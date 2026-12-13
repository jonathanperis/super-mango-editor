/*
 * fuzz_editor_roundtrip.c — Fuzz the editor's save → load round trip.
 *
 * The editor keeps a level in memory as a LevelDef, saves it with the
 * serializer and later opens the file again.  A designer expects to get
 * back exactly the level they saved.  This harness checks that promise:
 *
 *   1. Input bytes go through the normal parser (level_load_toml).  Most
 *      mutations are rejected there, which is fine.
 *   2. An accepted level is saved the way the editor saves a new file
 *      (level_save_toml_with_policy, create-only) and loaded back.  The
 *      reloaded LevelDef must equal the first one, byte for byte.
 *   3. The same level is saved as a crash-recovery snapshot, with the
 *      level's (fuzzed) name as the destination path, and loaded back.  It
 *      must equal the first one too, and level_read_recovery_path must give
 *      the destination back unless it holds a control byte, which the
 *      reader refuses by design.
 *
 * fuzz_level_parse.c already checks that two saves give the same bytes.
 * Comparing the LevelDefs themselves catches what that cannot: a field
 * that is loaded but never saved is lost the same way on both saves, so
 * the two files still match while the designer's level has changed.
 *
 * Comparing fields individually avoids any dependence on compiler padding
 * while still verifying that every authored field round-trips identically.
 *
 * See fuzz_replay_main.c for the standalone driver and the Makefile's
 * fuzz / fuzz-corpus targets for how it is built.  POSIX only.
 */

#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>  /* getpid */

#include "shared/serializer.h"
#include "levels/level.h"

static char saved_path[1024];
static char recovery_path[1024];

/* Normal exit only: after abort() the failing input stays on disk. */
static void remove_temp_files(void)
{
    remove(saved_path);
    remove(recovery_path);
}

/* Per-process names keep parallel fuzzers (-jobs=N) from sharing files. */
static void init_paths(void)
{
    const char *dir;

    if (saved_path[0] != '\0') return;
    atexit(remove_temp_files);
    /* The round trip is about bytes, not about surviving a power cut:
     * skip the fsync after each save (serializer_set_durable). */
    serializer_set_durable(0);
    dir = getenv("TMPDIR");
    if (!dir || dir[0] == '\0') dir = "/tmp";
    snprintf(saved_path, sizeof(saved_path), "%s/mango-editor-fuzz-%ld-save.toml",
             dir, (long)getpid());
    snprintf(recovery_path, sizeof(recovery_path),
             "%s/mango-editor-fuzz-%ld-recovery.toml", dir, (long)getpid());
}

static void round_trip_failed(const char *step)
{
    fprintf(stderr, "fuzz_editor_roundtrip: saved level did not come back at %s\n", step);
    abort();
}

static void fail_field(const char *step, const char *field)
{
    fprintf(stderr, "fuzz_editor_roundtrip: LevelDef differs at %s\n", field);
    round_trip_failed(step);
}

#define CHECK_EQ_FIELD(step, a, b, field) \
    do { if ((a) != (b)) fail_field((step), (field)); } while (0)
#define CHECK_STR_FIELD(step, a, b, field) \
    do { if (strcmp((a), (b)) != 0) fail_field((step), (field)); } while (0)
#define CHECK_XY_ARRAY(step, arrA, arrB, count, label) \
    do { \
        for (int _i = 0; _i < (count); _i++) { \
            CHECK_EQ_FIELD((step), (arrA)[_i].x, (arrB)[_i].x, label ".x"); \
            CHECK_EQ_FIELD((step), (arrA)[_i].y, (arrB)[_i].y, label ".y"); \
        } \
    } while (0)
