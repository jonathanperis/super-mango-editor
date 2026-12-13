/*
 * game_replay_test.c — Scripted input replay (input/game_replay.c).
 *
 * `--replay-script <name>` reads <name>.replay from the `--replay-dir`
 * folder (out/replays-smoke by default). These tests point
 * gs->screen.replay_dir, which that flag fills, at TEST_OUT "replays" so their
 * scratch scripts stay inside this build's output tree.
 */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L /* mkdir under -std=c11 */
#endif

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define test_mkdir(path) _mkdir(path)
#else
#include <sys/stat.h>
#define test_mkdir(path) mkdir(path, 0755)
#endif

#include "core/game_inspector.h"
#include "core/game_overlay.h"
#include "core/game_timing.h"
#include "core/game_update.h"
#include "input/game_events.h"
#include "input/game_replay.h"
#include "input/input_backend.h"
#include "player/player.h"
#include "gameplay_mechanics_test.h"
#include "test_paths.h"

#define REPLAY_LEVEL "tests/fixtures/runtime/climbing.toml"
#define REPLAY_DIR TEST_OUT "replays"

#include "check.h"  /* CHECK, test_run_cases */

static int make_dir(const char *path)
{
    return test_mkdir(path) == 0 || errno == EEXIST ? 0 : -1;
}

static int write_script(const char *name, const char *text)
{
    char path[512];
    if (make_dir(REPLAY_DIR)) return -1;
    snprintf(path, sizeof(path), REPLAY_DIR "/%s.replay", name);
    FILE *file = fopen(path, "wb");
    if (!file) return -1;
    int ok = fputs(text, file) >= 0;
    return fclose(file) == 0 && ok ? 0 : -1;
}

static void remove_script(const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), REPLAY_DIR "/%s.replay", name);
    remove(path);
}

/* Load script `name` from REPLAY_DIR, as `--replay-dir REPLAY_DIR
 * --replay-script name` would. */
static int load_script(GameState *gs, const char *name)
{
    snprintf(gs->screen.replay_script_path, sizeof(gs->screen.replay_script_path), "%s", name);
    snprintf(gs->screen.replay_dir, sizeof(gs->screen.replay_dir), "%s", REPLAY_DIR);
    return game_replay_load(gs);
}

typedef struct {
    float x[150], vy[150], final_x, final_y, final_vx;
    int on_ground, frames, cursor, held;
} ReplayRun;

/*
 * One game frame without drawing it: the same replay injection, event
 * handling and fixed-step loop game_frame runs, in the same order. Software
 * rendering costs far more than the simulation, so long runs use this and
 * one short run checks it against game_frame itself.
 */
static void replay_frame_unrendered(GameState *gs)
{
    game_replay_inject_events(gs);
    game_handle_events(gs);
    int steps = game_inspector_steps(gs, GAME_FIXED_STEP);
    for (int i = 0; i < steps; i++) {
        game_update_active(gs, GAME_FIXED_STEP, (int)gs->world.camera.x);
        if (game_simulation_blocked(gs)) break;
    }
    game_timing_tick_smoke(gs);
}

/* Play the move-right script for `frames` frames; rendered frames go
 * through game_frame, the rest through replay_frame_unrendered. */
static int play_move_right(ReplayRun *run, int frames, int rendered)
{
    int failed = 0;
    GameState gs;
    memset(run, 0, sizeof(*run));
    CHECK(frames <= (int)(sizeof(run->x) / sizeof(run->x[0])));
    CHECK(mechanics_open_level(&gs, REPLAY_LEVEL, 0) == 0);
    CHECK(load_script(&gs, "move-right") == 0);
    CHECK(gs.screen.replay_event_count == 3);
    for (int frame = 0; frame < frames; frame++) {
        if (frame < rendered) CHECK(mechanics_frames(&gs, 1) == 1);
        else replay_frame_unrendered(&gs);
        run->x[frame] = gs.world.player.x;
        run->vy[frame] = gs.world.player.vy;
    }
    run->final_x = gs.world.player.x;
    run->final_y = gs.world.player.y;
    run->final_vx = gs.world.player.vx;
    run->on_ground = gs.world.player.on_ground;
    run->frames = gs.screen.replay_frame;
    run->cursor = gs.screen.replay_cursor;
    run->held = (int)gs.screen.replay_held_mask;
done:
    game_cleanup(&gs);
    return failed;
}

