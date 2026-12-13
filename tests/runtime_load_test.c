#include <stdio.h>
#include <string.h>

#include "levels/level_loader.h"
#include "game.h"  /* GameState: this file reads its fields */
#include "shared/graphics.h"  /* display_open */
#include "check.h"

#define TEST_PLAYER_W 48
#define TEST_PLAYER_H 48
#define TEST_FLOOR_SINK 16.0f

static int expect_int(const char *name, int actual, int expected)
{
    if (actual != expected) {
        fprintf(stderr, "runtime_load_test: %s got %d expected %d\n",
                name, actual, expected);
        return 1;
    }
    return 0;
}

static int expect_float(const char *name, float actual, float expected)
{
    float diff = actual - expected;
    if (diff < 0.0f) diff = -diff;
    if (diff > 0.001f) {
        fprintf(stderr, "runtime_load_test: %s got %.3f expected %.3f\n",
                name, actual, expected);
        return 1;
    }
    return 0;
}

static int expect_ptr(const char *name, const void *actual, const void *expected)
{
    if (actual != expected) {
        fprintf(stderr, "runtime_load_test: %s got %p expected %p\n",
                name, actual, expected);
        return 1;
    }
    return 0;
}

static void init_test_player(GameState *gs)
{
    gs->world.player.w = TEST_PLAYER_W;
    gs->world.player.h = TEST_PLAYER_H;
}

static void fill_runtime_fixture(LevelDef *def)
{
    level_def_init_defaults(def);

    strncpy(def->name, "Runtime Fixture", sizeof(def->name) - 1);
    def->screen_count = 3;

    def->checkpoint_count = 2;
    def->checkpoints[0].x = 200.0f;
    def->checkpoints[0].y = 96.0f;
    def->checkpoints[1].x = 600.0f;
    def->checkpoints[1].y = 208.0f;

    def->floor_gap_count = 1;
    def->floor_gaps[0] = 128;

    def->rail_count = 1;
    def->rails[0].layout = RAIL_LAYOUT_HORIZ;
    def->rails[0].x = 192;
    def->rails[0].y = 96;
    def->rails[0].w = 5;
    def->rails[0].h = 0;
    def->rails[0].end_cap = 1;

    def->platform_count = 1;
    def->platforms[0].x = 96.0f;
    def->platforms[0].tile_height = 2;
    def->platforms[0].tile_width = 2;

    def->coin_count = 2;
    def->coins[0].x = 64.0f;
    def->coins[0].y = 120.0f;
    def->coins[1].x = 84.0f;
    def->coins[1].y = 130.0f;
    def->star_yellow_count = 1;
    def->star_yellows[0].x = 110.0f;
    def->star_yellows[0].y = 122.0f;
    def->star_green_count = 1;
    def->star_greens[0].x = 140.0f;
    def->star_greens[0].y = 124.0f;
    def->star_red_count = 1;
    def->star_reds[0].x = 170.0f;
    def->star_reds[0].y = 126.0f;
    def->last_star.x = 760.0f;
    def->last_star.y = 150.0f;

    def->spider_count = 1;
    def->spiders[0].x = 210.0f;
    def->spiders[0].vx = -24.0f;
    def->spiders[0].patrol_x0 = 190.0f;
    def->spiders[0].patrol_x1 = 260.0f;
    def->spiders[0].frame_index = 2;
    def->jumping_spider_count = 1;
    def->jumping_spiders[0].x = 300.0f;
    def->jumping_spiders[0].vx = 32.0f;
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
    def->spike_blocks[0].t_offset = 1.0f;
    def->spike_blocks[0].speed = 2.25f;
    def->blue_flame_count = 1;
    def->blue_flames[0].x = 128.0f;
    def->fire_flame_count = 1;
    def->fire_flames[0].x = 128.0f;   /* flames erupt from a floor gap */

    def->float_platform_count = 2;
    def->float_platforms[0].mode = FLOAT_PLATFORM_STATIC;
    def->float_platforms[0].x = 260.0f;
    def->float_platforms[0].y = 180.0f;
    def->float_platforms[0].tile_count = 4;
    def->float_platforms[1].mode = FLOAT_PLATFORM_RAIL;
    def->float_platforms[1].tile_count = 3;
    def->float_platforms[1].rail_index = 0;
    def->float_platforms[1].t_offset = 2.0f;
    def->float_platforms[1].speed = 1.5f;
    def->bridge_count = 1;
    def->bridges[0].x = 320.0f;
    def->bridges[0].y = 192.0f;
    def->bridges[0].brick_count = 3;
    def->bouncepad_small_count = 1;
    def->bouncepads_small[0].x = 360.0f;
    def->bouncepads_small[0].launch_vy = BOUNCEPAD_VY_SMALL;
    def->bouncepads_small[0].pad_type = BOUNCEPAD_GREEN;
    def->bouncepad_medium_count = 1;
    def->bouncepads_medium[0].x = 400.0f;
    def->bouncepads_medium[0].launch_vy = BOUNCEPAD_VY_MEDIUM;
    def->bouncepads_medium[0].pad_type = BOUNCEPAD_WOOD;
    def->bouncepad_high_count = 1;
    def->bouncepads_high[0].x = 440.0f;
    def->bouncepads_high[0].launch_vy = BOUNCEPAD_VY_HIGH;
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

    def->player_start_x = 48.0f;
    def->player_start_y = 176.0f;
    def->music_volume = 42;
    def->initial_hearts = 2;
    def->initial_lives = 4;
    def->score_per_life = 1500;
    def->coin_score = 125;
    def->physics.walk_max_speed = 82.0f;
    def->physics.air_friction = 0.0f;
}

