/*
 * gameplay_mechanics_test.c — Multi-step proofs of climbing, hazards, enemies
 * and bridges, driven through the production update and render paths.
 *
 * Every case loads a small fixture from tests/fixtures/runtime with
 * game_init, holds inputs through gs.screen.replay_input_mask (the same bits a
 * recorded run uses) and advances game_update_active one fixed step at a
 * time. Assertions read the resulting GameState: positions, states, hearts.
 * A few frames also go through game_frame with the debug overlay on, so the
 * entity renderers and the overlay draw every fixture at least once.
 *
 * The scripted-input replay (input/game_replay.c) is covered in
 * game_replay_test.c, linked into this same binary, and so are the direct
 * (level-free) checks of the creature updates (creature_update_test.c),
 * climbing (player_climb_test.c) and the thin modules
 * (thin_coverage_test.c).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "collision/collision_damage.h"
#include "core/debug.h"
#include "core/game_checkpoint.h"  /* game_checkpoint_clock_ms */
#include "core/game_experiment.h"
#include "core/game_overlay.h"
#include "core/game_profile.h"
#include "core/game_random.h"   /* game_random_seed */
#include "core/game_camera.h"   /* game_camera_snap */
#include "collision/game_collision.h"  /* game_damage_source_* */
#include "core/game_ghost.h"
#include "core/game_resume.h"
#include "effects/parallax.h"
#include "render/game_render.h"
#include "screens/settings_menu.h"
#include "core/game_timing.h"
#include "core/game_update.h"
#include "hazards/axe_trap.h"
#include "hazards/blue_flame.h"
#include "hazards/spike.h"
#include "hazards/spike_block.h"
#include "input/game_input.h"
#include "input/input_backend.h"
#include "levels/level_validate.h"  /* level_jumping_spider_min_gap_speed */
#include "player/player.h"   /* PLAYER_PHYS_PAD_X/TOP */
#include "shared/audio.h"
#include "gameplay_mechanics_test.h"

#define CLIMBING_LEVEL  "tests/fixtures/runtime/climbing.toml"
#define HAZARDS_LEVEL   "tests/fixtures/runtime/hazards.toml"
#define CREATURES_LEVEL "tests/fixtures/runtime/creatures.toml"
#define FAR_START_LEVEL "tests/fixtures/runtime/far_start.toml"
#define TRANSITION_LEVEL "tests/fixtures/runtime/transition.toml"

#define STEPS_PER_SECOND 60
#include "check.h"  /* CHECK, test_run_cases */
#define NEAR(a, b, tolerance) (fabsf((float)(a) - (float)(b)) <= (tolerance))

int mechanics_open_level(GameState *gs, const char *path, int debug)
{
    memset(gs, 0, sizeof(*gs));
    gs->screen.random_seed = 7;
    /* The random streams are process-wide and only main() seeds them (from
     * --seed). Seed them here as a fresh run would, or each case would
     * inherit wherever the case before it left them. */
    game_random_seed(gs->screen.random_seed);
    gs->screen.debug_mode = debug;
    snprintf(gs->world.level_path, sizeof(gs->world.level_path), "%s", path);
    if (game_init(gs) != 0) return -1;
    input_clear();
    game_input_test_set_physical_state(0, 0);
    return 0;
}

/* Advance n fixed steps holding the given PLAYER_INPUT_* bits. */
void mechanics_step(GameState *gs, unsigned int input, int n)
{
    for (int i = 0; i < n; i++) {
        gs->screen.replay_input_mask = input;
        game_update_active(gs, GAME_FIXED_STEP, (int)gs->world.camera.x);
    }
    gs->screen.replay_input_mask = 0;
}

/* Run whole frames (input, fixed step, render) at the deterministic smoke
 * frame length, as `--smoke-test-frames` does. */
int mechanics_frames(GameState *gs, int n)
{
    int presented = 0;
    gs->screen.smoke_test_frames = n + 1;  /* never reaches the smoke exit */
    for (int i = 0; i < n; i++) presented += game_frame(gs);
    gs->screen.smoke_test_frames = 0;
    return presented;
}

static void stand_at(GameState *gs, float x)
{
    Player *p = &gs->world.player;
    p->x = x;
    p->y = (float)(FLOOR_Y - p->h + PLAYER_FLOOR_SINK);
    p->vx = p->vy = 0.0f;
    p->on_ground = 1;
    p->on_vine = 0;
    p->jump_held = 0;
    p->hurt_timer = 0.0f;
    gs->screen.loop.fp_prev_riding = -1;
}

/*
 * Put the player's hitbox centre on the centre of target, in mid-air, and
 * run one step. Returns 1 when that step cost a heart.
 */
static int touch_costs_heart(GameState *gs, IntRect target)
{
    Player *p = &gs->world.player;
    IntRect body = player_get_hitbox(p);
    p->x = target.x + target.w / 2.0f - body.w / 2.0f - PLAYER_PHYS_PAD_X;
    p->y = target.y + target.h / 2.0f - body.h / 2.0f - PLAYER_PHYS_PAD_TOP;
    p->vx = p->vy = 0.0f;
    p->on_ground = p->on_vine = 0;
    p->hurt_timer = 0.0f;
    gs->world.hearts = 3;
    int hearts = gs->world.hearts;
    mechanics_step(gs, 0, 1);
    return gs->world.hearts == hearts - 1 && p->hurt_timer > 0.0f;
}

/* ------------------------------------------------------------------ */
/* Climbing                                                            */
/* ------------------------------------------------------------------ */

static int climbing_ladder_rope_and_vine(void)
{
    int failed = 0;
    GameState gs;
    Player *p = &gs.world.player;
    CHECK(mechanics_open_level(&gs, CLIMBING_LEVEL, 1) == 0);
    CHECK(gs.world.ladder_count == 1 && gs.world.rope_count == 1 && gs.world.vine_count == 1);
    const float floor_y = (float)(FLOOR_Y - p->h + PLAYER_FLOOR_SINK);
    const float ladder_top = gs.world.ladders[0].y;

    /* Up with nothing to hold does nothing: the spawn is far from all three. */
    mechanics_step(&gs, PLAYER_INPUT_UP, 5);
    CHECK(!p->on_vine && p->on_ground && NEAR(p->y, floor_y, 0.01f));

    /* Up at the ladder grabs it: no gravity, 80 px/s upwards. */
    stand_at(&gs, gs.world.ladders[0].x - 8.0f);
    mechanics_step(&gs, PLAYER_INPUT_UP, 1);
    CHECK(p->on_vine && p->climb_source == 1 && p->vine_index == 0);
    CHECK(!p->on_ground && p->vy < 0.0f);
    float before = p->y;
    mechanics_step(&gs, PLAYER_INPUT_UP, 30);
    CHECK(NEAR(before - p->y, 40.0f, 0.5f));
    CHECK(p->anim_state == ANIM_CLIMB);

    /* Holding Up past the top clamps the head at the ladder top. */
    mechanics_step(&gs, PLAYER_INPUT_UP, 3 * STEPS_PER_SECOND);
    CHECK(p->on_vine && NEAR(p->y + PLAYER_PHYS_PAD_TOP, ladder_top, 0.01f));

    /* No input while climbing: the player hangs still. */
    before = p->y;
    mechanics_step(&gs, 0, 30);
    CHECK(p->on_vine && NEAR(p->y, before, 0.001f));

    /* Climbing down past the bottom lets go, and the floor catches the
     * player instead of letting them sink through it. */
    mechanics_step(&gs, PLAYER_INPUT_DOWN, 3 * STEPS_PER_SECOND);
    CHECK(!p->on_vine);
    mechanics_step(&gs, 0, 10);
    CHECK(p->on_ground && NEAR(p->y, floor_y, 0.01f));

    /* Drifting sideways off the grab zone also lets go, then gravity wins. */
    stand_at(&gs, gs.world.ladders[0].x - 8.0f);
    mechanics_step(&gs, PLAYER_INPUT_UP, 40);
    CHECK(p->on_vine);
    int steps_to_detach = 0;
    while (p->on_vine && steps_to_detach < STEPS_PER_SECOND) {
        mechanics_step(&gs, PLAYER_INPUT_RIGHT, 1);
        steps_to_detach++;
    }
    CHECK(!p->on_vine && steps_to_detach < 20 && !p->facing_left);
    mechanics_step(&gs, 0, 2 * STEPS_PER_SECOND);
    CHECK(p->on_ground && NEAR(p->y, floor_y, 0.01f));

    /* Jump releases the ladder with a full jump impulse. */
    stand_at(&gs, gs.world.ladders[0].x - 8.0f);
    mechanics_step(&gs, PLAYER_INPUT_UP, 40);
    CHECK(p->on_vine);
    mechanics_step(&gs, PLAYER_INPUT_JUMP, 1);
    CHECK(!p->on_vine && p->vy < JUMP_VY + GRAVITY * GAME_FIXED_STEP + 0.01f);
    mechanics_step(&gs, 0, 2 * STEPS_PER_SECOND);
    CHECK(p->on_ground);

    /* Up + Jump together never grabs: it would grab and jump off again on
     * every step, gaining height each time. */
    stand_at(&gs, gs.world.ladders[0].x - 8.0f);
    mechanics_step(&gs, PLAYER_INPUT_UP | PLAYER_INPUT_JUMP, 1);
    CHECK(!p->on_vine && p->vy < 0.0f);
    mechanics_step(&gs, 0, 2 * STEPS_PER_SECOND);

    /* The rope and the vine use the same rules with their own heights. */
    stand_at(&gs, gs.world.ropes[0].x - 8.0f);
    mechanics_step(&gs, PLAYER_INPUT_UP, 1);
    CHECK(p->on_vine && p->climb_source == 2);
    mechanics_step(&gs, PLAYER_INPUT_UP | PLAYER_INPUT_LEFT, 3 * STEPS_PER_SECOND);
    CHECK(!p->on_vine && p->facing_left);  /* left drifts off the rope */
    mechanics_step(&gs, 0, 2 * STEPS_PER_SECOND);

    stand_at(&gs, gs.world.vines[0].x - 8.0f);
    mechanics_step(&gs, PLAYER_INPUT_UP, 1);
    CHECK(p->on_vine && p->climb_source == 0);
    mechanics_step(&gs, PLAYER_INPUT_UP, 3 * STEPS_PER_SECOND);
    CHECK(p->on_vine && NEAR(p->y + PLAYER_PHYS_PAD_TOP, gs.world.vines[0].y, 0.01f));

    /* Draw the climbing state with the debug overlay on. */
    CHECK(mechanics_frames(&gs, 3) == 3);
    CHECK(p->on_vine);
done:
    game_cleanup(&gs);
    return failed;
}

/*
 * A hit while climbing throws the player off with the usual knockback, even
 * while Up stays held. The climbing controls used to overwrite the push on
 * the next step, and holding Up would re-grab the ladder at once.
 */
static int knockback_throws_a_climber_off(void)
{
    int failed = 0;
    GameState gs;
    Player *p = &gs.world.player;
    CHECK(mechanics_open_level(&gs, CLIMBING_LEVEL, 0) == 0);
    stand_at(&gs, gs.world.ladders[0].x - 8.0f);
    mechanics_step(&gs, PLAYER_INPUT_UP, 20);
    mechanics_step(&gs, 0, 1);              /* hang still on the ladder */
    CHECK(p->on_vine && p->vx == 0.0f && p->vy == 0.0f);

    /* A hit from the right of a still player pushes it left and up. */
    const float x_before = p->x;
    apply_damage(&gs, 1, 1, p->x + p->w, p->y);
    CHECK(!p->on_vine && p->vx < 0.0f && p->vy < 0.0f);
    mechanics_step(&gs, PLAYER_INPUT_UP, 1);
    CHECK(!p->on_vine && p->x < x_before - 3.0f && p->vy < 0.0f);

    /* Still holding Up, the player flies clear instead of re-grabbing. */
    mechanics_step(&gs, PLAYER_INPUT_UP, STEPS_PER_SECOND / 2);
    CHECK(!p->on_vine && p->x < x_before - 40.0f);
done:
    game_cleanup(&gs);
    return failed;
}

