/*
 * app_session.c — Own the application, not just one level.
 *
 * main → session_create → session_run → session_destroy is the native path.
 * A browser registers a frame callback instead of blocking in a while loop.
 * Both paths use the same screen routes below.
 *
 * Ownership hierarchy:
 *   session: one window/context, audio device, profile, campaign catalog
 *            and the shared game sprites and sounds (GameAssets)
 *     screen: menu OR GameState, its render target and the files its level
 *             names; a GameState borrows the session's GameAssets
 *
 * A transition can prepare a candidate game before releasing the old menu.
 * Resources outlive neither their owning screen nor the shared GPU/audio
 * context. Read session_apply_*_route for transitions and session_step for
 * the frame order; low-level drawing belongs to the screens/render modules.
 */
#include "app_session.h"
#include "../shared/platform.h"  /* str_copy */
#include "../shared/geometry.h"  /* float_same_value */
#include "../shared/graphics.h"  /* display_scale_fit, display_follow_monitor */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../input/game_web_input.h"
#include "../input/game_input.h"
#include "../levels/level_session.h"
#include "../levels/level_path.h"
#include "game_overlay.h"
#include "game_experiment.h"
#include "game_ghost.h"
#include "game_resources.h"
#include "game_resume.h"
#include "game_timing.h"
#include "../shared/serializer_io.h"  /* serializer_fingerprint_utf8 */

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
EM_JS(void, session_browser_ended, (int fatal, int profile_error), {
    if (typeof Module.onGameEnded === 'function') Module.onGameEnded(fatal, profile_error);
});
#endif

static void copy_path(char *out, size_t size, const char *path)
{
    if (out && size) str_copy(out, path ? path : "", size);
}

static void session_emit(AppSession *session, AppSessionLifecycleEvent event, const char *path)
{
    if (session->hooks.lifecycle) session->hooks.lifecycle(event, path, session->hooks.userdata);
}

static int session_read_catalog(AppSession *session)
{
    if (session->catalog_loaded) return 0;
    if (campaign_catalog_load(session->campaign_path, &session->catalog)) return -1;
    session->catalog_loaded = 1;
    return 0;
}

static int session_load_catalog(AppSession *session)
{
    if (session_read_catalog(session)) {
        copy_path(session->status_message, sizeof(session->status_message), "Campaign manifest unavailable");
        return -1;
    }
    return 0;
}

/*
 * session_campaign_refusal — Why the campaign will not play `path`, or
 * NULL when it may.
 *
 * The manifest marks an entry unavailable when its file is missing or
 * invalid, or when it breaks the campaign order (campaign_check_chain).
 * The menu already refuses such an entry; Next Level and --continue ask
 * here too, so the campaign flow never reaches a level its own menu greys
 * out. A level the manifest does not list (a lab, a --level file) has no
 * campaign rule to break, and without a readable manifest there is none
 * to apply. --level itself never asks: it loads a file directly and
 * bypasses the manifest on purpose.
 */
static const char *session_campaign_refusal(AppSession *session, const char *path)
{
    if (!path || !path[0] || session_read_catalog(session)) return NULL;
    for (size_t i = 0; i < session->catalog.count; i++) {
        const CampaignLevel *entry = &session->catalog.levels[i];
        if (!strcmp(entry->path, path)) return entry->available ? NULL : entry->problem;
    }
    return NULL;
}

static void session_free_owned(AppSession *session)
{
    game_profile_close(&session->profile);
    campaign_catalog_cleanup(&session->catalog);
    free(session);
}

static void session_repair_web_input(AppSession *session)
{
    game_web_input_flush_stale_keys();
    session->web_input_repair_count++;
    session_emit(session, APP_SESSION_EVENT_WEB_INPUT_REPAIRED, NULL);
}

/*
 * session_keep_menu_files — Hold the start menu's font, logo and confirm
 * sound for the rest of the session.
 *
 * A menu acquires these three itself and releases them when it closes.
 * With no other holder they would be idle while a game is on screen, and
 * the trim after the next level load would unload them, so every return to
 * Level Select would read the files again. The session therefore takes one
 * reference of its own to each. A file that could not be loaded leaves its
 * slot empty and is tried again when the next menu opens.
 */
static void session_keep_menu_files(AppSession *session)
{
    AssetCache *cache = &session->cache;
    if (!session->menu_font) session->menu_font = asset_cache_font_acquire(cache);
    if (!session->menu_logo) session->menu_logo = asset_cache_texture_acquire(cache, START_MENU_LOGO_PATH);
    if (!session->menu_confirm)
        session->menu_confirm = asset_cache_sound_acquire(cache, START_MENU_CONFIRM_PATH);
}

/* Give those three references back; the menu is closed by now. */
static void session_release_menu_files(AppSession *session)
{
    asset_cache_sound_release(&session->cache, session->menu_confirm);
    asset_cache_texture_release(&session->cache, session->menu_logo);
    asset_cache_font_release(&session->cache, session->menu_font);
    session->menu_confirm = NULL;
    session->menu_logo = NULL;
    session->menu_font = NULL;
}