static int load_applies_runtime_state(void)
{
    GameState gs = {0};
    LevelDef def;

    fill_runtime_fixture(&def);
    init_test_player(&gs);
    gs.world.score = 999;

    if (level_load(&gs, &def) != 0) return 1;

    if (expect_ptr("current level", gs.world.runtime.current_level, &def) != 0)
        return 1;
    if (expect_int("world width", gs.world.runtime.world_w, 3 * GAME_W) != 0)
        return 1;
    if (expect_float("initial respawn x", gs.world.respawn_x, def.player_start_x) != 0)
        return 1;
    if (expect_float("initial respawn y", gs.world.respawn_y, def.player_start_y) != 0)
        return 1;
    if (expect_int("initial checkpoint index", gs.world.checkpoint_index, -1) != 0)
        return 1;
    if (expect_int("fog enabled", gs.world.runtime.fog_enabled, 1) != 0) return 1;
    if (expect_int("water enabled", gs.world.runtime.water_enabled, 1) != 0)
        return 1;

    if (expect_int("floor gap count", gs.world.floor_gap_count, 1) != 0) return 1;
    if (expect_int("rail count", gs.world.rail_count, 1) != 0) return 1;
    if (expect_int("rail tile count", gs.world.rails[0].count, 5) != 0) return 1;
    if (expect_int("platform count", gs.world.platform_count, 1) != 0) return 1;
    if (expect_float("platform x", gs.world.platforms[0].x, 96.0f) != 0)
        return 1;
    if (expect_float("platform y", gs.world.platforms[0].y,
                     (float)(FLOOR_Y - 2 * TILE_SIZE + 16)) != 0)
        return 1;
    if (expect_int("platform width", gs.world.platforms[0].w, 2 * TILE_SIZE) != 0)
        return 1;

    if (expect_int("coin count", gs.world.coin_count, 2) != 0) return 1;
    if (expect_int("coin active", gs.world.coins[0].active, 1) != 0) return 1;
    if (expect_int("last star active", gs.world.last_star.active, 1) != 0) return 1;
    if (expect_int("bird count", gs.world.bird_count, 1) != 0) return 1;
    if (expect_float("faster bird vx", gs.world.faster_birds[0].vx, -62.0f) != 0)
        return 1;
    if (expect_float("fish water y", gs.world.fish[0].water_y, gs.world.fish[0].y) != 0)
        return 1;

    if (expect_int("spike block count", gs.world.spike_block_count, 1) != 0)
        return 1;
    if (expect_ptr("spike block rail", gs.world.spike_blocks[0].rail,
                   &gs.world.rails[0]) != 0) return 1;
    if (expect_int("blue flame state", gs.world.blue_flames[0].state,
                   BLUE_FLAME_WAITING) != 0) return 1;
    if (expect_float("blue flame x", gs.world.blue_flames[0].x,
                     128.0f + (FLOOR_GAP_W - BLUE_FLAME_DISPLAY_W) / 2.0f) != 0)
        return 1;

    if (expect_int("float platform count", gs.world.float_platform_count, 2) != 0)
        return 1;
    if (expect_int("rail platform mode", gs.world.float_platforms[1].mode,
                   FLOAT_PLATFORM_RAIL) != 0) return 1;
    if (expect_ptr("rail platform rail", gs.world.float_platforms[1].rail,
                   &gs.world.rails[0]) != 0) return 1;
    if (expect_int("bridge count", gs.world.bridge_count, 1) != 0) return 1;
    if (expect_int("bridge brick active", gs.world.bridges[0].bricks[0].active, 1) != 0)
        return 1;
    if (expect_int("small pad idle", gs.world.bouncepads_small[0].state,
                   BOUNCE_IDLE) != 0) return 1;
    if (expect_float("small pad y", gs.world.bouncepads_small[0].y,
                     (float)(FLOOR_Y - BOUNCEPAD_SRC_H)) != 0) return 1;
    if (expect_int("vine count", gs.world.vine_count, 1) != 0) return 1;
    if (expect_int("ladder count", gs.world.ladder_count, 1) != 0) return 1;
    if (expect_int("rope count", gs.world.rope_count, 1) != 0) return 1;

    if (expect_float("player spawn x", gs.world.player.x, def.player_start_x) != 0)
        return 1;
    if (expect_float("player spawn y", gs.world.player.y,
                     def.player_start_y - TEST_PLAYER_H + TEST_FLOOR_SINK) != 0)
        return 1;
    if (expect_int("hearts", gs.world.hearts, 2) != 0) return 1;
    if (expect_int("lives", gs.world.lives, 4) != 0) return 1;
    if (expect_int("score reset", gs.world.score, 0) != 0) return 1;
    if (expect_int("score per life", gs.world.rules.score_per_life, 1500) != 0)
        return 1;
    if (expect_int("score next", gs.world.score_life_next, 1500) != 0) return 1;
    if (expect_int("coin score", gs.world.rules.coin_score, 125) != 0) return 1;
    if (expect_float("walk max speed", gs.world.player.walk_max_speed, 82.0f) != 0)
        return 1;
    if (expect_float("zero air friction", gs.world.player.air_friction, 0.0f) != 0)
        return 1;

    return 0;
}