/* ------------------------------------------------------------------ */
/* Hazards                                                             */
/* ------------------------------------------------------------------ */

static int blue_flame_erupts_on_a_cycle_and_burns(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, HAZARDS_LEVEL, 0) == 0);
    CHECK(gs.world.blue_flame_count == 1);
    BlueFlame *flame = &gs.world.blue_flames[0];
    const float start_y = flame->start_y;
    CHECK(flame->state == BLUE_FLAME_WAITING && NEAR(flame->y, start_y, 0.01f));

    /* Record the step on which each state begins, over one and a bit
     * cycles. The first flame's wait timer starts at zero. */
    int began[4][2] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}};
    BlueFlameState last = flame->state;
    float apex_y = start_y, apex_angle = 0.0f;
    for (int step = 1; step <= 5 * STEPS_PER_SECOND; step++) {
        mechanics_step(&gs, 0, 1);
        if (flame->y < apex_y) apex_y = flame->y;
        if (flame->state == BLUE_FLAME_FLIPPING) apex_angle = flame->angle;
        if (flame->state != last) {
            int slot = began[flame->state][0] < 0 ? 0 : 1;
            if (began[flame->state][slot] < 0) began[flame->state][slot] = step;
            last = flame->state;
        }
    }
    /* Launch at 550 px/s against 800 px/s² of drag: 0.6875 s up. */
    CHECK(began[BLUE_FLAME_RISING][0] == 1);
    CHECK(abs(began[BLUE_FLAME_FLIPPING][0] - began[BLUE_FLAME_RISING][0] - 41) <= 1);
    /* The 180-degree flip takes 0.12 s. */
    CHECK(abs(began[BLUE_FLAME_FALLING][0] - began[BLUE_FLAME_FLIPPING][0] - 7) <= 1);
    CHECK(apex_angle > 150.0f && apex_angle <= 180.0f);
    /* It falls back as far as it rose, then hides for 1.5 s. */
    CHECK(abs(began[BLUE_FLAME_WAITING][0] - began[BLUE_FLAME_FALLING][0] - 41) <= 2);
    CHECK(abs(began[BLUE_FLAME_RISING][1] - began[BLUE_FLAME_WAITING][0] - 90) <= 1);
    /* v²/2a = 189 px of rise, well above the tallest pillar. */
    CHECK(NEAR(start_y - apex_y, 550.0f * 550.0f / (2.0f * 800.0f), 6.0f));
    CHECK(apex_y < 120.0f);

    /* Burns at the apex... */
    for (int n = 0; flame->state != BLUE_FLAME_FLIPPING && n < 10 * STEPS_PER_SECOND; n++)
        mechanics_step(&gs, 0, 1);
    CHECK(flame->state == BLUE_FLAME_FLIPPING);
    CHECK(touch_costs_heart(&gs, blue_flame_get_hitbox(flame)));
    /* ...but a hidden flame under the floor does not. */
    for (int n = 0; flame->state != BLUE_FLAME_WAITING && n < 10 * STEPS_PER_SECOND; n++)
        mechanics_step(&gs, 0, 1);
    CHECK(flame->state == BLUE_FLAME_WAITING);
    CHECK(!touch_costs_heart(&gs, blue_flame_get_hitbox(flame)));

    /* Draw the rising flame with the overlay. */
    gs.screen.debug_mode = 1;
    debug_init(&gs.screen.debug);
    for (int n = 0; flame->state != BLUE_FLAME_RISING && n < 10 * STEPS_PER_SECOND; n++)
        mechanics_step(&gs, 0, 1);
    CHECK(flame->state == BLUE_FLAME_RISING);
    stand_at(&gs, 250.0f);
    CHECK(mechanics_frames(&gs, 4) == 4);
done:
    game_cleanup(&gs);
    return failed;
}

static int axe_traps_swing_spin_and_hit(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, HAZARDS_LEVEL, 0) == 0);
    CHECK(gs.world.axe_trap_count == 2);
    AxeTrap *pendulum = &gs.world.axe_traps[0], *spin = &gs.world.axe_traps[1];
    CHECK(pendulum->mode == AXE_MODE_PENDULUM && spin->mode == AXE_MODE_SPIN);
    /* The pivot is the centre of the authored pillar. */
    CHECK(NEAR(pendulum->x, 560.0f + TILE_SIZE / 2.0f, 0.01f));

    /* A 2 s pendulum: +60 degrees at 0.5 s, back through 0 at 1 s, -60 at
     * 1.5 s. The spinning axe turns 180 degrees per second. */
    mechanics_step(&gs, 0, STEPS_PER_SECOND / 2);
    CHECK(NEAR(pendulum->angle, AXE_SWING_AMPLITUDE, 0.1f));
    CHECK(NEAR(spin->angle, 90.0f, 0.1f));
    mechanics_step(&gs, 0, STEPS_PER_SECOND / 2);
    CHECK(NEAR(pendulum->angle, 0.0f, 0.5f));
    mechanics_step(&gs, 0, STEPS_PER_SECOND / 2);
    CHECK(NEAR(pendulum->angle, -AXE_SWING_AMPLITUDE, 0.1f));
    CHECK(NEAR(spin->angle, 270.0f, 0.1f));
    /* The spin wraps at a full turn instead of growing without bound. */
    mechanics_step(&gs, 0, STEPS_PER_SECOND);
    CHECK(spin->angle >= 0.0f && spin->angle < 360.0f && NEAR(spin->angle, 90.0f, 0.2f));
    /* So does the pendulum's clock, 2.5 s in: it is 0.5 s into its second
     * cycle, and the swing went on through the wrap to +60 degrees again. */
    CHECK(pendulum->time >= 0.0f && pendulum->time < AXE_SWING_PERIOD);
    CHECK(NEAR(pendulum->time, 0.5f, 0.01f));
    CHECK(NEAR(pendulum->angle, AXE_SWING_AMPLITUDE, 0.1f));

    /* The blade's hitbox follows the swing: it moves sideways between the
     * two extremes, and touching it costs a heart. */
    IntRect left_hit = axe_trap_get_hitbox(pendulum);
    mechanics_step(&gs, 0, STEPS_PER_SECOND);
    IntRect right_hit = axe_trap_get_hitbox(pendulum);
    CHECK(abs(left_hit.x - right_hit.x) > 60);
    CHECK(touch_costs_heart(&gs, axe_trap_get_hitbox(pendulum)));
    CHECK(touch_costs_heart(&gs, axe_trap_get_hitbox(spin)));

    /* Draw both axes with the overlay. */
    gs.screen.debug_mode = 1;
    debug_init(&gs.screen.debug);
    stand_at(&gs, 650.0f);
    CHECK(mechanics_frames(&gs, 3) == 3);
done:
    game_cleanup(&gs);
    return failed;
}

/* The hurt window blinks the sprite at 5 Hz; with reduced motion it stays
 * on screen, half transparent, for the whole window instead. */
static int hurt_blink_honours_reduced_motion(void)
{
    int failed = 0;
    Player p = {0};
    Color tint;
    CHECK(player_hurt_tint(&p, 0, &tint) && tint.a == 255);
    CHECK(player_hurt_tint(&p, 1, &tint) && tint.a == 255);
    p.hurt_timer = 0.95f;  /* 9th 100 ms interval: the blink's off phase */
    CHECK(!player_hurt_tint(&p, 0, &tint));
    CHECK(player_hurt_tint(&p, 1, &tint) && tint.a == 128 && tint.r == 255);
    p.hurt_timer = 1.05f;  /* 10th interval: on */
    CHECK(player_hurt_tint(&p, 0, &tint) && tint.a == 255);
    CHECK(player_hurt_tint(&p, 1, &tint) && tint.a == 128);
done:
    return failed;
}

/* Put the player's hitbox centre on target's centre and run game_collide
 * alone (no movement, no hazard update). Returns the hearts it cost. */
static int collide_cost_at(GameState *gs, IntRect target)
{
    Player *p = &gs->world.player;
    IntRect body = player_get_hitbox(p);
    p->x = target.x + target.w / 2.0f - body.w / 2.0f - PLAYER_PHYS_PAD_X;
    p->y = target.y + target.h / 2.0f - body.h / 2.0f - PLAYER_PHYS_PAD_TOP;
    p->vx = p->vy = 0.0f;
    p->hurt_timer = 0.0f;
    gs->world.hearts = 3;
    game_collide(gs, 0.0f);
    return 3 - gs->world.hearts;
}

/*
 * Which box hurts, checked one collision pass at a time (mutation testing
 * found each of these unchecked; see the Testing page): every tile of a
 * spike row bites, the last as much as the first; a blue flame waiting
 * below its gap, or switched off, does not; nothing hurts once the game is
 * over or the level complete; and the damage-source table refuses an index
 * outside it instead of reading past its end.
 */
static int damage_comes_only_from_live_boxes(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, HAZARDS_LEVEL, 0) == 0);
    const SpikeRow *row = &gs.world.spike_rows[0];
    CHECK(row->count == 3);
    IntRect first = {(int)row->x, (int)row->y, SPIKE_TILE_W, SPIKE_TILE_H};
    IntRect last = {(int)row->x + 2 * SPIKE_TILE_W, (int)row->y, SPIKE_TILE_W, SPIKE_TILE_H};
    CHECK(collide_cost_at(&gs, first) == 1);
    CHECK(collide_cost_at(&gs, last) == 1);

    CHECK(gs.world.blue_flame_count > 0);
    BlueFlame *flame = &gs.world.blue_flames[0];
    flame->state = BLUE_FLAME_RISING;
    flame->active = 1;
    IntRect fire = blue_flame_get_hitbox(flame);
    CHECK(collide_cost_at(&gs, fire) == 1);
    flame->state = BLUE_FLAME_WAITING;
    CHECK(collide_cost_at(&gs, fire) == 0);
    flame->state = BLUE_FLAME_RISING;
    flame->active = 0;
    CHECK(collide_cost_at(&gs, fire) == 0);

    gs.screen.game_over = 1;
    CHECK(collide_cost_at(&gs, first) == 0);
    gs.screen.game_over = 0;
    gs.screen.completion.complete = 1;
    CHECK(collide_cost_at(&gs, first) == 0);
    gs.screen.completion.complete = 0;

    const int kinds = game_damage_source_count();
    CHECK(kinds > 0);
    CHECK(game_damage_source_items(&gs.world, -1) == 0);
    CHECK(game_damage_source_items(&gs.world, kinds) == 0);
    CHECK(game_damage_source_items(NULL, 0) == 0);
    CHECK(game_damage_source_name(-1) == NULL && game_damage_source_name(kinds) == NULL);
done:
    game_cleanup(&gs);
    return failed;
}

