/*
 * asset_cache_test.c — Which files are read, and when they are freed.
 *
 * The cases are run by session-test (which opens the window and the audio
 * device before each case and links the counting builds of the loaders):
 *
 *   asset_cache_contract_test   the cache alone: holders, idle entries,
 *                               trim, a full table, a missing file.
 *   session_asset_reuse_test    a whole session: Replay, Retry, Level
 *                               Select -> Play and Next Level read from
 *                               disk only what the session does not hold.
 *   menu_files_are_read_once_test  the start menu's logo, sound and font
 *                               are read by the first menu only.
 *   game_without_session_frees_its_files_test, and the menu's twin: no
 *                               session, so no cache; each loads and
 *                               frees its own copies.
 *
 * "Loads" below always means calls that really read a file, counted inside
 * texture_load, sound_load, music_load and font_load themselves, so a load
 * that went around the cache would be counted too.
 */
#include <stdio.h>
#include <string.h>

#include "test_paths.h"

#include "collision/collision_damage.h"  /* game_restart_after_game_over */
#include "core/app_session.h"
#include "core/game_resources.h"         /* DEFAULT_FLOOR_TILE_PATH */
#include "game.h"
#include "levels/level.h"
#include "levels/campaign_catalog.h"
#include "levels/level_ref.h"
#include "levels/level_session.h"
#include "levels/level_start.h"
#include "screens/start_menu.h"
#include "shared/asset_cache.h"
#include "shared/graphics.h"
#include "shared/platform.h"             /* str_copy */
#include "shared/ui.h"

#define COIN_PNG  "assets/sprites/collectibles/coin.png"
#define STAR_PNG  "assets/sprites/collectibles/star_yellow.png"
#define MUSIC_QOA "assets/sounds/levels/water.qoa"
#define SOUND_QOA "assets/sounds/collectibles/coin.qoa"

typedef struct {
    int textures, sounds, music, fonts;
} Counts;

static Counts loads_now(void)
{
    return (Counts){texture_test_loads(), sound_test_loads(), music_test_loads(), font_test_loads()};
}

static Counts live_now(void)
{
    return (Counts){texture_test_live(), sound_test_live(), music_test_live(), font_test_live()};
}

static int expect_int(const char *name, int actual, int expected)
{
    if (actual == expected) return 0;
    fprintf(stderr, "asset_cache_test: %s got %d expected %d\n", name, actual, expected);
    return 1;
}

static int expect_counts(const char *name, Counts got, Counts want)
{
    if (got.textures == want.textures && got.sounds == want.sounds &&
        got.music == want.music && got.fonts == want.fonts) return 0;
    fprintf(stderr, "asset_cache_test: %s got %d textures, %d sounds, %d music, %d fonts; "
            "expected %d, %d, %d, %d\n", name, got.textures, got.sounds, got.music, got.fonts,
            want.textures, want.sounds, want.music, want.fonts);
    return 1;
}

/* Files loaded since *mark; then move the mark to now. */
static Counts loads_since(Counts *mark)
{
    Counts now = loads_now();
    Counts delta = {now.textures - mark->textures, now.sounds - mark->sounds,
                    now.music - mark->music, now.fonts - mark->fonts};
    *mark = now;
    return delta;
}

static int expect_no_loads(const char *name, Counts *mark)
{
    return expect_counts(name, loads_since(mark), (Counts){0, 0, 0, 0});
}

static const CachedAsset *cache_entry(const AssetCache *cache, const char *path)
{
    for (int i = 0; i < cache->count; i++)
        if (strcmp(cache->entries[i].path, path) == 0) return &cache->entries[i];
    return NULL;
}

static int cache_idle_count(const AssetCache *cache)
{
    int idle = 0;
    for (int i = 0; i < cache->count; i++) idle += cache->entries[i].holders == 0;
    return idle;
}

/* ------------------------------------------------------------------ */
/* The cache alone                                                     */
/* ------------------------------------------------------------------ */

static int holders_are_counted_and_idle_entries_stay_loaded(void)
{
    AssetCache cache = {0};
    Counts live = live_now(), mark = loads_now();
    int failed = 0;

    Texture2D *first = asset_cache_texture_acquire(&cache, COIN_PNG);
    Texture2D *second = asset_cache_texture_acquire(&cache, COIN_PNG);
    failed |= expect_int("acquire loads the file", first != NULL, 1);
    failed |= expect_int("second acquire returns the same texture", second == first, 1);
    failed |= expect_counts("two acquires, one load", loads_since(&mark), (Counts){1, 0, 0, 0});
    failed |= expect_int("one entry", cache.count, 1);
    failed |= expect_int("two holders", cache.entries[0].holders, 2);

    asset_cache_texture_release(&cache, first);
    failed |= expect_int("one holder left", cache.entries[0].holders, 1);
    asset_cache_texture_release(&cache, second);
    failed |= expect_int("idle, not removed", cache.count, 1);
    failed |= expect_int("idle has no holders", cache.entries[0].holders, 0);
    failed |= expect_int("idle texture is still loaded", texture_test_live(), live.textures + 1);

    /* Releasing once too often, or something the cache never handed out,
     * is reported and changes nothing: no double unload. */
    Texture2D foreign = {0};
    asset_cache_texture_release(&cache, first);
    asset_cache_texture_release(&cache, &foreign);
    asset_cache_texture_release(&cache, NULL);
    failed |= expect_int("over-release keeps the count at zero", cache.entries[0].holders, 0);
    failed |= expect_int("over-release unloads nothing", texture_test_live(), live.textures + 1);

    /* The next holder gets the idle texture back without a load. */
    Texture2D *again = asset_cache_texture_acquire(&cache, COIN_PNG);
    failed |= expect_int("idle entry is reused", again == first, 1);
    failed |= expect_no_loads("reuse reads no file", &mark);

    /* Trim leaves a held entry alone and unloads an idle one. */
    Texture2D *star = asset_cache_texture_acquire(&cache, STAR_PNG);
    asset_cache_texture_release(&cache, again);
    asset_cache_trim(&cache);
    failed |= expect_int("trim keeps the held entry", cache.count, 1);
    failed |= expect_int("the held entry moved down", strcmp(cache.entries[0].path, STAR_PNG), 0);
    failed |= expect_int("its texture is untouched", cache.entries[0].asset == star, 1);
    failed |= expect_int("trim unloaded the idle one", texture_test_live(), live.textures + 1);
    asset_cache_texture_release(&cache, star);

    failed |= expect_int("nothing held at shutdown", asset_cache_clear(&cache), 0);
    failed |= expect_int("clear empties the table", cache.count, 0);
    failed |= expect_counts("everything unloaded once", live_now(), live);
    return failed;
}