static void session_runtime_cleanup(AppSession *session)
{
    /* Several failure/exit routes meet here. The flag makes teardown happen
     * once even when a caller later destroys an already-ended session. */
    if (session->runtime_cleaned) return;
#ifndef __EMSCRIPTEN__
    if (session->profile.dirty && game_profile_save(&session->profile) < 0)
        TraceLog(LOG_WARNING, "%s", session->profile.status);
#endif
    session->runtime_cleaned = 1;
    session->runtime_cleanup_count++;
    /* Every screen is closed by now, so nothing holds a file in the asset
     * cache and nothing borrows the shared sprites and sounds; unload both
     * while the GPU and audio device still exist. */
    session_release_menu_files(session);
    asset_cache_clear(&session->cache);
    if (session->assets_loaded) {
        game_resources_unload(&session->assets);
        session->assets_loaded = 0;
    }
    game_web_input_clear_touch();
    input_close();
    audio_close();
    if (IsWindowReady()) CloseWindow();
    session_emit(session, APP_SESSION_EVENT_RUNTIME_CLEANED, NULL);
}

static void session_cancel_callback(AppSession *session)
{
    if (!session->callback_registered || session->callback_cancelled) return;
    session->callback_cancelled = 1;
    session->callback_cancellation_count++;
    session_emit(session, APP_SESSION_EVENT_CALLBACK_CANCELLED, NULL);
#ifdef __EMSCRIPTEN__
    emscripten_cancel_main_loop();
#endif
}

static void session_close_menu(AppSession *session)
{
    if (!session->menu) return;
    settings_menu_cleanup(&session->settings);
    start_menu_close(&session->menu);
    session->menu_close_count++;
}

static void session_close_game(AppSession *session)
{
    if (!session->game) return;
    settings_menu_cleanup(&session->settings);
    GameState *game = session->game;
    /* A smoke run's count goes on in the next game (a Replay, say), rather
     * than starting again and never reaching its end. */
    if (session->smoke_test_frames > 0) {
        session->smoke_test_frames = game->screen.smoke_test_frames;
        session->smoke_frames_run = game->screen.loop.smoke_frames_run;
    }
    /* Detach the owner first, then release its contents and the allocation.
     * game_cleanup releases members; it does not free the GameState itself. */
    session->game = NULL;
    game_cleanup(game);
    free(game);
    session->game_close_count++;
    session_emit(session, APP_SESSION_EVENT_GAME_CLOSED, NULL);
}

static void session_profile_key(GameState *game, const char *source)
{
    game->screen.profile_level_key[0] = 0;
    if (source) {
        while (source[0] == '.' && (source[1] == '/' || source[1] == '\\')) source += 2;
    }
    if (game_profile_key_valid(source)) {
        copy_path(game->screen.profile_level_key, sizeof(game->screen.profile_level_key), source);
        return;
    }
    const char *base = strrchr(game->world.level_path, '/');
    const char *back = strrchr(game->world.level_path, '\\');
    if (!base || (back && back > base)) base = back;
    char key[PROFILE_LEVEL_PATH], resolved[GAME_LEVEL_PATH_MAX], world_resolved[GAME_LEVEL_PATH_MAX];
    int size = snprintf(key, sizeof(key), "levels/%s", base ? base+1 : game->world.level_path);
    if (size > 0 && (size_t)size < sizeof(key) && game_profile_key_valid(key) &&
        !level_resolve_path(key, resolved, sizeof(resolved)) &&
        !level_resolve_path(game->world.level_path, world_resolved, sizeof(world_resolved)) &&
        !strcmp(resolved, world_resolved))
        copy_path(game->screen.profile_level_key, sizeof(game->screen.profile_level_key), key);
}

#ifndef __EMSCRIPTEN__
/* Size the window to the window_scale setting, or to the largest smaller
 * scale the current monitor can show: 4x (1600x1200) on a 1080p laptop
 * would put the bottom of the game, and the window's own controls, off
 * screen. The setting itself is kept, so the same profile still gets 4x
 * on a bigger monitor. The Memory test backend has no monitors; there the
 * size is 0 and the requested scale applies unchanged. */
static void session_apply_window_scale(int requested)
{
    IntRect monitor = {0};
#ifndef MANGO_RAYLIB_MEMORY
    int index = GetCurrentMonitor();
    Vector2 origin = GetMonitorPosition(index);
    monitor = (IntRect){(int)origin.x, (int)origin.y, GetMonitorWidth(index), GetMonitorHeight(index)};
#endif
    int scale = display_scale_fit(requested, GAME_W, GAME_H, monitor.w, monitor.h);
    if (GetScreenWidth() == GAME_W*scale && GetScreenHeight() == GAME_H*scale) return;
    SetWindowSize(GAME_W*scale, GAME_H*scale);
#ifndef MANGO_RAYLIB_MEMORY
    /* Growing keeps the top-left corner where it was, so a window that
     * was not near the top-left of the monitor would now hang off it. */
    Vector2 at = GetWindowPosition();
    IntRect window = {(int)at.x, (int)at.y, GAME_W*scale, GAME_H*scale};
    IntRect moved = display_keep_on_monitor(window, monitor);
    if (moved.x != window.x || moved.y != window.y) SetWindowPosition(moved.x, moved.y);
#endif
}

/* Fullscreen is raylib's borderless windowed mode: a window without a frame
 * that covers the monitor at the desktop's own resolution. Unlike exclusive
 * fullscreen it switches no video mode, so changing it is instant and other
 * windows can still come to the front. display_present letterboxes the
 * canvas at the largest whole-number scale the monitor fits. */
static void session_apply_window(const GameSettings *s)
{
    int fullscreen = IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE) ? 1 : 0;
    /* Leaving fullscreen puts back the window's earlier size and position. */
    if (fullscreen != s->fullscreen) ToggleBorderlessWindowed();
    /* The scale is a windowed size; it applies again on leaving. */
    if (!s->fullscreen) session_apply_window_scale(s->window_scale);
}
#endif