static int spikes_hurt_once_per_invincibility(void)
{
    int failed = 0;
    GameState gs;
    Player *p = &gs.world.player;
    CHECK(mechanics_open_level(&gs, HAZARDS_LEVEL, 0) == 0);
    CHECK(gs.world.spike_row_count == 1 && gs.world.spike_rows[0].count == 3);
    IntRect row = spike_row_get_rect(&gs.world.spike_rows[0]);
    CHECK(row.w == 3 * SPIKE_TILE_W && row.y + row.h == FLOOR_Y);

    /* Walk right into the row: one heart, knocked back to the left. */
    stand_at(&gs, row.x - 60.0f);
    int hearts = gs.world.hearts, steps = 0;
    while (gs.world.hearts == hearts && steps < 2 * STEPS_PER_SECOND) {
        mechanics_step(&gs, PLAYER_INPUT_RIGHT, 1);
        steps++;
    }
    CHECK(gs.world.hearts == hearts - 1 && p->hurt_timer > 0.0f && p->vx < 0.0f);
    IntRect body = player_get_hitbox(p);
    CHECK(spike_row_hit_test(&gs.world.spike_rows[0], &body) || body.x + body.w >= row.x - 4);

    /* Standing in the spikes during the blink costs nothing more. */
    stand_at(&gs, row.x);
    p->hurt_timer = 1.0f;
    mechanics_step(&gs, 0, 20);
    CHECK(gs.world.hearts == hearts - 1);
    /* Once it runs out, the spikes bite again. */
    p->hurt_timer = 0.0f;
    mechanics_step(&gs, 0, 1);
    CHECK(gs.world.hearts == hearts - 2);

    gs.screen.debug_mode = 1;
    debug_init(&gs.screen.debug);
    stand_at(&gs, row.x - 100.0f);
    CHECK(mechanics_frames(&gs, 2) == 2);
done:
    game_cleanup(&gs);
    return failed;
}

/* Centre of a spike block, for comparisons along its rail. */
static void block_centre(const SpikeBlock *block, float *x, float *y)
{
    *x = block->x + block->w * 0.5f;
    *y = block->y + block->h * 0.5f;
}

static int spike_blocks_follow_their_rails(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, HAZARDS_LEVEL, 0) == 0);
    CHECK(gs.world.spike_block_count == 3 && gs.world.rail_count == 3);
    SpikeBlock *loop = &gs.world.spike_blocks[0];
    SpikeBlock *open = &gs.world.spike_blocks[1];
    SpikeBlock *capped = &gs.world.spike_blocks[2];
    CHECK(gs.world.rails[0].closed && !gs.world.rails[1].closed && !gs.world.rails[1].end_cap);
    CHECK(!gs.world.rails[2].closed && gs.world.rails[2].end_cap);

    /* Closed loop: the block circles at 3 tiles/s, never leaves the
     * rail's rectangle, and is back where it started after one lap. */
    float x0, y0, x, y;
    block_centre(loop, &x0, &y0);
    const float lap_seconds = (float)gs.world.rails[0].count / loop->speed;
    const int lap_steps = (int)lroundf(lap_seconds * STEPS_PER_SECOND);
    float min_x = x0, max_x = x0, min_y = y0, max_y = y0;
    for (int i = 0; i < lap_steps; i++) {
        mechanics_step(&gs, 0, 1);
        block_centre(loop, &x, &y);
        if (x < min_x) min_x = x;
        if (x > max_x) max_x = x;
        if (y < min_y) min_y = y;
        if (y > max_y) max_y = y;
    }
    block_centre(loop, &x, &y);
    CHECK(NEAR(x, x0, 1.0f) && NEAR(y, y0, 1.0f));
    CHECK(min_x >= 1200.0f && max_x <= 1200.0f + 6 * RAIL_TILE_W);
    CHECK(min_y >= 40.0f && max_y <= 40.0f + 4 * RAIL_TILE_H);
    CHECK(max_x - min_x > 3 * RAIL_TILE_W && max_y - min_y > RAIL_TILE_H);

    /* An open rail's block waits off-screen, so the player never meets a
     * block that already fell off its rail. */
    CHECK(open->waiting && open->active && open->t == 0.0f);

    /* Bring both open rails into view by moving the player there. */
    stand_at(&gs, 1650.0f);
    gs.world.camera.x = 1600.0f;
    mechanics_step(&gs, 0, 1);
    CHECK(!open->waiting && open->t > 0.0f);

    /* With no end cap the block runs off the end, keeps its speed while it
     * falls, and is removed once it is below the screen. */
    int detached_step = -1, removed_step = -1;
    float detach_x = 0.0f;
    for (int step = 0; step < 5 * STEPS_PER_SECOND && removed_step < 0; step++) {
        mechanics_step(&gs, 0, 1);
        if (open->detached && detached_step < 0) {
            detached_step = step;
            detach_x = open->x;
        }
        if (!open->active) removed_step = step;
    }
    /* 7 tiles at 4 tiles/s is 1.75 s of riding. */
    CHECK(detached_step >= 0 && abs(detached_step - 105) <= 2);
    CHECK(removed_step > detached_step);
    CHECK(open->x > detach_x && open->y > GAME_H);

    /* The capped rail turns its block around at each end instead. */
    int saw_reverse = 0, saw_forward_again = 0;
    for (int step = 0; step < 5 * STEPS_PER_SECOND; step++) {
        mechanics_step(&gs, 0, 1);
        if (capped->direction < 0) saw_reverse = 1;
        if (saw_reverse && capped->direction > 0) saw_forward_again = 1;
        CHECK(capped->active && !capped->detached);
        CHECK(capped->t >= 0.0f && capped->t <= (float)(gs.world.rails[2].count - 1));
    }
    CHECK(saw_reverse && saw_forward_again);

    /* Riding blocks hurt. */
    CHECK(touch_costs_heart(&gs, spike_block_get_hitbox(capped)));

    gs.screen.debug_mode = 1;
    debug_init(&gs.screen.debug);
    stand_at(&gs, 1250.0f);
    CHECK(mechanics_frames(&gs, 3) == 3);
done:
    game_cleanup(&gs);
    return failed;
}

/*
 * Run right through the hazards level for a few seconds and report on
 * which step the open rail's waiting block started (-1 = never).
 */
static int open_rail_block_start_step(int reduced_motion, GameWorld *end_state)
{
    GameState gs;
    GameProfile profile = {0};
    int started = -1;
    if (mechanics_open_level(&gs, HAZARDS_LEVEL, 0) != 0) return -2;
    profile.data.settings.reduced_motion = reduced_motion;
    gs.screen.profile = &profile;
    stand_at(&gs, 1100.0f);
    game_camera_snap(&gs);
    for (int step = 0; step < 4 * STEPS_PER_SECOND; step++) {
        gs.world.hearts = MAX_HEARTS;        /* the run is about timing, not damage */
        gs.world.player.hurt_timer = 0.0f;
        mechanics_step(&gs, PLAYER_INPUT_RIGHT | PLAYER_INPUT_RUN, 1);
        if (started < 0 && !gs.world.spike_blocks[1].waiting) started = step;
    }
    *end_state = gs.world;
    gs.screen.profile = NULL;
    game_cleanup(&gs);
    return started;
}

/* Field-by-field comparison so struct padding cannot cause false mismatches. */
static int spike_block_equal(const SpikeBlock *a, const SpikeBlock *b)
{
    return a->t == b->t && a->speed == b->speed && a->direction == b->direction &&
           a->waiting == b->waiting && a->detached == b->detached &&
           a->fall_vx == b->fall_vx && a->fall_vy == b->fall_vy &&
           a->x == b->x && a->y == b->y && a->w == b->w && a->h == b->h &&
           a->active == b->active && a->spin_angle == b->spin_angle &&
           a->rail == b->rail;
}

/* Reduced motion changes how the camera moves, and nothing else: the same
 * input gives the same run, step for step, with the setting on or off. */
static int reduced_motion_does_not_change_the_run(void)
{
    int failed = 0;
    static GameWorld normal, reduced;   /* ~47 KB each: not on the stack */
    int normal_step = open_rail_block_start_step(0, &normal);
    int reduced_step = open_rail_block_start_step(1, &reduced);
    CHECK(normal_step >= 0);
    CHECK(normal_step == reduced_step);
    CHECK(normal.spike_block_count == reduced.spike_block_count);
    for (int i = 0; i < normal.spike_block_count; i++)
        CHECK(spike_block_equal(&normal.spike_blocks[i], &reduced.spike_blocks[i]));
    CHECK(normal.player.x == reduced.player.x && normal.player.y == reduced.player.y);
    /* The cameras did differ, or this test proved nothing. */
    CHECK(normal.camera.x != reduced.camera.x ||
          normal.player.x + GAME_W >= (float)normal.runtime.world_w);
done:
    return failed;
}

/*
 * The debug overlay outlines the boxes of everything that hurts by asking
 * the collision code's own table (game_damage_source_hitbox). So for each
 * kind a level contains, the box that would be drawn is a box that really
 * costs a heart, and an item with no box (a waiting flame, an inactive
 * hazard) costs none.
 */
static int debug_boxes_are_the_boxes_that_hurt(void)
{
    int failed = 0;
    GameState gs;
    static const char *const levels[] = { HAZARDS_LEVEL, CREATURES_LEVEL };
    int kinds_checked = 0;
    int opened = 0;

    for (size_t level = 0; level < sizeof(levels) / sizeof(levels[0]); level++) {
        CHECK(mechanics_open_level(&gs, levels[level], 0) == 0);
        opened = 1;
        for (int source = 0; source < game_damage_source_count(); source++) {
            IntRect box;
            int items = game_damage_source_items(&gs.world, source);
            CHECK(game_damage_source_name(source) != NULL);
            /* Out of range: no box, and nothing is written through it. */
            CHECK(game_damage_source_hitbox(&gs.world, source, items, &box) == 0);
            CHECK(game_damage_source_hitbox(&gs.world, source, -1, &box) == 0);
            if (items == 0 || !game_damage_source_hitbox(&gs.world, source, 0, &box)) continue;
            CHECK(box.w > 0 && box.h > 0);
            /* Put the player's hitbox centre on the box's centre and run
             * the collision pass alone: nothing moves in between, so the
             * box asked for is the box tested. */
            {
                Player *p = &gs.world.player;
                IntRect body = player_get_hitbox(p);
                p->x = box.x + box.w / 2.0f - body.w / 2.0f - PLAYER_PHYS_PAD_X;
                p->y = box.y + box.h / 2.0f - body.h / 2.0f - PLAYER_PHYS_PAD_TOP;
                p->hurt_timer = 0.0f;
                gs.world.hearts = MAX_HEARTS;
                game_collide(&gs, GAME_FIXED_STEP);
                if (gs.world.hearts != MAX_HEARTS - 1)
                    fprintf(stderr, "gameplay_mechanics_test: %s[0] box did not hurt\n",
                            game_damage_source_name(source));
                CHECK(gs.world.hearts == MAX_HEARTS - 1);
            }
            kinds_checked++;
        }
        game_cleanup(&gs);
        opened = 0;
    }
    /* The two fixtures hold most kinds between them; a table that lost
     * its rows would check none. */
    CHECK(kinds_checked >= 6);
    CHECK(game_damage_source_name(-1) == NULL);
    CHECK(game_damage_source_name(game_damage_source_count()) == NULL);
done:
    if (opened) game_cleanup(&gs);
    return failed;
}

/* ------------------------------------------------------------------ */
/* Enemies and bridges                                                 */
/* ------------------------------------------------------------------ */

