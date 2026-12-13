#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L  /* lstat, symlink */
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>   /* free */
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "shared/serializer.h"
#include "shared/serializer_load_header.h"
#include "shared/serializer_schema.h"  /* serializer_load_schema */
#include "shared/serializer_emit.h"    /* serializer_message_text */
#include "levels/level.h"
#include "test_paths.h"         /* TEST_OUT scratch directory */
#include "check.h"

static int level_defs_equal(const LevelDef *a, const LevelDef *b)
{
    if (!a || !b) return 0;
    if (a->format_version != b->format_version ||
        strcmp(a->name, b->name) != 0 ||
        strcmp(a->description, b->description) != 0 ||
        strcmp(a->generated_by, b->generated_by) != 0 ||
        a->screen_count != b->screen_count ||
        a->checkpoint_count != b->checkpoint_count ||
        a->floor_gap_count != b->floor_gap_count ||
        a->rail_count != b->rail_count ||
        a->platform_count != b->platform_count ||
        a->coin_count != b->coin_count ||
        a->star_yellow_count != b->star_yellow_count ||
        a->star_green_count != b->star_green_count ||
        a->star_red_count != b->star_red_count ||
        a->last_star.x != b->last_star.x ||
        a->last_star.y != b->last_star.y ||
        strcmp(a->next_phase, b->next_phase) != 0 ||
        a->spider_count != b->spider_count ||
        a->jumping_spider_count != b->jumping_spider_count ||
        a->bird_count != b->bird_count ||
        a->faster_bird_count != b->faster_bird_count ||
        a->fish_count != b->fish_count ||
        a->faster_fish_count != b->faster_fish_count ||
        a->axe_trap_count != b->axe_trap_count ||
        a->circular_saw_count != b->circular_saw_count ||
        a->spike_row_count != b->spike_row_count ||
        a->spike_platform_count != b->spike_platform_count ||
        a->spike_block_count != b->spike_block_count ||
        a->blue_flame_count != b->blue_flame_count ||
        a->fire_flame_count != b->fire_flame_count ||
        a->float_platform_count != b->float_platform_count ||
        a->bridge_count != b->bridge_count ||
        a->bouncepad_small_count != b->bouncepad_small_count ||
        a->bouncepad_medium_count != b->bouncepad_medium_count ||
        a->bouncepad_high_count != b->bouncepad_high_count ||
        a->vine_count != b->vine_count ||
        a->ladder_count != b->ladder_count ||
        a->rope_count != b->rope_count ||
        a->background_layer_count != b->background_layer_count ||
        a->foreground_layer_count != b->foreground_layer_count ||
        a->fog_layer_count != b->fog_layer_count ||
        a->player_start_x != b->player_start_x ||
        a->player_start_y != b->player_start_y ||
        strcmp(a->music_path, b->music_path) != 0 ||
        a->music_volume != b->music_volume ||
        strcmp(a->floor_tile_path, b->floor_tile_path) != 0 ||
        a->initial_hearts != b->initial_hearts ||
        a->initial_lives != b->initial_lives ||
        a->score_per_life != b->score_per_life ||
        a->coin_score != b->coin_score ||
        a->physics.walk_max_speed != b->physics.walk_max_speed ||
        a->physics.run_max_speed != b->physics.run_max_speed ||
        a->physics.walk_ground_accel != b->physics.walk_ground_accel ||
        a->physics.run_ground_accel != b->physics.run_ground_accel ||
        a->physics.ground_friction != b->physics.ground_friction ||
        a->physics.ground_counter_accel != b->physics.ground_counter_accel ||
        a->physics.air_accel_walk != b->physics.air_accel_walk ||
        a->physics.air_accel_run != b->physics.air_accel_run ||
        a->physics.air_friction != b->physics.air_friction ||
        a->physics.cam_lookahead_vx_factor != b->physics.cam_lookahead_vx_factor ||
        a->physics.cam_lookahead_max != b->physics.cam_lookahead_max) {
        return 0;
    }
    for (int i = 0; i < a->checkpoint_count; i++)
        if (a->checkpoints[i].x != b->checkpoints[i].x || a->checkpoints[i].y != b->checkpoints[i].y) return 0;
    for (int i = 0; i < a->floor_gap_count; i++)
        if (a->floor_gaps[i] != b->floor_gaps[i]) return 0;
    for (int i = 0; i < a->rail_count; i++)
        if (a->rails[i].layout != b->rails[i].layout || a->rails[i].x != b->rails[i].x ||
            a->rails[i].y != b->rails[i].y || a->rails[i].w != b->rails[i].w ||
            a->rails[i].h != b->rails[i].h || a->rails[i].end_cap != b->rails[i].end_cap) return 0;
    for (int i = 0; i < a->platform_count; i++)
        if (a->platforms[i].x != b->platforms[i].x || a->platforms[i].tile_height != b->platforms[i].tile_height ||
            a->platforms[i].tile_width != b->platforms[i].tile_width ||
            strcmp(a->platforms[i].tile_path, b->platforms[i].tile_path) != 0) return 0;
    for (int i = 0; i < a->coin_count; i++)
        if (a->coins[i].x != b->coins[i].x || a->coins[i].y != b->coins[i].y) return 0;
    for (int i = 0; i < a->star_yellow_count; i++)
        if (a->star_yellows[i].x != b->star_yellows[i].x || a->star_yellows[i].y != b->star_yellows[i].y) return 0;
    for (int i = 0; i < a->star_green_count; i++)
        if (a->star_greens[i].x != b->star_greens[i].x || a->star_greens[i].y != b->star_greens[i].y) return 0;
    for (int i = 0; i < a->star_red_count; i++)
        if (a->star_reds[i].x != b->star_reds[i].x || a->star_reds[i].y != b->star_reds[i].y) return 0;
    for (int i = 0; i < a->spider_count; i++)
        if (a->spiders[i].x != b->spiders[i].x || a->spiders[i].vx != b->spiders[i].vx ||
            a->spiders[i].patrol_x0 != b->spiders[i].patrol_x0 || a->spiders[i].patrol_x1 != b->spiders[i].patrol_x1 ||
            a->spiders[i].frame_index != b->spiders[i].frame_index) return 0;
    for (int i = 0; i < a->jumping_spider_count; i++)
        if (a->jumping_spiders[i].x != b->jumping_spiders[i].x || a->jumping_spiders[i].vx != b->jumping_spiders[i].vx ||
            a->jumping_spiders[i].patrol_x0 != b->jumping_spiders[i].patrol_x0 ||
            a->jumping_spiders[i].patrol_x1 != b->jumping_spiders[i].patrol_x1) return 0;
    for (int i = 0; i < a->bird_count; i++)
        if (a->birds[i].x != b->birds[i].x || a->birds[i].base_y != b->birds[i].base_y ||
            a->birds[i].vx != b->birds[i].vx || a->birds[i].patrol_x0 != b->birds[i].patrol_x0 ||
            a->birds[i].patrol_x1 != b->birds[i].patrol_x1 || a->birds[i].frame_index != b->birds[i].frame_index) return 0;
    for (int i = 0; i < a->faster_bird_count; i++)
        if (a->faster_birds[i].x != b->faster_birds[i].x || a->faster_birds[i].base_y != b->faster_birds[i].base_y ||
            a->faster_birds[i].vx != b->faster_birds[i].vx || a->faster_birds[i].patrol_x0 != b->faster_birds[i].patrol_x0 ||
            a->faster_birds[i].patrol_x1 != b->faster_birds[i].patrol_x1 || a->faster_birds[i].frame_index != b->faster_birds[i].frame_index) return 0;
    for (int i = 0; i < a->fish_count; i++)
        if (a->fish[i].x != b->fish[i].x || a->fish[i].vx != b->fish[i].vx ||
            a->fish[i].patrol_x0 != b->fish[i].patrol_x0 || a->fish[i].patrol_x1 != b->fish[i].patrol_x1) return 0;
    for (int i = 0; i < a->faster_fish_count; i++)
        if (a->faster_fish[i].x != b->faster_fish[i].x || a->faster_fish[i].vx != b->faster_fish[i].vx ||
            a->faster_fish[i].patrol_x0 != b->faster_fish[i].patrol_x0 || a->faster_fish[i].patrol_x1 != b->faster_fish[i].patrol_x1) return 0;
    for (int i = 0; i < a->axe_trap_count; i++)
        if (a->axe_traps[i].pillar_x != b->axe_traps[i].pillar_x || a->axe_traps[i].y != b->axe_traps[i].y ||
            a->axe_traps[i].mode != b->axe_traps[i].mode) return 0;
    for (int i = 0; i < a->circular_saw_count; i++)
        if (a->circular_saws[i].x != b->circular_saws[i].x || a->circular_saws[i].y != b->circular_saws[i].y ||
            a->circular_saws[i].patrol_x0 != b->circular_saws[i].patrol_x0 || a->circular_saws[i].patrol_x1 != b->circular_saws[i].patrol_x1 ||
            a->circular_saws[i].direction != b->circular_saws[i].direction) return 0;
    for (int i = 0; i < a->spike_row_count; i++)
        if (a->spike_rows[i].x != b->spike_rows[i].x || a->spike_rows[i].count != b->spike_rows[i].count) return 0;
    for (int i = 0; i < a->spike_platform_count; i++)
        if (a->spike_platforms[i].x != b->spike_platforms[i].x || a->spike_platforms[i].y != b->spike_platforms[i].y ||
            a->spike_platforms[i].tile_count != b->spike_platforms[i].tile_count) return 0;
    for (int i = 0; i < a->spike_block_count; i++)
        if (a->spike_blocks[i].rail_index != b->spike_blocks[i].rail_index ||
            a->spike_blocks[i].t_offset != b->spike_blocks[i].t_offset || a->spike_blocks[i].speed != b->spike_blocks[i].speed) return 0;
    for (int i = 0; i < a->blue_flame_count; i++)
        if (a->blue_flames[i].x != b->blue_flames[i].x) return 0;
    for (int i = 0; i < a->fire_flame_count; i++)
        if (a->fire_flames[i].x != b->fire_flames[i].x) return 0;
    for (int i = 0; i < a->float_platform_count; i++)
        if (a->float_platforms[i].mode != b->float_platforms[i].mode || a->float_platforms[i].x != b->float_platforms[i].x ||
            a->float_platforms[i].y != b->float_platforms[i].y || a->float_platforms[i].tile_count != b->float_platforms[i].tile_count ||
            a->float_platforms[i].rail_index != b->float_platforms[i].rail_index ||
            a->float_platforms[i].t_offset != b->float_platforms[i].t_offset ||
            a->float_platforms[i].speed != b->float_platforms[i].speed) return 0;
    for (int i = 0; i < a->bridge_count; i++)
        if (a->bridges[i].x != b->bridges[i].x || a->bridges[i].y != b->bridges[i].y ||
            a->bridges[i].brick_count != b->bridges[i].brick_count) return 0;
    for (int i = 0; i < a->bouncepad_small_count; i++)
        if (a->bouncepads_small[i].x != b->bouncepads_small[i].x ||
            a->bouncepads_small[i].launch_vy != b->bouncepads_small[i].launch_vy ||
            a->bouncepads_small[i].pad_type != b->bouncepads_small[i].pad_type) return 0;
    for (int i = 0; i < a->bouncepad_medium_count; i++)
        if (a->bouncepads_medium[i].x != b->bouncepads_medium[i].x ||
            a->bouncepads_medium[i].launch_vy != b->bouncepads_medium[i].launch_vy ||
            a->bouncepads_medium[i].pad_type != b->bouncepads_medium[i].pad_type) return 0;
    for (int i = 0; i < a->bouncepad_high_count; i++)
        if (a->bouncepads_high[i].x != b->bouncepads_high[i].x ||
            a->bouncepads_high[i].launch_vy != b->bouncepads_high[i].launch_vy ||
            a->bouncepads_high[i].pad_type != b->bouncepads_high[i].pad_type) return 0;
    for (int i = 0; i < a->vine_count; i++)
        if (a->vines[i].x != b->vines[i].x || a->vines[i].y != b->vines[i].y ||
            a->vines[i].tile_count != b->vines[i].tile_count || a->vines[i].vine_type != b->vines[i].vine_type) return 0;
    for (int i = 0; i < a->ladder_count; i++)
        if (a->ladders[i].x != b->ladders[i].x || a->ladders[i].y != b->ladders[i].y ||
            a->ladders[i].tile_count != b->ladders[i].tile_count) return 0;
    for (int i = 0; i < a->rope_count; i++)
        if (a->ropes[i].x != b->ropes[i].x || a->ropes[i].y != b->ropes[i].y ||
            a->ropes[i].tile_count != b->ropes[i].tile_count) return 0;
    for (int i = 0; i < a->background_layer_count; i++)
        if (strcmp(a->background_layers[i].path, b->background_layers[i].path) != 0 ||
            a->background_layers[i].speed != b->background_layers[i].speed) return 0;
    for (int i = 0; i < a->foreground_layer_count; i++)
        if (strcmp(a->foreground_layers[i].path, b->foreground_layers[i].path) != 0 ||
            a->foreground_layers[i].speed != b->foreground_layers[i].speed) return 0;
    for (int i = 0; i < a->fog_layer_count; i++)
        if (strcmp(a->fog_layers[i].path, b->fog_layers[i].path) != 0 ||
            a->fog_layers[i].speed != b->fog_layers[i].speed) return 0;
    return 1;
}

static int fail(const char *msg)
{
    fprintf(stderr, "level_serializer_test: %s\n", msg);
    return 1;
}

static int ensure_out_dir(void)
{
#ifdef _WIN32
    if (_mkdir(MANGO_TEST_OUTDIR) != 0 && errno != EEXIST)
        return fail("could not create out directory");
#else
    if (mkdir(MANGO_TEST_OUTDIR, 0755) != 0 && errno != EEXIST)
        return fail("could not create out directory");
#endif
    return 0;
}

static int expect_int_value(const char *name, int actual, int expected)
{
    if (actual != expected) {
        fprintf(stderr, "level_serializer_test: %s got %d expected %d\n",
                name, actual, expected);
        return 1;
    }
    return 0;
}

static int expect_float_value(const char *name, float actual, float expected)
{
    float diff = actual - expected;
    if (diff < 0.0f) diff = -diff;
    if (diff > 0.001f) {
        fprintf(stderr, "level_serializer_test: %s got %.3f expected %.3f\n",
                name, actual, expected);
        return 1;
    }
    return 0;
}

static int expect_str_value(const char *name, const char *actual,
                            const char *expected)
{
    if (strcmp(actual, expected) != 0) {
        fprintf(stderr, "level_serializer_test: %s got '%s' expected '%s'\n",
                name, actual, expected);
        return 1;
    }
    return 0;
}

