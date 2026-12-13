#include "shared/audio.h"
#include "game.h"
#include "levels/level.h"
#include <stdio.h>
#include <stdlib.h>

#ifndef INPUT_QUEUE_SIZE_BUDGET
#define INPUT_QUEUE_SIZE_BUDGET (16 * 1024)
#endif
_Static_assert(GAME_STATE_SIZE_BUDGET + LEVEL_DEF_SIZE_BUDGET + INPUT_QUEUE_SIZE_BUDGET <= 128 * 1024,
               "WRAM budgets (GameState + LevelDef + input queue) exceed 128 KiB");

extern float test_last_music_volume;

static int observing, alias_count, alias_frees, bad_order;
static Sound aliases[8];
static float volumes[8];
static float pans[8] = {99.0f, 99.0f};
static float pitches[8] = {99.0f, 99.0f};

Sound test_LoadSoundAlias(Sound source)
{
    Sound alias = LoadSoundAlias(source);
    if (observing && alias_count < 8) aliases[alias_count++] = alias;
    return alias;
}

void test_SetSoundVolume(Sound sound, float volume)
{
    if (observing) for (int i = 0; i < alias_count; i++)
        if (aliases[i].stream.buffer == sound.stream.buffer) volumes[i] = volume;
    SetSoundVolume(sound, volume);
}

/* Records each observed voice's stereo position (raylib 6: -1 left .. 1 right). */
void test_SetSoundPan(Sound sound, float pan)
{
    if (observing) for (int i = 0; i < alias_count; i++)
        if (aliases[i].stream.buffer == sound.stream.buffer) pans[i] = pan;
    SetSoundPan(sound, pan);
}

/* Records each observed voice's pitch (1 = as recorded). */
void test_SetSoundPitch(Sound sound, float pitch)
{
    if (observing) for (int i = 0; i < alias_count; i++)
        if (aliases[i].stream.buffer == sound.stream.buffer) pitches[i] = pitch;
    SetSoundPitch(sound, pitch);
}

void test_UnloadSoundAlias(Sound alias)
{
    if (observing) alias_frees++;
    UnloadSoundAlias(alias);
}

void test_UnloadSound(Sound sound)
{
    if (observing && alias_frees != alias_count) bad_order = 1;
    UnloadSound(sound);
}

static SoundEffect *make_silent_effect(void)
{
    Wave wave = {.frameCount=48000*5,.sampleRate=48000,.sampleSize=32,.channels=1};
    wave.data = calloc(wave.frameCount, sizeof(float));
    SoundEffect *effect = calloc(1, sizeof(*effect));
    if (!wave.data || !effect) { free(wave.data); free(effect); return NULL; }
    effect->sample = LoadSoundFromWave(wave);
    effect->volume = 1;
    UnloadWave(wave);
    if (!IsSoundValid(effect->sample)) { free(effect); return NULL; }
    return effect;
}