static int sound_music_and_font_are_shared_too(void)
{
    AssetCache cache = {0};
    Counts live = live_now(), mark = loads_now();
    int failed = 0;

    MusicTrack *music = asset_cache_music_acquire(&cache, MUSIC_QOA);
    TextFont *font = asset_cache_font_acquire(&cache);
    TextFont *font_again = asset_cache_font_acquire(&cache);
    SoundEffect *sound = asset_cache_sound_acquire(&cache, SOUND_QOA);
    SoundEffect *sound_again = asset_cache_sound_acquire(&cache, SOUND_QOA);
    if (!music || !font || !sound) {
        fprintf(stderr, "asset_cache_test: sound, music or font did not load\n");
        asset_cache_clear(&cache);
        return 1;
    }
    failed |= expect_int("one font handle for both holders", font_again == font, 1);
    failed |= expect_int("one sound for both holders", sound_again == sound, 1);
    failed |= expect_counts("one sound, one music file, one font", loads_since(&mark),
                            (Counts){0, 1, 1, 1});

    /* A sound outlives the holder that released it while another holds it. */
    asset_cache_sound_release(&cache, sound);
    failed |= expect_int("released sound is still loaded", sound_test_live(), live.sounds + 1);
    asset_cache_sound_release(&cache, sound_again);

    /* Releasing the last holder silences the track but keeps it loaded. */
    music_play(music);
    failed |= expect_int("track plays", IsMusicStreamPlaying(music->stream), 1);
    asset_cache_music_release(&cache, music);
    failed |= expect_int("idle track is stopped", IsMusicStreamPlaying(music->stream), 0);
    failed |= expect_int("idle track is still loaded", music_test_live(), live.music + 1);
    failed |= expect_int("same track for the next holder",
                         asset_cache_music_acquire(&cache, MUSIC_QOA) == music, 1);
    failed |= expect_no_loads("reacquiring music and font reads nothing", &mark);

    /* A texture and a music file may not be confused by their kind. */
    failed |= expect_int("a track is not a texture",
                         asset_cache_texture_acquire(&cache, MUSIC_QOA) == NULL, 1);

    asset_cache_music_release(&cache, music);
    asset_cache_font_release(&cache, font);
    asset_cache_font_release(&cache, font_again);
    asset_cache_trim(&cache);
    failed |= expect_int("trim empties an all-idle cache", cache.count, 0);
    failed |= expect_counts("sound, music and font unloaded once", live_now(), live);
    return failed;
}

/*
 * A file that cannot be loaded is not remembered: the next acquire reads
 * the disk again, so putting the file back fixes the next game.
 */
static int missing_file_is_tried_again(void)
{
    const char *path = TEST_OUT "asset-cache-retry.png";
    AssetCache cache = {0};
    Counts live = live_now();
    int failed = 0;

    if (strlen(path) >= ASSET_CACHE_PATH_SIZE) return 0;  /* an unusually long OUTDIR */
    remove(path);
    failed |= expect_int("missing file gives NULL", asset_cache_texture_acquire(&cache, path) == NULL, 1);
    failed |= expect_int("missing file adds no entry", cache.count, 0);

    int size = 0;
    unsigned char *bytes = LoadFileData(COIN_PNG, &size);
    if (!bytes || !SaveFileData(path, bytes, size)) {
        fprintf(stderr, "asset_cache_test: cannot write %s\n", path);
        UnloadFileData(bytes);
        return 1;
    }
    UnloadFileData(bytes);
    Texture2D *texture = asset_cache_texture_acquire(&cache, path);
    failed |= expect_int("the file is read once it exists", texture != NULL, 1);
    asset_cache_texture_release(&cache, texture);
    remove(path);

    /* A path longer than the key is refused instead of being cut short. */
    char too_long[ASSET_CACHE_PATH_SIZE + 8];
    memset(too_long, 'a', sizeof(too_long) - 1);
    too_long[sizeof(too_long) - 1] = '\0';
    failed |= expect_int("too long a path gives NULL", asset_cache_texture_acquire(&cache, too_long) == NULL, 1);
    failed |= expect_int("NULL path gives NULL", asset_cache_texture_acquire(&cache, NULL) == NULL, 1);

    asset_cache_clear(&cache);
    failed |= expect_counts("nothing left behind", live_now(), live);
    return failed;
}

/*
 * The shipped sounds are QOA, but a level may still name a WAV of its own,
 * so WAV sounds and music keep loading (and unloading cleanly: raylib's WAV
 * music decoder carries a source fix, see vendor/raylib/README.md).
 */
static int wav_sound_and_music_still_load(void)
{
    /* One file per kind: the cache never hands one path out as two kinds. */
    const char *sound_path = TEST_OUT "asset-cache-sound.wav";
    const char *music_path = TEST_OUT "asset-cache-music.wav";
    static short pcm[2205];
    AssetCache cache = {0};
    Counts live = live_now();
    int failed = 0;

    if (strlen(music_path) >= ASSET_CACHE_PATH_SIZE) return 0;  /* an unusually long OUTDIR */
    for (int i = 0; i < 2205; i++) pcm[i] = (short)((i % 50) * 400 - 10000);
    Wave wave = {.frameCount = 2205, .sampleRate = 22050, .sampleSize = 16,
                 .channels = 1, .data = pcm};
    if (!ExportWave(wave, sound_path) || !ExportWave(wave, music_path)) {
        fprintf(stderr, "asset_cache_test: cannot write %s\n", music_path);
        return 1;
    }
    SoundEffect *sound = asset_cache_sound_acquire(&cache, sound_path);
    MusicTrack *music = asset_cache_music_acquire(&cache, music_path);
    failed |= expect_int("a WAV sound loads", sound != NULL, 1);
    failed |= expect_int("a WAV track loads", music != NULL, 1);
    if (music) {
        music_play(music);
        failed |= expect_int("the WAV track plays", IsMusicStreamPlaying(music->stream), 1);
        asset_cache_music_release(&cache, music);
    }
    if (sound) asset_cache_sound_release(&cache, sound);
    asset_cache_clear(&cache);
    remove(sound_path);
    remove(music_path);
    failed |= expect_counts("WAV sound and track unloaded", live_now(), live);
    return failed;
}