static void fill_rich_roundtrip_fixture(LevelDef *def)
{
    level_def_init_defaults(def);

    strncpy(def->name, "Rich Serializer Fixture", sizeof(def->name) - 1);
    strncpy(def->description, "Roundtrip every major LevelDef field.",
            sizeof(def->description) - 1);
    strncpy(def->generated_by, "serializer-test", sizeof(def->generated_by) - 1);
    def->screen_count = 2;

    def->checkpoint_count = 2;
    def->checkpoints[0].x = 240.0f;
    def->checkpoints[0].y = 104.0f;
    def->checkpoints[1].x = 560.0f;
    def->checkpoints[1].y = 196.0f;

    def->floor_gaps[0] = 320;
    def->floor_gaps[1] = 704;
    def->floor_gap_count = 2;

    def->rail_count = 2;
    def->rails[0].layout = RAIL_LAYOUT_RECT;
    def->rails[0].x = 240;
    def->rails[0].y = 96;
    def->rails[0].w = 4;
    def->rails[0].h = 3;
    def->rails[0].end_cap = 0;
    def->rails[1].layout = RAIL_LAYOUT_HORIZ;
    def->rails[1].x = 560;
    def->rails[1].y = 144;
    def->rails[1].w = 5;
    def->rails[1].h = 0;
    def->rails[1].end_cap = 1;

    def->platform_count = 1;
    def->platforms[0].x = 180.25f;
    def->platforms[0].tile_height = 3;
    def->platforms[0].tile_width = 2;
    strncpy(def->platforms[0].tile_path,
            "assets/sprites/levels/grass_tileset.png",
            sizeof(def->platforms[0].tile_path) - 1);

    def->coin_count = 1;
    def->coins[0].x = 64.5f;
    def->coins[0].y = 128.25f;
    def->star_yellow_count = 1;
    def->star_yellows[0].x = 90.0f;
    def->star_yellows[0].y = 120.0f;
    def->star_green_count = 1;
    def->star_greens[0].x = 120.0f;
    def->star_greens[0].y = 130.0f;
    def->star_red_count = 1;
    def->star_reds[0].x = 150.0f;
    def->star_reds[0].y = 140.0f;
    def->last_star.x = 760.0f;
    def->last_star.y = 160.0f;
    strncpy(def->next_phase, "levels/02_lugio_02.toml",
            sizeof(def->next_phase) - 1);

    def->spider_count = 1;
    def->spiders[0].x = 210.0f;
    def->spiders[0].vx = -24.5f;
    def->spiders[0].patrol_x0 = 190.0f;
    def->spiders[0].patrol_x1 = 260.0f;
    def->spiders[0].frame_index = 2;
    def->jumping_spider_count = 1;
    def->jumping_spiders[0].x = 300.0f;
    def->jumping_spiders[0].vx = 52.0f;  /* fast enough to jump the gap at 320 */
    def->jumping_spiders[0].patrol_x0 = 280.0f;
    def->jumping_spiders[0].patrol_x1 = 360.0f;
    def->bird_count = 1;
    def->birds[0].x = 420.0f;
    def->birds[0].base_y = 72.0f;
    def->birds[0].vx = 38.0f;
    def->birds[0].patrol_x0 = 390.0f;
    def->birds[0].patrol_x1 = 510.0f;
    def->birds[0].frame_index = 1;
    def->faster_bird_count = 1;
    def->faster_birds[0].x = 520.0f;
    def->faster_birds[0].base_y = 82.0f;
    def->faster_birds[0].vx = -62.0f;
    def->faster_birds[0].patrol_x0 = 480.0f;
    def->faster_birds[0].patrol_x1 = 620.0f;
    def->faster_birds[0].frame_index = FBIRD_FRAMES - 1;
    def->fish_count = 1;
    def->fish[0].x = 340.0f;
    def->fish[0].vx = 18.0f;
    def->fish[0].patrol_x0 = 320.0f;
    def->fish[0].patrol_x1 = 380.0f;
    def->faster_fish_count = 1;
    def->faster_fish[0].x = 440.0f;
    def->faster_fish[0].vx = -28.0f;
    def->faster_fish[0].patrol_x0 = 400.0f;
    def->faster_fish[0].patrol_x1 = 500.0f;

    def->axe_trap_count = 1;
    def->axe_traps[0].pillar_x = 288.0f;
    def->axe_traps[0].y = 112.0f;
    def->axe_traps[0].mode = AXE_MODE_SPIN;
    def->circular_saw_count = 1;
    def->circular_saws[0].x = 500.0f;
    def->circular_saws[0].y = 184.0f;
    def->circular_saws[0].patrol_x0 = 460.0f;
    def->circular_saws[0].patrol_x1 = 560.0f;
    def->circular_saws[0].direction = -1;
    def->spike_row_count = 1;
    def->spike_rows[0].x = 600.0f;
    def->spike_rows[0].count = 4;
    def->spike_platform_count = 1;
    def->spike_platforms[0].x = 660.0f;
    def->spike_platforms[0].y = 190.0f;
    def->spike_platforms[0].tile_count = 3;
    def->spike_block_count = 1;
    def->spike_blocks[0].rail_index = 0;
    def->spike_blocks[0].t_offset = 1.5f;
    def->spike_blocks[0].speed = 2.25f;
    def->blue_flame_count = 1;
    def->blue_flames[0].x = 320.0f;
    def->fire_flame_count = 1;
    def->fire_flames[0].x = 704.0f;

    def->float_platform_count = 1;
    def->float_platforms[0].mode = FLOAT_PLATFORM_RAIL;
    def->float_platforms[0].x = 560.0f;
    def->float_platforms[0].y = 144.0f;
    def->float_platforms[0].tile_count = 4;
    def->float_platforms[0].rail_index = 1;
    def->float_platforms[0].t_offset = 0.75f;
    def->float_platforms[0].speed = 1.5f;
    def->bridge_count = 1;
    def->bridges[0].x = 220.0f;
    def->bridges[0].y = 192.0f;
    def->bridges[0].brick_count = 5;
    def->bouncepad_small_count = 1;
    def->bouncepads_small[0].x = 260.0f;
    def->bouncepads_small[0].launch_vy = -340.0f;
    def->bouncepads_small[0].pad_type = BOUNCEPAD_GREEN;
    def->bouncepad_medium_count = 1;
    def->bouncepads_medium[0].x = 300.0f;
    def->bouncepads_medium[0].launch_vy = -420.0f;
    def->bouncepads_medium[0].pad_type = BOUNCEPAD_WOOD;
    def->bouncepad_high_count = 1;
    def->bouncepads_high[0].x = 340.0f;
    def->bouncepads_high[0].launch_vy = -520.0f;
    def->bouncepads_high[0].pad_type = BOUNCEPAD_RED;
    def->vine_count = 1;
    def->vines[0].x = 180.0f;
    def->vines[0].y = 96.0f;
    def->vines[0].tile_count = 3;
    def->vines[0].vine_type = 1;
    def->ladder_count = 1;
    def->ladders[0].x = 400.0f;
    def->ladders[0].y = 120.0f;
    def->ladders[0].tile_count = 4;
    def->rope_count = 1;
    def->ropes[0].x = 480.0f;
    def->ropes[0].y = 80.0f;
    def->ropes[0].tile_count = 5;

    def->background_layer_count = 1;
    strncpy(def->background_layers[0].path,
            "assets/sprites/backgrounds/sky.png",
            sizeof(def->background_layers[0].path) - 1);
    def->background_layers[0].speed = 0.25f;
    def->foreground_layer_count = 1;
    strncpy(def->foreground_layers[0].path,
            "assets/sprites/foregrounds/water.png",
            sizeof(def->foreground_layers[0].path) - 1);
    def->foreground_layers[0].speed = 1.0f;
    def->fog_layer_count = 1;
    strncpy(def->fog_layers[0].path,
            "assets/sprites/foregrounds/fog.png",
            sizeof(def->fog_layers[0].path) - 1);
    def->fog_layers[0].speed = 0.1f;

    def->player_start_x = 24.0f;
    def->player_start_y = 176.0f;
    strncpy(def->music_path, "assets/sounds/levels/water.qoa",
            sizeof(def->music_path) - 1);
    def->music_volume = 42;
    strncpy(def->floor_tile_path, "assets/sprites/levels/grass_tileset.png",
            sizeof(def->floor_tile_path) - 1);
    def->initial_hearts = 3;
    def->initial_lives = 5;
    def->score_per_life = 1500;
    def->coin_score = 125;
    def->physics.walk_max_speed = 82.0f;
    def->physics.run_max_speed = 136.0f;
    def->physics.walk_ground_accel = 720.0f;
    def->physics.run_ground_accel = 980.0f;
    def->physics.ground_friction = 840.0f;
    def->physics.ground_counter_accel = 1100.0f;
    def->physics.air_accel_walk = 390.0f;
    def->physics.air_accel_run = 300.0f;
    def->physics.air_friction = 42.0f;
    def->physics.cam_lookahead_vx_factor = 0.08f;
    def->physics.cam_lookahead_max = 18.0f;
}

static int compare_rich_roundtrip(const LevelDef *before, const LevelDef *after)
{
    if (expect_str_value("rich name", after->name, before->name) != 0) return 1;
    if (expect_str_value("rich description", after->description,
                         before->description) != 0) return 1;
    if (expect_str_value("rich generated_by", after->generated_by,
                         before->generated_by) != 0) return 1;
    if (expect_int_value("rich screen_count", after->screen_count,
                         before->screen_count) != 0) return 1;
    if (expect_int_value("rich floor_gap_count", after->floor_gap_count,
                         before->floor_gap_count) != 0) return 1;
    if (expect_int_value("rich checkpoint_count", after->checkpoint_count,
                         before->checkpoint_count) != 0) return 1;
    if (expect_float_value("rich checkpoint[0] x", after->checkpoints[0].x,
                           before->checkpoints[0].x) != 0) return 1;
    if (expect_float_value("rich checkpoint[1] y", after->checkpoints[1].y,
                           before->checkpoints[1].y) != 0) return 1;
    if (expect_int_value("rich floor_gaps[0]", after->floor_gaps[0],
                         before->floor_gaps[0]) != 0) return 1;
    if (expect_int_value("rich floor_gaps[1]", after->floor_gaps[1],
                         before->floor_gaps[1]) != 0) return 1;
    if (expect_int_value("rich rail_count", after->rail_count,
                         before->rail_count) != 0) return 1;
    if (expect_int_value("rich rails[1].layout", after->rails[1].layout,
                         before->rails[1].layout) != 0) return 1;
    if (expect_int_value("rich rails[1].end_cap", after->rails[1].end_cap,
                         before->rails[1].end_cap) != 0) return 1;
    if (expect_float_value("rich platform x", after->platforms[0].x,
                           before->platforms[0].x) != 0) return 1;
    if (expect_str_value("rich platform tile_path", after->platforms[0].tile_path,
                         before->platforms[0].tile_path) != 0) return 1;

    if (expect_float_value("rich coin y", after->coins[0].y,
                           before->coins[0].y) != 0) return 1;
    if (expect_int_value("rich star_green_count", after->star_green_count,
                         before->star_green_count) != 0) return 1;
    if (expect_float_value("rich star_red x", after->star_reds[0].x,
                           before->star_reds[0].x) != 0) return 1;
    if (expect_str_value("rich next_phase", after->next_phase,
                         before->next_phase) != 0) return 1;

    if (expect_int_value("rich spider frame", after->spiders[0].frame_index,
                         before->spiders[0].frame_index) != 0) return 1;
    if (expect_float_value("rich jumping spider vx", after->jumping_spiders[0].vx,
                           before->jumping_spiders[0].vx) != 0) return 1;
    if (expect_float_value("rich bird base_y", after->birds[0].base_y,
                           before->birds[0].base_y) != 0) return 1;
    if (expect_float_value("rich faster bird vx", after->faster_birds[0].vx,
                           before->faster_birds[0].vx) != 0) return 1;
    if (expect_float_value("rich fish patrol_x1", after->fish[0].patrol_x1,
                           before->fish[0].patrol_x1) != 0) return 1;
    if (expect_float_value("rich faster fish vx", after->faster_fish[0].vx,
                           before->faster_fish[0].vx) != 0) return 1;

    if (expect_int_value("rich axe mode", after->axe_traps[0].mode,
                         before->axe_traps[0].mode) != 0) return 1;
    if (expect_int_value("rich saw direction", after->circular_saws[0].direction,
                         before->circular_saws[0].direction) != 0) return 1;
    if (expect_int_value("rich spike row count", after->spike_rows[0].count,
                         before->spike_rows[0].count) != 0) return 1;
    if (expect_int_value("rich spike platform tile_count",
                         after->spike_platforms[0].tile_count,
                         before->spike_platforms[0].tile_count) != 0) return 1;
    if (expect_float_value("rich spike block speed", after->spike_blocks[0].speed,
                           before->spike_blocks[0].speed) != 0) return 1;
    if (expect_float_value("rich blue flame x", after->blue_flames[0].x,
                           before->blue_flames[0].x) != 0) return 1;
    if (expect_float_value("rich fire flame x", after->fire_flames[0].x,
                           before->fire_flames[0].x) != 0) return 1;

    if (expect_int_value("rich float platform mode", after->float_platforms[0].mode,
                         before->float_platforms[0].mode) != 0) return 1;
    if (expect_int_value("rich bridge brick_count", after->bridges[0].brick_count,
                         before->bridges[0].brick_count) != 0) return 1;
    if (expect_int_value("rich small pad type", after->bouncepads_small[0].pad_type,
                         before->bouncepads_small[0].pad_type) != 0) return 1;
    if (expect_float_value("rich medium pad launch",
                           after->bouncepads_medium[0].launch_vy,
                           before->bouncepads_medium[0].launch_vy) != 0) return 1;
    if (expect_int_value("rich high pad type", after->bouncepads_high[0].pad_type,
                         before->bouncepads_high[0].pad_type) != 0) return 1;
    if (expect_int_value("rich vine type", after->vines[0].vine_type,
                         before->vines[0].vine_type) != 0) return 1;
    if (expect_int_value("rich ladder tile_count", after->ladders[0].tile_count,
                         before->ladders[0].tile_count) != 0) return 1;
    if (expect_int_value("rich rope tile_count", after->ropes[0].tile_count,
                         before->ropes[0].tile_count) != 0) return 1;

    if (expect_str_value("rich background path", after->background_layers[0].path,
                         before->background_layers[0].path) != 0) return 1;
    if (expect_float_value("rich foreground speed", after->foreground_layers[0].speed,
                           before->foreground_layers[0].speed) != 0) return 1;
    if (expect_str_value("rich fog path", after->fog_layers[0].path,
                         before->fog_layers[0].path) != 0) return 1;

    if (expect_float_value("rich player_start_x", after->player_start_x,
                           before->player_start_x) != 0) return 1;
    if (expect_str_value("rich music_path", after->music_path,
                         before->music_path) != 0) return 1;
    if (expect_int_value("rich music_volume", after->music_volume,
                         before->music_volume) != 0) return 1;
    if (expect_int_value("rich coin_score", after->coin_score,
                         before->coin_score) != 0) return 1;
    if (expect_float_value("rich physics air_friction",
                           after->physics.air_friction,
                           before->physics.air_friction) != 0) return 1;
    if (expect_float_value("rich physics cam lookahead",
                           after->physics.cam_lookahead_vx_factor,
                           before->physics.cam_lookahead_vx_factor) != 0) return 1;

    return 0;
}

static int write_coins_fixture(const char *path, int coins);

static int write_too_many_coins_fixture(const char *path)
{
    return write_coins_fixture(path, MAX_COINS + 1);
}

static int write_coins_fixture(const char *path, int coins)
{
    FILE *fp = fopen(path, "w");
    if (!fp) return -1;

    fprintf(fp, "name = \"Too Many Coins\"\n");
    fprintf(fp, "screen_count = 1\n");
    fprintf(fp, "player_start_x = 0.0\n");
    fprintf(fp, "player_start_y = 0.0\n");
    fprintf(fp, "music_path = \"\"\n");
    fprintf(fp, "music_volume = 0\n");
    fprintf(fp, "floor_tile_path = \"\"\n");
    fprintf(fp, "initial_hearts = 3\n");
    fprintf(fp, "initial_lives = 3\n");
    fprintf(fp, "score_per_life = 1000\n");
    fprintf(fp, "coin_score = 100\n\n");

    for (int i = 0; i < coins; i++) {
        fprintf(fp, "[[coins]]\n");
        fprintf(fp, "x = %d.0\n", i % 300);
        fprintf(fp, "y = 0.0\n\n");
    }

    fclose(fp);
    return 0;
}

static int write_too_many_checkpoints_fixture(const char *path)
{
    FILE *fp = fopen(path, "w");
    if (!fp) return -1;

    fprintf(fp, "format_version = 1\n");
    fprintf(fp, "name = \"Too Many Checkpoints\"\n");
    fprintf(fp, "screen_count = 1\n\n");
    for (int i = 0; i < MAX_CHECKPOINTS + 1; i++) {
        fprintf(fp, "[[checkpoints]]\n");
        fprintf(fp, "x = %d.0\n", 100 + i);
        fprintf(fp, "y = 100.0\n\n");
    }
    fclose(fp);
    return 0;
}