static int jumping_spider_leaps_the_gap(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, CREATURES_LEVEL, 0) == 0);
    CHECK(gs.world.jumping_spider_count == 1 && gs.world.floor_gap_count == 2);
    JumpingSpider *spider = &gs.world.jumping_spiders[0];
    const float gap = (float)gs.world.floor_gaps[0];
    /* Keep the player well away on the far side of the level. */
    stand_at(&gs, 1000.0f);

    float min_y = 0.0f;
    int took_off = -1, landed = -1;
    for (int step = 0; step < 3 * STEPS_PER_SECOND && landed < 0; step++) {
        mechanics_step(&gs, 0, 1);
        if (!spider->on_ground && took_off < 0) took_off = step;
        if (spider->y < min_y) min_y = spider->y;
        if (took_off >= 0 && spider->on_ground) landed = step;
        /* Never walks into the hole: grounded means the body is beside it. */
        float centre = spider->x + JSPIDER_ART_X + JSPIDER_ART_W / 2.0f;
        if (spider->on_ground)
            CHECK(centre < gap + 0.01f || centre >= gap + FLOOR_GAP_W - 0.01f);
    }
    CHECK(took_off >= 0 && landed > took_off);
    /* 200 px/s up against 600 px/s²: about 33 px high, 0.67 s in the air. */
    CHECK(NEAR(-min_y, 200.0f * 200.0f / (2.0f * 600.0f), 2.0f));
    CHECK(abs((landed - took_off) - 40) <= 2);
    CHECK(spider->y == 0.0f && spider->vx > 0.0f);
    CHECK(spider->x + JSPIDER_ART_X >= gap + FLOOR_GAP_W - JSPIDER_ART_W);

    /* It turns at the end of its patrol and jumps the gap again going home. */
    int turned = 0, jumped_back = 0;
    for (int step = 0; step < 8 * STEPS_PER_SECOND && !jumped_back; step++) {
        mechanics_step(&gs, 0, 1);
        if (spider->vx < 0.0f) turned = 1;
        if (turned && !spider->on_ground) jumped_back = 1;
        CHECK(spider->x >= 48.0f - 0.01f && spider->x + JSPIDER_FRAME_W <= 320.0f + 0.01f);
    }
    CHECK(turned && jumped_back);
done:
    game_cleanup(&gs);
    return failed;
}

/*
 * The validator's slowest jumping-spider speed is the one that really
 * clears a gap: at it the spider lands past the gap, while a spider 1 px/s
 * slower lands back over it, snaps to the edge and hops in place forever.
 * Both directions, so the edge snap is tested each way.
 */
static int spider_crosses_gap(float vx)
{
    const int gap = 400;
    const float centre = JSPIDER_ART_X + JSPIDER_ART_W / 2.0f;
    JumpingSpider s = {0};
    /* Start 20 px before the near edge, walking towards the gap. */
    s.x = (vx > 0.0f ? (float)gap - 20.0f : (float)(gap + FLOOR_GAP_W) + 20.0f) - centre;
    s.vx = vx;
    s.patrol_x0 = 0.0f;
    s.patrol_x1 = 1000.0f;
    s.on_ground = 1;
    for (int step = 0; step < 10 * STEPS_PER_SECOND; step++) {
        jumping_spiders_update(&s, 1, GAME_FIXED_STEP, &gap, 1, NULL, 0.0f, 0);
        float c = s.x + centre;
        if (s.on_ground && (vx > 0.0f ? c >= gap + FLOOR_GAP_W : c < gap)) return 1;
    }
    return 0;
}

static int jumping_spider_minimum_speed_clears_a_gap(void)
{
    int failed = 0;
    float min_speed = level_jumping_spider_min_gap_speed();
    CHECK(min_speed > 45.0f && min_speed < JSPIDER_SPEED);
    CHECK(spider_crosses_gap(min_speed) && spider_crosses_gap(-min_speed));
    CHECK(!spider_crosses_gap(min_speed - 1.0f) && !spider_crosses_gap(-(min_speed - 1.0f)));
    CHECK(spider_crosses_gap(JSPIDER_SPEED));
done:
    return failed;
}

/*
 * The fixture spider is authored at -150 px/s, three times SPIDER_SPEED. It
 * must keep that speed after turning at the floor gap and at its patrol end;
 * the old code dropped it to SPIDER_SPEED at the first turn.
 */
static int spider_keeps_its_authored_speed(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, CREATURES_LEVEL, 0) == 0);
    CHECK(gs.world.spider_count == 1);
    Spider *spider = &gs.world.spiders[0];
    const float gap = (float)gs.world.floor_gaps[0];
    CHECK(spider->vx == -150.0f);
    stand_at(&gs, 1000.0f);

    int gap_turn = 0, end_turn = 0;
    for (int step = 0; step < 4 * STEPS_PER_SECOND && !end_turn; step++) {
        float before = spider->vx;
        mechanics_step(&gs, 0, 1);
        if (before < 0.0f && spider->vx > 0.0f) gap_turn = 1;
        if (gap_turn && before > 0.0f && spider->vx < 0.0f) end_turn = 1;
        CHECK(fabsf(spider->vx) == 150.0f);
        /* Never over the hole: the gap check still catches it every step. */
        float centre = spider->x + SPIDER_ART_X + SPIDER_ART_W / 2.0f;
        CHECK(centre < gap || centre >= gap + FLOOR_GAP_W);
    }
    CHECK(gap_turn && end_turn);
    CHECK(NEAR(spider->x + SPIDER_FRAME_W, 400.0f, 0.01f));
    /* A full step later it has walked 150 / 60 = 2.5 px back. */
    mechanics_step(&gs, 0, 1);
    CHECK(NEAR(spider->x + SPIDER_FRAME_W, 397.5f, 0.01f));
done:
    game_cleanup(&gs);
    return failed;
}

static int fish_leap_from_the_water_and_patrol(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, CREATURES_LEVEL, 0) == 0);
    CHECK(gs.world.fish_count == 1);
    Fish *fish = &gs.world.fish[0];
    const float water_y = fish->water_y;
    CHECK(fish->y == water_y && fish->vx > 0.0f);
    stand_at(&gs, 1000.0f);

    /* Jump delays are 1.4-3.0 s; give it time for at least one leap. */
    float top = water_y;
    int leaps = 0, turned = 0;
    for (int step = 0; step < 7 * STEPS_PER_SECOND; step++) {
        float before = fish->vy;
        mechanics_step(&gs, 0, 1);
        if (before == 0.0f && fish->vy < 0.0f) leaps++;
        if (fish->y < top) top = fish->y;
        if (fish->vx < 0.0f) turned = 1;
        CHECK(fish->y <= water_y);
        CHECK(fish->x >= 560.0f - 0.01f && fish->x + FISH_RENDER_W <= 860.0f + 0.01f);
    }
    CHECK(leaps >= 2);
    /* 280 px/s up under 800 px/s²: about 49 px above the water. */
    CHECK(NEAR(water_y - top, 280.0f * 280.0f / (2.0f * 800.0f), 3.0f));
    CHECK(turned);

    /* The fish is dangerous mid-leap. */
    for (int n = 0; !(fish->vy < 0.0f) && n < 10 * STEPS_PER_SECOND; n++)
        mechanics_step(&gs, 0, 1);
    CHECK(fish->vy < 0.0f);
    CHECK(touch_costs_heart(&gs, fish_get_hitbox(fish)));
done:
    game_cleanup(&gs);
    return failed;
}

/*
 * The faster fish runs the shared fish code with its own tuning: it patrols
 * at its authored 120 px/s, leaps -420 px/s every 1.0-2.2 s (about 110 px
 * above the water) and hurts on contact.
 */
static int faster_fish_leap_higher_and_patrol_faster(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, CREATURES_LEVEL, 0) == 0);
    CHECK(gs.world.faster_fish_count == 1);
    FasterFish *fish = &gs.world.faster_fish[0];
    const float water_y = fish->water_y;
    CHECK(fish->y == water_y && fish->vx == -120.0f);
    stand_at(&gs, 1000.0f);

    /* Ten steps at 120 px/s: 20 px to the left, before any turn. */
    const float start_x = fish->x;
    mechanics_step(&gs, 0, 10);
    CHECK(NEAR(start_x - fish->x, 20.0f, 0.01f));

    float top = water_y;
    int leaps = 0, turned_right = 0, turned_left = 0;
    for (int step = 0; step < 6 * STEPS_PER_SECOND; step++) {
        float before_vx = fish->vx, before_vy = fish->vy;
        mechanics_step(&gs, 0, 1);
        if (before_vy == 0.0f && fish->vy < 0.0f) leaps++;
        if (before_vx < 0.0f && fish->vx > 0.0f) turned_right = 1;
        if (before_vx > 0.0f && fish->vx < 0.0f) turned_left = 1;
        if (fish->y < top) top = fish->y;
        CHECK(fabsf(fish->vx) == 120.0f);
        CHECK(fish->y <= water_y);
        CHECK(fish->x >= 400.0f - 0.01f && fish->x + FISH_RENDER_W <= 560.0f + 0.01f);
    }
    CHECK(leaps >= 2 && turned_right && turned_left);
    /* 420 px/s up under 800 px/s²: about 110 px above the water. */
    CHECK(NEAR(water_y - top, 420.0f * 420.0f / (2.0f * 800.0f), 4.0f));

    /* Mid-leap it costs a heart, like the regular fish. */
    for (int n = 0; !(fish->vy < 0.0f) && n < 5 * STEPS_PER_SECOND; n++)
        mechanics_step(&gs, 0, 1);
    CHECK(fish->vy < 0.0f);
    CHECK(touch_costs_heart(&gs, faster_fish_get_hitbox(fish)));
done:
    game_cleanup(&gs);
    return failed;
}

static int birds_patrol_at_their_own_speeds(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, CREATURES_LEVEL, 0) == 0);
    CHECK(gs.world.bird_count == 1 && gs.world.faster_bird_count == 1);
    Bird *bird = &gs.world.birds[0];
    const float bird_x = bird->x, fast_x = gs.world.faster_birds[0].x;
    stand_at(&gs, 1000.0f);

    /* One second: the slow bird covers 45 px, the faster one 80 px. */
    mechanics_step(&gs, 0, STEPS_PER_SECOND);
    CHECK(NEAR(bird->x - bird_x, 45.0f, 0.5f));
    CHECK(NEAR(fast_x - gs.world.faster_birds[0].x, 80.0f, 0.5f));

    /* The hitbox bobs on a sine wave as the bird flies. */
    int min_y = 1000, max_y = -1000;
    for (int step = 0; step < 4 * STEPS_PER_SECOND; step++) {
        mechanics_step(&gs, 0, 1);
        IntRect hit = bird_get_hitbox(bird);
        if (hit.y < min_y) min_y = hit.y;
        if (hit.y > max_y) max_y = hit.y;
    }
    CHECK(max_y - min_y > 10 && max_y - min_y <= 41);

    /* Both turn at the ends of their patrols and stay inside them. */
    int bird_turned = 0, fast_turned = 0;
    for (int step = 0; step < 10 * STEPS_PER_SECOND; step++) {
        mechanics_step(&gs, 0, 1);
        if (bird->vx < 0.0f) bird_turned = 1;
        if (gs.world.faster_birds[0].vx > 0.0f) fast_turned = 1;
        CHECK(bird->x >= -0.01f && bird->x + BIRD_FRAME_W <= 400.0f + 0.01f);
    }
    CHECK(bird_turned && fast_turned);

    /* Touching a bird costs a heart. */
    CHECK(touch_costs_heart(&gs, bird_get_hitbox(bird)));

    /* Draw every creature with the overlay. */
    gs.screen.debug_mode = 1;
    debug_init(&gs.screen.debug);
    stand_at(&gs, 100.0f);
    CHECK(mechanics_frames(&gs, 3) == 3);
    stand_at(&gs, 650.0f);
    gs.world.camera.x = 450.0f;
    CHECK(mechanics_frames(&gs, 3) == 3);
done:
    game_cleanup(&gs);
    return failed;
}