#ifndef __EMSCRIPTEN__
/*
 * session_in_active_play — Is the player moving through a level right now?
 *
 * True while a game is open and nothing has stopped it: no pause (the
 * player's, a lost focus, the settings panel), no completion summary, no
 * game over. Those are the moments a hitch would be felt.
 *
 * Only the native build asks (it holds a slow profile save back until the
 * game is not being played), so the browser build leaves it out: an unused
 * static function is a warning, and the web build treats warnings as errors.
 */
static int session_in_active_play(const AppSession *session)
{
    const GameState *game = session->game;
    return session->screen == APP_SCREEN_GAME && game &&
           !game->screen.paused && !game->screen.pause_reasons &&
           !game->screen.completion.complete && !game->screen.game_over;
}
#endif

static void session_apply_preferences(AppSession *session)
{
    /* Settings edit a profile in memory. Apply a changed revision after the
     * panel closes, rather than resizing/reconfiguring on every draw call. */
    if (game_profile_poll(&session->profile) < 0) TraceLog(LOG_WARNING, "%s", session->profile.status);
    GameSettings *s = &session->profile.data.settings;
    if (!session->settings.open && (!session->preferences_applied ||
        session->applied_settings_revision != session->profile.revision)) {
        int volume = s->muted ? 0 : s->effects_volume;
        if (session->game) game_audio_apply_settings(session->game);
        if (session->menu) sound_set_volume(session->menu->snd_confirm, volume);
#ifndef __EMSCRIPTEN__
        if (IsWindowReady()) session_apply_window(s);
#endif
        session->preferences_applied = 1;
        session->applied_settings_revision = session->profile.revision;
    }
    if (session->settings.open != session->settings_were_open) {
        /* In a game, one predicate decides (pause overlay, focus, settings);
         * the menu has no pause overlay, so only the panel matters there. */
        if (session->game) game_music_sync(session->game);
        else if (session->settings.open) music_pause();
        else music_resume();
        session->settings_were_open = session->settings.open;
    }
#ifndef __EMSCRIPTEN__
    /*
     * A native save is done right here, on the frame's own thread: encode,
     * lock file, temporary file, fsync, read back, rename. On a slow disk
     * (or under a virus scanner) that takes long enough to see, and a
     * Continue point recorded at a checkpoint would put that pause in the
     * middle of a jump. So that one write waits for the next moment the
     * game is not being played: a pause, the end of the level, leaving it,
     * or the exit, which always saves a dirty profile. Until then the
     * point is in memory; only a crash before that moment loses it, and
     * then the previous point is still on disk. The browser's save is
     * asynchronous and has no such cost, so it is not held back.
     */
    if (session->resume_save_deferred && session_in_active_play(session)) return;
    session->resume_save_deferred = 0;
#endif
    /* A failed save is visible to the user. Retry only after another edit,
     * not every frame; a pending browser save retains its own snapshot. */
    if (!session->settings.open && !session->profile.pending_text && session->profile.dirty &&
        session->attempted_save_revision != session->profile.revision) {
        session->attempted_save_revision = session->profile.revision;
        if (game_profile_save(&session->profile) < 0) TraceLog(LOG_WARNING, "%s", session->profile.status);
    }
}

static int session_profile_ready_to_leave(AppSession *session)
{
    /* Native saves complete synchronously. Browser saves may still hold a
     * Web Lock; keep rendering until their acknowledgement settles. */
    int result = game_profile_poll(&session->profile);
    if (result == PROFILE_SAVE_PENDING) return 0;
    if (session->profile.dirty && session->attempted_save_revision != session->profile.revision) {
        session->attempted_save_revision = session->profile.revision;
        result = game_profile_save(&session->profile);
        if (result < 0) TraceLog(LOG_WARNING, "%s", session->profile.status);
    }
    return result != PROFILE_SAVE_PENDING;
}

/*
 * Continue points (GameResume in game_profile.h).
 *
 * The session records one when the player reaches a new respawn point,
 * when a pause begins (the browser pauses when its tab is hidden, the only
 * warning before a tab is closed), and when the player leaves a level
 * part-way through Exit or Level Select. Finishing the level or losing its
 * last life clears it. Recording only on those events, not every frame,
 * keeps profile writes rare. resume_respawn_x/y and resume_was_paused
 * remember what the last check saw.
 */
static void session_watch_resume(AppSession *session, const GameState *game)
{
    session->resume_respawn_x = game->world.respawn_x;
    session->resume_respawn_y = game->world.respawn_y;
    session->resume_was_paused = 0;
}