static int write_bad_rail_link_fixture(const char *path)
{
    FILE *fp = fopen(path, "w");
    if (!fp) return -1;

    fprintf(fp, "name = \"Bad Rail Link\"\n");
    fprintf(fp, "screen_count = 1\n\n");
    fprintf(fp, "[[spike_blocks]]\n");
    fprintf(fp, "rail_index = 0\n");
    fprintf(fp, "t_offset = 0.0\n");
    fprintf(fp, "speed = 1.0\n");

    fclose(fp);
    return 0;
}

typedef struct {
    const char *level_path;
    const char *roundtrip_path;
} ShippedLevel;

enum { EXPECTED_SHIPPED_LEVEL_COUNT = 3 };

/* Keep this explicit inventory aligned with levels/campaigns/main.toml. */
static const ShippedLevel shipped_levels[] = {
    {"levels/00_sandbox_01.toml", TEST_OUT "test_roundtrip_01.toml"},
    {"levels/01_lugio_01.toml", TEST_OUT "test_roundtrip_02.toml"},
    {"levels/02_lugio_02.toml", TEST_OUT "test_roundtrip_03.toml"},
};

_Static_assert(sizeof(shipped_levels) / sizeof(shipped_levels[0]) ==
                   EXPECTED_SHIPPED_LEVEL_COUNT,
               "shipped level inventory count changed");

static int load_all_repo_levels(void)
{
    const int level_count = (int)(sizeof(shipped_levels) /
                                  sizeof(shipped_levels[0]));

    if (expect_int_value("shipped level inventory", level_count,
                         EXPECTED_SHIPPED_LEVEL_COUNT) != 0)
        return 1;

    for (int i = 0; i < level_count; i++) {
        LevelDef def;
        if (level_load_toml(shipped_levels[i].level_path, &def) != 0) {
            fprintf(stderr, "failed to load %s\n",
                    shipped_levels[i].level_path);
            return 1;
        }
        if (def.name[0] == '\0') return fail("level name should not be empty");
        if (def.screen_count <= 0) return fail("screen_count should be positive");
    }

    return 0;
}

/*
 * compare_shipped_roundtrip — Verify shipped LevelDef data survives TOML save/load.
 *
 * Compares top-level metadata, all entity counts, representative active entity
 * fields, layer paths/speeds, game rules, spawn data, and physics overrides.
 */