#define CHECK_ENEMY_PATROL(step, arrA, arrB, count, label) \
    do { \
        for (int _i = 0; _i < (count); _i++) { \
            CHECK_EQ_FIELD((step), (arrA)[_i].x, (arrB)[_i].x, label ".x"); \
            CHECK_EQ_FIELD((step), (arrA)[_i].vx, (arrB)[_i].vx, label ".vx"); \
            CHECK_EQ_FIELD((step), (arrA)[_i].patrol_x0, (arrB)[_i].patrol_x0, label ".patrol_x0"); \
            CHECK_EQ_FIELD((step), (arrA)[_i].patrol_x1, (arrB)[_i].patrol_x1, label ".patrol_x1"); \
        } \
    } while (0)
#define CHECK_LAYERS(step, arrA, arrB, count, label) \
    do { \
        for (int _i = 0; _i < (count); _i++) { \
            CHECK_STR_FIELD((step), (arrA)[_i].path, (arrB)[_i].path, label ".path"); \
            CHECK_EQ_FIELD((step), (arrA)[_i].speed, (arrB)[_i].speed, label ".speed"); \
        } \
    } while (0)

/* Abort, naming the first field where the two levels differ. */
static void expect_same_level(const char *step, const LevelDef *want,
                              const LevelDef *got)
{
    CHECK_EQ_FIELD(step, want->format_version, got->format_version, "format_version");
    CHECK_STR_FIELD(step, want->name, got->name, "name");
    CHECK_STR_FIELD(step, want->description, got->description, "description");
    CHECK_STR_FIELD(step, want->generated_by, got->generated_by, "generated_by");
    CHECK_EQ_FIELD(step, want->screen_count, got->screen_count, "screen_count");

    CHECK_EQ_FIELD(step, want->checkpoint_count, got->checkpoint_count, "checkpoint_count");
    CHECK_XY_ARRAY(step, want->checkpoints, got->checkpoints, want->checkpoint_count, "checkpoints");

    CHECK_EQ_FIELD(step, want->floor_gap_count, got->floor_gap_count, "floor_gap_count");
    for (int i = 0; i < want->floor_gap_count; i++)
        CHECK_EQ_FIELD(step, want->floor_gaps[i], got->floor_gaps[i], "floor_gaps");

    CHECK_EQ_FIELD(step, want->rail_count, got->rail_count, "rail_count");
    for (int i = 0; i < want->rail_count; i++) {
        CHECK_EQ_FIELD(step, want->rails[i].layout, got->rails[i].layout, "rails.layout");
        CHECK_EQ_FIELD(step, want->rails[i].x, got->rails[i].x, "rails.x");
        CHECK_EQ_FIELD(step, want->rails[i].y, got->rails[i].y, "rails.y");
        CHECK_EQ_FIELD(step, want->rails[i].w, got->rails[i].w, "rails.w");
        CHECK_EQ_FIELD(step, want->rails[i].h, got->rails[i].h, "rails.h");
        CHECK_EQ_FIELD(step, want->rails[i].end_cap, got->rails[i].end_cap, "rails.end_cap");
    }

    CHECK_EQ_FIELD(step, want->platform_count, got->platform_count, "platform_count");
    for (int i = 0; i < want->platform_count; i++) {
        CHECK_EQ_FIELD(step, want->platforms[i].x, got->platforms[i].x, "platforms.x");
        CHECK_EQ_FIELD(step, want->platforms[i].tile_height, got->platforms[i].tile_height, "platforms.tile_height");
        CHECK_EQ_FIELD(step, want->platforms[i].tile_width, got->platforms[i].tile_width, "platforms.tile_width");
        CHECK_STR_FIELD(step, want->platforms[i].tile_path, got->platforms[i].tile_path, "platforms.tile_path");
    }

    CHECK_EQ_FIELD(step, want->coin_count, got->coin_count, "coin_count");
    CHECK_XY_ARRAY(step, want->coins, got->coins, want->coin_count, "coins");
    CHECK_EQ_FIELD(step, want->star_yellow_count, got->star_yellow_count, "star_yellow_count");
    CHECK_XY_ARRAY(step, want->star_yellows, got->star_yellows, want->star_yellow_count, "star_yellows");
    CHECK_EQ_FIELD(step, want->star_green_count, got->star_green_count, "star_green_count");
    CHECK_XY_ARRAY(step, want->star_greens, got->star_greens, want->star_green_count, "star_greens");
    CHECK_EQ_FIELD(step, want->star_red_count, got->star_red_count, "star_red_count");
    CHECK_XY_ARRAY(step, want->star_reds, got->star_reds, want->star_red_count, "star_reds");
    CHECK_EQ_FIELD(step, want->last_star.x, got->last_star.x, "last_star.x");
    CHECK_EQ_FIELD(step, want->last_star.y, got->last_star.y, "last_star.y");
    CHECK_STR_FIELD(step, want->next_phase, got->next_phase, "next_phase");

    CHECK_EQ_FIELD(step, want->spider_count, got->spider_count, "spider_count");
    CHECK_ENEMY_PATROL(step, want->spiders, got->spiders, want->spider_count, "spiders");
    for (int i = 0; i < want->spider_count; i++)
        CHECK_EQ_FIELD(step, want->spiders[i].frame_index, got->spiders[i].frame_index, "spiders.frame_index");

    CHECK_EQ_FIELD(step, want->jumping_spider_count, got->jumping_spider_count, "jumping_spider_count");
    CHECK_ENEMY_PATROL(step, want->jumping_spiders, got->jumping_spiders, want->jumping_spider_count, "jumping_spiders");

    CHECK_EQ_FIELD(step, want->bird_count, got->bird_count, "bird_count");
    CHECK_ENEMY_PATROL(step, want->birds, got->birds, want->bird_count, "birds");
    for (int i = 0; i < want->bird_count; i++) {
        CHECK_EQ_FIELD(step, want->birds[i].base_y, got->birds[i].base_y, "birds.base_y");
        CHECK_EQ_FIELD(step, want->birds[i].frame_index, got->birds[i].frame_index, "birds.frame_index");
    }

    CHECK_EQ_FIELD(step, want->faster_bird_count, got->faster_bird_count, "faster_bird_count");
    CHECK_ENEMY_PATROL(step, want->faster_birds, got->faster_birds, want->faster_bird_count, "faster_birds");
    for (int i = 0; i < want->faster_bird_count; i++) {
        CHECK_EQ_FIELD(step, want->faster_birds[i].base_y, got->faster_birds[i].base_y, "faster_birds.base_y");
        CHECK_EQ_FIELD(step, want->faster_birds[i].frame_index, got->faster_birds[i].frame_index, "faster_birds.frame_index");
    }

    CHECK_EQ_FIELD(step, want->fish_count, got->fish_count, "fish_count");
    CHECK_ENEMY_PATROL(step, want->fish, got->fish, want->fish_count, "fish");
    CHECK_EQ_FIELD(step, want->faster_fish_count, got->faster_fish_count, "faster_fish_count");
    CHECK_ENEMY_PATROL(step, want->faster_fish, got->faster_fish, want->faster_fish_count, "faster_fish");

    CHECK_EQ_FIELD(step, want->axe_trap_count, got->axe_trap_count, "axe_trap_count");
    for (int i = 0; i < want->axe_trap_count; i++) {
        CHECK_EQ_FIELD(step, want->axe_traps[i].pillar_x, got->axe_traps[i].pillar_x, "axe_traps.pillar_x");
        CHECK_EQ_FIELD(step, want->axe_traps[i].y, got->axe_traps[i].y, "axe_traps.y");
        CHECK_EQ_FIELD(step, want->axe_traps[i].mode, got->axe_traps[i].mode, "axe_traps.mode");
    }

    CHECK_EQ_FIELD(step, want->circular_saw_count, got->circular_saw_count, "circular_saw_count");
    for (int i = 0; i < want->circular_saw_count; i++) {
        CHECK_EQ_FIELD(step, want->circular_saws[i].x, got->circular_saws[i].x, "circular_saws.x");
        CHECK_EQ_FIELD(step, want->circular_saws[i].y, got->circular_saws[i].y, "circular_saws.y");
        CHECK_EQ_FIELD(step, want->circular_saws[i].patrol_x0, got->circular_saws[i].patrol_x0, "circular_saws.patrol_x0");
        CHECK_EQ_FIELD(step, want->circular_saws[i].patrol_x1, got->circular_saws[i].patrol_x1, "circular_saws.patrol_x1");
        CHECK_EQ_FIELD(step, want->circular_saws[i].direction, got->circular_saws[i].direction, "circular_saws.direction");
    }

    CHECK_EQ_FIELD(step, want->spike_row_count, got->spike_row_count, "spike_row_count");
    for (int i = 0; i < want->spike_row_count; i++) {
        CHECK_EQ_FIELD(step, want->spike_rows[i].x, got->spike_rows[i].x, "spike_rows.x");
        CHECK_EQ_FIELD(step, want->spike_rows[i].count, got->spike_rows[i].count, "spike_rows.count");
    }

    CHECK_EQ_FIELD(step, want->spike_platform_count, got->spike_platform_count, "spike_platform_count");
    for (int i = 0; i < want->spike_platform_count; i++) {
        CHECK_EQ_FIELD(step, want->spike_platforms[i].x, got->spike_platforms[i].x, "spike_platforms.x");
        CHECK_EQ_FIELD(step, want->spike_platforms[i].y, got->spike_platforms[i].y, "spike_platforms.y");
        CHECK_EQ_FIELD(step, want->spike_platforms[i].tile_count, got->spike_platforms[i].tile_count, "spike_platforms.tile_count");
    }

    CHECK_EQ_FIELD(step, want->spike_block_count, got->spike_block_count, "spike_block_count");
    for (int i = 0; i < want->spike_block_count; i++) {
        CHECK_EQ_FIELD(step, want->spike_blocks[i].rail_index, got->spike_blocks[i].rail_index, "spike_blocks.rail_index");
        CHECK_EQ_FIELD(step, want->spike_blocks[i].t_offset, got->spike_blocks[i].t_offset, "spike_blocks.t_offset");
        CHECK_EQ_FIELD(step, want->spike_blocks[i].speed, got->spike_blocks[i].speed, "spike_blocks.speed");
    }

    CHECK_EQ_FIELD(step, want->blue_flame_count, got->blue_flame_count, "blue_flame_count");
    for (int i = 0; i < want->blue_flame_count; i++)
        CHECK_EQ_FIELD(step, want->blue_flames[i].x, got->blue_flames[i].x, "blue_flames.x");
    CHECK_EQ_FIELD(step, want->fire_flame_count, got->fire_flame_count, "fire_flame_count");
    for (int i = 0; i < want->fire_flame_count; i++)
        CHECK_EQ_FIELD(step, want->fire_flames[i].x, got->fire_flames[i].x, "fire_flames.x");

    CHECK_EQ_FIELD(step, want->float_platform_count, got->float_platform_count, "float_platform_count");
    for (int i = 0; i < want->float_platform_count; i++) {
        CHECK_EQ_FIELD(step, want->float_platforms[i].mode, got->float_platforms[i].mode, "float_platforms.mode");
        CHECK_EQ_FIELD(step, want->float_platforms[i].x, got->float_platforms[i].x, "float_platforms.x");
        CHECK_EQ_FIELD(step, want->float_platforms[i].y, got->float_platforms[i].y, "float_platforms.y");
        CHECK_EQ_FIELD(step, want->float_platforms[i].tile_count, got->float_platforms[i].tile_count, "float_platforms.tile_count");
        CHECK_EQ_FIELD(step, want->float_platforms[i].rail_index, got->float_platforms[i].rail_index, "float_platforms.rail_index");
        CHECK_EQ_FIELD(step, want->float_platforms[i].t_offset, got->float_platforms[i].t_offset, "float_platforms.t_offset");
        CHECK_EQ_FIELD(step, want->float_platforms[i].speed, got->float_platforms[i].speed, "float_platforms.speed");
    }

    CHECK_EQ_FIELD(step, want->bridge_count, got->bridge_count, "bridge_count");
    for (int i = 0; i < want->bridge_count; i++) {
        CHECK_EQ_FIELD(step, want->bridges[i].x, got->bridges[i].x, "bridges.x");
        CHECK_EQ_FIELD(step, want->bridges[i].y, got->bridges[i].y, "bridges.y");
        CHECK_EQ_FIELD(step, want->bridges[i].brick_count, got->bridges[i].brick_count, "bridges.brick_count");
    }

    CHECK_EQ_FIELD(step, want->bouncepad_small_count, got->bouncepad_small_count, "bouncepad_small_count");
    for (int i = 0; i < want->bouncepad_small_count; i++) {
        CHECK_EQ_FIELD(step, want->bouncepads_small[i].x, got->bouncepads_small[i].x, "bouncepads_small.x");
        CHECK_EQ_FIELD(step, want->bouncepads_small[i].launch_vy, got->bouncepads_small[i].launch_vy, "bouncepads_small.launch_vy");
        CHECK_EQ_FIELD(step, want->bouncepads_small[i].pad_type, got->bouncepads_small[i].pad_type, "bouncepads_small.pad_type");
    }
    CHECK_EQ_FIELD(step, want->bouncepad_medium_count, got->bouncepad_medium_count, "bouncepad_medium_count");
    for (int i = 0; i < want->bouncepad_medium_count; i++) {
        CHECK_EQ_FIELD(step, want->bouncepads_medium[i].x, got->bouncepads_medium[i].x, "bouncepads_medium.x");
        CHECK_EQ_FIELD(step, want->bouncepads_medium[i].launch_vy, got->bouncepads_medium[i].launch_vy, "bouncepads_medium.launch_vy");
        CHECK_EQ_FIELD(step, want->bouncepads_medium[i].pad_type, got->bouncepads_medium[i].pad_type, "bouncepads_medium.pad_type");
    }
    CHECK_EQ_FIELD(step, want->bouncepad_high_count, got->bouncepad_high_count, "bouncepad_high_count");
    for (int i = 0; i < want->bouncepad_high_count; i++) {
        CHECK_EQ_FIELD(step, want->bouncepads_high[i].x, got->bouncepads_high[i].x, "bouncepads_high.x");
        CHECK_EQ_FIELD(step, want->bouncepads_high[i].launch_vy, got->bouncepads_high[i].launch_vy, "bouncepads_high.launch_vy");
        CHECK_EQ_FIELD(step, want->bouncepads_high[i].pad_type, got->bouncepads_high[i].pad_type, "bouncepads_high.pad_type");
    }

    CHECK_EQ_FIELD(step, want->vine_count, got->vine_count, "vine_count");
    for (int i = 0; i < want->vine_count; i++) {
        CHECK_EQ_FIELD(step, want->vines[i].x, got->vines[i].x, "vines.x");
        CHECK_EQ_FIELD(step, want->vines[i].y, got->vines[i].y, "vines.y");
        CHECK_EQ_FIELD(step, want->vines[i].tile_count, got->vines[i].tile_count, "vines.tile_count");
        CHECK_EQ_FIELD(step, want->vines[i].vine_type, got->vines[i].vine_type, "vines.vine_type");
    }
    CHECK_EQ_FIELD(step, want->ladder_count, got->ladder_count, "ladder_count");
    for (int i = 0; i < want->ladder_count; i++) {
        CHECK_EQ_FIELD(step, want->ladders[i].x, got->ladders[i].x, "ladders.x");
        CHECK_EQ_FIELD(step, want->ladders[i].y, got->ladders[i].y, "ladders.y");
        CHECK_EQ_FIELD(step, want->ladders[i].tile_count, got->ladders[i].tile_count, "ladders.tile_count");
    }
    CHECK_EQ_FIELD(step, want->rope_count, got->rope_count, "rope_count");
    for (int i = 0; i < want->rope_count; i++) {
        CHECK_EQ_FIELD(step, want->ropes[i].x, got->ropes[i].x, "ropes.x");
        CHECK_EQ_FIELD(step, want->ropes[i].y, got->ropes[i].y, "ropes.y");
        CHECK_EQ_FIELD(step, want->ropes[i].tile_count, got->ropes[i].tile_count, "ropes.tile_count");
    }

    CHECK_EQ_FIELD(step, want->background_layer_count, got->background_layer_count, "background_layer_count");
    CHECK_LAYERS(step, want->background_layers, got->background_layers, want->background_layer_count, "background_layers");
    CHECK_EQ_FIELD(step, want->foreground_layer_count, got->foreground_layer_count, "foreground_layer_count");
    CHECK_LAYERS(step, want->foreground_layers, got->foreground_layers, want->foreground_layer_count, "foreground_layers");
    CHECK_EQ_FIELD(step, want->fog_layer_count, got->fog_layer_count, "fog_layer_count");
    CHECK_LAYERS(step, want->fog_layers, got->fog_layers, want->fog_layer_count, "fog_layers");

    CHECK_EQ_FIELD(step, want->player_start_x, got->player_start_x, "player_start_x");
    CHECK_EQ_FIELD(step, want->player_start_y, got->player_start_y, "player_start_y");
    CHECK_STR_FIELD(step, want->music_path, got->music_path, "music_path");
    CHECK_EQ_FIELD(step, want->music_volume, got->music_volume, "music_volume");
    CHECK_STR_FIELD(step, want->floor_tile_path, got->floor_tile_path, "floor_tile_path");
    CHECK_EQ_FIELD(step, want->initial_hearts, got->initial_hearts, "initial_hearts");
    CHECK_EQ_FIELD(step, want->initial_lives, got->initial_lives, "initial_lives");
    CHECK_EQ_FIELD(step, want->score_per_life, got->score_per_life, "score_per_life");
    CHECK_EQ_FIELD(step, want->coin_score, got->coin_score, "coin_score");

    CHECK_EQ_FIELD(step, want->physics.walk_max_speed, got->physics.walk_max_speed, "physics.walk_max_speed");
    CHECK_EQ_FIELD(step, want->physics.run_max_speed, got->physics.run_max_speed, "physics.run_max_speed");
    CHECK_EQ_FIELD(step, want->physics.walk_ground_accel, got->physics.walk_ground_accel, "physics.walk_ground_accel");
    CHECK_EQ_FIELD(step, want->physics.run_ground_accel, got->physics.run_ground_accel, "physics.run_ground_accel");
    CHECK_EQ_FIELD(step, want->physics.ground_friction, got->physics.ground_friction, "physics.ground_friction");
    CHECK_EQ_FIELD(step, want->physics.ground_counter_accel, got->physics.ground_counter_accel, "physics.ground_counter_accel");
    CHECK_EQ_FIELD(step, want->physics.air_accel_walk, got->physics.air_accel_walk, "physics.air_accel_walk");
    CHECK_EQ_FIELD(step, want->physics.air_accel_run, got->physics.air_accel_run, "physics.air_accel_run");
    CHECK_EQ_FIELD(step, want->physics.air_friction, got->physics.air_friction, "physics.air_friction");
    CHECK_EQ_FIELD(step, want->physics.cam_lookahead_vx_factor, got->physics.cam_lookahead_vx_factor, "physics.cam_lookahead_vx_factor");
    CHECK_EQ_FIELD(step, want->physics.cam_lookahead_max, got->physics.cam_lookahead_max, "physics.cam_lookahead_max");
}