static int bridge_crumbles_under_the_player(void)
{
    int failed = 0;
    GameState gs;
    Player *p = &gs.world.player;
    CHECK(mechanics_open_level(&gs, CREATURES_LEVEL, 1) == 0);
    CHECK(gs.world.bridge_count == 1 && gs.world.bridges[0].brick_count == 8);
    Bridge *bridge = &gs.world.bridges[0];
    const float on_bridge_y = bridge->base_y - p->h + PLAYER_FLOOR_SINK;

    /* Stand on brick 2: the bridge holds the player up... */
    stand_at(&gs, bridge->x + 2 * BRIDGE_TILE_W + BRIDGE_TILE_W / 2.0f - p->w / 2.0f);
    p->y = on_bridge_y;
    mechanics_step(&gs, 0, 1);
    CHECK(p->on_ground && NEAR(p->y, on_bridge_y, 0.01f));
    CHECK(bridge->bricks[2].fall_delay >= 0.0f && !bridge->bricks[2].falling);
    /* ...the debug log names the brick that was touched... */
    int logged = 0;
    for (int i = 0; i < gs.screen.debug.log_count; i++)
        logged |= strstr(gs.screen.debug.log[i].text, "BRIDGE brick[2] touched") != NULL;
    CHECK(logged);
    /* ...for 0.2 s, then the brick drops and the player with it. */
    mechanics_step(&gs, 0, 9);
    CHECK(!bridge->bricks[2].falling && p->on_ground);
    mechanics_step(&gs, 0, 3);
    CHECK(bridge->bricks[2].falling && bridge->bricks[2].y_offset > 0.0f);
    CHECK(!bridge->bricks[0].falling && !bridge->bricks[7].falling);
    mechanics_step(&gs, 0, STEPS_PER_SECOND);
    CHECK(p->on_ground && NEAR(p->y, (float)(FLOOR_Y - p->h + PLAYER_FLOOR_SINK), 0.01f));
    /* Untouched bricks stay put; the fallen one is removed below the screen. */
    mechanics_step(&gs, 0, 2 * STEPS_PER_SECOND);
    CHECK(!bridge->bricks[2].active);
    CHECK(bridge->bricks[0].active && !bridge->bricks[0].falling);
    CHECK(bridge->bricks[7].active && !bridge->bricks[7].falling);
    CHECK(bridge_has_solid_at(bridge, bridge->x + 1.0f) &&
          !bridge_has_solid_at(bridge, bridge->x + 2 * BRIDGE_TILE_W + 1.0f));

    /* Running along the remaining bricks crumbles each one behind the
     * player in turn: a cascade from left to right. */
    stand_at(&gs, bridge->x + 3 * BRIDGE_TILE_W);
    p->y = on_bridge_y;
    const int first_brick = (int)((p->x + p->w / 2.0f - bridge->x) / BRIDGE_TILE_W);
    int touched = 0;
    for (int step = 0; step < STEPS_PER_SECOND && p->y <= on_bridge_y + 0.01f; step++)
        mechanics_step(&gs, PLAYER_INPUT_RIGHT, 1);
    for (int i = first_brick; i < bridge->brick_count; i++)
        touched += bridge->bricks[i].fall_delay >= 0.0f || bridge->bricks[i].falling;
    CHECK(touched >= 2);
    CHECK(bridge->bricks[first_brick].falling || !bridge->bricks[first_brick].active);

    stand_at(&gs, bridge->x);
    gs.world.camera.x = bridge->x - 100.0f;
    CHECK(mechanics_frames(&gs, 2) == 2);

    /* GI-01: span support keeps holding the player when center is over a fallen
     * brick while an edge overlaps an intact neighbour brick. */
    bridge->bricks[0].active = 1;
    bridge->bricks[0].falling = 0;
    bridge->bricks[1].active = 0;
    CHECK(!bridge_has_solid_at(bridge, bridge->x + 1.0f * BRIDGE_TILE_W + 8.0f));
    CHECK(bridge_has_solid_span(bridge,
                                bridge->x + 0.5f * BRIDGE_TILE_W,
                                bridge->x + 1.5f * BRIDGE_TILE_W));
done:
    game_cleanup(&gs);
    return failed;
}

static int water_fish_edge_and_socd_climb_cooldown(void)
{
    int failed = 0;

    /* GI-09: water_update wraps cleanly and reload handles NULL/"" fallback. */
    Water w = {0};
    CHECK(water_init(&w, NULL) == 0 && w.texture == w.default_strip && w.default_strip != NULL);
    water_update(&w, 100.0f);
    CHECK(w.scroll_x >= 0.0f && w.scroll_x < (float)WATER_PERIOD);
    water_reload_texture(&w, NULL, "assets/no-such-water-strip.png");
    CHECK(w.texture == w.default_strip);
    water_reload_texture(&w, NULL, "assets/sprites/foregrounds/lava.png");
    CHECK(w.level_strip != NULL && w.texture == w.level_strip);
    water_reload_texture(&w, NULL, "");
    CHECK(w.level_strip == NULL && w.texture == w.default_strip);
    water_render(&w);
    water_cleanup(&w, NULL);
    CHECK(w.texture == NULL);

    /* Fish patrolling past world bounds clamps within [0, world_w - FISH_RENDER_W]. */
    Fish edge_fish = {.x = 400.0f, .y = 260.0f, .vx = 100.0f,
                      .patrol_x0 = -20.0f, .patrol_x1 = 500.0f, .water_y = 260.0f,
                      .jump_timer = 10.0f};
    fish_update(&edge_fish, 1, 0.2f, 400);
    CHECK(edge_fish.x <= (float)(400 - FISH_RENDER_W) && edge_fish.vx < 0.0f);

    /* GI-16 & GI-17: neutral SOCD cancels opposing left+right, and jump dismount
     * prevents immediate frame-1 climb regrab while Up stays held. */
    const VineDecor vine = {100.0f, 80.0f, 5, VINE_GREEN};
    const PlayerSurfaces surf = {.vines = &vine, .vine_count = 1, .world_w = GAME_W};
    Player p = {0};
    p.w = PLAYER_FRAME_W; p.h = PLAYER_FRAME_H;
    player_apply_default_physics(&p);
    p.x = 92.0f; p.y = 100.0f;
    player_handle_input(&p, NULL, PLAYER_INPUT_LEFT | PLAYER_INPUT_RIGHT, 0, &surf);
    CHECK(p.move_dir == 0);
    player_handle_input(&p, NULL, PLAYER_INPUT_UP, 0, &surf);
    CHECK(p.on_vine == 1);
    player_handle_input(&p, NULL, PLAYER_INPUT_JUMP, 0, &surf);
    CHECK(p.on_vine == 0 && p.climb_grab_cooldown > 0.0f);
    player_handle_input(&p, NULL, PLAYER_INPUT_UP, 0, &surf);
    CHECK(p.on_vine == 0);
done:
    return failed;
}

/*
 * A player standing on a platform 2 px below the bridge's top, over a solid
 * brick, stands on the platform, not the bridge: that is what the landing
 * test decided. The bridge update used to guess again from "feet within 4 px
 * of the bridge top" and crumbled the brick anyway.
 */
static int bridge_ignores_a_player_on_another_surface(void)
{
    int failed = 0;
    GameState gs;
    Player *p = &gs.world.player;
    CHECK(mechanics_open_level(&gs, CREATURES_LEVEL, 0) == 0);
    Bridge *bridge = &gs.world.bridges[0];
    gs.world.platform_count = 1;
    gs.world.platforms[0] = (Platform){.x = bridge->x, .y = bridge->base_y + 2.0f,
                                 .w = bridge->brick_count * BRIDGE_TILE_W, .h = 64};
    stand_at(&gs, bridge->x + 2 * BRIDGE_TILE_W + BRIDGE_TILE_W / 2.0f - p->w / 2.0f);
    p->y = gs.world.platforms[0].y - p->h + PLAYER_FLOOR_SINK;
    mechanics_step(&gs, 0, STEPS_PER_SECOND / 2);
    CHECK(p->on_ground);
    CHECK(NEAR(p->y + p->h - PLAYER_FLOOR_SINK, gs.world.platforms[0].y, 0.01f));
    for (int i = 0; i < bridge->brick_count; i++)
        CHECK(bridge->bricks[i].fall_delay < 0.0f && !bridge->bricks[i].falling);
done:
    game_cleanup(&gs);
    return failed;
}

/*
 * GP-3: a buffered jump that triggers on the landing frame must clear the
 * landed float-platform and bridge indices before post-step updates run, so
 * the airborne jump is never carried by a moving platform or triggers crumble.
 */
static int buffered_jump_off_moving_surface_leaves_support(void)
{
    int failed = 0;
    int gs_open = 0;
    GameState gs;
    Player p;
    memset(&p, 0, sizeof(p));
    p.w = PLAYER_FRAME_W;
    p.h = PLAYER_FRAME_H;
    player_apply_default_physics(&p);

    FloatPlatform fp;
    float_platform_init(&fp, FLOAT_PLATFORM_STATIC, 80.0f, 120.0f, 4, 0.0f, NULL, 0.0f, 0.0f);
    p.x = 90.0f;
    p.y = fp.y - p.h + PLAYER_FLOOR_SINK - 1.0f;
    p.vy = 100.0f;
    p.on_ground = 0;
    p.jump_buffer_timer = 0.08f;

    PlayerSurfaces on_fp = {
        .float_platforms = &fp, .float_platform_count = 1, .world_w = 800
    };
    PlayerLanding landed = {0};
    player_update(&p, GAME_FIXED_STEP, NULL, &on_fp, -1, &landed);
    CHECK(!p.on_ground && p.vy == JUMP_VY);
    CHECK(landed.float_platform == -1 && landed.bridge == -1);

    Bridge br;
    memset(&br, 0, sizeof(br));
    br.x = 80.0f;
    br.base_y = 120.0f;
    br.brick_count = 4;
    for (int i = 0; i < br.brick_count; i++) {
        br.bricks[i].active = 1;
        br.bricks[i].fall_delay = -1.0f;
    }
    p.x = 90.0f;
    p.y = br.base_y - p.h + PLAYER_FLOOR_SINK - 1.0f;
    p.vy = 100.0f;
    p.on_ground = 0;
    p.jump_buffer_timer = 0.08f;
    PlayerSurfaces on_br = { .bridges = &br, .bridge_count = 1, .world_w = 800 };
    player_update(&p, GAME_FIXED_STEP, NULL, &on_br, -1, &landed);
    CHECK(!p.on_ground && p.vy == JUMP_VY);
    CHECK(landed.bridge == -1 && landed.float_platform == -1);

    /* End-to-end GameState check: buffered jump off a rail platform is not
     * nudged by the platform's movement on the jump-off step. */
    CHECK(mechanics_open_level(&gs, CREATURES_LEVEL, 0) == 0);
    gs_open = 1;
    gs.world.rail_count = 1;
    Rail *rail = &gs.world.rails[0];
    memset(rail, 0, sizeof(*rail));
    rail->count = 2;
    rail->closed = 0;
    rail->end_cap = 1;
    rail->tiles[0] = (RailTile){80, 120, RAIL_E};
    rail->tiles[1] = (RailTile){128, 120, RAIL_W};
    gs.world.float_platform_count = 1;
    FloatPlatform *rfp = &gs.world.float_platforms[0];
    float_platform_init(rfp, FLOAT_PLATFORM_RAIL, 80.0f, 120.0f, 4, 0.0f, rail, 0.0f, 12.0f);
    gs.world.player.x = rfp->x + 4.0f;
    gs.world.player.y = rfp->y - gs.world.player.h + PLAYER_FLOOR_SINK - 1.0f;
    gs.world.player.vx = 0.0f;
    gs.world.player.vy = 100.0f;
    gs.world.player.on_ground = 0;
    gs.world.player.jump_buffer_timer = 0.08f;
    gs.screen.loop.fp_prev_riding = -1;
    float start_x = gs.world.player.x;
    mechanics_step(&gs, 0, 1);
    CHECK(!gs.world.player.on_ground && gs.world.player.vy == JUMP_VY);
    CHECK(gs.screen.loop.fp_prev_riding == -1);
    CHECK(NEAR(gs.world.player.x, start_x, 0.001f));
done:
    if (gs_open) game_cleanup(&gs);
    return failed;
}

