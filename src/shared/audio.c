/*
 * audio.c — Explicit sample/voice ownership and streamed music.
 *
 * A SoundEffect owns decoded bytes. Each play borrows those bytes through a
 * raylib alias with its own cursor and volume. Music instead decodes chunks
 * while AppSession calls music_update; PlayMusicStream alone is insufficient.
 */
#include "audio.h"
#include <stdlib.h>

/* Seven effect aliases plus one streamed music track equals eight total voices,
 * matching the SNES S-DSP voice limit. Each alias owns independent playback
 * state while sharing its owner's decoded sample. */
#define EFFECT_VOICES 7
_Static_assert(EFFECT_VOICES + 1 == 8,
               "S-DSP audio voice limit requires 7 effect voices + 1 music stream == 8");
typedef struct {
    Sound alias;
    SoundEffect *owner;
    float volume;
} EffectVoice;
static EffectVoice voices[EFFECT_VOICES];
static MusicTrack *current_music;
static int s_music_volume = 128;

static int clamp_volume(int volume)
{
    if (volume < 0) return 0;
    if (volume > 128) return 128;
    return volume;
}

#ifdef MANGO_TESTING
/* Test builds count sound and music files loaded and still alive (audio.h). */
static int s_test_sound_loads, s_test_sounds_live;
static int s_test_music_loads, s_test_music_live;
int sound_test_loads(void) { return s_test_sound_loads; }
int sound_test_live(void) { return s_test_sounds_live; }
int music_test_loads(void) { return s_test_music_loads; }
int music_test_live(void) { return s_test_music_live; }
#endif

int audio_open(void)
{
    InitAudioDevice();
    return IsAudioDeviceReady() ? 0 : -1;
}

static void voice_clear(EffectVoice *voice)
{
    /* An alias must stop before its sample owner can disappear. Clearing the
     * slot also makes repeated cleanup harmless and permits its next use. */
    if (!voice->owner) return;
    StopSound(voice->alias);
    UnloadSoundAlias(voice->alias);
    *voice = (EffectVoice){0};
}

void sound_stop_all(void)
{
    for (int i = 0; i < EFFECT_VOICES; i++) voice_clear(&voices[i]);
}

void audio_close(void)
{
    sound_stop_all();
    music_stop();
    if (IsAudioDeviceReady()) CloseAudioDevice();
}

SoundEffect *sound_load(const char *path)
{
    if (!IsAudioDeviceReady()) return NULL;
    Sound sample = LoadSound(path);
    if (!IsSoundValid(sample)) return NULL;
    SoundEffect *sound = malloc(sizeof(*sound));
    if (!sound) {
        UnloadSound(sample);
        return NULL;
    }
    *sound = (SoundEffect){sample, 1.0f};
#ifdef MANGO_TESTING
    s_test_sound_loads++;
    s_test_sounds_live++;
#endif
    return sound;
}

void sound_stop(SoundEffect *sound)
{
    if (!sound) return;
    for (int i = 0; i < EFFECT_VOICES; i++)
        if (voices[i].owner == sound) voice_clear(&voices[i]);
}

void sound_unload(SoundEffect *sound)
{
    if (!sound) return;
    /* Release every alias referencing this sample before freeing the sample
     * itself; otherwise an audio callback could still read the shared bytes. */
    sound_stop(sound);
    UnloadSound(sound->sample);
    free(sound);
#ifdef MANGO_TESTING
    s_test_sounds_live--;
#endif
}

void sound_play(SoundEffect *sound, int volume)
{
    sound_play_at(sound, volume, 0.0f);
}

void sound_play_at(SoundEffect *sound, int volume, float pan)
{
    sound_play_ex(sound, volume, pan, 1.0f);
}

void sound_play_ex(SoundEffect *sound, int volume, float pan, float pitch)
{
    if (!sound) return;
    for (int i = 0; i < EFFECT_VOICES; i++) {
        EffectVoice *voice = &voices[i];
        /* Reuse only an idle voice. If all eight are busy, drop this new
         * effect rather than interrupting a sound already in progress. */
        if (voice->owner && IsSoundPlaying(voice->alias)) continue;
        voice_clear(voice);
        Sound alias = LoadSoundAlias(sound->sample);
        if (!IsSoundValid(alias)) return;
        *voice = (EffectVoice){alias, sound, clamp_volume(volume) / 128.0f};
        /* Multiplication combines user/sample loudness with this play's
         * distance attenuation. Dividing by 128 maps saved units to 0..1. */
        SetSoundVolume(alias, sound->volume * voice->volume);
        /* Set on every play: a fresh alias starts centred, and a source on
         * one side of the screen should sound from that side. */
        SetSoundPan(alias, pan);
        SetSoundPitch(alias, pitch);
        PlaySound(alias);
        return;
    }
}

void sound_set_volume(SoundEffect *sound, int volume)
{
    if (!sound) return;
    sound->volume = clamp_volume(volume) / 128.0f;
    for (int i = 0; i < EFFECT_VOICES; i++)
        if (voices[i].owner == sound)
            SetSoundVolume(voices[i].alias, sound->volume * voices[i].volume);
}

MusicTrack *music_load(const char *path)
{
    if (!IsAudioDeviceReady()) return NULL;
    Music stream = LoadMusicStream(path);
    if (!IsMusicValid(stream)) return NULL;
    MusicTrack *music = malloc(sizeof(*music));
    if (!music) {
        UnloadMusicStream(stream);
        return NULL;
    }
    stream.looping = true;
    music->stream = stream;
#ifdef MANGO_TESTING
    s_test_music_loads++;
    s_test_music_live++;
#endif
    return music;
}

void music_stop(void)
{
    if (current_music) StopMusicStream(current_music->stream);
    current_music = NULL;
}

void music_stop_track(MusicTrack *music)
{
    if (music && current_music == music) music_stop();
}

void music_unload(MusicTrack *music)
{
    if (!music) return;
    music_stop_track(music);
    UnloadMusicStream(music->stream);
    free(music);
#ifdef MANGO_TESTING
    s_test_music_live--;
#endif
}

void music_play(MusicTrack *music)
{
    music_stop();
    current_music = music;
    if (music) {
        SetMusicVolume(music->stream, s_music_volume / 128.0f);
        PlayMusicStream(music->stream);
    }
}

void music_pause(void)
{
    if (current_music) PauseMusicStream(current_music->stream);
}

void music_resume(void)
{
    if (current_music) ResumeMusicStream(current_music->stream);
}

void music_update(void)
{
    if (current_music) UpdateMusicStream(current_music->stream);
}
void music_set_volume(int volume)
{
    s_music_volume = clamp_volume(volume);
    if (current_music) SetMusicVolume(current_music->stream, s_music_volume / 128.0f);
}