int replay_scripts_drive_the_game(void)
{
    int failed = 0;
    ReplayRun first, second;
    CHECK(write_script("move-right",
                       "# Hold right, jump once on the way, then let go.\n"
                       "0 down right\n"
                       "  20 tap space\n"
                       "\n"
                       "60 up right\n") == 0);
    CHECK(play_move_right(&first, 150, 0) == 0);
    /* Every event ran, in order, and nothing is left held. */
    CHECK(first.frames == 150 && first.cursor == 3 && first.held == 0);
    /* Held right walks; the tap on frame 20 jumps; release stops. */
    CHECK(first.x[19] > first.x[0] + 10.0f);
    CHECK(first.x[59] > first.x[19] + 30.0f);
    /* A one-frame tap starts a full-speed jump, and letting go on the next
     * frame cuts it short: a tap is a small hop. */
    CHECK(first.vy[19] == 0.0f && first.vy[20] < -300.0f);
    CHECK(first.vy[21] > -150.0f && first.vy[21] < 0.0f);
    CHECK(first.on_ground && first.final_vx == 0.0f);
    CHECK(fabsf(first.final_x - first.x[100]) < 0.001f);

    /* A replay is deterministic: the same script gives the same run,
     * frame by frame, bit for bit, whether or not frames are drawn. */
    CHECK(play_move_right(&second, 150, 12) == 0);
    CHECK(memcmp(first.x, second.x, sizeof(first.x)) == 0);
    CHECK(memcmp(first.vy, second.vy, sizeof(first.vy)) == 0);
    CHECK(first.final_x == second.final_x && first.final_y == second.final_y);

    /* Escape taps pause and resume the game through the normal key path;
     * nothing moves while it is paused. */
    {
        GameState gs;
        CHECK(write_script("pause-resume", "0 down d\n5 tap esc\n30 tap escape\n") == 0);
        CHECK(mechanics_open_level(&gs, REPLAY_LEVEL, 0) == 0);
        int loaded = load_script(&gs, "pause-resume") == 0;
        int paused_ok = 0, frozen_ok = 0, resumed_ok = 0;
        if (loaded) {
            for (int i = 0; i < 6; i++) replay_frame_unrendered(&gs);
            paused_ok = gs.screen.paused == 1;
            float x = gs.world.player.x;
            for (int i = 0; i < 20; i++) replay_frame_unrendered(&gs);
            /* Draw the pause overlay once. */
            frozen_ok = mechanics_frames(&gs, 1) == 1 && gs.world.player.x == x;
            for (int i = 0; i < 10; i++) replay_frame_unrendered(&gs);
            resumed_ok = gs.screen.paused == 0 && gs.world.player.x > x;
        }
        game_cleanup(&gs);
        CHECK(loaded && paused_ok && frozen_ok && resumed_ok);
    }

    /* Key aliases: a/d/w/s, jump, run, return and esc all parse. */
    {
        GameState gs = {0};
        CHECK(write_script("jump-right",
                           "0 press a\n0 release d\n1 down w\n1 up s\n"
                           "2 tap jump\n2 tap run\n3 tap return\n3 tap esc\n") == 0);
        int loaded = load_script(&gs, "jump-right");
        int count = gs.screen.replay_event_count;
        int keys_ok = loaded == 0 && count == 8 &&
                      gs.screen.replay_events[0].key == KEY_LEFT &&
                      gs.screen.replay_events[1].key == KEY_RIGHT &&
                      gs.screen.replay_events[2].key == KEY_UP &&
                      gs.screen.replay_events[3].key == KEY_DOWN &&
                      gs.screen.replay_events[4].key == KEY_SPACE &&
                      gs.screen.replay_events[5].key == KEY_LEFT_SHIFT &&
                      gs.screen.replay_events[6].key == KEY_ENTER &&
                      gs.screen.replay_events[7].key == KEY_ESCAPE &&
                      strcmp(gs.screen.replay_events[1].action, "release") == 0;
        /* Inject without a level: press/release only change held keys;
         * a tap holds its bit for exactly one frame. */
        int held_ok = 0;
        if (keys_ok) {
            input_clear();
            game_replay_inject_events(&gs);   /* frame 0: press a */
            held_ok = gs.screen.replay_input_mask == PLAYER_INPUT_LEFT;
            game_replay_inject_events(&gs);   /* frame 1: hold w */
            held_ok &= gs.screen.replay_input_mask == (PLAYER_INPUT_LEFT | PLAYER_INPUT_UP);
            game_replay_inject_events(&gs);   /* frame 2: taps */
            held_ok &= gs.screen.replay_input_mask ==
                       (PLAYER_INPUT_LEFT | PLAYER_INPUT_UP | PLAYER_INPUT_JUMP | PLAYER_INPUT_RUN);
            game_replay_inject_events(&gs);   /* frame 3: taps end */
            held_ok &= gs.screen.replay_input_mask == (PLAYER_INPUT_LEFT | PLAYER_INPUT_UP);
            held_ok &= gs.screen.replay_cursor == 8 && gs.screen.replay_frame == 4;
            input_clear();
        }
        game_replay_cleanup(&gs);
        CHECK(keys_ok && held_ok);
        CHECK(gs.screen.replay_events == NULL && gs.screen.replay_event_count == 0 && gs.screen.replay_cursor == 0);
        /* With no script, injection only repeats the held keys. */
        gs.screen.replay_held_mask = PLAYER_INPUT_RIGHT;
        game_replay_inject_events(&gs);
        CHECK(gs.screen.replay_input_mask == PLAYER_INPUT_RIGHT);
    }
done:
    remove_script("move-right");
    remove_script("pause-resume");
    remove_script("jump-right");
    return failed;
}