static void session_track_resume(AppSession *session, const GameState *game, int leaving)
{
    GameProfile *profile = &session->profile;
    /* Labs and editor playtests have no profile key; F8 experiments are
     * debug runs, which never touch the personal profile anyway. A run from
     * a --start-x / --start-checkpoint point neither records a point (its
     * respawn may be one no normal run could save, which game_resume_apply
     * would refuse) nor clears the real one when it ends. */
    if (!game->screen.profile_level_key[0] || game->screen.experiment ||
        game->screen.start_point_run) return;
    if (game->screen.completion.complete || game->screen.game_over) {
        /* A finished or lost attempt leaves nothing to continue. */
        if (game_profile_resume(profile, game->screen.profile_level_key)) game_profile_clear_resume(profile);
        return;
    }
    int paused = game->screen.paused || game->screen.pause_reasons;
    int moved = !float_same_value(game->world.respawn_x, session->resume_respawn_x) ||
                !float_same_value(game->world.respawn_y, session->resume_respawn_y);
    int pause_began = paused && !session->resume_was_paused;
    session->resume_was_paused = paused;
    if (!leaving && !moved && !pause_began) return;
    session->resume_respawn_x = game->world.respawn_x;
    session->resume_respawn_y = game->world.respawn_y;
    GameResume resume;
    game_resume_capture(game, &resume);
    if (game_profile_set_resume(profile, &resume))
        TraceLog(LOG_WARNING, "Profile: Continue point for %s was out of range and not saved",
                 game->screen.profile_level_key);
    /* Recorded only because the respawn point moved (a checkpoint crossed
     * in mid-play): its write to disk waits for a quiet moment, see
     * session_apply_preferences. A pause or leaving is such a moment. */
    else if (!leaving && !pause_began)
        session->resume_save_deferred = 1;
}

/*
 * Put a freshly opened game on its saved Continue point. A point that no
 * longer fits (the level file changed since it was saved) is dropped and
 * the run starts at the level start.
 */
static void session_apply_resume(AppSession *session, GameState *game)
{
    const GameResume *resume = game_profile_resume(&session->profile, game->screen.profile_level_key);
    if (resume && game_resume_apply(game, resume)) {
        TraceLog(LOG_WARNING, "Continue point for %s no longer matches the level; starting from its start",
                 game->screen.profile_level_key);
        game_profile_clear_resume(&session->profile);
    }
    session_watch_resume(session, game);
}

/*
 * Before the menu offers Continue, check the saved point against the level
 * file's current bytes, the same hash game_resume_apply compares. An edited
 * or missing level loses its Continue point here, so the menu never shows a
 * button that would start somewhere else.
 */
static void session_drop_stale_resume(AppSession *session)
{
    const GameResume *resume = &session->profile.data.resume;
    char resolved[GAME_LEVEL_PATH_MAX];
    SerializerFileFingerprint fingerprint;
    if (!resume->path[0]) return;
    if (level_resolve_path(resume->path, resolved, sizeof(resolved)) != 0 ||
        serializer_fingerprint_utf8(resolved, &fingerprint) != 1 ||
        fingerprint.content_hash != resume->level_hash) {
        TraceLog(LOG_WARNING, "Continue point for %s dropped: the level changed", resume->path);
        game_profile_clear_resume(&session->profile);
    }
}

/*
 * Time trial. A game that saves to the personal profile gets a ghost
 * recorder and its level's best run to race. A stored ghost recorded on
 * another version of the level file (a different content hash) is ignored:
 * it would run through walls that have moved. The next finished run then
 * replaces it.
 */
static void session_load_ghost(AppSession *session, GameState *game)
{
    if (!session->profile.enabled || !game->screen.profile_level_key[0]) return;
    if (!game->screen.ghost && game_ghost_begin(game)) return;  /* out of memory: no ghost */
    GameGhostTrack best;
    int found = game_ghost_load(&session->profile, game->screen.profile_level_key, &best);
    if (found < 0)
        TraceLog(LOG_WARNING, "Ghost for %s is unreadable or invalid; ignored", game->screen.profile_level_key);
    else if (found == 1 && best.level_hash != game->world.source_level_hash) {
        TraceLog(LOG_INFO, "Ghost for %s was recorded on another version of the level; ignored",
                 game->screen.profile_level_key);
        game_ghost_track_free(&best);
    } else if (found == 1) {
        game_ghost_set_best(game, &best);
    }
}

/*
 * A finished run becomes the level's ghost when there is none yet (or only
 * one for another version of the level, which was never loaded) or when it
 * beat the stored ghost's time. A run continued from a saved point or
 * started at a --start-x / --start-checkpoint point, or one longer than
 * GHOST_MAX_STEPS, recorded no whole run and is skipped.
 */
static void session_save_ghost(AppSession *session, GameState *game)
{
    GameGhostTrack run;
    if (!game->screen.ghost || !session->profile.enabled || !session->profile.writable) return;
    if (game_ghost_take_run(game, &run)) return;
    const GameGhostTrack *best = &game->screen.ghost->best;
    if (best->count == 0 || run.time < best->time) {
        int saved = game_ghost_save(&session->profile, &run);
        if (saved == GHOST_SAVE_FAILED)
            TraceLog(LOG_WARNING, "Ghost for %s was not saved (storage full or unavailable)", run.level);
        else if (saved == GHOST_SAVE_KEPT)
            TraceLog(LOG_INFO, "Ghost for %s kept: another game saved a faster run meanwhile", run.level);
    }
    /* Whatever comes next (Replay, Next Level, Level Select) loads the
     * stored ghost again, so this game does not need the new one. */
    game_ghost_track_free(&run);
}

/*
 * session_load_assets — Load the shared sprites and sounds the first time a
 * game opens; later games reuse them. A failed load is undone, so the next
 * attempt (another Play) starts clean, and the missing file is named in
 * session->load_error. A sprite or sound that was missing from an earlier
 * load is tried again each time, so putting the file back fixes the next
 * Play without restarting. No game holds a copy of the set at this point
 * (Replay closes its game first), so filling empty slots is safe. Returns
 * 0 when the set is loaded.
 */