/* The i-th of many spellings of one file: "./" repeated in three places. */
static void spelled_path(int i, char *out, size_t size)
{
    static const char *dots[] = {"", "./", "././", "./././"};
    snprintf(out, size, "assets/%ssprites/%scollectibles/%scoin.png",
             dots[i % 4], dots[(i / 4) % 4], dots[(i / 16) % 4]);
}

static int full_table_makes_room_from_idle_entries(void)
{
    static AssetCache cache;
    static Texture2D *held[ASSET_CACHE_MAX];
    char path[ASSET_CACHE_PATH_SIZE];
    Counts live = live_now();
    int failed = 0;

    cache = (AssetCache){0};
    _Static_assert(ASSET_CACHE_MAX <= 64, "spelled_path makes 64 different paths");
    for (int i = 0; i < ASSET_CACHE_MAX; i++) {
        spelled_path(i, path, sizeof(path));
        held[i] = asset_cache_texture_acquire(&cache, path);
        if (!held[i]) {
            fprintf(stderr, "asset_cache_test: could not load %s\n", path);
            asset_cache_clear(&cache);
            return 1;
        }
    }
    failed |= expect_int("table is full", cache.count, ASSET_CACHE_MAX);

    /* Everything is held: one more file is refused, and nothing leaks. */
    failed |= expect_int("full table refuses another file",
                         asset_cache_texture_acquire(&cache, STAR_PNG) == NULL, 1);
    failed |= expect_int("refusal loaded nothing", texture_test_live(), live.textures + ASSET_CACHE_MAX);

    /* One idle entry is enough: acquire trims it away and takes its place. */
    asset_cache_texture_release(&cache, held[7]);
    held[7] = NULL;
    Texture2D *star = asset_cache_texture_acquire(&cache, STAR_PNG);
    failed |= expect_int("an idle entry made room", star != NULL, 1);
    failed |= expect_int("table is full again", cache.count, ASSET_CACHE_MAX);
    spelled_path(7, path, sizeof(path));
    failed |= expect_int("the idle entry is gone", cache_entry(&cache, path) == NULL, 1);
    spelled_path(8, path, sizeof(path));
    failed |= expect_int("a held entry kept its texture",
                         cache_entry(&cache, path) && cache_entry(&cache, path)->asset == held[8], 1);

    /* Shutting down with holders is reported, and still unloads each once.
     * Two stay held here: held[8] and the star. */
    for (int i = 0; i < ASSET_CACHE_MAX; i++)
        if (i != 8) asset_cache_texture_release(&cache, held[i]);
    failed |= expect_int("clear reports the entries still held", asset_cache_clear(&cache), 2);
    failed |= expect_counts("clear unloaded all of them", live_now(), live);
    return failed;
}

/* Without a cache, acquire and release are a plain load and unload. */
static int null_cache_loads_private_copies(void)
{
    Counts live = live_now(), mark = loads_now();
    int failed = 0;

    Texture2D *one = asset_cache_texture_acquire(NULL, COIN_PNG);
    Texture2D *two = asset_cache_texture_acquire(NULL, COIN_PNG);
    TextFont *font = asset_cache_font_acquire(NULL);
    MusicTrack *music = asset_cache_music_acquire(NULL, MUSIC_QOA);
    failed |= expect_int("private copies are separate", one && two && one != two, 1);
    failed |= expect_counts("each acquire loads", loads_since(&mark), (Counts){2, 0, 1, 1});
    asset_cache_texture_release(NULL, one);
    asset_cache_texture_release(NULL, two);
    asset_cache_font_release(NULL, font);
    asset_cache_music_release(NULL, music);
    asset_cache_trim(NULL);
    failed |= expect_int("clearing no cache is harmless", asset_cache_clear(NULL), 0);
    failed |= expect_counts("each release unloads", live_now(), live);
    return failed;
}

static int metrics_equal(const ImageMetrics *a, const ImageMetrics *b)
{
    return a && b &&
           a->opaque == b->opaque &&
           a->first_row == b->first_row &&
           a->row_count == b->row_count &&
           a->first_col == b->first_col &&
           a->col_count == b->col_count &&
           a->opaque_from_row == b->opaque_from_row;
}