static int compare_shipped_roundtrip(const char *label, const LevelDef *before,
                                     const LevelDef *after)
{
#define CHECK_INT(field) \
    do { \
        if ((after)->field != (before)->field) { \
            fprintf(stderr, "level_serializer_test: %s changed %s\n", \
                    label, #field); \
            return 1; \
        } \
    } while (0)

#define CHECK_FLOAT(field) \
    do { \
        float diff = (after)->field - (before)->field; \
        if (diff < 0.0f) diff = -diff; \
        if (diff > 0.001f) { \
            fprintf(stderr, "level_serializer_test: %s changed %s\n", \
                    label, #field); \
            return 1; \
        } \
    } while (0)

#define CHECK_STR(field) \
    do { \
        if (strcmp((after)->field, (before)->field) != 0) { \
            fprintf(stderr, "level_serializer_test: %s changed %s\n", \
                    label, #field); \
            return 1; \
        } \
    } while (0)

    CHECK_INT(format_version);
    CHECK_STR(name);
    CHECK_STR(description);
    CHECK_STR(generated_by);
    CHECK_INT(screen_count);
    CHECK_STR(next_phase);
    CHECK_STR(music_path);
    CHECK_INT(music_volume);
    CHECK_STR(floor_tile_path);
    CHECK_INT(initial_hearts);
    CHECK_INT(initial_lives);
    CHECK_INT(score_per_life);
    CHECK_INT(coin_score);
    CHECK_FLOAT(player_start_x);
    CHECK_FLOAT(player_start_y);

    CHECK_INT(floor_gap_count);
    CHECK_INT(checkpoint_count);
    CHECK_INT(rail_count);
    CHECK_INT(platform_count);
    CHECK_INT(coin_count);
    CHECK_INT(star_yellow_count);
    CHECK_INT(star_green_count);
    CHECK_INT(star_red_count);
    CHECK_INT(spider_count);
    CHECK_INT(jumping_spider_count);
    CHECK_INT(bird_count);
    CHECK_INT(faster_bird_count);
    CHECK_INT(fish_count);
    CHECK_INT(faster_fish_count);
    CHECK_INT(axe_trap_count);
    CHECK_INT(circular_saw_count);
    CHECK_INT(spike_row_count);
    CHECK_INT(spike_platform_count);
    CHECK_INT(spike_block_count);
    CHECK_INT(blue_flame_count);
    CHECK_INT(fire_flame_count);
    CHECK_INT(float_platform_count);
    CHECK_INT(bridge_count);
    CHECK_INT(bouncepad_small_count);
    CHECK_INT(bouncepad_medium_count);
    CHECK_INT(bouncepad_high_count);
    CHECK_INT(vine_count);
    CHECK_INT(ladder_count);
    CHECK_INT(rope_count);
    CHECK_INT(background_layer_count);
    CHECK_INT(foreground_layer_count);
    CHECK_INT(fog_layer_count);

    if (before->floor_gap_count > 0) {
        int last = before->floor_gap_count - 1;
        CHECK_INT(floor_gaps[0]);
        CHECK_INT(floor_gaps[last]);
    }
    if (before->rail_count > 0) {
        int last = before->rail_count - 1;
        CHECK_INT(rails[0].layout);
        CHECK_INT(rails[last].end_cap);
        CHECK_INT(rails[last].w);
    }
    if (before->platform_count > 0) {
        int last = before->platform_count - 1;
        CHECK_FLOAT(platforms[0].x);
        CHECK_INT(platforms[last].tile_height);
        CHECK_STR(platforms[last].tile_path);
    }
    if (before->coin_count > 0) {
        int last = before->coin_count - 1;
        CHECK_FLOAT(coins[0].x);
        CHECK_FLOAT(coins[last].y);
    }
    if (before->star_yellow_count > 0) CHECK_FLOAT(star_yellows[0].x);
    if (before->star_green_count > 0) CHECK_FLOAT(star_greens[0].y);
    if (before->star_red_count > 0) CHECK_FLOAT(star_reds[0].x);
    CHECK_FLOAT(last_star.x);
    CHECK_FLOAT(last_star.y);

    if (before->spider_count > 0) CHECK_FLOAT(spiders[0].patrol_x1);
    if (before->jumping_spider_count > 0) CHECK_FLOAT(jumping_spiders[0].vx);
    if (before->bird_count > 0) CHECK_FLOAT(birds[0].base_y);
    if (before->faster_bird_count > 0) CHECK_FLOAT(faster_birds[0].vx);
    if (before->fish_count > 0) CHECK_FLOAT(fish[0].patrol_x0);
    if (before->faster_fish_count > 0) CHECK_FLOAT(faster_fish[0].patrol_x1);

    if (before->axe_trap_count > 0) CHECK_INT(axe_traps[0].mode);
    if (before->circular_saw_count > 0) CHECK_INT(circular_saws[0].direction);
    if (before->spike_row_count > 0) CHECK_INT(spike_rows[0].count);
    if (before->spike_platform_count > 0) CHECK_INT(spike_platforms[0].tile_count);
    if (before->spike_block_count > 0) CHECK_FLOAT(spike_blocks[0].speed);
    if (before->blue_flame_count > 0) CHECK_FLOAT(blue_flames[0].x);
    if (before->fire_flame_count > 0) CHECK_FLOAT(fire_flames[0].x);

    if (before->float_platform_count > 0) CHECK_INT(float_platforms[0].mode);
    if (before->bridge_count > 0) CHECK_INT(bridges[0].brick_count);
    if (before->bouncepad_small_count > 0) CHECK_INT(bouncepads_small[0].pad_type);
    if (before->bouncepad_medium_count > 0) CHECK_FLOAT(bouncepads_medium[0].launch_vy);
    if (before->bouncepad_high_count > 0) CHECK_INT(bouncepads_high[0].pad_type);
    if (before->vine_count > 0) CHECK_INT(vines[0].vine_type);
    if (before->ladder_count > 0) CHECK_INT(ladders[0].tile_count);
    if (before->rope_count > 0) CHECK_INT(ropes[0].tile_count);

    if (before->background_layer_count > 0) {
        int last = before->background_layer_count - 1;
        CHECK_STR(background_layers[0].path);
        CHECK_FLOAT(background_layers[last].speed);
    }
    if (before->foreground_layer_count > 0) {
        int last = before->foreground_layer_count - 1;
        CHECK_STR(foreground_layers[0].path);
        CHECK_FLOAT(foreground_layers[last].speed);
    }
    if (before->fog_layer_count > 0) {
        int last = before->fog_layer_count - 1;
        CHECK_STR(fog_layers[0].path);
        CHECK_FLOAT(fog_layers[last].speed);
    }

    CHECK_FLOAT(physics.walk_max_speed);
    CHECK_FLOAT(physics.run_max_speed);
    CHECK_FLOAT(physics.walk_ground_accel);
    CHECK_FLOAT(physics.run_ground_accel);
    CHECK_FLOAT(physics.ground_friction);
    CHECK_FLOAT(physics.ground_counter_accel);
    CHECK_FLOAT(physics.air_accel_walk);
    CHECK_FLOAT(physics.air_accel_run);
    CHECK_FLOAT(physics.air_friction);
    CHECK_FLOAT(physics.cam_lookahead_vx_factor);
    CHECK_FLOAT(physics.cam_lookahead_max);

#undef CHECK_INT
#undef CHECK_FLOAT
#undef CHECK_STR

    return 0;
}

/*
 * roundtrip_repo_levels — Save and reload every committed level file.
 *
 * This protects shipped TOML fixtures from serializer drift without requiring
 * level designers to maintain hand-written expected output copies.
 */
static int roundtrip_repo_levels(void)
{
    const int level_count = (int)(sizeof(shipped_levels) /
                                  sizeof(shipped_levels[0]));

    for (int i = 0; i < level_count; i++) {
        LevelDef before;
        LevelDef after;

        if (level_load_toml(shipped_levels[i].level_path, &before) != 0)
            return fail("could not load repo level for roundtrip");

        if (level_save_toml(&before, shipped_levels[i].roundtrip_path) != 0)
            return fail("could not save repo roundtrip fixture");

        if (level_load_toml(shipped_levels[i].roundtrip_path, &after) != 0)
            return fail("could not reload repo roundtrip fixture");

        if (compare_shipped_roundtrip(shipped_levels[i].level_path, &before,
                                      &after) != 0)
            return 1;

        remove(shipped_levels[i].roundtrip_path);
    }

    return 0;
}

static int escaped_strings_roundtrip(void)
{
    const char *path = TEST_OUT "test_escaped_strings.toml";
    LevelDef before;
    LevelDef after;

    level_def_init_defaults(&before);
    before.screen_count = 1;
    strncpy(before.name, "Quote \"Mango\"", sizeof(before.name) - 1);
    strncpy(before.description, "Line one\\path\nLine \"two\"\tTabbed",
            sizeof(before.description) - 1);
    strncpy(before.generated_by, "Bosser \\ QA", sizeof(before.generated_by) - 1);
    strncpy(before.music_path, "assets/sounds/screens/confirm_ui.wav",
            sizeof(before.music_path) - 1);
    strncpy(before.floor_tile_path, "assets/sprites/levels/grass_tileset.png",
            sizeof(before.floor_tile_path) - 1);

    if (level_save_toml(&before, path) != 0)
        return fail("could not save escaped string fixture");

    if (level_load_toml(path, &after) != 0)
        return fail("could not reload escaped string fixture");

    if (strcmp(before.name, after.name) != 0)
        return fail("escaped roundtrip changed name");
    if (strcmp(before.description, after.description) != 0)
        return fail("escaped roundtrip changed description");
    if (strcmp(before.generated_by, after.generated_by) != 0)
        return fail("escaped roundtrip changed generated_by");
    if (strcmp(before.music_path, after.music_path) != 0)
        return fail("escaped roundtrip changed music_path");
    if (strcmp(before.floor_tile_path, after.floor_tile_path) != 0)
        return fail("escaped roundtrip changed floor_tile_path");

    remove(path);
    return 0;
}

/*
 * TOML forbids raw control characters (except tab) in strings and comments,
 * and DEL (0x7F) counts as one.  The loader accepts "\u007F", so the saver
 * must write the escape back instead of the raw byte.
 */
static int file_has_raw_control_bytes(const char *path)
{
    FILE *fp = fopen(path, "rb");
    int ch;
    int found = 0;

    if (!fp) return 1;
    while ((ch = fgetc(fp)) != EOF) {
        if ((ch < 0x20 && ch != '\n' && ch != '\r' && ch != '\t') || ch == 0x7F) {
            found = 1;
            break;
        }
    }
    fclose(fp);
    return found;
}

static int control_chars_roundtrip(void)
{
    const char *path = TEST_OUT "test_control_chars.toml";
    const char *recovery = TEST_OUT "test_control_recovery.toml";
    LevelDef before;
    LevelDef after;
    char destination[128];

    level_def_init_defaults(&before);
    before.screen_count = 1;
    strncpy(before.name, "Del\x7F" "ete", sizeof(before.name) - 1);
    strncpy(before.description, "bell\x07 unit\x1f del\x7f",
            sizeof(before.description) - 1);

    if (level_save_toml(&before, path) != 0)
        return fail("could not save control character fixture");
    if (file_has_raw_control_bytes(path))
        return fail("saved TOML contains a raw control byte");
    if (level_load_toml(path, &after) != 0)
        return fail("could not reload control character fixture");
    if (expect_str_value("DEL name", after.name, before.name) != 0 ||
        expect_str_value("control description", after.description,
                         before.description) != 0)
        return 1;
    remove(path);

    /* The recovery comment must stay valid TOML for any destination path. */
    if (level_save_toml_recovery(&before, recovery, "levels/del\x7f.toml") != 0)
        return fail("could not save recovery with DEL destination");
    if (file_has_raw_control_bytes(recovery))
        return fail("recovery comment contains a raw control byte");
    if (level_load_toml(recovery, &after) != 0)
        return fail("recovery with DEL destination should still load");
    if (level_read_recovery_path(recovery, destination, sizeof(destination)) != -1 ||
        destination[0] != '\0')
        return fail("control-byte recovery destination should be rejected");

    if (level_save_toml_recovery(&before, recovery, "levels/plain \"q\".toml") != 0 ||
        level_read_recovery_path(recovery, destination, sizeof(destination)) != 1 ||
        strcmp(destination, "levels/plain \"q\".toml") != 0)
        return fail("plain recovery destination should round-trip");
    /* The comment is the file's first line, and only that line is read:
     * a description long enough to make a later line overflow any path
     * buffer (4080 bytes, most of them escaped to two) must not lose it. */
    memset(before.description, '\n', 4080);
    before.description[4080] = '\0';
    if (level_save_toml_recovery(&before, recovery, "levels/long description.toml") != 0)
        return fail("could not save recovery with a long description");
    if (level_read_recovery_path(recovery, destination, sizeof(destination)) != 1 ||
        strcmp(destination, "levels/long description.toml") != 0)
        return fail("a long description should keep the recovery destination");
    /* A normal save has no such comment: 0, not an error. */
    if (level_save_toml(&before, path) != 0 ||
        level_read_recovery_path(path, destination, sizeof(destination)) != 0)
        return fail("a normal save should report no recovery destination");
    /* The comment is read by hand, one byte at a time, so each way it can
     * be wrong is tried: 1 = a destination, 0 = no comment, -1 = malformed. */
    {
        static const struct { const char *first_line; int result; const char *destination; } cases[] = {
            { "", 0, "" },                                               /* an empty file */
            { "# super_mango_recovery_path = \"a\\\\b \\\"c\\\".toml\"\n", 1, "a\\b \"c\".toml" },
            { "# super_mango_recovery_path = \"levels/a.toml\"\r\n", 1, "levels/a.toml" },
            { "# super_mango_recovery_path = \"levels/a.toml\n", -1, "" },      /* no closing quote */
            { "# super_mango_recovery_path = \"levels/a.toml\" x\n", -1, "" }, /* text after it   */
            { "# super_mango_recovery_path = \"a\\qb\"\n", -1, "" },           /* unknown escape  */
            { "# super_mango_recovery_path = \"a\\tb\"\n", -1, "" },           /* a control byte  */
            { "# super_mango_recovery_path = \"a\\nb\"\n", -1, "" },
            { "# super_mango_recovery_path = \"a\\rb\"\n", -1, "" },
            { "# super_mango_recovery_path = \"a\\bb\"\n", -1, "" },
            { "# super_mango_recovery_path = \"a\\fb\"\n", -1, "" },
        };
        char small[8];

        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            FILE *file = fopen(recovery, "wb");
            if (!file) return fail("cannot write a recovery comment fixture");
            fputs(cases[i].first_line, file);
            if (fclose(file) != 0) return fail("cannot close a recovery comment fixture");
            if (level_read_recovery_path(recovery, destination, sizeof(destination)) != cases[i].result ||
                strcmp(destination, cases[i].destination) != 0) {
                fprintf(stderr, "level_serializer_test: recovery comment case %zu read '%s'\n",
                        i, destination);
                return fail("a recovery comment should be read exactly");
            }
        }
        /* A destination that does not fit the caller's buffer is refused,
         * not cut: half a path would name another file. */
        {
            FILE *file = fopen(recovery, "wb");
            if (!file) return fail("cannot write the long destination fixture");
            fputs("# super_mango_recovery_path = \"levels/a.toml\"\n", file);
            if (fclose(file) != 0) return fail("cannot close the long destination fixture");
        }
        if (level_read_recovery_path(recovery, small, sizeof(small)) != -1 || small[0] != '\0')
            return fail("a destination longer than the buffer should be refused");
        /* So is a comment longer than any path can be. */
        {
            FILE *file = fopen(recovery, "wb");
            if (!file) return fail("cannot write the endless comment fixture");
            fputs("# super_mango_recovery_path = \"", file);
            for (int i = 0; i < 3 * SERIALIZER_IO_PATH_MAX; i++) fputc('a', file);
            fputs("\"\n", file);
            if (fclose(file) != 0) return fail("cannot close the endless comment fixture");
        }
        if (level_read_recovery_path(recovery, destination, sizeof(destination)) != -1)
            return fail("a comment longer than a path should be refused");
        if (level_read_recovery_path(TEST_OUT "no_such_recovery.toml", destination,
                                     sizeof(destination)) != -1)
            return fail("a missing recovery file should be an error");
    }
    remove(path);
    remove(recovery);
    return 0;
}

/*
 * A save never follows a symlink by itself: a link planted at a destination
 * must not redirect the write to the file it names.  A caller that means to
 * update the linked file (the editor saving the document it opened) resolves
 * the link first; then the real file changes and the link stays in place.
 */
static int symlinked_save_updates_target(void)
{
#ifdef _WIN32
    return 0;
#else
    const char *target = TEST_OUT "test_symlink_target.toml";
    const char *link_path = TEST_OUT "test_symlink_link.toml";
    char resolved[SERIALIZER_IO_PATH_MAX];
    LevelDef before;
    LevelDef after;
    struct stat link_stat;
    int failed = 0;

    level_def_init_defaults(&before);
    before.screen_count = 1;
    strncpy(before.name, "Original", sizeof(before.name) - 1);
    remove(link_path);
    if (level_save_toml(&before, target) != 0)
        return fail("could not save symlink target fixture");
    if (symlink("test_symlink_target.toml", link_path) != 0)
        return fail("could not create symlink fixture");

    /* Resolved on purpose: the target changes and the link survives. */
    strncpy(before.name, "Through link", sizeof(before.name) - 1);
    if (serializer_resolve_save_target(link_path, resolved, sizeof(resolved)) != 0 ||
        level_save_toml(&before, resolved) != 0) failed = fail("save through symlink failed");
    if (!failed && (lstat(link_path, &link_stat) != 0 || !S_ISLNK(link_stat.st_mode)))
        failed = fail("save replaced the symlink instead of its target");
    if (!failed && (level_load_toml(target, &after) != 0 ||
                    strcmp(after.name, "Through link") != 0))
        failed = fail("symlink target was not updated");

    /* Unresolved: the link itself is replaced and its target is untouched. */
    strncpy(before.name, "Replaced link", sizeof(before.name) - 1);
    if (!failed && level_save_toml(&before, link_path) != 0)
        failed = fail("save over symlink failed");
    if (!failed && (lstat(link_path, &link_stat) != 0 || !S_ISREG(link_stat.st_mode)))
        failed = fail("plain save followed the symlink");
    if (!failed && (level_load_toml(target, &after) != 0 ||
                    strcmp(after.name, "Through link") != 0))
        failed = fail("plain save over a symlink modified its target");

    remove(link_path);
    remove(target);
    return failed;
#endif
}

/* 1 when the level file at path loads and carries this name. */
static int saved_level_is_named(const char *path, const char *name)
{
    LevelDef loaded;
    return level_load_toml(path, &loaded) == 0 && strcmp(loaded.name, name) == 0;
}

/*
 * A Windows save replaces the level with ReplaceFileW, which can stop
 * halfway: the old file already moved away, the new one not yet in place.
 * The save must then move the new file in by itself, trying a few times, and
 * if no try works it must keep the temporary file, the only copy left.
 *
 * No test can make the real ReplaceFileW stop halfway, so a seam reports
 * that failure in its place and removes the old file, as the real failure
 * would.  Everything after that is production code: on Windows the real
 * MoveFileExW fallback and its retry loop run here.  POSIX has no such
 * failure (rename() is one step), so there the seam leads into the same
 * loop around rename(), which keeps these cases running on every platform.
 *
 * Each case also refuses some of the fallback's tries:
 *   0                      the first real move finishes the save;
 *   all but one            the last try finishes it (the retry loop);
 *   every one              nothing works and the temporary file is kept.
 */
static int half_done_replace_is_finished_or_kept(void)
{
    const char *target = TEST_OUT "test_half_replace.toml";
    const struct {
        int refused_moves;
        int kept;               /* 1: the save ends with the temp file kept */
        const char *name;       /* the level name this save writes */
    } cases[] = {
        {0, 0, "Moved at once"},
        {SERIALIZER_REPLACE_MOVE_TRIES - 1, 0, "Moved on the last try"},
        {SERIALIZER_REPLACE_MOVE_TRIES, 1, "Kept in the temporary file"},
    };
    char temp[SERIALIZER_IO_PATH_MAX];
    LevelDef def;
    int failed = 0;

    level_def_init_defaults(&def);
    def.screen_count = 1;
    /* A save's temporary file is the first free name of this form; nothing
     * else is using it, so this is the file each save below writes. */
    if (serializer_make_temp_path(target, temp, sizeof(temp)) != 0)
        return fail("half replace: temporary path too long");
    (void)serializer_remove_utf8(temp);

    for (size_t i = 0; !failed && i < sizeof(cases) / sizeof(cases[0]); i++) {
        int result;
        int tries;

        /* The seam only acts on a replace, so the old file comes first. */
        snprintf(def.name, sizeof(def.name), "Original");
        if (level_save_toml(&def, target) != 0)
            return fail("half replace: could not save the original");

        snprintf(def.name, sizeof(def.name), "%s", cases[i].name);
        serializer_test_set_half_replace(cases[i].refused_moves);
        result = level_save_toml(&def, target);
        tries = serializer_test_fallback_tries();
        serializer_test_set_failure(SERIALIZER_TEST_FAILURE_NONE);

        if (!cases[i].kept) {
            /* At least one try is the real move.  It is "at least" and not
             * "exactly" because a real Windows move may itself need a second
             * go while a scanner still holds the file just written. */
            if (expect_int_value("half replace: save result", result, 0) ||
                expect_int_value("half replace: fallback ran",
                                 tries > cases[i].refused_moves, 1) ||
                expect_int_value("half replace: target holds the new level",
                                 saved_level_is_named(target, cases[i].name), 1) ||
                expect_int_value("half replace: no temporary file left",
                                 serializer_file_exists_utf8(temp), 0) ||
                expect_str_value("half replace: no kept path",
                                 level_save_kept_temp_path(), ""))
                failed = 1;
        } else {
            /* Every try was refused, so the count is exact.  The old file is
             * gone (the half-done replace took it) and the new level lives
             * on in the temporary file, whose path the save reports. */
            if (expect_int_value("half replace: kept result", result,
                                 SERIALIZER_REPLACE_TEMP_KEPT) ||
                expect_int_value("half replace: every try used", tries,
                                 SERIALIZER_REPLACE_MOVE_TRIES) ||
                expect_str_value("half replace: kept path reported",
                                 level_save_kept_temp_path(), temp) ||
                expect_int_value("half replace: temporary file holds the level",
                                 saved_level_is_named(temp, cases[i].name), 1) ||
                expect_int_value("half replace: target is gone",
                                 serializer_file_exists_utf8(target), 0))
                failed = 1;
        }
    }

    /* The next save starts clean: it works and forgets the kept path. */
    if (!failed && (level_save_toml(&def, target) != 0 ||
                    level_save_kept_temp_path()[0] != '\0'))
        failed = fail("half replace: a later save did not start clean");

    /* The player profile, ghost runs and the editor's Campaign view write a
     * temporary file themselves and install it with serializer_install_temp,
     * which deletes that file after an ordinary failure.  After this failure
     * it must not: the file is the only copy left. */
    if (!failed) {
        char written[SERIALIZER_IO_PATH_MAX];
        int result;

        snprintf(def.name, sizeof(def.name), "Installed copy kept");
        if (level_write_temp(&def, target, written, sizeof(written)) != 0)
            return fail("half replace: could not write a temporary file");
        serializer_test_set_half_replace(SERIALIZER_REPLACE_MOVE_TRIES);
        result = serializer_install_temp(written, target, 0);
        serializer_test_set_failure(SERIALIZER_TEST_FAILURE_NONE);
        if (expect_int_value("half replace: install result", result,
                             SERIALIZER_REPLACE_TEMP_KEPT) ||
            expect_int_value("half replace: install kept its temporary file",
                             saved_level_is_named(written, def.name), 1) ||
            expect_int_value("half replace: install target is gone",
                             serializer_file_exists_utf8(target), 0))
            failed = 1;
        (void)serializer_remove_utf8(written);
    }

    (void)serializer_remove_utf8(temp);
    (void)serializer_remove_utf8(target);
    return failed;
}

static int rich_level_roundtrip(void)
{
    const char *path = TEST_OUT "test_rich_level_roundtrip.toml";
    LevelDef before;
    LevelDef after;

    fill_rich_roundtrip_fixture(&before);

    if (level_save_toml(&before, path) != 0)
        return fail("could not save rich roundtrip fixture");

    if (level_load_toml(path, &after) != 0)
        return fail("could not reload rich roundtrip fixture");

    if (compare_rich_roundtrip(&before, &after) != 0) return 1;

    remove(path);
    return 0;
}

static int independent_star_color_counts_roundtrip(void)
{
    const char *path = TEST_OUT "test_star_color_counts.toml";
    LevelDef before;
    LevelDef after;

    level_def_init_defaults(&before);
    before.screen_count = 1;
    before.star_yellow_count = 1;
    before.star_yellows[0].x = 64.0f;
    before.star_yellows[0].y = 100.0f;
    before.star_green_count = 2;
    before.star_greens[0].x = 96.0f;
    before.star_greens[0].y = 110.0f;
    before.star_greens[1].x = 128.0f;
    before.star_greens[1].y = 120.0f;
    before.star_red_count = 3;
    before.star_reds[0].x = 160.0f;
    before.star_reds[0].y = 130.0f;
    before.star_reds[1].x = 192.0f;
    before.star_reds[1].y = 140.0f;
    before.star_reds[2].x = 224.0f;
    before.star_reds[2].y = 150.0f;

    if (level_save_toml(&before, path) != 0)
        return fail("could not save star color count fixture");

    if (level_load_toml(path, &after) != 0)
        return fail("could not reload star color count fixture");

    if (expect_int_value("star yellow count", after.star_yellow_count, 1) != 0)
        return 1;
    if (expect_int_value("star green count", after.star_green_count, 2) != 0)
        return 1;
    if (expect_int_value("star red count", after.star_red_count, 3) != 0)
        return 1;
    if (expect_float_value("star green last x", after.star_greens[1].x,
                           before.star_greens[1].x) != 0)
        return 1;
    if (expect_float_value("star red last y", after.star_reds[2].y,
                           before.star_reds[2].y) != 0)
        return 1;

    remove(path);
    return 0;
}

static int missing_physics_uses_engine_defaults(void)
{
    const char *path = TEST_OUT "test_no_physics.toml";
    FILE *fp = fopen(path, "w");
    LevelDef def;

    if (!fp) return fail("could not write no-physics fixture");
    fprintf(fp, "name = \"No Physics\"\n");
    fprintf(fp, "screen_count = 1\n");
    fclose(fp);

    if (level_load_toml(path, &def) != 0)
        return fail("could not load no-physics fixture");

    if (def.physics.walk_max_speed != -1.0f)
        return fail("missing physics walk_max_speed should default to -1");
    if (def.physics.run_max_speed != -1.0f)
        return fail("missing physics run_max_speed should default to -1");
    if (def.physics.cam_lookahead_max != -1.0f)
        return fail("missing physics cam_lookahead_max should default to -1");

    remove(path);
    return 0;
}

/*
 * A Last Star the file puts at (0, 0) stays there through a load and a save,
 * and a level without one gets the default position.  (0, 0) used to mean
 * "not placed", so a star authored there jumped to the default.
 */
static int last_star_at_origin_stays_there(void)
{
    const char *path = TEST_OUT "test_last_star_origin.toml";
    FILE *fp = fopen(path, "w");
    LevelDef def, again;

    if (!fp) return fail("could not write last-star fixture");
    fprintf(fp, "name = \"Origin Star\"\n");
    fprintf(fp, "screen_count = 1\n");
    fprintf(fp, "[last_star]\nx = 0\ny = 0\n");
    fclose(fp);

    if (level_load_toml(path, &def) != 0)
        return fail("could not load last-star fixture");
    if (def.last_star.x != 0.0f || def.last_star.y != 0.0f)
        return fail("a last star authored at (0, 0) should stay there");
    if (level_save_toml(&def, path) != 0 || level_load_toml(path, &again) != 0)
        return fail("could not round-trip last-star fixture");
    if (again.last_star.x != 0.0f || again.last_star.y != 0.0f)
        return fail("a last star at (0, 0) should survive a save");

    fp = fopen(path, "w");
    if (!fp) return fail("could not rewrite last-star fixture");
    fprintf(fp, "name = \"No Star\"\n");
    fprintf(fp, "screen_count = 1\n");
    fclose(fp);
    if (level_load_toml(path, &def) != 0)
        return fail("could not load star-less fixture");
    if (def.last_star.x != LEVEL_DEFAULT_LAST_STAR_X ||
        def.last_star.y != LEVEL_DEFAULT_LAST_STAR_Y)
        return fail("a level without [last_star] should get the default position");

    remove(path);
    return 0;
}

/* The problems level_load_toml_explained reported, first one kept. */
typedef struct {
    int count;
    int first_line;
    char first[256];
} LoadProblemLog;

static void log_load_problem(void *context, const char *message, int line)
{
    LoadProblemLog *log = context;
    if (log->count++ == 0) {
        log->first_line = line;
        snprintf(log->first, sizeof(log->first), "%s", message);
    }
}

/*
 * A schema error names the value and the line it is on (looked up by
 * following the message's TOML path through the parsed tree), and a load
 * that succeeds reports nothing.
 */
/*
 * A level file is read once, with a size limit, and the same bytes are
 * hashed and parsed: an oversized file is refused before any of it is
 * parsed, the fingerprint a load reports is the file's own, and bytes
 * already in memory load exactly as the file does.
 */
static int level_file_is_read_once_and_bounded(void)
{
    const char *path = TEST_OUT "test_level_too_large.toml";
    const char *shipped = "levels/00_sandbox_01.toml";
    static LevelDef from_file, from_text;
    LoadProblemLog log = {0};
    SerializerFileFingerprint parsed, on_disk;
    char *text = NULL;
    size_t size = 0;
    int too_large = 0;

    /* Valid TOML all the way through: only the size is wrong. */
    FILE *file = fopen(path, "wb");
    if (!file) return fail("cannot write oversized fixture");
    fputs("format_version = 1\nscreen_count = 1\n", file);
    for (size_t written = 0; written < LEVEL_TEXT_MAX; written += 63)
        /* 63 bytes a line */ fputs("# padding padding padding padding padding padding padding 63b.\n", file);
    if (fclose(file) != 0) return fail("cannot close oversized fixture");

    if (level_load_toml_explained(path, &from_file, log_load_problem, &log) == 0)
        return fail("a level larger than LEVEL_TEXT_MAX should be refused");
    if (log.count != 1 || !strstr(log.first, "larger than"))
        return fail("the oversized-file reason should say so");
    if (level_load_toml_file(path, &from_file, NULL, NULL, &parsed) == 0 || parsed.valid)
        return fail("an unread file must not report a fingerprint");
    if (serializer_read_bytes(path, LEVEL_TEXT_MAX, &text, &size, &too_large) !=
            SERIALIZER_PATH_ERROR || text != NULL || !too_large)
        return fail("serializer_read_bytes should report too_large");
    remove(path);
    if (serializer_read_bytes(path, LEVEL_TEXT_MAX, &text, &size, &too_large) !=
            SERIALIZER_PATH_MISSING || too_large)
        return fail("a missing file is missing, not too large");

    /* The fingerprint of a load is the fingerprint of the file. */
    if (level_load_toml_file(shipped, &from_file, NULL, NULL, &parsed) != 0 ||
        serializer_fingerprint_utf8(shipped, &on_disk) != 1 ||
        !serializer_fingerprint_equal(&parsed, &on_disk))
        return fail("a load should report the fingerprint of the bytes it parsed");

    /* The same bytes from memory give the same level. */
    if (serializer_read_bytes(shipped, LEVEL_TEXT_MAX, &text, &size, NULL) !=
            SERIALIZER_PATH_EXISTING)
        return fail("cannot read the shipped level into memory");
    int loaded = level_load_toml_text(text, size, "memory", &from_text, NULL, NULL);
    free(text);
    if (loaded != 0 || !level_defs_equal(&from_file, &from_text))
        return fail("a level loaded from memory should equal the file's");
    return 0;
}

/* Every message of one load, joined, with the count. */
typedef struct {
    int count;
    char all[1024];
} LoadMessageLog;

static void log_every_message(void *context, const char *message, int line)
{
    LoadMessageLog *log = context;
    char entry[300];
    log->count++;
    snprintf(entry, sizeof(entry), "%d: %s\n", line, message);
    strncat(log->all, entry, sizeof(log->all) - strlen(log->all) - 1);
}

/*
 * A file without format_version loads leniently, and says what it skipped:
 * a misspelt table, an unknown key inside a table and a value of the wrong
 * type each give a "warning:" with the line. A file that states its
 * version has nothing to warn about (the same mistakes are errors there).
 */
static int legacy_file_warns_about_ignored_values(void)
{
    const char *path = TEST_OUT "test_legacy_warnings.toml";
    static LevelDef def;
    LoadMessageLog log = {0};
    FILE *file = fopen(path, "wb");
    if (!file) return fail("cannot write legacy warning fixture");
    fputs("name = \"Hand written\"\n"        /* 1 */
          "screen_count = 1\n"                /* 2 */
          "music_volume = \"loud\"\n"         /* 3: wrong type */
          "\n"
          "[[plataforms]]\n"                  /* 5: misspelt table */
          "x = 100\n"
          "\n"
          "[[coins]]\n"                       /* 8 */
          "x = 100\n"
          "y = 100\n"
          "colour = \"gold\"\n", file);       /* 11: unknown key */
    if (fclose(file) != 0) return fail("cannot close legacy warning fixture");

    if (level_load_toml_explained(path, &def, log_every_message, &log) != 0)
        return fail("a legacy file with ignored values should still load");
    if (def.coin_count != 1 || def.platform_count != 0)
        return fail("the legacy file should load what it could read");
    if (log.count != 3 ||
        !strstr(log.all, "3: warning: root.music_volume has type string") ||
        !strstr(log.all, "warning: root has unknown key 'plataforms'") ||
        !strstr(log.all, "warning: root.coins[0] has unknown key 'colour'")) {
        fprintf(stderr, "level_serializer_test: legacy warnings were:\n%s", log.all);
        return fail("each ignored value should be reported");
    }
    remove(path);

    memset(&log, 0, sizeof(log));
    if (level_load_toml_explained("levels/00_sandbox_01.toml", &def,
                                  log_every_message, &log) != 0 || log.count != 0)
        return fail("a versioned level should load without warnings");
    return 0;
}

static int explained_load_gives_schema_lines(void)
{
    const char *path = TEST_OUT "test_explained_schema.toml";
    LevelDef def;
    LoadProblemLog log = {0};
    FILE *file = fopen(path, "wb");

    if (!file) return fail("cannot write explained-load fixture");
    fputs("format_version = 1\n"
          "name = \"Schema\"\n"
          "\n"
          "[[coins]]\n"
          "x = 10.0\n"
          "y = 10.0\n"
          "\n"
          "[[coins]]\n"
          "x = \"left\"\n"
          "y = 10.0\n", file);
    if (fclose(file) != 0) return fail("cannot close explained-load fixture");

    level_def_init_defaults(&def);
    if (level_load_toml_explained(path, &def, log_load_problem, &log) == 0)
        return fail("schema fixture loaded");
    if (expect_int_value("schema problems", log.count, 1) != 0 ||
        expect_int_value("schema line", log.first_line, 9) != 0 ||
        expect_int_value("schema names the value",
                         strncmp(log.first, "root.coins[1].x has type string", 31), 0) != 0)
        return 1;

    memset(&log, 0, sizeof(log));
    if (level_load_toml_explained("levels/00_sandbox_01.toml", &def,
                                  log_load_problem, &log) != 0 ||
        expect_int_value("valid load problems", log.count, 0) != 0)
        return fail("valid level reported problems");
    (void)remove(path);
    return 0;
}

/*
 * Each string field is checked against the array it is copied into: a
 * layer path against LevelLayer.path (64 bytes) and last_star.next_phase
 * against LevelDef.next_phase (256 bytes).  One character more than fits
 * is a schema error naming that field's own limit.
 */
static int expect_string_too_long(const char *table, const char *key,
                                  size_t capacity, const char *expected)
{
    const char *path = TEST_OUT "test_string_capacity.toml";
    LevelDef def;
    LoadProblemLog log = {0};
    FILE *file = fopen(path, "wb");

    if (!file) return fail("cannot write string-capacity fixture");
    fprintf(file, "format_version = 1\n%s\n%s = \"", table, key);
    for (size_t i = 0; i < capacity; i++) fputc('x', file);
    fputs("\"\n", file);
    if (fclose(file) != 0) return fail("cannot close string-capacity fixture");

    level_def_init_defaults(&def);
    int loaded = level_load_toml_explained(path, &def, log_load_problem, &log) == 0;
    (void)remove(path);
    if (loaded) return fail("an over-long string field loaded");
    if (!strstr(log.first, expected)) {
        fprintf(stderr, "FAIL: expected '%s' in '%s'\n", expected, log.first);
        return 1;
    }
    return 0;
}

static int string_fields_use_their_own_capacity(void)
{
    if (expect_string_too_long("[[background_layers]]", "path",
                               sizeof(((LevelDef *)0)->background_layers[0].path),
                               "background_layers[0].path exceeds its 63-byte storage"))
        return 1;
    if (expect_string_too_long("[last_star]", "next_phase",
                               sizeof(((LevelDef *)0)->next_phase),
                               "last_star.next_phase exceeds its 255-byte storage"))
        return 1;
    return 0;
}

static int write_format_version_fixture(const char *path, const char *version)
{
    FILE *fp = fopen(path, "w");
    if (!fp) return -1;

    if (version) fprintf(fp, "format_version = %s\n", version);
    fprintf(fp, "name = \"Format Version Fixture\"\n");
    fprintf(fp, "screen_count = 1\n");
    if (fclose(fp) != 0) return -1;
    return 0;
}

/* What serializer_legacy_warnings reported, for the direct calls below. */
typedef struct {
    int count;
    char all[1024];
} WarningLog;

static void log_warning(void *context, const char *message)
{
    WarningLog *log = context;
    size_t used = strlen(log->all);

    log->count++;
    snprintf(log->all + used, sizeof(log->all) - used, "%s\n", message);
}

/*
 * The rest of what a file without format_version can lose, asked of
 * serializer_legacy_warnings directly: some of these files do not load at
 * all (a level needs its [last_star] to be a table), and the warnings are
 * about what the lenient reader skipped, not about whether the level is
 * playable.
 */
static int legacy_warnings_name_every_skipped_shape(void)
{
    const char *text =
        "physics = 3\n"                      /* a table was expected  */
        "coins = 5\n"                        /* an array was expected */
        "platforms = [1, {x = 10}]\n"        /* one item is no table  */
        /* These two fail the load instead (validate_legacy), so saying
         * "it is ignored" about them would be untrue: no warning. */
        "floor_gaps = [16, \"wide\"]\n"
        "checkpoints = [3]\n"
        "[last_star]\n"
        "x = \"left\"\n"                       /* a key of a single table */
        "[[bouncepads_medium]]\n"
        "pad_type = \"WOD\"\n";                /* not a pad type        */
    toml_result_t parsed = toml_parse(text, (int)strlen(text));
    WarningLog log = {0};
    int count;

    if (!parsed.ok) {
        toml_free(parsed);
        return fail("legacy shape fixture did not parse");
    }
    count = serializer_legacy_warnings(parsed.toptab, log_warning, &log);
    toml_free(parsed);
    if (count != 5 || log.count != 5 ||
        !strstr(log.all, "root.physics has type integer, expected table; it is ignored") ||
        !strstr(log.all, "root.coins has type integer, expected array; it is ignored") ||
        !strstr(log.all, "root.platforms[0] has type integer, expected table; it is ignored") ||
        !strstr(log.all, "root.last_star.x has type string and is ignored") ||
        !strstr(log.all, "root.bouncepads_medium[0].pad_type has unknown value 'WOD'; "
                         "WOOD is used instead")) {
        fprintf(stderr, "level_serializer_test: legacy shape warnings were:\n%s", log.all);
        return fail("each skipped shape should be reported");
    }

    /* A file that states its version is checked strictly instead. */
    parsed = toml_parse("format_version = 1\n", 19);
    memset(&log, 0, sizeof(log));
    count = parsed.ok ? serializer_legacy_warnings(parsed.toptab, log_warning, &log) : -1;
    toml_free(parsed);
    if (count != 0 || log.count != 0)
        return fail("a versioned file has nothing to warn about");
    return 0;
}

/*
 * serializer_dump_schema prints the table that tests/schema_parity_test.py
 * compares the Python validator with.  The lines checked here are one of
 * each kind, so a row that stops being printed fails in C as well, without
 * needing Python.
 */
static int schema_dump_lists_every_kind_of_row(void)
{
    const char *path = TEST_OUT "test_schema_dump.txt";
    static char text[32768];
    size_t length;
    FILE *file = fopen(path, "wb");

    if (!file) return fail("cannot create the schema dump");
    serializer_dump_schema(NULL);            /* tolerated: prints nothing */
    serializer_dump_schema(file);
    if (fclose(file) != 0) return fail("cannot close the schema dump");
    file = fopen(path, "rb");
    if (!file) return fail("cannot reopen the schema dump");
    length = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    remove(path);
    text[length] = '\0';

    {
        char name_line[64], gaps_line[64], checkpoints_line[64];
        const char *wanted[] = {
            "value format_version integer\n",
            name_line,
            "value music_volume integer\n",
            "value player_start_x number\n",
            gaps_line,
            "table physics\n",
            "field physics cam_lookahead_vx_factor number\n",
            "table last_star\n",
            checkpoints_line,
            "field checkpoints x number required\n",
            "field rails layout enum values=RECT,HORIZ\n",
        };
        snprintf(name_line, sizeof(name_line), "value name string capacity=%zu\n",
                 sizeof(((LevelDef *)0)->name));
        snprintf(gaps_line, sizeof(gaps_line), "integers floor_gaps max=%d\n", MAX_FLOOR_GAPS);
        snprintf(checkpoints_line, sizeof(checkpoints_line), "tables checkpoints max=%d\n",
                 MAX_CHECKPOINTS);
        for (size_t i = 0; i < sizeof(wanted) / sizeof(wanted[0]); i++) {
            if (!strstr(text, wanted[i])) {
                fprintf(stderr, "level_serializer_test: schema dump lacks: %s", wanted[i]);
                return fail("the schema dump should list every kind of row");
            }
        }
    }
    return 0;
}

/*
 * Every level-wide key, [physics], [last_star], floor_gaps and
 * [[checkpoints]] is a row of the schema table, written by
 * serializer_write_entry.  The file layout is part of the format, so this
 * compares the saved text of those rows byte for byte.
 */
static int level_wide_rows_keep_their_file_layout(void)
{
    const char *path = TEST_OUT "test_root_rows.toml";
    static LevelDef def;
    static char text[8192];
    size_t length;
    FILE *file;
    const char *expected_start =
        "format_version = 1\n"
        "name = \"Untitled\"\n"              /* an empty name is saved as this */
        "screen_count = 2\n"
        "player_start_x = 80.0\n";
    const char *expected_physics =
        "\n[physics]\n"
        "walk_max_speed       = 55.0\n"
        "run_max_speed        = -1.0\n";
    const char *expected_long_key = "cam_lookahead_vx_factor = 0.25\n";

    level_def_init_defaults(&def);
    def.name[0] = '\0';
    def.screen_count = 2;
    def.player_start_x = 80.0f;
    def.player_start_y = 100.0f;
    def.floor_gaps[0] = 96;
    def.floor_gaps[1] = 304;
    def.floor_gap_count = 2;
    def.checkpoints[0].x = 240.0f;
    def.checkpoints[0].y = 104.0f;
    def.checkpoint_count = 1;
    def.physics.walk_max_speed = 55.0f;
    def.physics.cam_lookahead_vx_factor = 0.25f;
    def.last_star.x = 700.0f;
    def.last_star.y = 150.0f;
    if (level_save_toml(&def, path) != 0) return fail("the level-wide fixture should save");

    file = fopen(path, "rb");
    if (!file) return fail("cannot reopen the level-wide fixture");
    length = fread(text, 1, sizeof(text) - 1, file);
    fclose(file);
    text[length] = '\0';
    if (strncmp(text, expected_start, strlen(expected_start)) != 0 ||
        strstr(text, "description") || strstr(text, "generated_by") ||
        !strstr(text, "floor_gaps = [96, 304]\n[[checkpoints]]\nx = 240.0\ny = 104.0\n\n") ||
        !strstr(text, expected_physics) || !strstr(text, expected_long_key) ||
        !strstr(text, "[last_star]\nx = 700.0\ny = 150.0\n\n") ||
        strstr(text, "next_phase")) {
        fprintf(stderr, "level_serializer_test: saved level-wide rows were:\n%s", text);
        return fail("level-wide rows should keep their file layout");
    }

    {
        static LevelDef loaded;
        if (level_load_toml(path, &loaded) != 0) return fail("the level-wide fixture should load");
        if (strcmp(loaded.name, "Untitled") != 0 ||
            expect_int_value("round-trip floor gap", loaded.floor_gaps[1], 304) != 0 ||
            expect_float_value("round-trip physics", loaded.physics.cam_lookahead_vx_factor,
                               0.25f) != 0 ||
            expect_float_value("round-trip checkpoint", loaded.checkpoints[0].y, 104.0f) != 0 ||
            expect_float_value("round-trip last star", loaded.last_star.x, 700.0f) != 0)
            return fail("level-wide rows should round-trip");
    }
    remove(path);
    return 0;
}

/*
 * A save refuses a level the game would refuse, before any file is made,
 * and a destination whose temporary sibling name cannot be built.
 */
static int saves_refuse_invalid_levels_and_paths(void)
{
    const char *path = TEST_OUT "test_refused_save.toml";
    static LevelDef def;
    static char long_path[SERIALIZER_IO_PATH_MAX + 64];
    char temp[SERIALIZER_IO_PATH_MAX];
    FILE *probe;

    remove(path);
    level_def_init_defaults(&def);
    def.floor_gaps[0] = 12;                    /* not on the 16 px floor grid */
    def.floor_gap_count = 1;
    if (level_save_toml(&def, path) != -1)
        return fail("an invalid level should not be saved");
    if (level_write_temp(&def, path, temp, sizeof(temp)) != -1)
        return fail("an invalid level should not be written to a temporary file");
    probe = fopen(path, "rb");
    if (probe) {
        fclose(probe);
        return fail("a refused save should leave no file behind");
    }

    level_def_init_defaults(&def);
    memset(long_path, 'a', sizeof(long_path) - 1);
    long_path[sizeof(long_path) - 1] = '\0';
    if (level_save_toml(&def, long_path) != -1)
        return fail("a path with no room for its temporary name should be refused");
    return 0;
}

/* Schema validation rejects a non-integer floor_gaps array before the
 * loaders run, so these cases parse TOML and call the loaders directly:
 * serializer_load_header for format_version, serializer_load_schema (the
 * one loop over the schema table) for every other key. The integer checkpoint still goes through level_load_toml;
 * its x must sit strictly after the default spawn (80). */
static int load_header_text(const char *text, LevelDef *def, int *status)
{
    toml_result_t parsed = toml_parse(text, (int)strlen(text));

    if (!parsed.ok) {
        toml_free(parsed);
        return fail("header fixture did not parse");
    }
    level_def_init_defaults(def);
    *status = serializer_load_header(parsed.toptab, def);
    toml_free(parsed);
    return 0;
}

static int load_schema_text(const char *text, LevelDef *def, int *status)
{
    toml_result_t parsed = toml_parse(text, (int)strlen(text));

    if (!parsed.ok) {
        toml_free(parsed);
        return fail("schema fixture did not parse");
    }
    level_def_init_defaults(def);
    *status = serializer_load_schema(parsed.toptab, def);
    toml_free(parsed);
    return 0;
}

static int header_and_checkpoint_rejects(void)
{
    const char *int_checkpoint = TEST_OUT "test_checkpoint_ints.toml";
    char too_many[512];
    int used = 0;
    int status = 0;
    FILE *fp;
    LevelDef def;
    toml_datum_t empty;
    memset(&empty, 0, sizeof(empty));

    if (serializer_load_header(empty, NULL) != -1)
        return fail("header load should reject a null level");
    if (serializer_load_schema(empty, NULL) != -1)
        return fail("schema load should reject a null level");

    if (load_header_text("format_version = true\n", &def, &status) != 0)
        return 1;
    if (status == 0) return fail("a boolean format_version should be rejected");

    if (load_header_text("format_version = 2\n", &def, &status) != 0)
        return 1;
    if (status == 0) return fail("an unsupported format_version should be rejected");

    if (load_header_text("format_version = 1\nname = \"Current\"\n", &def, &status) != 0)
        return 1;
    if (status != 0) return fail("the current format_version should load");
    if (expect_int_value("direct format version", def.format_version,
                         LEVEL_FORMAT_VERSION) != 0)
        return 1;

    if (load_schema_text("floor_gaps = [\"no\"]\n", &def, &status) != 0)
        return 1;
    if (status == 0) return fail("a non-numeric floor gap should be rejected");

    if (load_schema_text("floor_gaps = [12.5]\n", &def, &status) != 0)
        return 1;
    if (status != 0) return fail("a float floor gap should load");
    if (expect_int_value("float floor gap", def.floor_gaps[0], 12) != 0)
        return 1;

    used = snprintf(too_many, sizeof(too_many), "floor_gaps = [");
    for (int i = 0; i < MAX_FLOOR_GAPS + 1 && used > 0 &&
         used < (int)sizeof(too_many); i++)
        used += snprintf(too_many + used, sizeof(too_many) - (size_t)used,
                         "%s0", i ? ", " : "");
    if (used < 0 || used >= (int)sizeof(too_many) - 2)
        return fail("could not build too many floor gaps");
    too_many[used++] = ']';
    too_many[used] = '\0';
    if (load_schema_text(too_many, &def, &status) != 0) return 1;
    if (status == 0) return fail("too many floor gaps should be rejected");

    if (load_schema_text("checkpoints = 1\n", &def, &status) != 0)
        return 1;
    if (status == 0) return fail("a non-array checkpoints value should be rejected");

    if (load_schema_text("[[checkpoints]]\nx = \"no\"\ny = 104\n",
                             &def, &status) != 0)
        return 1;
    if (status == 0) return fail("a non-numeric checkpoint should be rejected");

    if (load_schema_text("[[checkpoints]]\nx = inf\ny = 104\n",
                             &def, &status) != 0)
        return 1;
    if (status == 0) return fail("a non-finite checkpoint should be rejected");

    if (load_schema_text("[[checkpoints]]\nx = 240\ny = 104\n",
                             &def, &status) != 0)
        return 1;
    if (status != 0) return fail("integer checkpoint coordinates should parse");

    if (expect_float_value("direct integer checkpoint x",
                           def.checkpoints[0].x, 240.0f) != 0)
        return 1;

    /* The rows of the schema table decide these, not code per key. */
    if (load_schema_text("[[checkpoints]]\nx = 240\n", &def, &status) != 0) return 1;
    if (status == 0) return fail("a checkpoint without y should be rejected");
    if (load_schema_text("checkpoints = [1]\n", &def, &status) != 0) return 1;
    if (status == 0) return fail("a checkpoint that is not a table should be rejected");
    if (load_schema_text("floor_gaps = [1e300]\n", &def, &status) != 0) return 1;
    if (status == 0) return fail("a floor gap outside the int range should be rejected");
    if (load_schema_text("floor_gaps = [inf]\n", &def, &status) != 0) return 1;
    if (status == 0) return fail("a non-finite floor gap should be rejected");

    /* A missing key takes its row's fallback; [last_star] keeps the
     * default position, and a missing [physics] key reads as -1. */
    {
        LevelDef defaults;
        level_def_init_defaults(&defaults);
        if (load_schema_text("[last_star]\nx = 700\n[physics]\nair_friction = 3\n",
                             &def, &status) != 0) return 1;
        if (status != 0) return fail("a partial last_star and physics should load");
        if (expect_float_value("last star x from the file", def.last_star.x, 700.0f) != 0)
            return 1;
        if (expect_float_value("last star y keeps its default", def.last_star.y,
                               defaults.last_star.y) != 0) return 1;
        if (expect_float_value("physics key from the file", def.physics.air_friction, 3.0f) != 0)
            return 1;
        if (expect_float_value("missing physics key", def.physics.run_max_speed, -1.0f) != 0)
            return 1;
        /* A missing name reads as empty, so a campaign can show the file
         * name instead (campaign_catalog.c); saving writes "Untitled". */
        if (def.name[0] != '\0')
            return fail("a missing name should read as empty");
        if (expect_int_value("missing screen_count", def.screen_count, 4) != 0) return 1;
    }
    if (load_schema_text("name = \"\"\nscreen_count = 2\nmusic_volume = 7\n"
                         "player_start_x = 90.5\n", &def, &status) != 0) return 1;
    if (status != 0) return fail("level-wide keys should load");
    if (def.name[0] != '\0') return fail("an empty name in the file should stay empty");
    if (expect_int_value("screen_count from the file", def.screen_count, 2) != 0) return 1;
    if (expect_int_value("music_volume from the file", def.music_volume, 7) != 0) return 1;
    if (expect_float_value("player_start_x from the file", def.player_start_x, 90.5f) != 0)
        return 1;

    fp = fopen(int_checkpoint, "w");
    if (!fp) return fail("could not write integer checkpoints");
    fputs("format_version = 1\nname = \"Checkpoint\"\nscreen_count = 1\n"
          "[[checkpoints]]\nx = 240\ny = 104\n", fp);
    if (fclose(fp) != 0) return fail("could not close integer checkpoints");
    if (level_load_toml(int_checkpoint, &def) != 0) {
        remove(int_checkpoint);
        return fail("integer checkpoint coordinates should load");
    }
    remove(int_checkpoint);
    if (expect_float_value("integer checkpoint x", def.checkpoints[0].x, 240.0f) != 0)
        return 1;
    return 0;
}

static int legacy_version_loads_as_current(void)
{
    const char *path = TEST_OUT "test_legacy_format_version.toml";
    LevelDef def;

    if (write_format_version_fixture(path, NULL) != 0)
        return fail("could not write legacy version fixture");
    if (level_load_toml(path, &def) != 0) {
        remove(path);
        return fail("legacy level without format_version should load");
    }
    remove(path);

    if (expect_int_value("legacy format_version", def.format_version,
                         LEVEL_FORMAT_VERSION) != 0)
        return 1;
    return 0;
}

static int explicit_version_saves_first_and_roundtrips(void)
{
    const char *path = TEST_OUT "test_explicit_format_version.toml";
    LevelDef before;
    LevelDef after;
    FILE *fp;
    char first_line[64];

    level_def_init_defaults(&before);
    strncpy(before.name, "Explicit Format Version", sizeof(before.name) - 1);
    before.screen_count = 1;

    if (level_save_toml(&before, path) != 0)
        return fail("could not save explicit version fixture");

    fp = fopen(path, "r");
    if (!fp || !fgets(first_line, sizeof(first_line), fp)) {
        if (fp) fclose(fp);
        remove(path);
        return fail("could not read saved format version");
    }
    fclose(fp);
    if (strcmp(first_line, "format_version = 1\n") != 0) {
        remove(path);
        return fail("format_version must be first saved scalar");
    }

    if (level_load_toml(path, &after) != 0) {
        remove(path);
        return fail("could not reload explicit version fixture");
    }
    remove(path);

    if (expect_int_value("explicit format_version", after.format_version,
                         LEVEL_FORMAT_VERSION) != 0)
        return 1;
    if (expect_str_value("explicit version name", after.name, before.name) != 0)
        return 1;
    return 0;
}

static int rejects_invalid_format_versions_transactionally(void)
{
    const char *versions[] = {"0", "-1", "2", "\"1\"", "1.0", "true"};
    LevelDef expected;

    level_def_init_defaults(&expected);
    strncpy(expected.name, "Destination Sentinel", sizeof(expected.name) - 1);
    expected.screen_count = 7;

    for (size_t i = 0; i < sizeof(versions) / sizeof(versions[0]); i++) {
        char path[256];
        LevelDef actual = expected;

        snprintf(path, sizeof(path), TEST_OUT "test_bad_format_version_%zu.toml", i);
        if (write_format_version_fixture(path, versions[i]) != 0)
            return fail("could not write invalid format version fixture");
        if (level_load_toml(path, &actual) == 0) {
            remove(path);
            return fail("invalid format_version should be rejected");
        }
        remove(path);
        if (!level_defs_equal(&actual, &expected))
            return fail("invalid format_version changed destination LevelDef");
    }

    return 0;
}

static int strict_v1_fixture_suite(void)
{
    static const char *const invalid_fixtures[] = {
        "bad_version.toml",
        "bad_scalar_type.toml",
        "bad_fractional_integer.toml",
        "bad_integer_overflow.toml",
        "bad_string_type.toml",
        "bad_numeric_string.toml",
        "bad_nonfinite_number.toml",
        "bad_wrong_array_container.toml",
        "bad_non_table_element.toml",
        "bad_invalid_enum.toml",
        "bad_root_unknown.toml",
        "bad_nested_unknown.toml",
        "bad_floor_gaps.toml",
        "bad_floor_gap_off_grid.toml",
        "bad_flame_off_gap.toml",
        "bad_bouncepad_launch_vy.toml",
        "bad_rail_speed.toml",
        "bad_patrol_narrow.toml",
        "bad_nested_table_type.toml",
        "bad_root_key_embedded_nul.toml",
        "bad_nested_key_embedded_nul.toml",
        "bad_enum_embedded_nul.toml",
        "bad_path_embedded_nul.toml",
        "bad_string_embedded_nul.toml",
        "bad_legacy_format_version_key_embedded_nul.toml",
        "bad_checkpoint_missing_y.toml",
        "bad_checkpoint_type.toml",
        "bad_checkpoint_unknown.toml",
        "bad_checkpoint_nonfinite.toml",
        "bad_checkpoint_bounds.toml",
        "bad_checkpoint_duplicate.toml",
        "bad_checkpoint_over_gap.toml",
        "bad_checkpoint_array.toml",
        "bad_screen_count_max_plus_one.toml",
        "bad_utf8_overlong.toml",
        "bad_utf8_surrogate.toml",
        "bad_utf8_above_max.toml",
        "bad_utf8_truncated.toml",
        "bad_utf8_stray_continuation.toml",
        "bad_utf8_legacy.toml",
    };
    const char *const fixture_dir = "tests/fixtures/serializer_v1/";
    LevelDef expected;

    if (level_load_toml("tests/fixtures/serializer_v1/valid_legacy.toml",
                        &expected) != 0) {
        return fail("valid legacy schema fixture should load");
    }
    if (expected.format_version != LEVEL_FORMAT_VERSION) {
        return fail("legacy schema fixture should receive current version");
    }

    if (level_load_toml("tests/fixtures/serializer_v1/valid_v1.toml",
                        &expected) != 0) {
        return fail("valid v1 schema fixture should load");
    }

    /* Two-, three- and four-byte characters are all fine; only malformed
     * byte sequences (the bad_utf8_* fixtures) are refused. */
    if (level_load_toml("tests/fixtures/serializer_v1/valid_utf8.toml",
                        &expected) != 0 ||
        strcmp(expected.name, "Mang\xc3\xa1 \xe2\x9c\x93 \xf0\x9f\xa5\xad") != 0) {
        return fail("valid multi-byte UTF-8 fixture should load unchanged");
    }

    if (level_load_toml("tests/fixtures/serializer_v1/valid_screen_count_max.toml",
                        &expected) != 0 ||
        expect_int_value("maximum screen count", expected.screen_count,
                         MAX_LEVEL_SCREENS) != 0 ||
        expect_float_value("maximum screen checkpoint x",
                           expected.checkpoints[0].x,
                           (float)(MAX_LEVEL_SCREENS * GAME_W - TILE_SIZE)) != 0) {
        return fail("valid maximum screen-count fixture should load");
    }

    level_def_init_defaults(&expected);
    strncpy(expected.name, "transaction sentinel", sizeof(expected.name) - 1);
    expected.screen_count = 7;
    expected.player_start_x = 33.5f;

    for (size_t i = 0; i < sizeof(invalid_fixtures) / sizeof(invalid_fixtures[0]); i++) {
        char path[160];
        LevelDef actual = expected;

        snprintf(path, sizeof(path), "%s%s", fixture_dir, invalid_fixtures[i]);
        if (level_load_toml(path, &actual) == 0) {
            fprintf(stderr, "level_serializer_test: accepted invalid fixture %s\n",
                    invalid_fixtures[i]);
            return 1;
        }
        if (!level_defs_equal(&actual, &expected)) {
            fprintf(stderr,
                    "level_serializer_test: invalid fixture changed LevelDef %s\n",
                    invalid_fixtures[i]);
            return 1;
        }
    }

    return 0;
}

static int rejects_oversized_arrays(void)
{
    const char *path = TEST_OUT "test_too_many_coins.toml";
    LevelDef def;

    if (write_too_many_coins_fixture(path) != 0)
        return fail("could not write oversized fixture");

    if (level_load_toml(path, &def) == 0)
        return fail("oversized coins array should fail");

    /* The limit itself is allowed: exactly MAX_COINS coins load (mutation
     * testing found `>` against the limit unchecked: `>=` passed too). */
    if (write_coins_fixture(path, MAX_COINS) != 0)
        return fail("could not write full coins fixture");
    if (level_load_toml(path, &def) != 0 || def.coin_count != MAX_COINS) {
        remove(path);
        return fail("exactly MAX_COINS coins should load");
    }
    remove(path);
    return 0;
}

static int rejects_oversized_checkpoints_transactionally(void)
{
    const char *path = TEST_OUT "test_too_many_checkpoints.toml";
    LevelDef expected;
    LevelDef actual;

    level_def_init_defaults(&expected);
    strncpy(expected.name, "checkpoint sentinel", sizeof(expected.name) - 1);
    expected.screen_count = 7;
    actual = expected;
    if (write_too_many_checkpoints_fixture(path) != 0)
        return fail("could not write oversized checkpoint fixture");
    if (level_load_toml(path, &actual) == 0) {
        remove(path);
        return fail("oversized checkpoints array should fail");
    }
    remove(path);
    if (!level_defs_equal(&actual, &expected))
        return fail("oversized checkpoints changed destination LevelDef");
    return 0;
}

static int rejects_bad_runtime_links(void)
{
    const char *path = TEST_OUT "test_bad_rail_link.toml";
    LevelDef def;

    if (write_bad_rail_link_fixture(path) != 0)
        return fail("could not write bad rail link fixture");

    if (level_load_toml(path, &def) == 0)
        return fail("bad rail link should fail");

    remove(path);
    return 0;
}

static int write_unsafe_path_fixture(const char *path, const char *body)
{
    FILE *fp = fopen(path, "w");
    if (!fp) return fail("could not write unsafe path fixture");
    fputs("name = \"Unsafe Path\"\n", fp);
    fputs("screen_count = 1\n", fp);
    fputs(body, fp);
    fclose(fp);
    return 0;
}

static int expect_unsafe_toml_rejected(const char *path, const char *body)
{
    LevelDef def;
    if (write_unsafe_path_fixture(path, body) != 0) return 1;
    if (level_load_toml(path, &def) == 0) {
        remove(path);
        return fail("unsafe TOML path should fail");
    }
    remove(path);
    return 0;
}

/*
 * Levels saved while the shipped loops were WAV files still play them: the
 * three old names load as the QOA files, and another .wav path is kept.
 */
static int legacy_wav_music_loads_as_qoa(void)
{
    static const struct { const char *saved, *loaded; } cases[] = {
        {"assets/sounds/levels/water.wav", "assets/sounds/levels/water.qoa"},
        {"assets/sounds/levels/lava.wav", "assets/sounds/levels/lava.qoa"},
        {"assets/sounds/levels/winds.wav", "assets/sounds/levels/winds.qoa"},
        {"assets/sounds/levels/my_song.wav", "assets/sounds/levels/my_song.wav"},
    };
    const char *path = TEST_OUT "test_legacy_music.toml";
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char body[128];
        LevelDef def;
        snprintf(body, sizeof(body), "music_path = \"%s\"\n", cases[i].saved);
        if (write_unsafe_path_fixture(path, body) != 0) return 1;
        int loaded = level_load_toml(path, &def);
        remove(path);
        if (loaded != 0) return fail("legacy music path should load");
        if (strcmp(def.music_path, cases[i].loaded) != 0) {
            fprintf(stderr, "level_serializer_test: %s loaded as %s, expected %s\n",
                    cases[i].saved, def.music_path, cases[i].loaded);
            return 1;
        }
    }
    return 0;
}

static int rejects_unsafe_toml_paths(void)
{
    if (expect_unsafe_toml_rejected(TEST_OUT "test_unsafe_music.toml",
                                    "music_path = \"../assets/sounds/levels/water.wav\"\n") != 0)
        return 1;
    if (expect_unsafe_toml_rejected(TEST_OUT "test_unsafe_floor.toml",
                                    "floor_tile_path = \"/tmp/grass.png\"\n") != 0)
        return 1;
    if (expect_unsafe_toml_rejected(TEST_OUT "test_unsafe_layer.toml",
                                    "[[background_layers]]\npath = \"assets/../secret.png\"\nspeed = 0.25\n") != 0)
        return 1;
    if (expect_unsafe_toml_rejected(TEST_OUT "test_unsafe_platform.toml",
                                    "[[platforms]]\nx = 64\ntile_height = 1\ntile_width = 1\ntile_path = \"../secret.png\"\n") != 0)
        return 1;
    if (expect_unsafe_toml_rejected(TEST_OUT "test_unsafe_phase.toml",
                                    "[last_star]\nx = 100\ny = 100\nnext_phase = \"../levels/evil.toml\"\n") != 0)
        return 1;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Audit round 4: files without format_version, guards, physics caps   */
/* ------------------------------------------------------------------ */

/* Load text as a level with every message of the load joined in log. */
static int load_text_logged(const char *text, LevelDef *def, LoadMessageLog *log)
{
    memset(log, 0, sizeof(*log));
    return level_load_toml_text(text, strlen(text), "audit4", def, log_every_message, log);
}

/* 1 when log holds no byte a terminal would act on (ESC, BEL, ...). */
static int log_has_control_bytes(const LoadMessageLog *log)
{
    for (const char *p = log->all; *p; p++) {
        unsigned char byte = (unsigned char)*p;
        if ((byte < 0x20 && byte != '\n') || byte == 0x7f) return 1;
    }
    return 0;
}

/*
 * coins = [1, {x = 100, y = 100}, "x"] in a file without format_version:
 * the warnings said the two non-table items "are ignored", but they were
 * counted and loaded as coins at 0,0. They are skipped now, and the one
 * real coin is the first.
 */
static int legacy_non_table_items_are_really_ignored(void)
{
    static LevelDef def;
    LoadMessageLog log;
    int status = 0;

    if (load_text_logged("screen_count = 1\n"
                         "coins = [1, {x = 100, y = 120}, \"x\"]\n", &def, &log) != 0) {
        fprintf(stderr, "level_serializer_test: messages were:\n%s", log.all);
        return fail("a legacy array with non-table items should load");
    }
    if (expect_int_value("tables counted", def.coin_count, 1) != 0 ||
        expect_float_value("first coin is the table", def.coins[0].x, 100.0f) != 0 ||
        expect_float_value("first coin y", def.coins[0].y, 120.0f) != 0)
        return 1;
    if (log.count != 2 ||
        !strstr(log.all, "warning: root.coins[0] has type integer, expected table; it is ignored") ||
        !strstr(log.all, "warning: root.coins[2] has type string, expected table; it is ignored")) {
        fprintf(stderr, "level_serializer_test: messages were:\n%s", log.all);
        return fail("each skipped item should be reported");
    }
    /* serializer_load_schema on its own skips them too. */
    if (load_schema_text("coins = [7, {x = 5, y = 6}]\n", &def, &status) != 0) return 1;
    if (status != 0 || expect_int_value("schema loader count", def.coin_count, 1) != 0 ||
        expect_float_value("schema loader coin", def.coins[0].x, 5.0f) != 0)
        return fail("serializer_load_schema should skip non-table items");
    return 0;
}

/*
 * pad_type = "WOD" in a [[bouncepads_medium]] of a file without
 * format_version became BOUNCEPAD_GREEN, the first value of the enum, with
 * no word. It is the row's own default now (WOOD for a medium pad), and a
 * warning names the value.
 */
static int legacy_unknown_enum_uses_the_default(void)
{
    static LevelDef def;
    LoadMessageLog log;

    if (load_text_logged("screen_count = 1\n"
                         "[[bouncepads_medium]]\n"            /* line 2 */
                         "x = 100\n"
                         "launch_vy = -400\n"
                         "pad_type = \"WOD\"\n"               /* line 5 */
                         "[[axe_traps]]\n"
                         "pillar_x = 200\n"
                         "y = 100\n"
                         "mode = \"SPN\"\n", &def, &log) != 0) {
        fprintf(stderr, "level_serializer_test: messages were:\n%s", log.all);
        return fail("a legacy level with a misspelt enum should load");
    }
    if (expect_int_value("medium pad keeps its default type",
                         (int)def.bouncepads_medium[0].pad_type, (int)BOUNCEPAD_WOOD) != 0 ||
        expect_int_value("axe keeps its default mode",
                         (int)def.axe_traps[0].mode, (int)AXE_MODE_PENDULUM) != 0)
        return 1;
    if (log.count != 2 ||
        !strstr(log.all, "5: warning: root.bouncepads_medium[0].pad_type has unknown value "
                         "'WOD'; WOOD is used instead") ||
        !strstr(log.all, "root.axe_traps[0].mode has unknown value 'SPN'; PENDULUM is used")) {
        fprintf(stderr, "level_serializer_test: messages were:\n%s", log.all);
        return fail("an unknown enum value should be reported");
    }
    return 0;
}

/*
 * The legacy warnings were only given when the level loaded. A file that
 * fails, at the schema check or at the runtime rules, now lists them too,
 * after the error: a misspelt key is often the reason a load fails.
 */
static int legacy_warnings_come_with_a_failed_load(void)
{
    static LevelDef def;
    LoadMessageLog log;
    const char *first_newline;

    /* Fails the runtime rules: music_volume is at most 128. */
    if (load_text_logged("screen_count = 1\n"
                         "music_volume = 500\n"
                         "colour = \"red\"\n", &def, &log) == 0)
        return fail("a level with music_volume 500 should not load");
    first_newline = strchr(log.all, '\n');
    if (log.count != 2 || !strstr(log.all, "music_volume") ||
        !strstr(log.all, "warning: root has unknown key 'colour'; it is ignored") ||
        !first_newline || strstr(log.all, "warning") < first_newline) {
        fprintf(stderr, "level_serializer_test: messages were:\n%s", log.all);
        return fail("a failed load should list the error, then the legacy warnings");
    }

    /* Fails the schema check: a floor gap that is not a number. */
    if (load_text_logged("screen_count = 1\n"
                         "floor_gaps = [\"wide\"]\n"
                         "colour = \"red\"\n", &def, &log) == 0)
        return fail("a non-number floor gap should not load");
    if (log.count != 2 ||
        !strstr(log.all, "2: root.floor_gaps[0] has type string, expected integer") ||
        !strstr(log.all, "warning: root has unknown key 'colour'")) {
        fprintf(stderr, "level_serializer_test: messages were:\n%s", log.all);
        return fail("a schema failure should list the legacy warnings too");
    }
    return 0;
}

/*
 * A load that cannot get memory for its staging copy says so and leaves
 * the caller's LevelDef exactly as it was.
 */
static int load_without_memory_leaves_the_level_alone(void)
{
    static LevelDef def;
    LoadMessageLog log;

    level_def_init_defaults(&def);
    snprintf(def.name, sizeof(def.name), "%s", "kept");
    serializer_test_set_failure(SERIALIZER_TEST_FAILURE_LOAD_MEMORY);
    int loaded = load_text_logged("name = \"replaced\"\nscreen_count = 1\n", &def, &log);
    serializer_test_set_failure(SERIALIZER_TEST_FAILURE_NONE);
    if (loaded == 0) return fail("a load without memory should fail");
    if (log.count != 1 || !strstr(log.all, "out of memory") || strcmp(def.name, "kept") != 0) {
        fprintf(stderr, "level_serializer_test: messages were:\n%s", log.all);
        return fail("a load without memory should report it and keep the caller's level");
    }
    return 0;
}

/*
 * What a file without format_version cannot skip fails its load. Those
 * failures reached the editor as "cannot read the level's settings and
 * tables" on line 0, or named the bare key ("tile_height is outside C int
 * range"). Each now names the full TOML path and its line.
 */
static int expect_legacy_error(const char *text, const char *message, int line)
{
    static LevelDef def;
    LoadMessageLog log;
    char expected[256];

    if (load_text_logged(text, &def, &log) == 0) {
        fprintf(stderr, "level_serializer_test: loaded, expected '%s'\n", message);
        return 1;
    }
    snprintf(expected, sizeof(expected), "%d: %s", line, message);
    if (strncmp(log.all, expected, strlen(expected)) != 0) {
        fprintf(stderr, "level_serializer_test: expected '%s' first; messages were:\n%s",
                expected, log.all);
        return 1;
    }
    return 0;
}

static int legacy_errors_name_path_and_line(void)
{
    char too_many[1024];
    int used = snprintf(too_many, sizeof(too_many), "screen_count = 4\nfloor_gaps = [");

    for (int i = 0; i <= MAX_FLOOR_GAPS && used > 0 && (size_t)used < sizeof(too_many); i++)
        used += snprintf(too_many + used, sizeof(too_many) - (size_t)used, "%s%d",
                         i ? ", " : "", 64 + i * 64);
    if (used <= 0 || (size_t)used + 3 >= sizeof(too_many)) return fail("fixture too long");
    snprintf(too_many + used, sizeof(too_many) - (size_t)used, "]\n");

    if (expect_legacy_error(too_many, "root.floor_gaps has 17 items (max 16)", 2)) return 1;
    if (expect_legacy_error("screen_count = 1\n"
                            "floor_gaps = [16, \"wide\"]\n",
                            "root.floor_gaps[1] has type string, expected integer", 2))
        return 1;
    if (expect_legacy_error("screen_count = 1\n"
                            "[[checkpoints]]\n"
                            "y = 100\n",
                            "root.checkpoints[0] missing required key 'x'", 2))
        return 1;
    if (expect_legacy_error("screen_count = 1\n"
                            "[[checkpoints]]\n"
                            "x = 100\n"
                            "y = 100\n"
                            "[[checkpoints]]\n"
                            "x = \"left\"\n"
                            "y = 100\n",
                            "root.checkpoints[1].x has type string, expected finite number", 6))
        return 1;
    if (expect_legacy_error("screen_count = 1\n"
                            "checkpoints = [3]\n",
                            "root.checkpoints[0] has type integer, expected table", 2))
        return 1;
    if (expect_legacy_error("screen_count = 1\n"
                            "[[platforms]]\n"
                            "x = 100\n"
                            "[[platforms]]\n"
                            "x = 200\n"
                            "tile_height = 1e20\n",
                            "root.platforms[1].tile_height is outside C int range", 6))
        return 1;
    if (expect_legacy_error("music_volume = 1e20\n",
                            "root.music_volume is outside C int range", 1))
        return 1;
    return 0;
}

/*
 * A key or a value quoted in a message is untrusted: an ESC in it would
 * reach the terminal that shows the log, or the editor's status bar, as a
 * control sequence. Every such byte is written as \xHH instead.
 */
static int messages_escape_control_bytes(void)
{
    static LevelDef def;
    LoadMessageLog log;

    /* A versioned file: unknown keys are errors, at the root and in a table. */
    if (load_text_logged("format_version = 1\n"
                         "\"\\u001b[31mred\" = 1\n", &def, &log) == 0)
        return fail("an unknown root key should not load");
    if (!strstr(log.all, "root has unknown key '\\x1b[31mred'") || log_has_control_bytes(&log)) {
        fprintf(stderr, "level_serializer_test: messages were:\n%s", log.all);
        return fail("an unknown root key should be escaped");
    }
    if (load_text_logged("format_version = 1\n"
                         "[[coins]]\n"
                         "x = 1\n"
                         "y = 1\n"
                         "\"\\u001b]0;title\\u0007\" = 2\n", &def, &log) == 0)
        return fail("an unknown table key should not load");
    if (!strstr(log.all, "root.coins[0] has unknown key '\\x1b]0;title\\x07'") ||
        log_has_control_bytes(&log)) {
        fprintf(stderr, "level_serializer_test: messages were:\n%s", log.all);
        return fail("an unknown table key should be escaped");
    }

    /* A file without format_version: the same keys are warnings, and an
     * unknown enum value is quoted as well. */
    if (load_text_logged("screen_count = 1\n"
                         "\"\\u001b[2J\" = 1\n"
                         "[[coins]]\n"
                         "x = 10\n"
                         "y = 10\n"
                         "\"back\\\\slash\\u009b\" = 2\n"
                         "[[axe_traps]]\n"
                         "pillar_x = 200\n"
                         "y = 100\n"
                         "mode = \"\\u001b[5m\"\n", &def, &log) != 0) {
        fprintf(stderr, "level_serializer_test: messages were:\n%s", log.all);
        return fail("a legacy level with odd keys should load");
    }
    if (!strstr(log.all, "root has unknown key '\\x1b[2J'") ||
        !strstr(log.all, "root.coins[0] has unknown key 'back\\\\slash\\xc2\\x9b'") ||
        !strstr(log.all, "mode has unknown value '\\x1b[5m'") ||
        log_has_control_bytes(&log)) {
        fprintf(stderr, "level_serializer_test: messages were:\n%s", log.all);
        return fail("legacy warnings should escape keys and values");
    }

    /* Malformed TOML with a quoted key containing \u001b[31m: tomlc17 embeds
     * the unescaped key in r.errmsg, so both stderr and LoadProblems must escape it. */
    {
        const char *malformed =
            "format_version = 1\n"
            "\"\\u001b[31mred\" = 1\n"
            "\"\\u001b[31mred\".sub = 2\n";
        int loaded;
#ifndef _WIN32
        const char *stderr_path = TEST_OUT "lio_serializer_stderr.txt";
        FILE *cap;
        int saved_stderr = -1;
        char stderr_buf[512] = "";
        size_t stderr_n = 0;

        if (ensure_out_dir() != 0) return 1;
        cap = fopen(stderr_path, "wb");
        if (!cap) return fail("could not open stderr capture file");
        fflush(stderr);
        saved_stderr = dup(STDERR_FILENO);
        if (saved_stderr >= 0) dup2(fileno(cap), STDERR_FILENO);
        fclose(cap);
        loaded = load_text_logged(malformed, &def, &log);
        if (saved_stderr >= 0) {
            fflush(stderr);
            dup2(saved_stderr, STDERR_FILENO);
            close(saved_stderr);
        }
        cap = fopen(stderr_path, "rb");
        if (cap) {
            stderr_n = fread(stderr_buf, 1, sizeof(stderr_buf) - 1, cap);
            stderr_buf[stderr_n] = '\0';
            fclose(cap);
        }
        remove(stderr_path);
        if (!strstr(stderr_buf, "\\x1b[31mred") || strchr(stderr_buf, '\x1b') != NULL) {
            fprintf(stderr, "level_serializer_test: stderr was:\n%s", stderr_buf);
            return fail("malformed TOML stderr output should escape control bytes");
        }
#else
        loaded = load_text_logged(malformed, &def, &log);
#endif
        if (loaded == 0)
            return fail("a malformed quoted key should not load");
        if (!strstr(log.all, "TOML syntax:") ||
            !strstr(log.all, "\\x1b[31mred") ||
            log_has_control_bytes(&log)) {
            fprintf(stderr, "level_serializer_test: messages were:\n%s", log.all);
            return fail("malformed TOML parse errors should escape control bytes");
        }
    }

    /* The helper itself: a cut never leaves half an escape behind. */
    {
        char small[6];
        serializer_message_text(small, sizeof(small), "ab\x1b", 3);
        if (strcmp(small, "ab") != 0) return fail("a cut escape should be left out whole");
        serializer_message_text(small, sizeof(small), NULL, 4);
        if (small[0] != '\0') return fail("no text should give an empty string");
    }
    return 0;
}

/*
 * Every row of the schema table but format_version (written by hand, first)
 * is written by a save exactly once, and the save writes nothing that is
 * not a row. A row added to the table and to neither order list would load
 * and then vanish on the next save.
 */
static int save_order_covers_every_schema_row(void)
{
    size_t rows = serializer_schema_row_count();
    size_t entries = serializer_save_order_count();

    if (rows < 40 || entries + 1 != rows) {
        fprintf(stderr, "level_serializer_test: %zu schema rows, %zu saved entries\n",
                rows, entries);
        return fail("the save order should have one entry per schema row but format_version");
    }
    for (size_t r = 0; r < rows; r++) {
        const char *name = serializer_schema_row_name(r);
        int seen = 0;

        if (!name) return fail("a schema row has no name");
        for (size_t e = 0; e < entries; e++)
            if (strcmp(serializer_save_order_name(e), name) == 0) seen++;
        if (seen != (strcmp(name, "format_version") == 0 ? 0 : 1)) {
            fprintf(stderr, "level_serializer_test: '%s' is saved %d times\n", name, seen);
            return fail("every schema row should be saved exactly once");
        }
    }
    for (size_t e = 0; e < entries; e++) {
        const char *name = serializer_save_order_name(e);
        int found = 0;
        for (size_t r = 0; r < rows && !found; r++)
            found = strcmp(serializer_schema_row_name(r), name) == 0;
        if (!found) {
            fprintf(stderr, "level_serializer_test: '%s' is saved but is no row\n", name);
            return fail("the save order should only name schema rows");
        }
    }
    if (serializer_schema_row_name(rows) != NULL || serializer_save_order_name(entries) != NULL)
        return fail("an index past the end should give NULL");
    return 0;
}

/*
 * A [physics] override is exactly -1 (the engine's value) or a number from
 * 0 to its cap: MAX_PLAYER_SPEED (960 px/s, 16 px a step) for the two top
 * speeds and MAX_PLAYER_ACCEL for the rest. Any negative value used to
 * pass (and then meant "engine default"), and a top speed of 10000 px/s
 * moved the player 166 px a step, through any wall.
 */
static int expect_physics(const char *key, const char *value, int loads)
{
    static LevelDef def;
    LoadMessageLog log;
    char text[256];
    int loaded;

    snprintf(text, sizeof(text), "format_version = 1\nscreen_count = 1\n[physics]\n%s = %s\n",
             key, value);
    loaded = load_text_logged(text, &def, &log) == 0;
    if (loaded != loads) {
        fprintf(stderr, "level_serializer_test: physics.%s = %s %s; messages were:\n%s",
                key, value, loaded ? "loaded" : "did not load", log.all);
        return 1;
    }
    if (!loads && !strstr(log.all, "must be -1 for the engine default, or 0 to")) {
        fprintf(stderr, "level_serializer_test: physics message was:\n%s", log.all);
        return 1;
    }
    return 0;
}

static int physics_overrides_are_default_or_capped(void)
{
    if (expect_physics("walk_max_speed", "-1.0", 1) ||
        expect_physics("walk_max_speed", "0.0", 1) ||
        expect_physics("walk_max_speed", "960.0", 1) ||
        expect_physics("run_max_speed", "960.5", 0) ||
        expect_physics("run_max_speed", "10000.0", 0) ||
        expect_physics("walk_max_speed", "-5.0", 0) ||
        expect_physics("walk_max_speed", "-0.5", 0) ||
        expect_physics("air_friction", "10000.0", 1) ||
        expect_physics("air_friction", "10001.0", 0) ||
        expect_physics("ground_counter_accel", "-2.0", 0) ||
        expect_physics("cam_lookahead_vx_factor", "-0.2", 0) ||
        expect_physics("cam_lookahead_max", "50.0", 1))
        return fail("physics overrides should be -1 or within 0..cap");
    if (expect_float_value("speed cap", (float)MAX_PLAYER_SPEED,
                           (float)(FLOOR_PIECE_W * TARGET_FPS)) != 0)
        return 1;
    return 0;
}

int parser_boundary_test(void);

static int metadata_roundtrip_and_limits(void)
{
    const char *path=TEST_OUT "test_long_metadata.toml";
    LevelDef before, after;
    level_def_init_defaults(&before);
    before.screen_count=1;
    memset(before.description,'x',sizeof(before.description)-1);
    before.description[sizeof(before.description)-1]='\0';
    if (level_save_toml(&before,path) || level_load_toml(path,&after) ||
        strcmp(before.description,after.description)) { remove(path); return 1; }
    FILE *fp=fopen(path,"wb");
    if (!fp) return 1;
    fputs("description=\"",fp);
    for (size_t i=0;i<sizeof(before.description);i++) fputc('x',fp);
    fputs("\"\n",fp); fclose(fp);
    int failed=level_load_toml(path,&after)==0 || strcmp(before.description,after.description);
    remove(path);
    return failed;
}

static int unsafe_numeric_cases(void)
{
    const char *numeric_cases[] = {
        "music_volume = nan\n", "music_volume = 1e30\n",
        "music_volume = 9223372036854775807\n", "floor_gaps = [nan]\n",
        "[[spiders]]\nx = 100\npatrol_x0 = 0\npatrol_x1 = 200\nvx = inf\n",
        "description = \"\\u", "player_start_x = 1e100\n"
    };
    for (size_t i = 0; i < sizeof(numeric_cases) / sizeof(numeric_cases[0]); i++) {
        if (expect_unsafe_toml_rejected(TEST_OUT "test_unsafe_numeric.toml", numeric_cases[i])) return 1;
    }
    return 0;
}

static int sl_serializer_contracts(void)
{
    int failed = 0;
    const char *toml_src =
        "format_version = 1\n"
        "screen_count = 1\n"
        "player_start_x = -50.0\n"
        "player_start_y = 900.0\n"
        "[last_star]\n"
        "next_phase = \"levels/labs/01_collision.toml\"\n";
    toml_result_t parsed = toml_parse(toml_src, (int)strlen(toml_src));
    CHECK(parsed.ok);
    /* SL-M1: player_start.x / player_start.y and root next_phase line lookups */
    CHECK(serializer_toml_line(parsed.toptab, "player_start.x out of range") == 3);
    CHECK(serializer_toml_line(parsed.toptab, "player_start.y out of range") == 4);
    CHECK(serializer_toml_line(parsed.toptab, "next_phase must be in levels/") == 6);
    toml_free(parsed);
    parsed = (toml_result_t){0};

    /* SL-M1 end-to-end explained load on bad player_start and next_phase */
    {
        static LevelDef def;
        LoadProblemLog log = {0};
        const char *bad_start = "format_version = 1\nscreen_count = 1\nplayer_start_x = -5.0\n";
        level_def_init_defaults(&def);
        CHECK(level_load_toml_text(bad_start, strlen(bad_start), "bad_start.toml",
                                   &def, log_load_problem, &log) != 0);
        CHECK(log.count > 0 && log.first_line == 3);

        memset(&log, 0, sizeof(log));
        level_def_init_defaults(&def);
        const char *bad_next = "format_version = 1\nscreen_count = 1\n[last_star]\nnext_phase = \"levels/con.toml\"\n";
        CHECK(level_load_toml_text(bad_next, strlen(bad_next), "bad_next.toml",
                                   &def, log_load_problem, &log) != 0);
        CHECK(log.count > 0 && log.first_line == 4);
    }

    /* SL-L5: embedded NUL in legacy enum warns rather than matching prefix */
    {
        const char *legacy_nul =
            "name = \"Legacy\"\n"
            "screen_count = 1\n"
            "[[float_platforms]]\n"
            "mode = \"STATIC\\u0000garbage\"\n"
            "x = 100\ny = 100\ntile_count = 2\n";
        WarningLog wlog = {0};
        toml_result_t lp = toml_parse(legacy_nul, (int)strlen(legacy_nul));
        CHECK(lp.ok);
        int warns = serializer_legacy_warnings(lp.toptab, log_warning, &wlog);
        toml_free(lp);
        CHECK(warns == 1 && strstr(wlog.all, "has unknown value") != NULL);
    }

    /* SL-M6: saving a LevelDef with non-UTF-8 strings fails cleanly */
    {
        static LevelDef bad;
        level_def_init_defaults(&bad);
        strcpy(bad.name, "Invalid\xFFUtf8");
        CHECK(level_save_toml(&bad, TEST_OUT "sl_bad_utf8.toml") != 0);
        remove(TEST_OUT "sl_bad_utf8.toml");
    }

done:
    toml_free(parsed);
    return failed;
}

int serializer_io_edge_cases(void);  /* tests/serializer_io_test.c */

int main(int argc, char **argv)
{
    static const TestCase cases[] = {
        TEST_CASE(parser_boundary_test),
        TEST_CASE(metadata_roundtrip_and_limits),
        TEST_CASE(unsafe_numeric_cases),
        TEST_CASE(sl_serializer_contracts),
        TEST_CASE(load_all_repo_levels),
        TEST_CASE(explained_load_gives_schema_lines),
        TEST_CASE(level_file_is_read_once_and_bounded),
        TEST_CASE(legacy_file_warns_about_ignored_values),
        TEST_CASE(string_fields_use_their_own_capacity),
        TEST_CASE(roundtrip_repo_levels),
        TEST_CASE(escaped_strings_roundtrip),
        TEST_CASE(control_chars_roundtrip),
        TEST_CASE(symlinked_save_updates_target),
        TEST_CASE(half_done_replace_is_finished_or_kept),
        TEST_CASE(rich_level_roundtrip),
        TEST_CASE(independent_star_color_counts_roundtrip),
        TEST_CASE(missing_physics_uses_engine_defaults),
        TEST_CASE(last_star_at_origin_stays_there),
        TEST_CASE(legacy_version_loads_as_current),
        TEST_CASE(explicit_version_saves_first_and_roundtrips),
        TEST_CASE(rejects_invalid_format_versions_transactionally),
        TEST_CASE(header_and_checkpoint_rejects),
        TEST_CASE(legacy_warnings_name_every_skipped_shape),
        TEST_CASE(schema_dump_lists_every_kind_of_row),
        TEST_CASE(level_wide_rows_keep_their_file_layout),
        TEST_CASE(saves_refuse_invalid_levels_and_paths),
        TEST_CASE(strict_v1_fixture_suite),
        TEST_CASE(rejects_oversized_arrays),
        TEST_CASE(rejects_oversized_checkpoints_transactionally),
        TEST_CASE(rejects_bad_runtime_links),
        TEST_CASE(rejects_unsafe_toml_paths),
        TEST_CASE(legacy_wav_music_loads_as_qoa),
        TEST_CASE(legacy_non_table_items_are_really_ignored),
        TEST_CASE(legacy_unknown_enum_uses_the_default),
        TEST_CASE(legacy_warnings_come_with_a_failed_load),
        TEST_CASE(load_without_memory_leaves_the_level_alone),
        TEST_CASE(legacy_errors_name_path_and_line),
        TEST_CASE(messages_escape_control_bytes),
        TEST_CASE(save_order_covers_every_schema_row),
        TEST_CASE(physics_overrides_are_default_or_capped),
        TEST_CASE(serializer_io_edge_cases),
    };
    TestHooks hooks = { ensure_out_dir, NULL };
    return test_run_cases("level_serializer_test", cases,
                          sizeof(cases) / sizeof(cases[0]),
                          hooks, argc, argv);
}