int audio_contract_test(void)
{
    /* A long silent sample keeps the overlap check independent of scheduling,
     * speakers and real content. Calls still go through raylib/miniaudio. */
    SoundEffect *effect = make_silent_effect();
    if (!effect) return 1;
    observing = 1;
    alias_count = alias_frees = bad_order = 0;
    sound_set_volume(effect, 64);
    pans[0] = pans[1] = 99.0f;
    pitches[0] = pitches[1] = 99.0f;
    sound_play(effect, 128);
    sound_play_ex(effect, 32, -0.5f, 1.25f);
    int failed = alias_count != 2;
    if (!failed) {
        /* A plain play is centred; sound_play_at sets the voice's own pan. */
        failed = aliases[0].stream.buffer == aliases[1].stream.buffer ||
                 !IsSoundPlaying(aliases[0]) || !IsSoundPlaying(aliases[1]) ||
                 volumes[0] != 0.5f || volumes[1] != 0.125f ||
                 pans[0] != 0.0f || pans[1] != -0.5f ||
                 pitches[0] != 1.0f || pitches[1] != 1.25f;
        sound_set_volume(effect, 32);
        failed |= volumes[0] != 0.25f || volumes[1] != 0.0625f;
        /* Out-of-range volumes clamp cleanly to [0, 128]. */
        sound_set_volume(effect, -10);
        if (volumes[0] != 0.0f || volumes[1] != 0.0f) {
            fprintf(stderr, "audio: sound_set_volume(-10) gave %g, %g\n", volumes[0], volumes[1]);
            failed = 1;
        }
        sound_set_volume(effect, 200);
        if (volumes[0] != 1.0f || volumes[1] != 0.25f) {
            fprintf(stderr, "audio: sound_set_volume(200) gave %g, %g\n", volumes[0], volumes[1]);
            failed = 1;
        }
        /* sound_stop releases active aliases for this effect immediately. */
        sound_stop(effect);
        if (alias_frees != 2) {
            fprintf(stderr, "audio: sound_stop alias_frees=%d\n", alias_frees);
            failed = 1;
        }
    }
    sound_unload(effect);
    failed |= alias_frees != 2 || bad_order;

    /* Clamp individual play volumes as well. */
    {
        SoundEffect *clamp_fx = make_silent_effect();
        if (!clamp_fx) { observing = 0; return 1; }
        alias_count = alias_frees = bad_order = 0;
        sound_play(clamp_fx, -5);
        sound_play(clamp_fx, 300);
        if (alias_count != 2 || volumes[0] != 0.0f || volumes[1] != 1.0f) {
            fprintf(stderr, "audio: clamp_fx count=%d vols=%g,%g\n",
                    alias_count, volumes[0], volumes[1]);
            failed = 1;
        }
        sound_unload(clamp_fx);
        if (alias_frees != 2 || bad_order) {
            fprintf(stderr, "audio: clamp_fx unload frees=%d bad=%d\n", alias_frees, bad_order);
            failed = 1;
        }
    }

    /* EFFECT_VOICES = 7 (leaving the 8th S-DSP channel for streamed music):
     * seven concurrent plays succeed and an 8th drops without stealing. */
    SoundEffect *cap = make_silent_effect();
    if (!cap) { observing = 0; return 1; }
    alias_count = alias_frees = bad_order = 0;
    for (int i = 0; i < 8; i++) sound_play(cap, 128);
    failed |= alias_count != 7;
    for (int i = 0; i < 7; i++) {
        if (!IsSoundPlaying(aliases[i])) failed = 1;
    }
    sound_unload(cap);
    failed |= alias_frees != 7 || bad_order;
    observing = 0;

    /* Music lifecycle + volume clamp + persistence across music_play(). */
    {
        MusicTrack *track = music_load("assets/sounds/levels/lava.qoa");
        MusicTrack *other = music_load("assets/sounds/levels/water.qoa");
        if (!track || !other) {
            music_unload(other);
            music_unload(track);
            fprintf(stderr, "audio: failed to load shipped QOA music track\n");
            return 1;
        }
        music_play(track);
        music_set_volume(64);
        if (test_last_music_volume != 0.5f) {
            fprintf(stderr, "audio: music_set_volume(64) got %g\n", test_last_music_volume);
            failed = 1;
        }
        music_set_volume(-5);
        if (test_last_music_volume != 0.0f) {
            fprintf(stderr, "audio: music_set_volume(-5) got %g\n", test_last_music_volume);
            failed = 1;
        }
        music_set_volume(999);
        if (test_last_music_volume != 1.0f) {
            fprintf(stderr, "audio: music_set_volume(999) got %g\n", test_last_music_volume);
            failed = 1;
        }
        /* Stopping an inactive track leaves current_music running. */
        music_stop_track(other);
        music_set_volume(32);
        if (test_last_music_volume != 0.25f) {
            fprintf(stderr, "audio: music_stop_track(other) got %g\n", test_last_music_volume);
            failed = 1;
        }

        /* Stopping, updating desired volume, then starting a track applies it. */
        music_stop();
        music_set_volume(48);
        test_last_music_volume = -1.0f;
        music_play(track);
        if (test_last_music_volume != (48.0f / 128.0f)) {
            fprintf(stderr, "audio: music_play persisted vol got %g\n", test_last_music_volume);
            failed = 1;
        }

        music_pause();
        music_update();
        music_resume();
        music_update();
        music_stop_track(track);
        music_set_volume(128);
        music_unload(other);
        music_unload(track);
        test_last_music_volume = -1.0f;
    }
    if (failed) fprintf(stderr, "audio: overlap, voice limit, pan, pitch, music or ownership failed\n");
    return failed;
}