int replay_scripts_reject_malformed_files(void)
{
    int failed = 0;
    static const char *const bad[] = {
        "",                              /* no events */
        "# only a comment\n\n   \n",     /* still no events */
        "5 hop left\n",                  /* unknown action */
        "5 tap banana\n",                /* unknown key */
        "10 tap left\n5 tap left\n",     /* frames out of order */
        "-1 tap left\n",                 /* negative frame */
        "5 tap left now\n",              /* trailing token */
        "five tap left\n",               /* not a number */
        "5tap left\n",                   /* number glued to the action */
        "5 tap\n",                       /* missing key */
        "99999999999999999999 tap left\n" /* frame out of range */
    };
    GameState gs = {0};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(write_script("move-right", bad[i]) == 0);
        int result = load_script(&gs, "move-right");
        if (result != -1 || gs.screen.replay_events != NULL || gs.screen.replay_event_count != 0)
            fprintf(stderr, "game_replay_test: accepted bad script %zu\n", i);
        CHECK(result == -1 && gs.screen.replay_events == NULL && gs.screen.replay_event_count == 0);
    }

    /* A line longer than the 160-byte reader is refused, not split. */
    {
        char text[400];
        memset(text, ' ', 300);
        memcpy(text + 290, "1 tap left\n", 12);
        CHECK(write_script("move-right", text) == 0);
        CHECK(load_script(&gs, "move-right") == -1 && gs.screen.replay_events == NULL);
    }

    /* At most 4096 events: one more is refused as oversized. */
    {
        size_t size = 4097 * 12 + 1, used = 0;
        char *text = malloc(size);
        CHECK(text != NULL);
        for (int i = 0; i < 4097; i++)
            used += (size_t)snprintf(text + used, size - used, "%d tap left\n", i / 1000);
        int written = write_script("move-right", text);
        free(text);
        CHECK(written == 0);
        CHECK(load_script(&gs, "move-right") == -1 && gs.screen.replay_events == NULL);
    }

    /* Only the known script names map to files, and they must exist. */
    CHECK(load_script(&gs, "not-a-script") == -1);
    remove_script("jump-right");
    CHECK(load_script(&gs, "jump-right") == -1);
    /* The folder is read as given: a script that exists in REPLAY_DIR is
     * not found through a folder that does not. */
    CHECK(write_script("move-right", "0 tap left\n") == 0);
    CHECK(load_script(&gs, "move-right") == 0);
    game_replay_cleanup(&gs);
    snprintf(gs.screen.replay_dir, sizeof(gs.screen.replay_dir), "%s", TEST_OUT "no-such-replays");
    CHECK(game_replay_load(&gs) == -1 && gs.screen.replay_events == NULL);
    /* Exact 159-byte final line without trailing newline succeeds in both
     * file and text loaders; 160-byte line fails cleanly in both. */
    {
        char line159[160];
        memset(line159, ' ', 149);
        memcpy(line159 + 149, "0 tap left", 10);
        line159[159] = '\0';
        CHECK(strlen(line159) == 159);
        CHECK(write_script("move-right", line159) == 0);
        CHECK(load_script(&gs, "move-right") == 0 && gs.screen.replay_event_count == 1);
        /* Reloading frees previous events safely without leaking. */
        CHECK(game_replay_load_text(&gs, line159, 159) == 0 && gs.screen.replay_event_count == 1);
        char line160[161];
        memset(line160, ' ', 150);
        memcpy(line160 + 150, "0 tap left", 10);
        line160[160] = '\0';
        CHECK(write_script("move-right", line160) == 0);
        CHECK(load_script(&gs, "move-right") == -1 && gs.screen.replay_events == NULL);
        CHECK(game_replay_load_text(&gs, line160, 160) == -1 && gs.screen.replay_events == NULL);
        CHECK(game_replay_load(NULL) == -1 && game_replay_load_text(NULL, "0 tap left", 10) == -1);
        game_replay_cleanup(NULL);
        game_replay_inject_events(NULL);
    }

    /* No name means no replay, which is not an error. */
    gs.screen.replay_script_path[0] = '\0';
    CHECK(game_replay_load(&gs) == 0 && gs.screen.replay_events == NULL);