static int session_load_assets(AppSession *session)
{
    if (session->assets_loaded) {
        game_resources_reload_missing(&session->assets);
        return 0;
    }
    if (game_resources_load(&session->assets) != 0) {
        const char *missing = game_resources_missing_required(&session->assets);
        const char *name = missing ? strrchr(missing, '/') : NULL;
        if (missing)
            snprintf(session->load_error, sizeof(session->load_error), "Missing file: %s",
                     name ? name + 1 : missing);
        game_resources_unload(&session->assets);
        return -1;
    }
    session->assets_loaded = 1;
    return 0;
}

static GameState *session_make_game(AppSession *session, const char *path, const GameInputPhysicalState *inherited)
{
    session->load_error[0] = '\0';
    if (session_load_assets(session) != 0) return NULL;
    GameState *game = calloc(1, sizeof(*game));
    if (!game) return NULL;
    /* Lend the shared sprites and sounds: the game gets a copy of the
     * pointers (owns_assets stays 0), so game_cleanup leaves them loaded
     * for the next game and session_runtime_cleanup unloads them once. */
    game->assets = session->assets;
    /* Lend the asset cache too. The game acquires its level's files from it
     * and releases them in game_cleanup; the cache keeps them loaded, so the
     * next game on the same level finds every one of them already there. */
    game->cache = &session->cache;
    game->screen.debug_mode = session->debug_mode;
    game->screen.random_seed = session->random_seed;
    game->screen.smoke_test_frames = session->smoke_test_frames;
    game->screen.loop.smoke_frames_run = session->smoke_frames_run;
    copy_path(game->world.level_path, sizeof(game->world.level_path), path);
    copy_path(game->screen.replay_script_path, sizeof(game->screen.replay_script_path), session->replay_script_path);
    copy_path(game->screen.replay_dir, sizeof(game->screen.replay_dir), session->replay_dir);
    /* A requested start point applies to the first game only. */
    game->screen.start_kind = (int)session->start.kind;
    game->screen.start_x = session->start.x;
    game->screen.start_checkpoint = session->start.checkpoint;
    session->start.kind = LEVEL_START_DEFAULT;
    /* Borrowed from the session before game_init, so the level that init
     * loads already starts its music at the player's mute and slider. */
    game->screen.profile = &session->profile;
    if (game_init(game)) {
        /* Keep its reason (a missing sprite, say) for the menu. */
        copy_path(session->load_error, sizeof(session->load_error), game->screen.load_error);
        free(game);
        return NULL;
    }
    game_timing_restart_clock(game);
    game->screen.settings_menu = &session->settings;
    /* These two pointers are borrowed from the longer-lived session. The
     * screen must not free them when a replay replaces its GameState. */
    session_profile_key(game, path);
    game_profile_select(&session->profile, game->screen.profile_level_key);
    session->preferences_applied = 0;
    game->screen.loop.fp_prev_riding = -1;
    session_repair_web_input(session);
    /* A confirm held on the old screen cannot immediately jump/confirm on
     * the new one. The latch waits for those physical controls to release. */
    game_input_arm_release_latch(game, inherited);
    session_watch_resume(session, game);
    session_load_ghost(session, game);
    session->game_open_count++;
    return game;
}

static int session_open_game(AppSession *session, const char *path, const GameInputPhysicalState *inherited)
{
    session->game = session_make_game(session, path, inherited);
    if (!session->game) return -1;
    session->screen = APP_SCREEN_GAME;
    return 0;
}

static int session_open_menu(AppSession *session)
{
    if (session_load_catalog(session)) return -1;
    game_web_input_clear_touch();
    input_clear();
    session_drop_stale_resume(session);
    session_keep_menu_files(session);
    session->menu = start_menu_create(&session->catalog, &session->cache);
    if (!session->menu) return -1;
    session->menu->profile = &session->profile;
    session->menu->settings_menu = &session->settings;
    for (size_t i = 0; i < session->catalog.count; i++) {
        if (session->catalog.levels[i].available &&
            !strcmp(session->catalog.levels[i].path, session->profile.data.last_level)) {
            session->menu->selected_level = (int)i;
            copy_path(session->menu->selected_level_path, sizeof(session->menu->selected_level_path), session->profile.data.last_level);
            break;
        }
    }
    session->preferences_applied = 0;
    session->menu->confirm_release_required = 1;
    session->screen = APP_SCREEN_MENU;
    return 0;
}

/*
 * session_show_load_failure — Tell the player a level did not open, on the
 * menu that is showing instead. Play and --continue both land here, so a
 * failed start never just leaves the player at the menu without a word.
 */
static void session_show_load_failure(AppSession *session, const char *path)
{
    /* Name the cause when the game gave one (a missing sprite or sound). */
    copy_path(session->status_message, sizeof(session->status_message),
              session->load_error[0] ? session->load_error : "Selected level could not be loaded");
    TraceLog(LOG_WARNING, "Level could not be loaded: %s (%s)", path, session->status_message);
    if (session->menu) start_menu_set_error(session->menu, session->status_message);
}

static void session_end(AppSession *session, int fatal)
{
    if (session->ended) return;
    session->fatal |= fatal;
    session_cancel_callback(session);
    session_close_menu(session);
    session_close_game(session);
    session->screen = APP_SCREEN_ENDED;
    if (fatal) session->route = APP_ROUTE_FATAL;
    session->ended = 1;
    session_runtime_cleanup(session);
#ifdef __EMSCRIPTEN__
    session_browser_ended(fatal, session->profile.error);
#endif
}