/* Writes a big-endian integer of `bytes` bytes, as QOA headers store them. */
static unsigned char *qoa_put(unsigned char *at, unsigned long long value, int bytes)
{
    for (int i = bytes - 1; i >= 0; i--) *at++ = (unsigned char)(value >> (8 * i));
    return at;
}

/* Crafted QOA files whose headers disagree with their contents. raylib's
 * bundled qoa.h trusted them before the raylib PR #6162 bounds checks, which
 * the build applies through vendor/raylib/patches.json:
 * - a nine-channel file wrote decoder state past qoa_desc's eight-channel
 *   array (a stack write), and is now refused;
 * - a file header promising one sample, followed by a frame of twenty, wrote
 *   twenty samples into a one-sample buffer (a heap write). The buffer now
 *   covers whole frames, so the frame decodes inside it.
 * The first case fails in every build: an unbounded decoder accepts the file.
 * The second only differs in where the samples land, so only the sanitizer
 * build (the CI Sanitizers job runs this test under ASan) can see the
 * out-of-bounds write; elsewhere it pins the decoded result. */
int qoa_bounds_contract_test(void)
{
    unsigned char nine[8 + 8 + 9 * 16] = {0}, *at = nine;
    at = qoa_put(at, 0x716f6166, 4);                 /* "qoaf" */
    at = qoa_put(at, 1, 4);                          /* one sample per channel */
    at = qoa_put(at, (9ull << 56) | (44100ull << 32) | (0ull << 16) | (sizeof(nine) - 8), 8);
    Wave refused = LoadWaveFromMemory(".qoa", nine, (int)sizeof(nine));
    int failed = refused.data != NULL;
    UnloadWave(refused);

    unsigned char longer[8 + 8 + 16 + 8] = {0};
    at = qoa_put(longer, 0x716f6166, 4);
    at = qoa_put(at, 1, 4);
    at = qoa_put(at, (1ull << 56) | (44100ull << 32) | (20ull << 16) | (sizeof(longer) - 8), 8);
    Wave bounded = LoadWaveFromMemory(".qoa", longer, (int)sizeof(longer));
    /* The frame's twenty samples decode into the whole-frame buffer and
     * are what raylib reports. */
    failed |= bounded.data == NULL || bounded.frameCount != 20 || bounded.channels != 1;
    UnloadWave(bounded);

    /* All 12 shipped QOA files must decode cleanly at 16000 Hz mono. */
    {
        static const char *const shipped_qoa[] = {
            "assets/sounds/collectibles/coin.qoa",
            "assets/sounds/entities/bird.qoa",
            "assets/sounds/entities/fish.qoa",
            "assets/sounds/entities/spider.qoa",
            "assets/sounds/hazards/axe_trap.qoa",
            "assets/sounds/levels/lava.qoa",
            "assets/sounds/levels/water.qoa",
            "assets/sounds/levels/winds.qoa",
            "assets/sounds/player/player_hit.qoa",
            "assets/sounds/player/player_jump.qoa",
            "assets/sounds/screens/confirm_ui.qoa",
            "assets/sounds/surfaces/bouncepad.qoa",
        };
        for (size_t i = 0; i < sizeof(shipped_qoa) / sizeof(shipped_qoa[0]); i++) {
            Wave wave = LoadWave(shipped_qoa[i]);
            if (!wave.data || wave.frameCount == 0 ||
                wave.sampleRate != 16000 || wave.channels != 1) {
                fprintf(stderr, "audio: %s invalid QOA contract (rate=%u ch=%u frames=%u)\n",
                        shipped_qoa[i], wave.sampleRate, wave.channels, wave.frameCount);
                failed = 1;
            }
            UnloadWave(wave);
        }
    }
    if (failed) fprintf(stderr, "audio: a crafted QOA header or shipped QOA violated contract\n");
    return failed;
}