done:
    game_replay_cleanup(&gs);
    remove_script("move-right");
    return failed;
}
/* ------------------------------------------------------------------ */
/* Cross-platform determinism                                          */
/* ------------------------------------------------------------------ */

#define DETERMINISM_DIR      "tests/fixtures/determinism"
#define DETERMINISM_LEVEL    DETERMINISM_DIR "/sandbox.toml"
#define DETERMINISM_EXPECTED DETERMINISM_DIR "/expected_state.txt"
#define DETERMINISM_FRAMES   1500

/* FNV-1a, 64 bit, fed one value at a time. Floats go in as their exact bit
 * pattern: "close enough" is not determinism. */
static void mix_bytes(uint64_t *hash, const void *data, size_t size)
{
    const unsigned char *bytes = data;
    for (size_t i = 0; i < size; i++) {
        *hash ^= bytes[i];
        *hash *= UINT64_C(1099511628211);
    }
}

static void mix_int(uint64_t *hash, int value)
{
    int32_t fixed = (int32_t)value;   /* the same width on every system */
    mix_bytes(hash, &fixed, sizeof(fixed));
}

static void mix_float(uint64_t *hash, float value)
{
    uint32_t bits;
    memcpy(&bits, &value, sizeof(bits));
    mix_bytes(hash, &bits, sizeof(bits));
}

/*
 * The state a replay must reproduce exactly: the player, the run's score
 * and lives, the camera, the step count, and where every moving thing is.
 * Only plain numbers go in, field by field: no padding bytes, pointers or
 * texture ids, which differ between backends and runs.
 */