/*
 * GP-5: riding a downward-moving float platform must keep the rider attached
 * even when another surface sits within one gravity step (~0.22 px) below.
 */
static int downward_float_platform_stay_on_beats_nearby_lower_surface(void)
{
    int failed = 0;
    Player p;
    memset(&p, 0, sizeof(p));
    p.w = PLAYER_FRAME_W;
    p.h = PLAYER_FRAME_H;
    player_apply_default_physics(&p);

    FloatPlatform fps[2];
    float_platform_init(&fps[0], FLOAT_PLATFORM_STATIC, 80.0f, 101.6f, 4, 0.0f, NULL, 0.0f, 0.0f);
    float_platform_init(&fps[1], FLOAT_PLATFORM_STATIC, 80.0f, 101.5f, 4, 0.0f, NULL, 0.0f, 0.0f);
    fps[1].prev_y = 100.0f;  /* moved down 1.5 px last step; rider carried to 101.5 */

    Platform lower_plat = { .x = 80.0f, .y = 101.6f, .w = 64, .h = 16 };
    PlayerSurfaces surfaces = {
        .platforms = &lower_plat, .platform_count = 1,
        .float_platforms = fps, .float_platform_count = 2,
        .world_w = 800,
    };

    p.x = 90.0f;
    p.y = fps[1].y - p.h + PLAYER_FLOOR_SINK;
    p.vy = 0.0f;
    p.on_ground = 1;
    PlayerLanding landed = {0};
    player_update(&p, GAME_FIXED_STEP, NULL, &surfaces, 1, &landed);
    CHECK(p.on_ground && p.vy == 0.0f);
    CHECK(landed.float_platform == 1);
    CHECK(NEAR(p.y + p.h - PLAYER_FLOOR_SINK, fps[1].y, 0.001f));
done:
    return failed;
}

/*
 * After losing a life far from the respawn point, and after Retry, the
 * camera is already on the respawn point; it used to pan back across the
 * level from where the player died.
 */
static int camera_jumps_to_the_respawn_point(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, CREATURES_LEVEL, 0) == 0);
    stand_at(&gs, 1200.0f);
    gs.world.player.y = 0.0f;   /* above every enemy and hazard */
    gs.world.camera.x = 1000.0f;
    mechanics_step(&gs, 0, 1);
    CHECK(gs.world.camera.x > 900.0f);

    /* Lose a life with the respawn back at the level start (x = 48, where
     * the camera rests at 0), not at the screen checkpoint just saved. */
    gs.world.respawn_x = 48.0f;
    gs.world.respawn_y = 252.0f;
    gs.world.hearts = 1;
    gs.world.player.hurt_timer = 0.0f;
    gs.screen.coin_streak = (CoinStreak){.count = 5, .last_step = gs.world.sim_steps};
    apply_damage(&gs, 1, 0, 0.0f, 0.0f);
    CHECK(NEAR(gs.world.player.x, 48.0f + (TILE_SIZE - gs.world.player.w) / 2.0f, 0.01f));
    CHECK(gs.world.camera.x == 0.0f);
    /* A new life's first coin plays the chime at its own pitch. */
    CHECK(gs.screen.coin_streak.count == 0);

    /* Retry after game over does the same. */
    gs.world.camera.x = 1000.0f;
    gs.world.lives = 0;
    gs.world.hearts = 1;
    apply_damage(&gs, 1, 0, 0.0f, 0.0f);
    CHECK(gs.screen.game_over);
    /* The overlay holds the step clock, so only a reset ends the streak. */
    gs.screen.coin_streak = (CoinStreak){.count = 5, .last_step = gs.world.sim_steps};
    game_restart_after_game_over(&gs);
    CHECK(!gs.screen.game_over && gs.world.camera.x == 0.0f);
    CHECK(gs.screen.coin_streak.count == 0 &&
          coin_streak_pitch(&gs.screen.coin_streak, gs.world.sim_steps) == 1.0f);
done:
    game_cleanup(&gs);
    return failed;
}

/* Where the camera rests for the player's current position: centred on
 * the player, clamped to the world (no lookahead: these players stand still). */
static float resting_camera_x(const GameState *gs)
{
    float x = gs->world.player.x + gs->world.player.w * 0.5f - GAME_W * 0.5f;
    if (x < 0.0f) x = 0.0f;
    if (x > (float)(gs->world.runtime.world_w - GAME_W)) x = (float)(gs->world.runtime.world_w - GAME_W);
    return x;
}

/*
 * A level that starts far from x = 0 shows its start on the very first
 * frame: game_init snaps the camera instead of leaving it at 0 for the
 * easing to pan across. A phase transition and an F8 experiment restart
 * place the player the same way, so they snap too.
 */
static int level_start_shows_the_start_at_once(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, FAR_START_LEVEL, 1) == 0);
    float rest = resting_camera_x(&gs);
    CHECK(rest > 600.0f);
    CHECK(gs.world.camera.x == rest);
    /* One idle step leaves it there: nothing was left to ease toward. */
    mechanics_step(&gs, 0, 1);
    CHECK(NEAR(gs.world.camera.x, rest, 0.5f));

    /* F8 restarts at the start: the camera follows at once. */
    gs.world.camera.x = 0.0f;
    CHECK(game_experiment_begin(&gs) == 0);
    CHECK(gs.world.camera.x == resting_camera_x(&gs) && gs.world.camera.x > 600.0f);
    game_cleanup(&gs);

    /* A phase transition puts the camera on the new level's start, not
     * where the old level's camera happened to be. */
    CHECK(mechanics_open_level(&gs, TRANSITION_LEVEL, 0) == 0);
    gs.world.camera.x = 300.0f;
    game_complete_level(&gs);
    CHECK(game_load_next_phase(&gs) == 0);
    CHECK(gs.world.camera.x == resting_camera_x(&gs));
done:
    game_cleanup(&gs);
    return failed;
}

/*
 * game_resume_apply accepts only a Continue point this exact level file
 * could have produced, and otherwise changes nothing. The transition
 * fixture has one authored checkpoint at (304, 252) and no coins.
 */
static int continue_point_must_fit_the_level(void)
{
    int failed = 0;
    GameState gs;
    GameResume good, bad;
    CHECK(mechanics_open_level(&gs, TRANSITION_LEVEL, 0) == 0);
    snprintf(gs.screen.profile_level_key, sizeof(gs.screen.profile_level_key), "levels/transition.toml");
    game_resume_capture(&gs, &good);
    good.checkpoint = 0;
    good.respawn_x = 304.0f;
    good.respawn_y = 252.0f;
    good.score = 70;
    good.lives = 1;

#define REJECTS(change) do { bad = good; change; \
        CHECK(game_resume_apply(&gs, &bad) == -1); \
        CHECK(gs.world.score == 0 && !gs.screen.resumed && gs.world.checkpoint_index == -1); } while (0)
    REJECTS(snprintf(bad.path, sizeof(bad.path), "levels/other.toml"));
    REJECTS(bad.level_hash ^= 1);          /* the file changed since */
    REJECTS(bad.checkpoint = 1);           /* only checkpoint 0 exists */
    REJECTS(bad.respawn_x = 305.0f);       /* not where checkpoint 0 is */
    REJECTS(bad.checkpoint = -1);          /* no checkpoint: must be the start */
    REJECTS(bad.coins = 1);                /* the fixture places no coins */
    REJECTS(bad.level_score_start = 71);   /* more than the run's score */
#undef REJECTS

    CHECK(game_resume_apply(&gs, &good) == 0);
    CHECK(gs.screen.resumed && gs.world.score == 70 && gs.world.lives == 1 && gs.world.checkpoint_index == 0);
    CHECK(NEAR(gs.world.player.x, 304.0f + (TILE_SIZE - gs.world.player.w) / 2.0f, 0.01f));
    CHECK(gs.world.checkpoint_feedback_kind == CHECKPOINT_FEEDBACK_RESPAWN);
    CHECK(gs.world.camera.x == resting_camera_x(&gs));
done:
    game_cleanup(&gs);
    return failed;
}

/*
 * In a level without authored checkpoints the respawn point is chosen by
 * the automatic screen checkpoints. A Continue point for such a level is
 * accepted only if they could have chosen it: the level start, or a safe
 * column on their search grid at or before a screen already entered.
 */
static int automatic_continue_point_must_be_one_the_game_saves(void)
{
    int failed = 0;
    GameState gs;
    GameResume good, bad;
    CHECK(mechanics_open_level(&gs, HAZARDS_LEVEL, 0) == 0);
    CHECK(((const LevelDef *)gs.world.runtime.current_level)->checkpoint_count == 0);
    snprintf(gs.screen.profile_level_key, sizeof(gs.screen.profile_level_key), "levels/hazards.toml");

    /* Walk into the second screen: the game saves its own point there. */
    stand_at(&gs, (float)GAME_W + 40.0f);
    mechanics_step(&gs, 0, 1);
    CHECK(gs.world.legacy_checkpoint_screen == 1);
    CHECK(gs.world.respawn_x > 0.0f && gs.world.respawn_x <= (float)GAME_W);
    game_resume_capture(&gs, &good);
    game_cleanup(&gs);

    CHECK(mechanics_open_level(&gs, HAZARDS_LEVEL, 0) == 0);
    snprintf(gs.screen.profile_level_key, sizeof(gs.screen.profile_level_key), "levels/hazards.toml");
#define REJECTS(change) do { bad = good; change; \
        CHECK(game_resume_apply(&gs, &bad) == -1); \
        CHECK(!gs.screen.resumed); } while (0)
    REJECTS(bad.respawn_x = 320.0f);            /* over the floor gap at 320 */
    REJECTS(bad.respawn_x += 3.0f);             /* off the 8 px search grid */
    REJECTS(bad.respawn_x = 3.0f * GAME_W);     /* beyond the screen entered */
    REJECTS(bad.legacy_screen = 6);             /* the level has screens 0..5 */
    REJECTS(bad.legacy_screen = 0);             /* no screen entered, yet not at the start */
    REJECTS(bad.respawn_y += 1.0f);             /* automatic points keep the start's y */
#undef REJECTS
    CHECK(game_resume_apply(&gs, &good) == 0);
    CHECK(gs.screen.resumed && gs.world.respawn_x == good.respawn_x);

    /* The level start is always acceptable, whatever screen was reached. */
    {
        float start_x, start_y;
        level_effective_spawn((const LevelDef *)gs.world.runtime.current_level, &start_x, &start_y);
        bad = good;
        bad.respawn_x = start_x;
        bad.legacy_screen = 4;
        gs.screen.resumed = 0;
        CHECK(game_resume_apply(&gs, &bad) == 0);
    }

    /* A stored point never claims more lives than MAX_LIVES. */
    gs.world.lives = 5000;
    game_resume_capture(&gs, &bad);
    CHECK(bad.lives == MAX_LIVES);
done:
    game_cleanup(&gs);
    return failed;
}

/*
 * Time trial: game_frame records one sample per fixed step, the finished
 * run becomes a track, and racing it shows sample n - 1 after n steps.
 * A continued run, Retry and the length cap all behave as documented, and
 * frames with the ghost drawn (also in high contrast and reduced motion)
 * render through the production path.
 */
/*
 * F8 restarts the level for a recording, and a replayed experiment starts
 * the same way. The simulated clock (which times the checkpoint banners)
 * used to keep counting from the first attempt, so a restarted run did
 * not see the clock the original saw. Applying a level now restarts it.
 */