static void session_apply_menu_route(AppSession *session)
{
    if (!session->menu || session->menu->route == MENU_ROUTE_NONE) return;
    MenuRoute route = session->menu->route;
    if (route == MENU_ROUTE_EXIT && !session_profile_ready_to_leave(session)) return;
    if (route == MENU_ROUTE_PLAY || route == MENU_ROUTE_CONTINUE) {
        /* Prepare before commit: a bad level leaves the menu usable, with an
         * error message, rather than destroying the only reachable screen. */
        GameInputPhysicalState inherited;
        session->route = APP_ROUTE_MENU_PLAY;
        start_menu_get_input_state(session->menu, &inherited);
        GameState *candidate = session_make_game(session, session->menu->selected_level_path, &inherited);
        if (!candidate) {
            session_show_load_failure(session, session->menu->selected_level_path);
            session->menu->route = MENU_ROUTE_NONE;
        } else {
            /* Continue starts from the saved point; Play from the start. */
            if (route == MENU_ROUTE_CONTINUE) session_apply_resume(session, candidate);
            session_close_menu(session);
            session->game = candidate;
            session->screen = APP_SCREEN_GAME;
        }
        session->route = APP_ROUTE_NONE;
    } else {
        session->route = route == MENU_ROUTE_EXIT ? APP_ROUTE_MENU_EXIT : APP_ROUTE_FATAL;
        session_end(session, route != MENU_ROUTE_EXIT);
    }
}

/*
 * session_open_next_level — Follow the finished level's next_phase.
 *
 * Three outcomes: the campaign refuses the level (it is listed as
 * unavailable), the level loads and becomes a fresh attempt, or the load
 * fails. In the two failing cases the finished level stays on screen, so
 * Replay, Level Select and Exit still work; the session's status message
 * says which one happened.
 */
static void session_open_next_level(AppSession *session, GameState *game)
{
    char path[GAME_LEVEL_PATH_MAX];

    session->route = APP_ROUTE_GAME_NEXT_LEVEL;
    copy_path(path, sizeof(path), game->screen.completion.next_phase);
    const char *refused = session_campaign_refusal(session, path);
    if (refused) {
        /* Like a failed load below, but the reason is the campaign's. */
        game->screen.completion.next_phase_failed = NEXT_PHASE_UNAVAILABLE;
        game->screen.terminal_action_index = 0;
        copy_path(session->status_message, sizeof(session->status_message),
                  "Next level is unavailable in the campaign");
        TraceLog(LOG_WARNING, "%s: %s (%s)", session->status_message, path, refused);
    } else if (!game_load_next_phase(game)) {
        session_profile_key(game, path);
        game_profile_select(&session->profile, game->screen.profile_level_key);
        /* The new level is played from its start: a whole attempt. */
        game->screen.resumed = 0;
        game->screen.start_point_run = 0;
        session_watch_resume(session, game);
        /* A new level, a new race: restart the recording, load its ghost. */
        game_ghost_restart(game);
        game_ghost_track_free(game->screen.ghost ? &game->screen.ghost->best : NULL);
        session_load_ghost(session, game);
        session->preferences_applied = 0;
        game_timing_restart_clock(game);
        game_input_arm_release_latch(game, NULL);
    } else {
        /* The current level is untouched, so Replay, Level Select and
         * Exit still work. Say what happened, drop the dead Next Level
         * row and focus the first remaining action. */
        game->screen.completion.next_phase_failed = NEXT_PHASE_LOAD_FAILED;
        game->screen.terminal_action_index = 0;
        copy_path(session->status_message, sizeof(session->status_message), "Next level failed to load");
        TraceLog(LOG_WARNING, "%s: %s", session->status_message, path);
    }
    game->screen.route = GAME_ROUTE_NONE;
    session->route = APP_ROUTE_NONE;
}

/*
 * session_replay_game — Start the same level again, in place.
 *
 * Native and browser builds both replace the game in place.
 *
 * Browser Replay used to save the level path in sessionStorage and
 * reload the whole page. That dates from the SDL2 build, where every
 * GameState created its own window and renderer, and the canvas's
 * WebGL context could not be torn down and rebuilt inside the
 * browser's frame callback. Since the raylib port this session owns
 * the one window, GL context and audio device for the whole run; a
 * GameState owns only its render target (the shared sprites and
 * sounds, and the cache holding its level's files, stay with the
 * session), which is exactly what Level Select and Play already
 * swap in place on the web. Staying on the page also keeps the
 * browser's unlocked audio (a reloaded page needs a new click, tap or
 * key press before it may play sound; web/audio-unlock.js adds the
 * key press, which raylib's miniaudio ignores) and the profile held
 * in memory, even an unsaved one. The old game is freed before the
 * new one loads, so the WebAssembly heap reuses its blocks instead
 * of growing on every Replay; the files it released wait in the
 * cache, idle, and the new game acquires every one of them again.
 *
 * That order means a level that no longer loads (its file was edited or
 * removed while the game was open) leaves no game to return to. The
 * session then opens the menu with the reason, as a failed Play does,
 * instead of ending the whole program. Only when the menu cannot open
 * either is there nothing left to show, and the session ends.
 */
static void session_replay_game(AppSession *session, GameState *game)
{
    char path[GAME_LEVEL_PATH_MAX];
    GameInputPhysicalState inherited;

    session->route = APP_ROUTE_GAME_REPLAY;
    /* Keep an independent path before the old GameState is freed. */
    copy_path(path, sizeof(path), game->world.level_path);
    game_input_read_physical(game->screen.controller, &inherited);
    session_close_game(session);
    if (session_open_game(session, path, &inherited)) {
        if (session_open_menu(session)) {
            session_end(session, 1);
            return;
        }
        session_show_load_failure(session, path);
    }
    session->route = APP_ROUTE_NONE;
}