static uint64_t world_state_hash(const GameState *gs)
{
    const GameWorld *w = &gs->world;
    const Player *p = &w->player;
    uint64_t h = UINT64_C(14695981039346656037);

    mix_float(&h, p->x); mix_float(&h, p->y); mix_float(&h, p->vx); mix_float(&h, p->vy);
    mix_float(&h, p->speed); mix_int(&h, p->w); mix_int(&h, p->h);
    mix_int(&h, p->on_ground); mix_int(&h, (int)p->anim_state);
    mix_int(&h, p->anim_frame_index); mix_float(&h, p->anim_timer_ms);
    mix_int(&h, p->facing_left); mix_int(&h, p->on_vine);
    mix_int(&h, p->vine_index); mix_int(&h, p->climb_source);
    mix_int(&h, p->jump_held); mix_int(&h, p->jump_cut_armed);
    mix_float(&h, p->coyote_timer); mix_float(&h, p->jump_buffer_timer);
    mix_int(&h, p->move_dir); mix_int(&h, p->is_running); mix_int(&h, p->air_is_running);
    mix_float(&h, p->climb_grab_cooldown); mix_float(&h, p->hurt_timer);
    mix_float(&h, p->spawn_x); mix_float(&h, p->spawn_y);
    mix_int(&h, p->frame.x); mix_int(&h, p->frame.y);

    mix_int(&h, w->hearts); mix_int(&h, w->lives); mix_int(&h, w->score);
    mix_int(&h, w->score_life_next); mix_int(&h, w->level_score_start);
    mix_int(&h, w->checkpoint_index); mix_int(&h, w->legacy_checkpoint_screen);
    mix_float(&h, w->respawn_x); mix_float(&h, w->respawn_y);
    mix_float(&h, w->camera.x); mix_int(&h, (int)w->sim_steps);
    mix_float(&h, w->water.scroll_x);
    mix_int(&h, gs->screen.game_over); mix_int(&h, gs->screen.completion.complete);

    for (int i = 0; i < FOG_MAX; i++) {
        const FogInstance *f = &w->fog.instances[i];
        mix_int(&h, f->active); mix_int(&h, f->tex_index); mix_float(&h, f->x);
        mix_float(&h, f->duration); mix_float(&h, f->elapsed);
        mix_int(&h, f->dir); mix_int(&h, f->spawned_next);
    }
    for (int i = 0; i < w->spider_count; i++) {
        mix_float(&h, w->spiders[i].x); mix_float(&h, w->spiders[i].vx);
        mix_int(&h, w->spiders[i].frame_index); mix_float(&h, w->spiders[i].anim_timer_ms);
    }
    for (int i = 0; i < w->jumping_spider_count; i++) {
        const JumpingSpider *s = &w->jumping_spiders[i];
        mix_float(&h, s->x); mix_float(&h, s->y); mix_float(&h, s->vx); mix_float(&h, s->vy);
        mix_int(&h, s->on_ground); mix_int(&h, s->frame_index); mix_float(&h, s->anim_timer_ms);
    }
    for (int i = 0; i < w->bird_count; i++) {
        mix_float(&h, w->birds[i].x); mix_float(&h, w->birds[i].base_y);
        mix_float(&h, w->birds[i].vx); mix_int(&h, w->birds[i].frame_index);
        mix_float(&h, w->birds[i].anim_timer_ms);
    }
    for (int i = 0; i < w->faster_bird_count; i++) {
        mix_float(&h, w->faster_birds[i].x); mix_float(&h, w->faster_birds[i].base_y);
        mix_float(&h, w->faster_birds[i].vx); mix_int(&h, w->faster_birds[i].frame_index);
        mix_float(&h, w->faster_birds[i].anim_timer_ms);
    }
    for (int i = 0; i < w->fish_count; i++) {
        const Fish *f = &w->fish[i];
        mix_float(&h, f->x); mix_float(&h, f->y); mix_float(&h, f->vx);
        mix_float(&h, f->vy); mix_float(&h, f->jump_timer);
        mix_int(&h, f->frame_index); mix_float(&h, f->anim_timer_ms);
    }
    for (int i = 0; i < w->faster_fish_count; i++) {
        const FasterFish *f = &w->faster_fish[i];
        mix_float(&h, f->x); mix_float(&h, f->y); mix_float(&h, f->vx);
        mix_float(&h, f->vy); mix_float(&h, f->jump_timer);
        mix_int(&h, f->frame_index); mix_float(&h, f->anim_timer_ms);
    }
    for (int i = 0; i < w->axe_trap_count; i++) {
        const AxeTrap *a = &w->axe_traps[i];
        mix_float(&h, a->angle); mix_float(&h, a->time);
        mix_int(&h, (int)a->mode); mix_int(&h, a->active);
    }
    for (int i = 0; i < w->spike_block_count; i++) {
        const SpikeBlock *b = &w->spike_blocks[i];
        mix_float(&h, b->x); mix_float(&h, b->y); mix_float(&h, b->t);
        mix_int(&h, b->direction); mix_int(&h, b->waiting); mix_int(&h, b->detached);
        mix_float(&h, b->fall_vx); mix_float(&h, b->fall_vy);
        mix_float(&h, b->spin_angle); mix_int(&h, b->active);
    }
    for (int i = 0; i < w->circular_saw_count; i++) {
        const CircularSaw *s = &w->circular_saws[i];
        mix_float(&h, s->x); mix_float(&h, s->y);
        mix_int(&h, s->direction); mix_float(&h, s->spin_angle); mix_int(&h, s->active);
    }
    for (int i = 0; i < w->blue_flame_count; i++) {
        const BlueFlame *bf = &w->blue_flames[i];
        mix_float(&h, bf->x); mix_float(&h, bf->y); mix_float(&h, bf->vy);
        mix_float(&h, bf->angle); mix_int(&h, (int)bf->state);
        mix_float(&h, bf->timer); mix_float(&h, bf->anim_timer);
        mix_int(&h, bf->anim_frame); mix_int(&h, bf->active);
    }
    for (int i = 0; i < w->fire_flame_count; i++) {
        const BlueFlame *ff = &w->fire_flames[i];
        mix_float(&h, ff->x); mix_float(&h, ff->y); mix_float(&h, ff->vy);
        mix_float(&h, ff->angle); mix_int(&h, (int)ff->state);
        mix_float(&h, ff->timer); mix_float(&h, ff->anim_timer);
        mix_int(&h, ff->anim_frame); mix_int(&h, ff->active);
    }
    for (int i = 0; i < w->float_platform_count; i++) {
        const FloatPlatform *fp = &w->float_platforms[i];
        mix_float(&h, fp->x); mix_float(&h, fp->y); mix_float(&h, fp->t);
        mix_int(&h, fp->direction); mix_float(&h, fp->stand_timer);
        mix_int(&h, fp->falling); mix_float(&h, fp->fall_vy); mix_int(&h, fp->active);
    }
    for (int i = 0; i < w->bridge_count; i++) {
        const Bridge *br = &w->bridges[i];
        mix_int(&h, br->brick_count);
        for (int b = 0; b < br->brick_count && b < MAX_BRIDGE_BRICKS; b++) {
            mix_float(&h, br->bricks[b].y_offset);
            mix_float(&h, br->bricks[b].fall_vy);
            mix_int(&h, br->bricks[b].falling);
            mix_int(&h, br->bricks[b].active);
            mix_float(&h, br->bricks[b].fall_delay);
        }
    }
    for (int i = 0; i < w->spike_platform_count; i++) mix_int(&h, w->spike_platforms[i].active);
    for (int i = 0; i < w->coin_count; i++) mix_int(&h, w->coins[i].active);
    for (int i = 0; i < w->star_yellow_count; i++) mix_int(&h, w->star_yellows[i].active);
    for (int i = 0; i < w->star_green_count; i++) mix_int(&h, w->star_greens[i].active);
    for (int i = 0; i < w->star_red_count; i++) mix_int(&h, w->star_reds[i].active);
    mix_int(&h, w->last_star.active);
    return h;
}