static int reset_restores_mutable_state_only(void)
{
    GameState gs = {0};
    LevelDef def;

    fill_runtime_fixture(&def);
    init_test_player(&gs);
    if (level_load(&gs, &def) != 0) return 1;

    gs.world.coins[0].active = 0;
    gs.world.star_yellows[0].active = 0;
    gs.world.last_star.active = 0;
    gs.world.last_star.collected = 1;
    gs.world.spiders[0].x = -20.0f;
    gs.world.blue_flames[0].state = BLUE_FLAME_RISING;
    gs.world.blue_flames[0].y = 0.0f;
    gs.world.float_platforms[0].falling = 1;
    gs.world.float_platforms[0].y = 999.0f;
    gs.world.bridges[0].bricks[0].active = 0;
    gs.world.bridges[0].bricks[0].falling = 1;
    gs.world.bouncepads_small[0].state = BOUNCE_ACTIVE;
    gs.world.bouncepads_small[0].anim_frame = 0;
    gs.world.player.x = 999.0f;
    gs.world.player.y = 999.0f;
    gs.world.player.vx = 12.0f;
    gs.world.player.on_ground = 0;
    gs.world.platforms[0].x = 777.0f;

    level_reset(&gs, &def);

    /* A life-loss reset keeps coins collected (no score farming) but brings
     * health stars back for the next life. */
    if (expect_float("coin x untouched", gs.world.coins[0].x, def.coins[0].x) != 0)
        return 1;
    if (expect_int("collected coin stays collected", gs.world.coins[0].active, 0) != 0)
        return 1;
    if (expect_int("reset star active", gs.world.star_yellows[0].active, 1) != 0)
        return 1;
    if (expect_int("reset last star active", gs.world.last_star.active, 1) != 0)
        return 1;
    if (expect_int("reset last star collected", gs.world.last_star.collected, 0) != 0)
        return 1;
    if (expect_float("reset spider x", gs.world.spiders[0].x, def.spiders[0].x) != 0)
        return 1;
    if (expect_int("reset flame state", gs.world.blue_flames[0].state,
                   BLUE_FLAME_WAITING) != 0) return 1;
    if (expect_float("reset flame y", gs.world.blue_flames[0].y,
                     (float)(FLOOR_Y + TILE_SIZE)) != 0) return 1;
    if (expect_int("reset platform falling", gs.world.float_platforms[0].falling, 0) != 0)
        return 1;
    if (expect_float("reset platform y", gs.world.float_platforms[0].y,
                     def.float_platforms[0].y) != 0) return 1;
    if (expect_int("reset brick active", gs.world.bridges[0].bricks[0].active, 1) != 0)
        return 1;
    if (expect_int("reset brick falling", gs.world.bridges[0].bricks[0].falling, 0) != 0)
        return 1;
    if (expect_float("reset brick delay", gs.world.bridges[0].bricks[0].fall_delay,
                     -1.0f) != 0) return 1;
    if (expect_int("reset pad state", gs.world.bouncepads_small[0].state,
                   BOUNCE_IDLE) != 0) return 1;
    if (expect_int("reset pad frame", gs.world.bouncepads_small[0].anim_frame, 2) != 0)
        return 1;
    if (expect_float("reset player x", gs.world.player.x, def.player_start_x) != 0)
        return 1;
    if (expect_int("reset player ground", gs.world.player.on_ground, 1) != 0)
        return 1;

    if (expect_float("static platform preserved", gs.world.platforms[0].x, 777.0f) != 0)
        return 1;

    return 0;
}