/*
 * session_open_level_select — Leave the game for the level selector.
 *
 * The campaign is read again first: if it no longer loads, the game stays
 * open and the status message says why, because closing it would leave
 * nothing to show.
 */
static void session_open_level_select(AppSession *session)
{
    session->route = APP_ROUTE_GAME_LEVEL_SELECT;
    if (session_load_catalog(session)) {
        copy_path(session->status_message, sizeof(session->status_message), "Level Select unavailable: campaign manifest failed");
        session->route = APP_ROUTE_NONE;
        return;
    }
    session_close_game(session);
    if (session_open_menu(session)) session_end(session, 1);
    else session->route = APP_ROUTE_NONE;
}

static void session_apply_game_route(AppSession *session)
{
    /* Routes are requests, not nested main loops. Consume them after the
     * screen frame, when its event/update/render code is no longer running. */
    GameState *game = session->game;
    if (!game) return;
    GameRoute route = game->screen.route;
    if (route == GAME_ROUTE_NONE && !game->screen.running) route = GAME_ROUTE_EXIT;
    if (route == GAME_ROUTE_NONE) return;
    /* Leaving a level part-way keeps a Continue point; record it before the
     * save below, so Exit writes it to disk with everything else. */
    if (route == GAME_ROUTE_EXIT || route == GAME_ROUTE_LEVEL_SELECT) session_track_resume(session, game, 1);
    /* Leaving the program waits for a pending browser save to settle. Every
     * other route keeps the session, and with it the profile in memory. */
    if (route == GAME_ROUTE_EXIT && !session_profile_ready_to_leave(session)) return;
    game->screen.route = GAME_ROUTE_NONE;
    switch (route) {
    case GAME_ROUTE_NEXT_LEVEL:
        session_open_next_level(session, game);
        break;
    case GAME_ROUTE_REPLAY:
        session_replay_game(session, game);
        break;
    case GAME_ROUTE_LEVEL_SELECT:
        session_open_level_select(session);
        break;
    default:
        session->route = route == GAME_ROUTE_SMOKE_EXIT ? APP_ROUTE_SMOKE_EXIT :
            route == GAME_ROUTE_FATAL ? APP_ROUTE_FATAL : APP_ROUTE_GAME_EXIT;
        session_end(session, route == GAME_ROUTE_FATAL);
        break;
    }
}

AppSession *session_create(const AppSessionConfig *config)
{
    /* calloc gives each owned resource slot an empty initial state. This
     * makes the fail label valid after any partially completed startup. */
    AppSession *session = calloc(1, sizeof(*session));
    const char *level = config ? config->level_path : NULL;
    if (!session) return NULL;
    game_profile_init(&session->profile);
    /* Say which path does not fit: main.c just exits when this fails. */
    const char *too_long = NULL;
    if (level && strlen(level) >= sizeof(session->boot_level_path)) too_long = "--level";
    else if (config && config->profile_path && strlen(config->profile_path) >= sizeof(session->profile.path))
        too_long = "--profile";
    else if (config && config->replay_script_path &&
             strlen(config->replay_script_path) >= sizeof(session->replay_script_path))
        too_long = "--replay-script";
    else if (config && config->replay_dir && strlen(config->replay_dir) >= sizeof(session->replay_dir))
        too_long = "--replay-dir";
    else if (config && config->campaign_path && strlen(config->campaign_path) >= sizeof(session->campaign_path))
        too_long = "the campaign manifest path";
    if (too_long) {
        fprintf(stderr, "Error: %s is too long\n", too_long);
        free(session);
        return NULL;
    }
    session->debug_mode = config && (config->debug_mode || config->experiment_path);
    session->random_seed = config ? config->random_seed : 1;
    session->smoke_test_frames = config ? config->smoke_test_frames : 0;
    if (config && config->hooks) session->hooks = *config->hooks;
    if (config) session->start = config->start;
    copy_path(session->campaign_path, sizeof(session->campaign_path),
              config && config->campaign_path ? config->campaign_path : CAMPAIGN_MANIFEST_PATH);
    copy_path(session->replay_script_path, sizeof(session->replay_script_path), config ? config->replay_script_path : NULL);
    copy_path(session->replay_dir, sizeof(session->replay_dir), config ? config->replay_dir : NULL);
    /* Acquire process resources before a screen loads GPU/audio assets. Tests
     * can supply a context; production creates one here and retains it across
     * menu/game transitions. The game requires an audio device to start. */
    if (!IsWindowReady() && display_open(WINDOW_W, WINDOW_H, WINDOW_TITLE,
        session->smoke_test_frames > 0 || getenv("MANGO_TEST_WINDOW") != NULL, 0)) goto fail;
    input_open(GAME_W, GAME_H);
    if (!IsAudioDeviceReady() && audio_open()) goto fail;
    /* Debug, smoke and replay are experiments, not personal progress. Keep
     * their settings in memory instead of opening the user's profile. */
    if (config && config->profile_enabled && !session->debug_mode && !config->experiment_path &&
        !session->smoke_test_frames && !session->replay_script_path[0]) {
        if (game_profile_open(&session->profile, config->profile_path)) TraceLog(LOG_WARNING, "%s", session->profile.status);
    } else copy_path(session->profile.status, sizeof(session->profile.status), "Saving disabled; settings apply to this run.");
    int continued = 0;  /* the level came from the profile, not the command line */
    int refused = 0;    /* ...but the campaign no longer offers it */
    if (!level && config && config->continue_last && session->profile.data.last_level[0]) {
        const char *problem = session_campaign_refusal(session, session->profile.data.last_level);
        if (problem) {
            refused = 1;
            copy_path(session->status_message, sizeof(session->status_message),
                      "Last stage is unavailable in the campaign");
            TraceLog(LOG_WARNING, "%s: %s (%s)", session->status_message,
                     session->profile.data.last_level, problem);
        } else {
            level = session->profile.data.last_level;
            continued = 1;
        }
    }
    if (level && level[0]) {
        copy_path(session->boot_level_path, sizeof(session->boot_level_path), level);
        /* An explicit --level that fails is an error. A remembered stage
         * that no longer loads falls back to the selector instead, which
         * says so the way a failed Play does. */
        if (session_open_game(session, session->boot_level_path, NULL)) {
            if (!continued || session_open_menu(session)) goto fail;
            session_show_load_failure(session, session->boot_level_path);
        }
        /* --continue also picks the stage up at its saved Continue point. */
        if (continued && session->game) session_apply_resume(session, session->game);
    } else if (session_open_menu(session)) goto fail;
    if (refused && session->menu) start_menu_set_error(session->menu, session->status_message);
    if (config && config->experiment_path && (!session->game || game_experiment_load(session->game, config->experiment_path))) goto fail;
    return session;
fail:
    session_close_game(session);
    session_close_menu(session);
    session_runtime_cleanup(session);
    session_free_owned(session);
    return NULL;
}