static int texture_metrics_are_cached_per_entry(void)
{
    const char *path = TEST_OUT "asset-cache-metrics.png";
    const char *path2 = TEST_OUT "asset-cache-metrics-gone.png";
    AssetCache cache = {0};
    Counts live = live_now();
    int failed = 0;

    if (strlen(path2) >= ASSET_CACHE_PATH_SIZE) return 0;  /* unusually long OUTDIR */
    int size = 0;
    unsigned char *bytes = LoadFileData(COIN_PNG, &size);
    if (!bytes || !SaveFileData(path, bytes, size) || !SaveFileData(path2, bytes, size)) {
        fprintf(stderr, "asset_cache_test: cannot write %s or %s\n", path, path2);
        UnloadFileData(bytes);
        remove(path);
        remove(path2);
        return 1;
    }

    Texture2D *tex = asset_cache_texture_acquire(&cache, path);
    failed |= expect_int("metrics test acquires texture", tex != NULL, 1);

    ImageMetrics first = {0};
    failed |= expect_int("first metrics call succeeds",
                         asset_cache_texture_metrics(&cache, path, &first), 1);
    failed |= expect_int("entry remembers measured metrics",
                         cache_entry(&cache, path) && cache_entry(&cache, path)->has_metrics, 1);
    failed |= expect_int("coin metrics are partial",
                         first.opaque == 0 && first.row_count > 0 && first.col_count > 0, 1);

    /* Delete the file on disk: a cache hit serves metrics without touching disk. */
    remove(path);
    ImageMetrics cached = {0};
    failed |= expect_int("cached metrics ignore removed file",
                         asset_cache_texture_metrics(&cache, path, &cached), 1);
    failed |= expect_int("cached metrics match initial measurement",
                         metrics_equal(&first, &cached), 1);

    /* Unacquired / NULL / invalid-argument calls leave cache.count untouched,
     * while the persistent metrics table caches successful measurements. */
    ImageMetrics direct = {0};
    failed |= expect_int("NULL cache measures from disk",
                         asset_cache_texture_metrics(NULL, COIN_PNG, &direct), 1);
    failed |= expect_int("direct metrics match cached",
                         metrics_equal(&first, &direct), 1);
    failed |= expect_int("NULL path returns 0",
                         asset_cache_texture_metrics(&cache, NULL, &direct), 0);
    failed |= expect_int("NULL output returns 0",
                         asset_cache_texture_metrics(&cache, path, NULL), 0);
    failed |= expect_int("missing path returns 0 cleanly",
                         asset_cache_texture_metrics(&cache, "assets/no-such-metrics.png", &direct), 0);
    failed |= expect_int("unacquired fallback leaves cache count untouched", cache.count, 1);

    /* SL-L8: metrics survive asset_cache_trim even after the idle texture entry is dropped,
     * and unacquired valid PNGs also cache in metrics_entries without inflating cache.count. */
    failed |= expect_int("unacquired valid PNG caches metrics",
                         asset_cache_texture_metrics(&cache, COIN_PNG, &direct), 1);
    failed |= expect_int("unacquired PNG left cache.count untouched", cache.count, 1);
    asset_cache_texture_release(&cache, tex);
    asset_cache_trim(&cache);
    failed |= expect_int("trim unloaded idle texture", cache.count, 0);
    ImageMetrics after_trim = {0};
    failed |= expect_int("persistent metrics hit after trim and unlink",
                         asset_cache_texture_metrics(&cache, path, &after_trim), 1);
    failed |= expect_int("persistent metrics match original",
                         metrics_equal(&first, &after_trim), 1);
    tex = asset_cache_texture_acquire(&cache, STAR_PNG);
    failed |= expect_int("re-acquire different texture succeeds", tex != NULL, 1);

    /* A cached entry whose file vanishes before first measurement returns 0
     * and keeps has_metrics at 0 so future calls do not cache a failure. */
    Texture2D *tex2 = asset_cache_texture_acquire(&cache, path2);
    failed |= expect_int("second metrics test acquires texture", tex2 != NULL, 1);
    remove(path2);
    failed |= expect_int("unmeasured vanished file returns 0",
                         asset_cache_texture_metrics(&cache, path2, &direct), 0);
    failed |= expect_int("vanished file leaves has_metrics at 0",
                         cache_entry(&cache, path2) && cache_entry(&cache, path2)->has_metrics == 0, 1);

    asset_cache_texture_release(&cache, tex2);
    asset_cache_texture_release(&cache, tex);

    /* Single-decode acquire_with_metrics caches metrics alongside the texture
     * (including across trim/re-acquire and NULL-cache private loads). */
    ImageMetrics direct_m = {0};
    int has_direct_m = 0;
    Texture2D *direct_tex = asset_cache_texture_acquire_with_metrics(
        NULL, COIN_PNG, &direct_m, &has_direct_m);
    failed |= expect_int("NULL-cache acquire_with_metrics loads",
                         direct_tex != NULL && has_direct_m == 1, 1);
    failed |= expect_int("NULL-cache metrics match", metrics_equal(&first, &direct_m), 1);
    asset_cache_texture_release(NULL, direct_tex);
    direct_m = (ImageMetrics){0};
    direct_tex = asset_cache_texture_acquire_with_metrics(NULL, COIN_PNG, &direct_m, NULL);
    failed |= expect_int("NULL has_metrics still populates out",
                         direct_tex != NULL && metrics_equal(&first, &direct_m), 1);
    asset_cache_texture_release(NULL, direct_tex);
    has_direct_m = 1;
    direct_tex = asset_cache_texture_acquire_with_metrics(NULL, COIN_PNG, NULL, &has_direct_m);
    failed |= expect_int("NULL out clears has_metrics",
                         direct_tex != NULL && has_direct_m == 0, 1);
    asset_cache_texture_release(NULL, direct_tex);
    failed |= expect_int("missing texture_load_with_metrics returns NULL",
                         texture_load_with_metrics("assets/no-such-metrics.png",
                                                   &direct_m, &has_direct_m) == NULL &&
                             has_direct_m == 0,
                         1);

    if (SaveFileData(path, bytes, size)) {
        ImageMetrics cold_m = {0};
        int has_cold_m = 0;
        Texture2D *cold_tex = asset_cache_texture_acquire_with_metrics(
            &cache, path, &cold_m, &has_cold_m);
        failed |= expect_int("cached acquire_with_metrics loads",
                             cold_tex != NULL && has_cold_m == 1, 1);
        failed |= expect_int("cached acquire_with_metrics matches",
                             metrics_equal(&first, &cold_m), 1);
        ImageMetrics warm_m = {0};
        int has_warm_m = 0;
        Texture2D *warm_tex = asset_cache_texture_acquire_with_metrics(
            &cache, path, &warm_m, &has_warm_m);
        failed |= expect_int("second acquire_with_metrics reuses entry",
                             warm_tex == cold_tex && has_warm_m == 1, 1);
        asset_cache_texture_release(&cache, warm_tex);
        asset_cache_texture_release(&cache, cold_tex);
        asset_cache_trim(&cache);
        ImageMetrics re_m = {0};
        int has_re_m = 0;
        Texture2D *re_tex = asset_cache_texture_acquire_with_metrics(
            &cache, path, &re_m, &has_re_m);
        failed |= expect_int("re-acquire after trim hits persistent metrics",
                             re_tex != NULL && has_re_m == 1 &&
                                 metrics_equal(&first, &re_m),
                             1);
        asset_cache_texture_release(&cache, re_tex);
        remove(path);
    }

    UnloadFileData(bytes);
    asset_cache_clear(&cache);
    failed |= expect_int("clear resets metrics cache", cache.metrics_count, 0);
    failed |= expect_counts("metrics test leaves nothing loaded", live_now(), live);
    return failed;
}