/* A readable line next to the hash, so a mismatch says what moved. */
static void describe_state(const GameState *gs, char *out, size_t size)
{
    const GameWorld *w = &gs->world;
    snprintf(out, size, "player %.3f,%.3f hearts %d lives %d score %d camera %.1f steps %u",
             (double)w->player.x, (double)w->player.y, w->hearts, w->lives, w->score,
             (double)w->camera.x, (unsigned)w->sim_steps);
}

/*
 * The committed replay (tests/fixtures/determinism/jump-right.replay) on its
 * frozen level, seed 7, for 1500 frames, must end in exactly the state that
 * tests/fixtures/determinism/expected_state.txt records, on every CI leg:
 * Linux (GCC and Clang), macOS (arm64), Windows (GCC and Clang). The other
 * replay checks compare two runs in one process, which cannot notice a
 * compiler or C library computing a float differently. This one can.
 *
 * An intended change to the simulation moves the state: run
 * `make replay-state-update` and commit the new expected_state.txt.
 */
int committed_replay_reaches_the_recorded_state(void)
{
    int failed = 0;
    GameState gs, rendered;
    char line[256], recorded_text[256] = "", now_text[256];
    unsigned long long recorded = 0, rec300 = 0, rec600 = 0;
    uint64_t cp300 = 0, cp600 = 0;
    uint64_t frame_hashes[300];
    const char *update = getenv("MANGO_REPLAY_STATE_UPDATE");

    CHECK(mechanics_open_level(&gs, DETERMINISM_LEVEL, 0) == 0);
    snprintf(gs.screen.replay_script_path, sizeof(gs.screen.replay_script_path), "jump-right");
    snprintf(gs.screen.replay_dir, sizeof(gs.screen.replay_dir), "%s", DETERMINISM_DIR);
    CHECK(game_replay_load(&gs) == 0);
    for (int frame = 1; frame <= DETERMINISM_FRAMES; frame++) {
        replay_frame_unrendered(&gs);
        if (frame <= 300) frame_hashes[frame - 1] = world_state_hash(&gs);
        if (frame == 300) cp300 = world_state_hash(&gs);
        if (frame == 600) cp600 = world_state_hash(&gs);
    }
    CHECK(gs.screen.replay_cursor == gs.screen.replay_event_count);   /* every event played */

    /* Run rendered frames in a separate pass after gs finishes so process-wide
     * game_random streams are seeded and consumed identically by each run. */
    CHECK(mechanics_open_level(&rendered, DETERMINISM_LEVEL, 0) == 0);
    snprintf(rendered.screen.replay_script_path, sizeof(rendered.screen.replay_script_path), "jump-right");
    snprintf(rendered.screen.replay_dir, sizeof(rendered.screen.replay_dir), "%s", DETERMINISM_DIR);
    CHECK(game_replay_load(&rendered) == 0);
    for (int frame = 1; frame <= 300; frame++) {
        CHECK(mechanics_frames(&rendered, 1) == 1);
        CHECK(world_state_hash(&rendered) == frame_hashes[frame - 1]);
    }

    const uint64_t hash = world_state_hash(&gs);
    describe_state(&gs, now_text, sizeof(now_text));

    if (update && strcmp(update, "1") == 0) {
        FILE *out = fopen(DETERMINISM_EXPECTED, "w");
        CHECK(out != NULL);
        fprintf(out, "# State after %d frames of jump-right.replay on sandbox.toml, seed 7.\n"
                     "# Written by `make replay-state-update`; read by\n"
                     "# committed_replay_reaches_the_recorded_state (tests/game_replay_test.c).\n"
                     "cp300 %016llx\ncp600 %016llx\nhash %016llx\nstate %s\n",
                DETERMINISM_FRAMES, (unsigned long long)cp300, (unsigned long long)cp600,
                (unsigned long long)hash, now_text);
        CHECK(fclose(out) == 0);
        printf("replay state: recorded %016llx (%s)\n", (unsigned long long)hash, now_text);
        goto done;
    }

    FILE *in = fopen(DETERMINISM_EXPECTED, "r");
    CHECK(in != NULL);
    while (fgets(line, sizeof(line), in)) {
        if (strncmp(line, "cp300 ", 6) == 0) rec300 = strtoull(line + 6, NULL, 16);
        if (strncmp(line, "cp600 ", 6) == 0) rec600 = strtoull(line + 6, NULL, 16);
        if (strncmp(line, "hash ", 5) == 0) recorded = strtoull(line + 5, NULL, 16);
        if (strncmp(line, "state ", 6) == 0) {
            snprintf(recorded_text, sizeof(recorded_text), "%s", line + 6);
            recorded_text[strcspn(recorded_text, "\r\n")] = '\0';
        }
    }
    fclose(in);
    if (recorded != (unsigned long long)hash || rec300 != (unsigned long long)cp300 ||
        rec600 != (unsigned long long)cp600) {
        fprintf(stderr, "replay state: hash %016llx (cp300 %016llx cp600 %016llx), "
                        "recorded %016llx (cp300 %016llx cp600 %016llx)\n"
                        "replay state: now      %s\nreplay state: recorded %s\n"
                        "replay state: if the simulation changed on purpose, run "
                        "`make replay-state-update` and commit " DETERMINISM_EXPECTED "\n",
                (unsigned long long)hash, (unsigned long long)cp300, (unsigned long long)cp600,
                recorded, rec300, rec600, now_text, recorded_text);
    }
    CHECK(rec300 == (unsigned long long)cp300 && rec600 == (unsigned long long)cp600 &&
          recorded == (unsigned long long)hash);
done:
    game_cleanup(&rendered);
    game_cleanup(&gs);
    return failed;
}