static int load_applies_defaults_for_missing_optional_config(void)
{
    GameState gs = {0};
    LevelDef def;

    level_def_init_defaults(&def);
    init_test_player(&gs);

    if (level_load(&gs, &def) != 0) return 1;

    if (expect_int("default world width", gs.world.runtime.world_w, WORLD_W) != 0)
        return 1;
    if (expect_int("default fog disabled", gs.world.runtime.fog_enabled, 0) != 0)
        return 1;
    if (expect_int("default water disabled", gs.world.runtime.water_enabled, 0) != 0)
        return 1;
    if (expect_float("default last star x", gs.world.last_star.x, LEVEL_DEFAULT_LAST_STAR_X) != 0)
        return 1;
    if (expect_float("default last star y", gs.world.last_star.y, LEVEL_DEFAULT_LAST_STAR_Y) != 0)
        return 1;
    if (expect_int("default hearts", gs.world.hearts, MAX_HEARTS) != 0) return 1;
    if (expect_int("default lives", gs.world.lives, DEFAULT_LIVES) != 0) return 1;
    if (expect_int("default score per life", gs.world.rules.score_per_life,
                   SCORE_PER_LIFE) != 0) return 1;
    if (expect_int("default coin score", gs.world.rules.coin_score, COIN_SCORE) != 0)
        return 1;

    return 0;
}

/* A Last Star placed at (0, 0) is drawn there, not at the default spot. */
static int load_keeps_last_star_at_origin(void)
{
    GameState gs = {0};
    LevelDef def;

    level_def_init_defaults(&def);
    def.last_star = (LastStarPlacement){0.0f, 0.0f};
    init_test_player(&gs);

    if (level_load(&gs, &def) != 0) return 1;
    if (expect_float("origin last star x", gs.world.last_star.x, 0.0f) != 0)
        return 1;
    if (expect_float("origin last star y", gs.world.last_star.y, 0.0f) != 0)
        return 1;
    return 0;
}

static int load_rejects_invalid_runtime_level_without_exiting(void)
{
    GameState gs = {0};
    LevelDef def;

    fill_runtime_fixture(&def);
    init_test_player(&gs);
    def.spike_blocks[0].rail_index = 7;

    if (expect_int("invalid level rejected", level_load(&gs, &def), -1) != 0)
        return 1;
    if (expect_ptr("current level unchanged", gs.world.runtime.current_level, NULL) != 0)
        return 1;
    if (expect_int("world width unchanged", gs.world.runtime.world_w, 0) != 0)
        return 1;

    return 0;
}

/*
 * x = 0 is a real gap (the shipped levels open one at the world's left
 * edge), so a flame placed there must load like any other. The loader used
 * to skip it while the validator accepted it, dropping it without a word.
 */
static int load_keeps_flames_at_world_edge_gap(void)
{
    GameState gs = {0};
    LevelDef def;

    level_def_init_defaults(&def);
    init_test_player(&gs);
    def.floor_gap_count = 1;
    def.floor_gaps[0] = 0;
    def.blue_flame_count = 1;
    def.blue_flames[0].x = 0.0f;
    def.fire_flame_count = 1;
    def.fire_flames[0].x = 0.0f;

    if (level_load(&gs, &def) != 0) return 1;
    if (expect_int("edge blue flame kept", gs.world.blue_flame_count, 1) != 0) return 1;
    if (expect_float("edge blue flame gap", gs.world.blue_flames[0].gap_x, 0.0f) != 0)
        return 1;
    if (expect_int("edge fire flame kept", gs.world.fire_flame_count, 1) != 0) return 1;
    if (expect_float("edge fire flame gap", gs.world.fire_flames[0].gap_x, 0.0f) != 0)
        return 1;

    return 0;
}