static int sl_shared_levels_contracts(void)
{
    int failed = 0;

    /* SL-M2: portable filenames reject whitespace-only stems & trailing spaces before '.'. */
    failed |= expect_int("whitespace-only stem rejected", level_file_name_portable("   .toml", 8), 0);
    failed |= expect_int("tab-only stem rejected", level_file_name_portable("\t .toml", 7), 0);
    failed |= expect_int("trailing space before dot rejected", level_file_name_portable("level .toml", 11), 0);
    failed |= expect_int("trailing space after extension rejected", level_file_name_portable("level.toml ", 11), 0);
    failed |= expect_int("valid filename accepted", level_file_name_portable("level_01.toml", 13), 1);

    /* SL-M2 / SL-M3: campaign display name fallback & duplicate canonical detection. */
    {
        CampaignLevel entries[2];
        CampaignCatalog catalog = {entries, 2};
        char err[256] = {0};

        memset(entries, 0, sizeof(entries));
        str_copy(entries[0].path, "levels/01_lugio_01.toml", sizeof(entries[0].path));
        str_copy(entries[1].path, "levels/01_lugio_01.toml", sizeof(entries[1].path));
        entries[0].loaded = 1;
        entries[1].loaded = 1;
        failed |= expect_int("duplicate path rejected by catalog check",
                             campaign_catalog_check(&catalog, err, sizeof(err)) != 0, 1);
    }
    {
        const char *dup_manifest =
            "format_version = 1\n"
            "levels = [\"levels/01_lugio_01.toml\", \"levels/01_lugio_01.toml\"]\n";
        CampaignCatalog cat = {0};
        failed |= expect_int("manifest loader rejects duplicate level",
                             campaign_catalog_load_text(dup_manifest, strlen(dup_manifest),
                                                        "dup_test.toml", &cat) != 0, 1);
        campaign_catalog_cleanup(&cat);
    }
    {
        /* White-space-only level.name derives display_name from filename and truncates
         * long UTF-8 filenames on a codepoint boundary. */
        CampaignLevel entry = {0};
        str_copy(entry.path, "levels/01_lugio_01.toml", sizeof(entry.path));
        campaign_entry_load(&entry);
        str_copy(entry.level.name, " \t \r\n ", sizeof(entry.level.name));
        CampaignCatalog cat = {&entry, 1};
        char err[256] = {0};
        entry.level.next_phase[0] = '\0';
        (void)campaign_catalog_check(&cat, err, sizeof(err));
        failed |= expect_int("whitespace name falls back to stem",
                             strcmp(entry.display_name, "01_lugio_01") == 0, 1);
    }

    /* SL-L3: sprite_draw_region guards zero/negative dest & source bounds without texture switch. */
    {
        Texture2D dummy = {.id = 999u, .width = 16, .height = 16};
        (void)texture_take_switches();
        sprite_draw_region(NULL, 0, 0, 4, 4, &(IntRect){0, 0, 16, 16}, WHITE);
        sprite_draw_region(&dummy, 0, 0, 4, 4, NULL, WHITE);
        sprite_draw_region(&dummy, 0, 0, 4, 4, &(IntRect){0, 0, 0, 16}, WHITE);
        sprite_draw_region(&dummy, 0, 0, 4, 4, &(IntRect){0, 0, 16, -2}, WHITE);
        sprite_draw_region(&dummy, -1, 0, 4, 4, &(IntRect){0, 0, 16, 16}, WHITE);
        sprite_draw_region(&dummy, 0, -1, 4, 4, &(IntRect){0, 0, 16, 16}, WHITE);
        sprite_draw_region(&dummy, 12, 0, 8, 4, &(IntRect){0, 0, 16, 16}, WHITE);
        sprite_draw_region(&dummy, 0, 12, 4, 8, &(IntRect){0, 0, 16, 16}, WHITE);
        failed |= expect_int("invalid sprite_draw_region skips drawing cleanly",
                             texture_take_switches(), 0);
    }

    /* SL-L1: game_level_load_initial resolves start point before committing. */
    {
        GameState *gs = calloc(1, sizeof(*gs));
        AssetCache cache = {0};
        if (!gs) return 1;
        gs->cache = &cache;
        if (game_resources_load(&gs->assets) == 0) {
            str_copy(gs->world.level_path, "levels/01_lugio_01.toml",
                     sizeof(gs->world.level_path));
            gs->screen.start_kind = LEVEL_START_AT_CHECKPOINT;
            gs->screen.start_checkpoint = 999;
            gs->world.score = 1234;
            gs->world.player.x = 77.0f;
            failed |= expect_int("bad start checkpoint fails load",
                                 game_level_load_initial(gs) != 0, 1);
            failed |= expect_int("prior score state kept on failure",
                                 gs->world.score, 1234);
            failed |= expect_int("prior player position kept on failure",
                                 gs->world.player.x == 77.0f, 1);
            failed |= expect_int("no staged LevelDef committed on failure",
                                 gs->world.level_def == NULL, 1);
        }
        game_resources_unload(&gs->assets);
        asset_cache_clear(&cache);
        free(gs);
    }

    /* SL-M7 / SL-M5 / SL-L6 / SL-M4 / SL-L9: UI null guards, dropdown scroll clamp,
     * tooltip wrapping, negative odd-step rounding, and UTF-8 edit scrolling. */
    {
        TextFont *font = font_load();
        if (!font) return 1;
        UIState ui = {0};
        const char *opts[] = {"A", "B", "C", "D", "E", "F", "G"};
        int selected = 0;
        int neg_val = 0;
        char text_buf[64] = "caf\xc3\xa9_world_\xc3\xa9\xc3\xa9";

        ui_init(&ui, font);
        ui.view_w = 240;
        ui.view_h = 80;
        failed |= expect_int("dropdown NULL UI returns 0",
                             ui_dropdown_unlisted(NULL, 1, 0, 0, 80, opts, 7, &selected, "-"), 0);
        ui_begin_frame(&ui);
        ui_focus_field(&ui, 10);
        ui_dropdown_unlisted(&ui, 10, 10, 10, 100, opts, 7, &selected, "-");
        ui_begin_frame(&ui);
        ui_dropdown_key(&ui, UI_KEY_END);
        ui_dropdown_unlisted(&ui, 10, 10, 10, 100, opts, 7, &selected, "-");
        ui_draw_overlays(&ui);
        failed |= expect_int("dropdown scroll clamps in short viewport",
                             ui.dropdown_scroll > 0, 1);

        ui_begin_frame(&ui);
        ui.time_ms = 0;
        ui_label(&ui, 10, 10, "tip");
        ui_tooltip(&ui, "line1\nsecond line wraps cleanly here");
        ui.time_ms = 1000;
        ui_draw_overlays(&ui);
        ui_draw_overlays(NULL);

        ui_begin_frame(&ui);
        ui_focus_field(&ui, 20);
        ui_int_field_limited(&ui, 20, 10, 10, 80, &neg_val, -20, 20, 3);
        ui_begin_frame(&ui);
        ui_edit_key(&ui, UI_KEY_SELECT_ALL, 0);
        ui_queue_text_input(&ui, "-5");
        ui_int_field_limited(&ui, 20, 10, 10, 80, &neg_val, -20, 20, 3);
        ui_apply_active_edit(&ui);
        failed |= expect_int("negative odd-step rounds to -6", neg_val, -6);

        ui_begin_frame(&ui);
        ui_focus_field(&ui, 21);
        ui_text_field(&ui, 21, 10, 10, 40, text_buf, (int)sizeof(text_buf));
        ui_begin_frame(&ui);
        ui_text_field(&ui, 21, 10, 10, 40, text_buf, (int)sizeof(text_buf));
        ui_edit_key(&ui, UI_KEY_LEFT, 0);
        ui_begin_frame(&ui);
        ui_text_field(&ui, 21, 10, 10, 40, text_buf, (int)sizeof(text_buf));
        ui_cancel_active_edit(&ui);

        ui_cleanup(&ui);
        font_unload(font);
    }
    return failed;
}