static int experiment_restart_resets_the_step_clock(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, CREATURES_LEVEL, 1) == 0);
    CHECK(game_checkpoint_clock_ms(&gs) == 0);
    mechanics_step(&gs, 0, 90);
    CHECK(game_checkpoint_clock_ms(&gs) == 1500);  /* 90 steps of 1000/60 ms */
    CHECK(game_experiment_begin(&gs) == 0);
    CHECK(game_checkpoint_clock_ms(&gs) == 0);
    mechanics_step(&gs, 0, 3);
    CHECK(game_checkpoint_clock_ms(&gs) == 50);
done:
    game_cleanup(&gs);
    return failed;
}

static int ghost_records_and_races_the_best_run(void)
{
    int failed = 0;
    GameState gs;
    static GameProfile profile;
    GameGhostTrack run = {0}, copy = {0};
    char *text = malloc(GHOST_TEXT_MAX);
    game_profile_init(&profile);
    CHECK(text && mechanics_open_level(&gs, CLIMBING_LEVEL, 0) == 0);
    gs.screen.profile = &profile;
    snprintf(gs.screen.profile_level_key, sizeof(gs.screen.profile_level_key), "levels/ghost_test.toml");
    CHECK(game_ghost_begin(&gs) == 0 && gs.screen.ghost->recording && gs.screen.ghost->step == 0);
    CHECK(game_ghost_current(&gs) == NULL);  /* no best run yet */

    /* Run right for 40 whole frames: one step and one sample each. */
    gs.screen.replay_held_mask = PLAYER_INPUT_RIGHT;
    CHECK(mechanics_frames(&gs, 40) == 40);
    gs.screen.replay_held_mask = 0;
    CHECK(gs.screen.ghost->step == 40 && gs.screen.ghost->run_count == 40);
    const GhostSample *last = &gs.screen.ghost->run[39];
    CHECK((int)last->x - GHOST_COORD_OFFSET == (int)gs.world.player.x);
    CHECK((int)last->y - GHOST_COORD_OFFSET == (int)gs.world.player.y);
    CHECK(!(last->cell & GHOST_CELL_FACING_LEFT) && gs.screen.ghost->run[0].x < last->x);
    CHECK((last->cell & (GHOST_CELL_FACING_LEFT - 1)) ==
          (gs.world.player.frame.y / GHOST_SHEET_FRAME) * GHOST_SHEET_COLS + gs.world.player.frame.x / GHOST_SHEET_FRAME);

    /* Finish: the recording becomes a track bound to this level file. */
    game_complete_level(&gs);
    CHECK(game_ghost_take_run(&gs, &run) == 0 && run.count == 40);
    CHECK(run.time == gs.screen.completion.elapsed && run.time > 0.6f && run.level_hash == gs.world.source_level_hash);
    CHECK(!strcmp(run.level, "levels/ghost_test.toml"));

    /* The text format round-trips every sample. */
    CHECK(game_ghost_encode(&run, text, GHOST_TEXT_MAX) == 0 && game_ghost_decode(&copy, text) == 0);
    CHECK(copy.count == 40 && copy.time == run.time && copy.level_hash == run.level_hash);
    for (int i = 0; i < 40; i++)
        CHECK(copy.samples[i].x == run.samples[i].x && copy.samples[i].y == run.samples[i].y &&
              copy.samples[i].cell == run.samples[i].cell);

    /* Retry: a fresh attempt races the run just made. */
    gs.screen.completion.complete = 0;
    gs.screen.game_over = 1;
    game_restart_after_game_over(&gs);
    CHECK(gs.screen.ghost->step == 0 && gs.screen.ghost->run_count == 0 && gs.screen.ghost->recording);
    game_ghost_set_best(&gs, &run);
    CHECK(run.samples == NULL && gs.screen.ghost->best.count == 40);
    CHECK(game_ghost_current(&gs) == &gs.screen.ghost->best.samples[0]);
    CHECK(game_ghost_previous(&gs) == &gs.screen.ghost->best.samples[0]);
    CHECK(mechanics_frames(&gs, 10) == 10);
    CHECK(game_ghost_current(&gs) == &gs.screen.ghost->best.samples[9]);
    /* Drawn between this sample and the one before, like the player. */
    CHECK(game_ghost_previous(&gs) == &gs.screen.ghost->best.samples[8]);
    profile.data.settings.ghost = 0;
    CHECK(game_ghost_current(&gs) == NULL);  /* Ghost: Off */
    profile.data.settings.ghost = 1;
    /* High contrast and reduced motion draw it their own way. */
    profile.data.settings.high_contrast = profile.data.settings.reduced_motion = 1;
    CHECK(mechanics_frames(&gs, 2) == 2);
    profile.data.settings.high_contrast = profile.data.settings.reduced_motion = 0;
    gs.screen.ghost->step = 41;
    CHECK(game_ghost_current(&gs) == NULL);  /* the best run already finished */

    /* A continued run is not a whole run: it stops recording. */
    gs.screen.resumed = 1;
    CHECK(mechanics_frames(&gs, 1) == 1 && !gs.screen.ghost->recording);
    game_complete_level(&gs);
    CHECK(game_ghost_take_run(&gs, &run) == -1);
    gs.screen.completion.complete = 0;

    /* Past GHOST_MAX_STEPS the recording stops rather than grow. */
    gs.screen.resumed = 0;
    game_ghost_restart(&gs);
    gs.screen.ghost->run_count = GHOST_MAX_STEPS;
    game_ghost_step(&gs);
    CHECK(!gs.screen.ghost->recording && gs.screen.ghost->run_count == GHOST_MAX_STEPS);
done:
    game_ghost_track_free(&run);
    game_ghost_track_free(&copy);
    free(text);
    game_cleanup(&gs);
    return failed;
}

/* ------------------------------------------------------------------ */
/* Debug overlay                                                       */
/* ------------------------------------------------------------------ */

static int debug_log_is_a_bounded_ring(void)
{
    int failed = 0;
    GameState gs;
    CHECK(mechanics_open_level(&gs, CREATURES_LEVEL, 1) == 0);
    DebugOverlay *dbg = &gs.screen.debug;
    debug_init(dbg);
    CHECK(dbg->log_count == 0 && dbg->fps_display == 0);

    /* Ten messages into eight slots: the two oldest are overwritten. */
    for (int i = 0; i < 10; i++) debug_log(dbg, "event %d", i);
    CHECK(dbg->log_count == DEBUG_LOG_MAX_ENTRIES);
    int newest = (dbg->log_head + DEBUG_LOG_MAX_ENTRIES - 1) % DEBUG_LOG_MAX_ENTRIES;
    CHECK(strcmp(dbg->log[newest].text, "event 9") == 0);
    CHECK(strcmp(dbg->log[dbg->log_head].text, "event 2") == 0);
    /* Long messages are cut to the slot, never overflow it. */
    debug_log(dbg, "%0*d", 200, 7);
    newest = (dbg->log_head + DEBUG_LOG_MAX_ENTRIES - 1) % DEBUG_LOG_MAX_ENTRIES;
    CHECK(strlen(dbg->log[newest].text) == DEBUG_LOG_MSG_LEN - 1);

    /* Messages age with game time; the counters refresh twice a second. */
    dbg->fps_prev_ticks -= 2 * DEBUG_FPS_SAMPLE_MS;
    debug_update(dbg, 0.5f);
    CHECK(dbg->fps_frame_count == 0 && dbg->fps_display >= 0);
    CHECK(NEAR(dbg->frame_ms, 500.0f, 0.01f) && NEAR(dbg->frame_ms_display, 500.0f, 0.01f));
    CHECK(dbg->mem_mb >= 0.0f);
    for (int i = 0; i < dbg->log_count; i++) CHECK(NEAR(dbg->log[i].age, 0.5f, 0.001f));

    /* Draw with fresh, fading and expired messages, a hurt player and an
     * authored checkpoint, so every optional panel line appears. */
    debug_log(dbg, "fresh");
    dbg->log[0].age = DEBUG_LOG_DISPLAY_SEC - 0.5f;
    dbg->log[1].age = DEBUG_LOG_DISPLAY_SEC + 1.0f;
    gs.world.player.hurt_timer = 1.0f;
    gs.world.checkpoint_index = 0;
    gs.screen.loop.fp_prev_riding = 0;
    BeginDrawing();
    BeginTextureMode(gs.screen.frame_target);
    debug_render(dbg, gs.screen.hud.font, &gs, 0);
    EndTextureMode();
    EndDrawing();
    gs.world.checkpoint_index = -1;
    gs.screen.loop.fp_prev_riding = -1;
    /* An empty panel draws nothing and takes no height. */
    CHECK(debug_draw_panel(gs.screen.hud.font, 0, 0, 0, NULL, NULL, 0) == 0);
    debug_cleanup(dbg);
done:
    game_cleanup(&gs);
    return failed;
}

/* ------------------------------------------------------------------ */

static int setup_window(void)
{
    if (display_open(GAME_W, GAME_H, "gameplay mechanics", 1, 0)) return 1;
    input_open(GAME_W, GAME_H);
    game_input_test_set_physical_state(0, 0);
    return audio_open() != 0;
}

/* ------------------------------------------------------------------ */
/* Parallax and render smoke                                           */
/* ------------------------------------------------------------------ */

/*
 * Each background layer scrolls at speed × camera and wraps every tex_w
 * pixels, so its tiles always cover the canvas. A missing image leaves its
 * layer empty instead of failing the level.
 */