/* 1 when text holds a byte the recovery reader refuses: U+0000..U+001F, DEL. */
static int has_control_byte(const char *text)
{
    for (const unsigned char *p = (const unsigned char *)text; *p; p++)
        if (*p < 0x20 || *p == 0x7F) return 1;
    return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    /* LevelDef is large; static storage keeps it off the fuzzer's stack. */
    static LevelDef opened;
    static LevelDef reopened;
    char destination[LEVEL_NAME_CAPACITY + 1];
    char arbitrary_orig[256];
    char arbitrary_dest[320];
    int found;

    init_paths();
    memset(&opened, 0, sizeof(opened));
    memset(&reopened, 0, sizeof(reopened));

    /* Parse the bytes where they are; no input file is needed. */
    if (level_load_toml_text((const char *)data, size, "fuzz input", &opened,
                             NULL, NULL) != 0) {
        /* Also fuzz the recovery-header parser on raw untrusted files. */
        FILE *raw = fopen(recovery_path, "wb");
        if (raw) {
            if (size > 0) (void)fwrite(data, 1, size, raw);
            if (fclose(raw) == 0) {
                (void)level_read_recovery_path(recovery_path, arbitrary_dest,
                                               sizeof(arbitrary_dest));
            }
            remove(recovery_path);
        }
        return 0;  /* rejected */
    }

    /* The one rewrite saving makes on purpose: a level with an empty name is
     * written as "Untitled" (serializer_save.c). Expect that, not the input. */
    if (opened.name[0] == '\0')
        snprintf(opened.name, sizeof(opened.name), "%s", "Untitled");

    /* Save As to a new file, then open it again. */
    remove(saved_path);
    if (level_save_toml_with_policy(&opened, saved_path,
                                    SERIALIZER_SAVE_CREATE_ONLY) != 0)
        round_trip_failed("save");
    memset(&reopened, 0, sizeof(reopened));
    if (level_load_toml(saved_path, &reopened) != 0) round_trip_failed("reopen");
    expect_same_level("reopen", &opened, &reopened);

    /* Autosave snapshot, with the name standing in for a fuzzed path. */
    remove(recovery_path);
    if (level_save_toml_recovery(&opened, recovery_path, opened.name) != 0)
        round_trip_failed("recovery save");
    memset(&reopened, 0, sizeof(reopened));
    if (level_load_toml(recovery_path, &reopened) != 0)
        round_trip_failed("recovery reopen");
    expect_same_level("recovery reopen", &opened, &reopened);

    found = level_read_recovery_path(recovery_path, destination, sizeof(destination));
    if (has_control_byte(opened.name)) {
        if (found != -1) round_trip_failed("recovery path with a control byte");
    } else if (found != 1 || strcmp(destination, opened.name) != 0) {
        round_trip_failed("recovery path");
    }

    /* Also exercise recovery with an arbitrary fuzzed original_path. */
    {
        size_t copy_len = size < sizeof(arbitrary_orig) - 1 ? size : sizeof(arbitrary_orig) - 1;
        for (size_t i = 0; i < copy_len; i++)
            arbitrary_orig[i] = data[i] ? (char)data[i] : 'x';
        arbitrary_orig[copy_len] = '\0';
        remove(recovery_path);
        if (level_save_toml_recovery(&opened, recovery_path, arbitrary_orig) == 0) {
            int f2 = level_read_recovery_path(recovery_path, arbitrary_dest,
                                              sizeof(arbitrary_dest));
            if (has_control_byte(arbitrary_orig)) {
                if (f2 != -1) round_trip_failed("arbitrary recovery path control byte");
            } else if (f2 != 1 || strcmp(arbitrary_dest, arbitrary_orig) != 0) {
                round_trip_failed("arbitrary recovery path");
            }
        }
    }
    return 0;
}