int asset_cache_contract_test(void)
{
    return holders_are_counted_and_idle_entries_stay_loaded() |
           sound_music_and_font_are_shared_too() |
           missing_file_is_tried_again() |
           wav_sound_and_music_still_load() |
           full_table_makes_room_from_idle_entries() |
           null_cache_loads_private_copies() |
           texture_metrics_are_cached_per_entry() |
           sl_shared_levels_contracts();
}

/* ------------------------------------------------------------------ */
/* A whole session                                                     */
/* ------------------------------------------------------------------ */

#define MAX_LEVEL_FILES (MAX_BACKGROUND_LAYERS + MAX_FOG_TEXTURES + MAX_PLATFORMS + 8)

typedef struct {
    char paths[MAX_LEVEL_FILES][ASSET_CACHE_PATH_SIZE];
    int  count;
} FileSet;

static int file_set_has(const FileSet *set, const char *path)
{
    for (int i = 0; i < set->count; i++)
        if (strcmp(set->paths[i], path) == 0) return 1;
    return 0;
}

static void file_set_add(FileSet *set, const char *path)
{
    if (!path[0] || file_set_has(set, path) || set->count >= MAX_LEVEL_FILES) return;
    str_copy(set->paths[set->count++], path, ASSET_CACHE_PATH_SIZE);
}

/*
 * level_textures — Every image a game on this level holds in the cache,
 * worked out from the LevelDef alone (not from the cache under test): its
 * own layers, strip, floor and platform tiles, plus the three every game
 * holds.
 */
static void level_textures(const LevelDef *def, FileSet *set)
{
    set->count = 0;
    file_set_add(set, "assets/sprites/foregrounds/water.png");
    file_set_add(set, "assets/sprites/player/player.png");
    file_set_add(set, "assets/sprites/screens/hud_coins.png");
    for (int i = 0; i < def->background_layer_count; i++) file_set_add(set, def->background_layers[i].path);
    for (int i = 0; i < def->fog_layer_count; i++) file_set_add(set, def->fog_layers[i].path);
    if (def->foreground_layer_count > 0)
        file_set_add(set, def->foreground_layers[def->foreground_layer_count - 1].path);
    if (strcmp(def->floor_tile_path, DEFAULT_FLOOR_TILE_PATH) != 0) file_set_add(set, def->floor_tile_path);
    for (int i = 0; i < def->platform_count; i++) file_set_add(set, def->platforms[i].tile_path);
}

static int count_missing_from(const FileSet *set, const FileSet *other)
{
    int missing = 0;
    for (int i = 0; i < set->count; i++) missing += !file_set_has(other, set->paths[i]);
    return missing;
}

static const LevelDef *active_level(const AppSession *session)
{
    return (const LevelDef *)session->game->world.runtime.current_level;
}

/*
 * After a level has opened, the cache holds exactly that level's files:
 * each one held, none idle, nothing left over from the level before. Once
 * a menu has been open it also holds the menu's logo, which the session
 * keeps for the next menu.
 */