static void session_step(AppSession *session, int callback_owned)
{
    if (!session || session->ended) return;
    /* A window moved to another display draws at that display's rate. */
    display_follow_monitor();
    session_apply_preferences(session);
    /* EndDrawing captured backend commands at the end of the previous frame.
     * Add sampled focus/gamepad changes, then let the active screen consume
     * the queue. Music decoding must be pumped even while an overlay is up. */
    input_collect();
    music_update();
    if (session->screen == APP_SCREEN_MENU) {
        session->menu->route_waiting_render = session->profile.pending_text != NULL;
        if (start_menu_frame(session->menu)) session->menu_presented_count++;
        session->menu->route_waiting_render = 0;
        session_apply_menu_route(session);
    } else if (session->screen == APP_SCREEN_GAME) {
        GameState *game = session->game;
        if (game_frame(game)) session->game_presented_count++;
        if (game->screen.completion.complete && !game->screen.profile_completion_recorded) {
            game->screen.profile_completion_recorded = 1;
            /* A level outside levels/ (a lab, an editor playtest) has no
             * profile key and is simply not recorded, and neither is a run
             * from a start point: it skipped part of the level, so its
             * time would be a false best. A refusal for a keyed level means
             * a lost result, so say so. */
            if (game->screen.profile_level_key[0] && !game->screen.start_point_run &&
                game_profile_record(&session->profile, game->screen.profile_level_key, game->world.score-game->world.level_score_start,
                                    game->screen.completion.coins_collected, game->screen.completion.elapsed) != 0)
                TraceLog(LOG_WARNING, "Profile: result for %s was not recorded (profile full or values out of range)",
                         game->screen.profile_level_key);
            session_save_ghost(session, game);
        }
        session_track_resume(session, game, 0);
        session_apply_game_route(session);
    } else session_end(session, 1);
    if (!session->ended) session_apply_preferences(session);
    if (session->ended && callback_owned) {
        /* The callback owns terminal teardown; a native blocking loop leaves
         * final destruction to main after session_run returns. */
        session_emit(session, APP_SESSION_EVENT_SESSION_FREED, NULL);
        session_free_owned(session);
    }
}

void session_frame(void *arg)
{
    AppSession *session = arg;
#ifdef __EMSCRIPTEN__
    session_step(session, 1);
#else
    session_step(session, session && session->hooks.force_callback_mode);
#endif
}

int session_run(AppSession *session)
{
    if (!session) return EXIT_FAILURE;
#ifdef __EMSCRIPTEN__
    if (!session->callback_registered) {
        session->callback_registered = 1;
        session->callback_registration_count++;
        session_emit(session, APP_SESSION_EVENT_CALLBACK_REGISTERED, NULL);
        /* fps=0 follows browser animation frames; simulate_infinite_loop=0
         * returns to the host. Keep session alive for subsequent callbacks. */
        emscripten_set_main_loop_arg(session_frame, session, 0, 0);
    }
    return EXIT_SUCCESS;
#else
    if (session->hooks.force_callback_mode) {
        if (!session->callback_registered) {
            session->callback_registered = 1;
            session->callback_registration_count++;
            session_emit(session, APP_SESSION_EVENT_CALLBACK_REGISTERED, NULL);
        }
        return EXIT_SUCCESS;
    }
    while (!session->ended)
        session_step(session, 0);
    return session->fatal ? EXIT_FAILURE : EXIT_SUCCESS;
#endif
}

void session_destroy(AppSession **session)
{
    if (!session || !*session) return;
    AppSession *owned = *session;
    *session = NULL;
    session_cancel_callback(owned);
    session_close_menu(owned);
    session_close_game(owned);
    session_runtime_cleanup(owned);
    session_emit(owned, APP_SESSION_EVENT_SESSION_FREED, NULL);
    session_free_owned(owned);
}