static int parallax_scrolls_and_wraps(void)
{
    int failed = 0;
    ParallaxSystem ps = {0};
    ParallaxLayer layer = {.tex_w = 384, .speed = 0.5f};
    CHECK(parallax_layer_offset(&layer, 100) == 50);
    CHECK(parallax_layer_offset(&layer, 1000) == 500 % 384);   /* wrapped */
    CHECK(parallax_layer_offset(&layer, 768) == 0);            /* one tile exactly */
    CHECK(parallax_layer_offset(&layer, -10) == 384 - 5);      /* never negative */
    layer.speed = 0.0f;
    CHECK(parallax_layer_offset(&layer, 5000) == 0);           /* static sky */
    layer.tex_w = 0;
    CHECK(parallax_layer_offset(&layer, 100) == 0);            /* failed image */
    /* For every camera, the first tile starts at or left of x = 0 and
     * reaches past it, so no gap opens at the left edge. */
    layer = (ParallaxLayer){.tex_w = 384, .speed = 0.38f};
    for (int cam = 0; cam < 4000; cam += 37) {
        int offset = parallax_layer_offset(&layer, cam);
        CHECK(offset >= 0 && offset < layer.tex_w && -offset + layer.tex_w > 0);
    }

    const char paths[2][64] = {"assets/sprites/backgrounds/sky_blue.png",
                               "assets/sprites/backgrounds/missing_layer.png"};
    const float speeds[2] = {0.0f, 0.25f};
    parallax_init_from_def(&ps, NULL, paths, speeds, 2);  /* NULL: no asset cache */
    CHECK(ps.count == 2);
    CHECK(ps.layers[0].texture && ps.layers[0].tex_w > 0 && ps.layers[0].speed == 0.0f);
    CHECK(!ps.layers[1].texture && ps.layers[1].tex_w == 0 && ps.layers[1].speed == 0.25f);
    /* The sky has no transparent pixel, so it is drawn without blending;
     * a cloud layer and a missing file keep blending on. */
    CHECK(ps.layers[0].opaque == 1 && ps.layers[1].opaque == 0);
    CHECK(image_file_is_opaque("assets/sprites/backgrounds/clouds_mg_1.png") == 0);
    CHECK(image_file_is_opaque("assets/sprites/backgrounds/missing_layer.png") == 0);
    /* Each layer draws only the band of rows with a visible pixel: all 216
     * for the sky, rows 165..215 for the low cloud band. */
    CHECK(ps.layers[0].first_row == 0 && ps.layers[0].row_count == ps.layers[0].tex_h);
    int first = -1, rows = -1;
    CHECK(image_file_visible_rows("assets/sprites/backgrounds/clouds_mg_1.png",
                                  &first, &rows) == 1);
    CHECK(first == 165 && rows == 51);
    /* A file that cannot be read leaves both numbers alone. */
    CHECK(image_file_visible_rows("assets/sprites/backgrounds/missing_layer.png",
                                  &first, &rows) == 0);
    CHECK(first == 165 && rows == 51);
    /* A fully transparent image has no visible rows or columns. */
    CHECK(image_file_visible_rows("tests/fixtures/images/transparent.png",
                                  &first, &rows) == 1);
    CHECK(first == 0 && rows == 0);

    /* image_file_metrics captures horizontal bounds and bottom opacity too. */
    ImageMetrics m = { .opaque = 7, .first_col = 7, .col_count = 7, .opaque_from_row = 7 };
    CHECK(image_file_metrics("assets/sprites/backgrounds/missing_layer.png", &m) == 0);
    CHECK(m.opaque == 7 && m.first_col == 7 && m.col_count == 7 && m.opaque_from_row == 7);

    CHECK(image_file_metrics("tests/fixtures/images/transparent.png", &m) == 1);
    CHECK(m.opaque == 0 && m.first_row == 0 && m.row_count == 0 &&
          m.first_col == 0 && m.col_count == 0 && m.opaque_from_row > 0);

    CHECK(image_file_metrics("assets/sprites/backgrounds/sky_blue.png", &m) == 1);
    CHECK(m.opaque == 1 && m.first_row == 0 && m.row_count == 216 &&
          m.first_col == 0 && m.col_count == 384 && m.opaque_from_row == 0);

    CHECK(image_file_metrics("assets/sprites/backgrounds/clouds_mg_1.png", &m) == 1);
    CHECK(m.opaque == 0 && m.first_row == 165 && m.row_count == 51 &&
          m.first_col == 0 && m.col_count == 384 && m.opaque_from_row == 209);

    CHECK(image_file_metrics("assets/sprites/backgrounds/clouds_lonely.png", &m) == 1);
    CHECK(m.opaque == 0 && m.first_row == 39 && m.row_count == 31 &&
          m.first_col == 213 && m.col_count == 89 && m.opaque_from_row == 216);

    /* Default 7-layer stack trims rows occluded behind later opaque bands
     * (keeping +1 row overlap) and records sparse horizontal column bounds. */
    parallax_cleanup(&ps, NULL);
    parallax_init(&ps, NULL);
    CHECK(ps.count == 7);
    CHECK(ps.layers[0].first_row == 0 && ps.layers[0].row_count == 104);
    CHECK(ps.layers[1].first_row == 47 && ps.layers[1].row_count == 73);
    CHECK(ps.layers[5].first_col == 213 && ps.layers[5].col_count == 89);
    BeginDrawing();
    parallax_render(&ps, 0);
    parallax_render(&ps, 800);
    EndDrawing();
    parallax_cleanup(&ps, NULL);

    /* Mixed-height stack (as in labs/06_camera.toml): an opaque 320x180
     * foreground layer covers the entire 384x216 sky behind it (0 rows). */
    const char mixed_paths[2][64] = {"assets/sprites/backgrounds/sky_blue.png",
                                     "assets/sprites/backgrounds/forest_leafs.png"};
    const float mixed_speeds[2] = {0.0f, 0.1f};
    parallax_init_from_def(&ps, NULL, mixed_paths, mixed_speeds, 2);
    CHECK(ps.count == 2);
    CHECK(ps.layers[0].row_count == 0);
    CHECK(ps.layers[1].opaque == 1 && ps.layers[1].row_count == 180);
    (void)texture_take_switches();
    BeginDrawing();
    parallax_render(&ps, 0);
    EndDrawing();
    CHECK(texture_take_switches() == 1);

    /* Partial opaque bottom band (opaque_from_row > 0) trims only the occluded
     * lower rows of sky_blue behind clouds_mg_1.png, keeping visible rows above. */
    const char partial_paths[2][64] = {"assets/sprites/backgrounds/sky_blue.png",
                                       "assets/sprites/backgrounds/clouds_mg_1.png"};
    const float partial_speeds[2] = {0.0f, 0.5f};
    parallax_cleanup(&ps, NULL);
    parallax_init_from_def(&ps, NULL, partial_paths, partial_speeds, 2);
    CHECK(ps.count == 2);
    CHECK(ps.layers[1].opaque_from_row > 0 && ps.layers[1].opaque_from_row < ps.layers[1].tex_h);
    CHECK(ps.layers[0].row_count > 0 && ps.layers[0].row_count < ps.layers[0].tex_h);

    /* Sparse horizontal layer (clouds_lonely: first_col=213, col_count=89):
     * when scrolled offscreen-left at cam_x so the leftmost wrapped tile ends
     * at <= 0, only the next wrapped tile (or 0 draws if none reaches >= 0) draws. */
    const char sparse_paths[1][64] = {"assets/sprites/backgrounds/clouds_lonely.png"};
    const float sparse_speeds[1] = {1.0f};
    parallax_cleanup(&ps, NULL);
    parallax_init_from_def(&ps, NULL, sparse_paths, sparse_speeds, 1);
    CHECK(ps.count == 1 && ps.layers[0].first_col > 0);
    (void)texture_take_switches();
    BeginDrawing();
    parallax_render(&ps, ps.layers[0].first_col + ps.layers[0].col_count);
    EndDrawing();
    CHECK(texture_take_switches() == 1);
done:
    parallax_cleanup(&ps, NULL);
    if (!failed && ps.count != 0) failed = 1;
    return failed;
}

/*
 * game_render_frame and the overlays in render_overlay.c must present a
 * frame in every overlay state: plain play, pause, game over, completion
 * with and without a next level, a failed next level, and the settings
 * panel on top. A draw path that failed would leave the frame unpresented
 * or ask for a fatal route.
 */
static int every_overlay_state_renders(void)
{
    int failed = 0;
    GameState gs;
    static GameProfile profile;
    SettingsMenu settings = {0};
    CHECK(mechanics_open_level(&gs, HAZARDS_LEVEL, 1) == 0);
    game_profile_init(&profile);
    gs.screen.profile = &profile;
    gs.screen.settings_menu = &settings;

    CHECK(game_overlay_state(&gs) == GAME_OVERLAY_NONE);
    CHECK(game_render_frame(&gs, 0, GAME_FIXED_STEP) == 1);
    game_overlay_toggle_pause(&gs);
    CHECK(game_overlay_state(&gs) == GAME_OVERLAY_PAUSED);
    CHECK(game_render_frame(&gs, 0, GAME_FIXED_STEP) == 1);
    game_overlay_resume(&gs);

    gs.screen.game_over = 1;
    CHECK(game_overlay_state(&gs) == GAME_OVERLAY_GAME_OVER);
    CHECK(game_render_frame(&gs, 0, GAME_FIXED_STEP) == 1);
    gs.screen.game_over = 0;

    gs.screen.completion.complete = 1;
    gs.screen.completion.pending_next_phase = 1;
    CHECK(game_overlay_state(&gs) == GAME_OVERLAY_LEVEL_COMPLETE);
    CHECK(game_render_frame(&gs, 0, GAME_FIXED_STEP) == 1);
    gs.screen.completion.next_phase_failed = 1;
    CHECK(game_render_frame(&gs, 0, GAME_FIXED_STEP) == 1);
    gs.screen.completion.pending_next_phase = gs.screen.completion.next_phase_failed = 0;
    CHECK(game_render_frame(&gs, 0, GAME_FIXED_STEP) == 1);  /* final level */
    gs.screen.completion.complete = 0;

    settings_menu_open(&settings);
    CHECK(game_render_frame(&gs, 0, GAME_FIXED_STEP) == 1);
    settings.page = 1;
    CHECK(game_render_frame(&gs, 0, GAME_FIXED_STEP) == 1);
    CHECK(gs.screen.route == GAME_ROUTE_NONE);
done:
    settings_menu_cleanup(&settings);
    gs.screen.settings_menu = NULL;
    gs.screen.profile = NULL;
    game_cleanup(&gs);
    return failed;
}

/* Every case shares the one window, so each one starts from empty input
 * queues and no held physical keys. */
static void mechanics_after_each(void)
{
    input_clear();
    game_input_test_set_physical_state(0, 0);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    static const TestCase cases[] = {
#define CASE TEST_CASE
        CASE(climbing_ladder_rope_and_vine),
        CASE(knockback_throws_a_climber_off),
        CASE(climb_grab_zones_cover_every_tile),
        CASE(climb_grab_picks_the_first_overlap),
        CASE(climb_update_moves_clamps_and_lets_go),
        CASE(climb_controls_follow_the_input),
        CASE(climb_a_whole_vine_up_and_down),
        CASE(blue_flame_erupts_on_a_cycle_and_burns),
        CASE(axe_traps_swing_spin_and_hit),
        CASE(spikes_hurt_once_per_invincibility),
        CASE(damage_comes_only_from_live_boxes),
        CASE(hurt_blink_honours_reduced_motion),
        CASE(spike_blocks_follow_their_rails),
        CASE(reduced_motion_does_not_change_the_run),
        CASE(debug_boxes_are_the_boxes_that_hurt),
        CASE(jumping_spider_leaps_the_gap),
        CASE(jumping_spider_minimum_speed_clears_a_gap),
        CASE(spider_keeps_its_authored_speed),
        CASE(spiders_update_patrols_and_animates),
        CASE(spiders_turn_at_floor_gaps),
        CASE(fish_leap_from_the_water_and_patrol),
        CASE(faster_fish_leap_higher_and_patrol_faster),
        CASE(birds_patrol_at_their_own_speeds),
        CASE(birds_update_patrols_and_turns),
        CASE(bird_wings_beat_at_each_variant_rate),
        CASE(bird_hitbox_rides_the_sine_wave),
        CASE(bird_variant_uses_its_spec),
        CASE(bridge_crumbles_under_the_player),
        CASE(water_fish_edge_and_socd_climb_cooldown),
        CASE(bridge_ignores_a_player_on_another_surface),
        CASE(buffered_jump_off_moving_surface_leaves_support),
        CASE(downward_float_platform_stay_on_beats_nearby_lower_surface),
        CASE(camera_jumps_to_the_respawn_point),
        CASE(level_start_shows_the_start_at_once),
        CASE(continue_point_must_fit_the_level),
        CASE(automatic_continue_point_must_be_one_the_game_saves),
        CASE(ghost_records_and_races_the_best_run),
        CASE(experiment_restart_resets_the_step_clock),
        CASE(debug_log_is_a_bounded_ring),
        CASE(parallax_scrolls_and_wraps),
        CASE(every_overlay_state_renders),
        CASE(replay_scripts_drive_the_game),
        CASE(replay_scripts_reject_malformed_files),
        CASE(committed_replay_reaches_the_recorded_state),
        CASE(thin_modules_cover_their_branches),
        CASE(hud_frame_matches_its_snapshot),
        CASE(level_frame_matches_its_snapshot),
        CASE(fog_and_water_frame_matches_its_snapshot),
        CASE(bridge_and_climb_frame_matches_its_snapshot),
        CASE(overlay_frame_matches_its_snapshot),
#undef CASE
    };
    int listing = argc > 1 && strcmp(argv[1], "--list") == 0;
    if (!listing && setup_window()) {
        fprintf(stderr, "gameplay_mechanics_test: window/audio setup failed\n");
        return 1;
    }
    TestHooks hooks = {.after_each = mechanics_after_each};
    int status = test_run_cases("mechanics", cases, sizeof(cases) / sizeof(cases[0]),
                                hooks, argc, argv);
    game_input_test_clear_physical_state();
    input_close();
    audio_close();
    if (IsWindowReady()) CloseWindow();
    return status;
}