static int expect_cache_holds_level(const char *step, const AppSession *session)
{
    static FileSet files;
    const LevelDef *def = active_level(session);
    const AssetCache *cache = &session->cache;
    int textures = 0, failed = 0;

    level_textures(def, &files);
    for (int i = 0; i < cache->count; i++) textures += cache->entries[i].kind == ASSET_TEXTURE;
    for (int i = 0; i < files.count; i++) {
        const CachedAsset *entry = cache_entry(cache, files.paths[i]);
        if (!entry || entry->holders < 1) {
            fprintf(stderr, "asset_cache_test: %s: %s is not held\n", step, files.paths[i]);
            failed = 1;
        }
    }
    int menu_textures = session->menu_logo != NULL;
    if (expect_int(step, textures, files.count + menu_textures) || expect_int(step, cache_idle_count(cache), 0)) {
        fprintf(stderr, "asset_cache_test: %s: cache holds other files than the level's\n", step);
        failed = 1;
    }
    return failed;
}

/* With the game closed and the menu open, every file of the level that was
 * played is still in the cache, held by nobody. */
static int expect_level_files_idle(const AssetCache *cache, const FileSet *files)
{
    int failed = 0;
    for (int i = 0; i < files->count; i++) {
        const CachedAsset *entry = cache_entry(cache, files->paths[i]);
        if (!entry || entry->holders != 0) {
            fprintf(stderr, "asset_cache_test: %s is not idle while the menu is open\n", files->paths[i]);
            failed = 1;
        }
    }
    return failed;
}

/* Leave the game for the menu, as Level Select does. 0 when the menu opened. */
static int go_to_level_select(AppSession *session)
{
    session->game->screen.route = GAME_ROUTE_LEVEL_SELECT;
    session_frame(session);
    return !session->menu;
}

/* Press Play on path. 0 when the game opened. */
static int play_from_menu(AppSession *session, const char *path)
{
    str_copy(session->menu->selected_level_path, path, sizeof(session->menu->selected_level_path));
    session->menu->route = MENU_ROUTE_PLAY;
    session_frame(session);
    return !session->game;
}

/* Finish the level with Next Level chosen, as the completion screen does. */
static int go_to_next_level(AppSession *session)
{
    GameState *game = session->game;
    char next[sizeof(game->screen.completion.next_phase)];
    /* Copy the path: the level change frees the LevelDef it comes from. */
    str_copy(next, active_level(session)->next_phase, sizeof(next));
    str_copy(game->screen.completion.next_phase, next, sizeof(game->screen.completion.next_phase));
    game->screen.route = GAME_ROUTE_NEXT_LEVEL;
    session_frame(session);
    return !session->game || strcmp(session->game->world.level_path, next) != 0;
}

static int replay(AppSession *session)
{
    int opened = session->game_open_count;
    session->game->screen.route = GAME_ROUTE_REPLAY;
    session_frame(session);
    return !session->game || session->game_open_count != opened + 1;
}

int session_asset_reuse_test(void)
{
    const char *sandbox = "levels/00_sandbox_01.toml";
    static FileSet before, after;
    Counts live = live_now(), mark = loads_now();
    int failed = 0;

    AppSessionConfig config = {.level_path = sandbox};
    AppSession *session = session_create(&config);
    if (!session || !session->game) {
        session_destroy(&session);
        return 1;
    }

    /* The first game really reads its files; without this the zeros below
     * would prove nothing. The shared sprites and sounds, then the level's
     * own images, its music and the font. */
    level_textures(active_level(session), &before);
    Counts opened = loads_since(&mark);
    failed |= expect_int("level has its own files", before.count > 3, 1);
    int shared_textures = (int)(sizeof(TextureResources) / sizeof(Texture2D *));
    int shared_sounds = (int)(sizeof(AudioResources) / sizeof(SoundEffect *));
    failed |= expect_counts("first open reads every file once", opened,
                            (Counts){shared_textures + before.count, shared_sounds, 1, 1});
    failed |= expect_int("game borrows the session's cache", session->game->cache == &session->cache, 1);
    failed |= expect_cache_holds_level("first open", session);

    /* Replay: a new GameState on the same level. */
    Texture2D *sheet = session->game->world.player.texture;
    MusicTrack *track = session->game->world.music;
    if (replay(session)) goto broken;
    failed |= expect_no_loads("Replay reads nothing", &mark);
    failed |= expect_int("Replay reuses the player sheet", session->game->world.player.texture == sheet, 1);
    failed |= expect_int("Replay reuses the music track", session->game->world.music == track, 1);
    failed |= expect_int("Replay restarts the music",
                         track && IsMusicStreamPlaying(track->stream), 1);
    failed |= expect_cache_holds_level("Replay", session);

    /* Retry after game over: the same GameState starts the level again. */
    session->game->screen.game_over = 1;
    game_restart_after_game_over(session->game);
    failed |= expect_no_loads("Retry reads nothing", &mark);

    /* Level Select, then Play the same level. This session began in a game,
     * so this is its first menu: it reads its logo and confirm sound (the
     * font is the one the HUD already made). The game that follows reads
     * nothing. */
    if (go_to_level_select(session)) goto broken;
    failed |= expect_level_files_idle(&session->cache, &before);
    failed |= expect_int("an idle track is silent", IsMusicStreamPlaying(track->stream), 0);
    failed |= expect_counts("the first menu reads its logo and sound", loads_since(&mark),
                            (Counts){1, 1, 0, 0});
    if (play_from_menu(session, sandbox)) goto broken;
    failed |= expect_no_loads("going back into the level reads nothing", &mark);
    failed |= expect_cache_holds_level("back in the level", session);

    /* Next Level to a level with other scenery: only its new files are
     * read, and the old level's files are unloaded once it has opened. */
    int live_textures = texture_test_live();
    if (go_to_next_level(session)) goto broken;
    level_textures(active_level(session), &after);
    int added = count_missing_from(&after, &before), dropped = count_missing_from(&before, &after);
    failed |= expect_int("the next level adds files", added > 0, 1);
    failed |= expect_int("the next level drops files", dropped > 0, 1);
    failed |= expect_counts("Next Level reads only what it adds", loads_since(&mark),
                            (Counts){added, 0, 1, 0});
    failed |= expect_int("the old level's files are unloaded", texture_test_live(),
                         live_textures + added - dropped);
    failed |= expect_int("one music track is loaded", music_test_live(), live.music + 1);
    failed |= expect_cache_holds_level("Next Level", session);

    if (replay(session)) goto broken;
    failed |= expect_no_loads("Replay of the next level reads nothing", &mark);

    /* Next Level to a level with the same scenery and music: nothing. */
    before = after;
    if (go_to_next_level(session)) goto broken;
    level_textures(active_level(session), &after);
    failed |= expect_int("this level shares every file", count_missing_from(&after, &before), 0);
    failed |= expect_no_loads("Next Level with the same files reads nothing", &mark);
    failed |= expect_cache_holds_level("second Next Level", session);

    /* Level Select, then Play a different level: the same rule through a
     * new GameState. Only the files the chosen level adds are read. */
    before = after;
    if (go_to_level_select(session)) goto broken;
    failed |= expect_no_loads("the second menu reads nothing", &mark);
    if (play_from_menu(session, sandbox)) goto broken;
    level_textures(active_level(session), &after);
    added = count_missing_from(&after, &before);
    failed |= expect_int("the chosen level adds files", added > 0, 1);
    failed |= expect_counts("Play of another level reads only what it adds", loads_since(&mark),
                            (Counts){added, 0, 1, 0});
    failed |= expect_cache_holds_level("Play of another level", session);

    /* The end of the session unloads everything, each thing once. */
    session_destroy(&session);
    failed |= expect_counts("session end leaves nothing loaded", live_now(), live);
    return failed;

broken:
    fprintf(stderr, "asset_cache_test: a session step did not open its screen\n");
    session_destroy(&session);
    return 1;
}