/*
 * 02_lugio_02.toml names stone_platform.png on 23 platforms, and the loader
 * used to decode that image once per platform, again on every reload. Each
 * distinct tile path must now load once, be shared, survive a reload of the
 * same level, and be unloaded exactly when no platform names it any more.
 */
#define STONE_TILE "assets/sprites/levels/stone_platform.png"
#define BRICK_TILE "assets/sprites/levels/brick_platform.png"

static int load_shares_one_texture_per_tile_path(void)
{
    static GameState gs;  /* static: GameState is too large for comfort here */
    static LevelDef def;
    int failed = 1;

    /* A hidden window gives raylib a context to upload textures into. */
    if (display_open(GAME_W, GAME_H, "runtime load test", 1, 0) != 0) {
        fprintf(stderr, "runtime_load_test: hidden window failed\n");
        return 1;
    }
    memset(&gs, 0, sizeof(gs));
    level_def_init_defaults(&def);
    init_test_player(&gs);
    def.platform_count = 5;
    for (int i = 0; i < def.platform_count; i++) {
        def.platforms[i].x = 100.0f * (float)i;
        def.platforms[i].tile_height = 1;
    }
    strcpy(def.platforms[0].tile_path, STONE_TILE);
    strcpy(def.platforms[1].tile_path, STONE_TILE);
    strcpy(def.platforms[2].tile_path, BRICK_TILE);
    strcpy(def.platforms[3].tile_path, STONE_TILE);
    /* platforms[4] has no tile_path and uses the default texture. */

    int before = level_loader_test_tile_loads();
    if (level_load(&gs, &def) != 0) goto done;
    if (expect_int("two paths load two images", level_loader_test_tile_loads() - before, 2) ||
        expect_int("cache holds two tiles", gs.world.platform_tiles.count, 2) ||
        expect_int("stone texture loaded", gs.world.platforms[0].tex != NULL, 1) ||
        expect_ptr("stone shared by 1", gs.world.platforms[1].tex, gs.world.platforms[0].tex) ||
        expect_ptr("stone shared by 3", gs.world.platforms[3].tex, gs.world.platforms[0].tex) ||
        expect_int("brick is its own texture", gs.world.platforms[2].tex != gs.world.platforms[0].tex, 1) ||
        expect_ptr("untiled platform uses default", gs.world.platforms[4].tex, NULL))
        goto done;

    /* Replay/F8 reload the same level: nothing is decoded again. */
    Texture2D *stone = gs.world.platforms[0].tex;
    if (level_load(&gs, &def) != 0) goto done;
    if (expect_int("reload loads nothing", level_loader_test_tile_loads() - before, 2) ||
        expect_ptr("reload keeps the stone texture", gs.world.platforms[0].tex, stone))
        goto done;

    /* A level without brick drops it; one new path loads once. */
    strcpy(def.platforms[2].tile_path, STONE_TILE);
    strcpy(def.platforms[4].tile_path, "assets/sprites/levels/leaf_platform.png");
    if (level_load(&gs, &def) != 0) goto done;
    if (expect_int("new path loads once", level_loader_test_tile_loads() - before, 3) ||
        expect_int("unused brick unloaded", gs.world.platform_tiles.count, 2) ||
        expect_ptr("stone still shared", gs.world.platforms[2].tex, stone))
        goto done;

    level_release_platform_tiles(&gs);
    if (expect_int("cleanup empties cache", gs.world.platform_tiles.count, 0) ||
        expect_ptr("cleanup clears borrowers", gs.world.platforms[0].tex, NULL))
        goto done;
    failed = 0;
done:
    level_release_platform_tiles(&gs);
    if (IsWindowReady()) CloseWindow();
    return failed;
}

int main(int argc, char **argv)
{
    static const TestCase cases[] = {
        TEST_CASE(load_applies_runtime_state),
        TEST_CASE(reset_restores_mutable_state_only),
        TEST_CASE(load_applies_defaults_for_missing_optional_config),
        TEST_CASE(load_keeps_last_star_at_origin),
        TEST_CASE(load_rejects_invalid_runtime_level_without_exiting),
        TEST_CASE(load_keeps_flames_at_world_edge_gap),
        TEST_CASE(load_shares_one_texture_per_tile_path),
    };
    return test_run_cases("runtime_load_test", cases,
                          sizeof(cases) / sizeof(cases[0]),
                          (TestHooks){0}, argc, argv);
}