/*
 * A GameState without a session has no cache: it loads its files itself
 * and frees them itself, through a level change as well.
 */
int game_without_session_frees_its_files_test(void)
{
    static GameState gs;
    Counts live = live_now();
    int failed = 0;

    memset(&gs, 0, sizeof(gs));
    str_copy(gs.world.level_path, "levels/00_sandbox_01.toml", sizeof(gs.world.level_path));
    if (game_init(&gs) != 0) return 1;
    failed |= expect_int("no session, no cache", gs.cache == NULL, 1);
    failed |= expect_int("it owns its shared sprites", gs.owns_assets, 1);
    failed |= expect_int("next level loads", game_load_next_phase(&gs), 0);
    game_cleanup(&gs);
    failed |= expect_counts("the game freed what it loaded", live_now(), live);
    return failed;
}

/*
 * The start menu's logo, confirm sound and font are read by the first menu
 * of a session and by no later one, whatever happened in between: the
 * session keeps a reference to each while games are on screen.
 */
int menu_files_are_read_once_test(void)
{
    const char *sandbox = "levels/00_sandbox_01.toml";
    Counts live = live_now(), mark = loads_now();
    int failed = 0;

    AppSessionConfig config = {0};  /* no level: the session opens the menu */
    AppSession *session = session_create(&config);
    if (!session || !session->menu) {
        session_destroy(&session);
        return 1;
    }
    failed |= expect_counts("the first menu reads its logo, sound and font", loads_since(&mark),
                            (Counts){1, 1, 0, 1});
    Texture2D *logo = session->menu->logo_tex;
    SoundEffect *confirm = session->menu->snd_confirm;
    TextFont *font = session->menu->font;
    failed |= expect_int("the menu has all three", logo && confirm && font, 1);
    failed |= expect_int("the menu uses the session's cache", session->menu->cache == &session->cache, 1);

    /* Menu -> game -> Level Select: the second menu. */
    if (play_from_menu(session, sandbox)) goto broken;
    failed |= expect_int("the game's HUD shares the menu's font", session->game->screen.hud.font == font, 1);
    (void)loads_since(&mark);  /* the level's own files */
    if (go_to_level_select(session)) goto broken;
    failed |= expect_no_loads("the second menu reads nothing", &mark);
    failed |= expect_int("same logo", session->menu->logo_tex == logo, 1);
    failed |= expect_int("same confirm sound", session->menu->snd_confirm == confirm, 1);
    failed |= expect_int("same font", session->menu->font == font, 1);

    /* Game again, a Replay and a Next Level (each load trims the cache
     * while no menu is open), then Level Select: the third menu. */
    if (play_from_menu(session, sandbox) || replay(session) || go_to_next_level(session)) goto broken;
    failed |= expect_int("the logo survives the trims", cache_entry(&session->cache, START_MENU_LOGO_PATH) != NULL, 1);
    (void)loads_since(&mark);  /* the next level's own files */
    if (go_to_level_select(session)) goto broken;
    failed |= expect_no_loads("the third menu reads nothing", &mark);
    failed |= expect_int("still the same logo", session->menu->logo_tex == logo, 1);

    /* Fourth menu, straight after a game that loaded nothing new. */
    if (play_from_menu(session, sandbox) || go_to_level_select(session)) goto broken;
    failed |= expect_int("same confirm sound again", session->menu->snd_confirm == confirm, 1);

    /* The session ends with the menu open: everything is freed once. */
    session_destroy(&session);
    failed |= expect_counts("session end leaves nothing loaded", live_now(), live);
    return failed;

broken:
    fprintf(stderr, "asset_cache_test: a menu step did not open its screen\n");
    session_destroy(&session);
    return 1;
}

/* A menu made without a session has no cache: it loads its own three
 * files each time and frees them when it closes. */
int menu_without_session_frees_its_files_test(void)
{
    CampaignCatalog catalog = {0};
    Counts live = live_now(), mark = loads_now();
    int failed = 0;

    if (campaign_catalog_load(CAMPAIGN_MANIFEST_PATH, &catalog) != 0) return 1;
    for (int round = 0; round < 2; round++) {
        StartMenu *menu = start_menu_create(&catalog, NULL);
        if (!menu) {
            campaign_catalog_cleanup(&catalog);
            return 1;
        }
        failed |= expect_counts("a menu without a cache loads its own files", loads_since(&mark),
                                (Counts){1, 1, 0, 1});
        start_menu_close(&menu);
        failed |= expect_counts("and frees them when it closes", live_now(), live);
    }
    campaign_catalog_cleanup(&catalog);
    return failed;
}
