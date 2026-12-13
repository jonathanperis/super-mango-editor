/*
 * player.c — Player physics update orchestration.
 */

#include "player.h"
#include "player_animation.h"
#include "player_climb.h"
#include "player_internal.h"
#include "player_jump.h"
#include "player_motion.h"
#include "player_surfaces.h"
#include "../surfaces/bouncepad.h"      /* Bouncepad — for bouncepad landing collision */
#include "../surfaces/float_platform.h" /* FloatPlatform — for one-way landing collision             */
#include "../surfaces/bridge.h"         /* Bridge — for one-way landing collision on bridges         */
#include "../surfaces/ladder.h"         /* LadderDecor — climbable, same mechanics as vine          */
#include "../surfaces/rope.h"           /* RopeDecor — climbable, same mechanics as vine            */
#include "../game_constants.h"          /* GRAVITY — vertical acceleration */
#include <math.h>                       /* fabsf */

/* ------------------------------------------------------------------ */

/*
 * player_update -- Apply gravity and velocity to position, handle floor and
 *                  one-way platform collisions.
 *
 * dt (delta time) is the length of one simulation step in seconds: always
 * GAME_FIXED_STEP (1/60 s) in play, see core/game_timing.h.
 * Multiplying velocity (px/s) by dt (s) gives displacement in pixels.
 * Numerical integration and discrete collision sampling still have
 * timestep-dependent error, but because the step is fixed that error is the
 * same at every frame rate (compare `make timing-lab`).
 *
 * One-way platforms:
 *   Only the TOP SURFACE of each platform triggers a landing.  The player
 *   can jump through from below; collision is only checked when the player
 *   is moving downward (vy >= 0) and their bottom edge crosses the platform
 *   top surface this frame (crossing test prevents tunnelling at high speed).
 */
void player_update(Player *player, float dt, SoundEffect *snd_jump,
                   const PlayerSurfaces *surfaces,
                   int prev_fp_landed_idx,
                   PlayerLanding *landed)
{

    /*
     * Unpack the view into locals, once. The steps below then read as they
     * always did ("platforms", "bridge_count"), and each one still gets
     * only the arrays it works on.
     */
    const Platform      *platforms       = surfaces->platforms;
    const int            platform_count  = surfaces->platform_count;
    const FloatPlatform *float_platforms = surfaces->float_platforms;
    const int            float_platform_count = surfaces->float_platform_count;
    const BouncepadList *bouncepad_lists = surfaces->bouncepad_lists;
    const int            bouncepad_list_count = surfaces->bouncepad_list_count;
    const VineDecor     *vines           = surfaces->vines;
    const LadderDecor   *ladders         = surfaces->ladders;
    const RopeDecor     *ropes           = surfaces->ropes;
    const Bridge        *bridges         = surfaces->bridges;
    const int            bridge_count    = surfaces->bridge_count;
    const SpikePlatform *spike_platforms = surfaces->spike_platforms;
    const int            spike_platform_count = surfaces->spike_platform_count;
    const int           *floor_gaps      = surfaces->floor_gaps;
    const int            floor_gap_count = surfaces->floor_gap_count;
    const int            world_w         = surfaces->world_w;

    /* Where the landing tests write their answers. */
    int *out_fp_landed_idx     = &landed->float_platform;
    int *out_bridge_landed_idx = &landed->bridge;
    landed->bouncepad_list  = -1;
    landed->bouncepad_index = -1;
    landed->float_platform  = -1;

    if (player->climb_grab_cooldown > 0.0f) {
        player->climb_grab_cooldown -= dt;
        if (player->climb_grab_cooldown < 0.0f) player->climb_grab_cooldown = 0.0f;
    }

    /* No bridge support until the bridge test below finds one; a climbing
     * player returns early and stands on nothing. */
    *out_bridge_landed_idx = -1;

    if (player_update_climbing(player, dt,
                               vines, surfaces->vine_count,
                               ladders, surfaces->ladder_count,
                               ropes, surfaces->rope_count,
                               world_w)) {
        return;
    }


    /*
     * Capture the ground state from LAST frame before clearing it.
     * on_ground is about to be reset below; the acceleration block needs the
     * previous value to decide between ground accel and air accel.
     */
    const int was_on_ground = player->on_ground;

    /*
     * Reset on_ground every frame so the player immediately starts falling
     * when they walk off the edge of a platform.  Collision checks below
     * will set it back to 1 if the player is resting on a surface.
     */
    player->on_ground = 0;

    /*
     * Sample the physics bottom BEFORE this frame's movement so the
     * platform crossing test can compare "where was the player last frame"
     * vs "where is the player now".
     *
     * Why capture it here instead of back-projecting later:
     *   back-projection computes  prev = (y_new + 32) - vy_new * dt
     *   which is mathematically   (y_old + vy_new*dt + 32) - vy_new*dt = y_old + 32.
     *   In IEEE 754 single-precision, (a + b) - b can differ from a by up
     *   to 1 ULP due to rounding during the addition.  When the player is
     *   snapped to a platform at y=plat->y, that 1-ULP error makes
     *   prev_bottom > plat->y, the crossing test fails, and the player
     *   silently sinks through the platform every frame until they hit the
     *   floor.  Capturing the true absolute value before the update avoids
     *   all cancellation error.
     */
    const float prev_bottom = player->y + player->h - PLAYER_FLOOR_SINK;
    /*
     * prev_top — sprite top edge before this frame's physics update.
     * Derived from prev_bottom: prev_top = prev_bottom − player->h + PLAYER_FLOOR_SINK.
     * Combined with PLAYER_PHYS_PAD_TOP below to obtain the physical head position
     * for the spike-platform ceiling crossing test.
     */
    const float prev_top    = prev_bottom - player->h + PLAYER_FLOOR_SINK;
    /*
     * prev_center_x — physics centre before this frame's movement. With
     * prev_bottom it tells the floor check whether the player was already
     * inside a floor gap, whose sides then hold them in.
     */
    const float prev_center_x = player->x + player->w / 2.0f;

    /*
     * Gravity: accelerate downward each frame.
     * Because on_ground was just cleared, gravity always runs here; the
     * floor/platform snap below cancels the tiny fall each frame while the
     * player stands still, keeping the character rock-solid on the ground.
     */
    player->vy += GRAVITY * dt;

    player_apply_horizontal_motion(player, dt, was_on_ground);

    player->x += player->vx * dt;   /* move horizontally */
    player->y += player->vy * dt;   /* move vertically   */

    player_resolve_platform_collisions(player, platforms, platform_count,
                                       float_platforms, float_platform_count,
                                       prev_bottom, out_fp_landed_idx,
                                       prev_fp_landed_idx);

    player_resolve_bridge_collision(player, bridges, bridge_count, prev_bottom,
                                    out_bridge_landed_idx);
    player_resolve_spike_platform_top_collision(player, spike_platforms,
                                                spike_platform_count,
                                                prev_bottom);
    player_resolve_spike_platform_ceiling_collision(player, spike_platforms,
                                                    spike_platform_count,
                                                    prev_top);

    player_resolve_floor_collision(player, bouncepad_lists, bouncepad_list_count,
                                   floor_gaps, floor_gap_count,
                                   prev_center_x, prev_bottom,
                                   &landed->bouncepad_list, &landed->bouncepad_index);
    player_resolve_world_bounds(player, world_w);

    if (player_update_jump_timers(player, dt, was_on_ground)) {
        player_start_jump(player, snd_jump);
    }

    /* A nearer bridge/spike surface, the floor, or a buffered jump started
     * above may have replaced or left the float platform or bridge candidate.
     * Do not carry the player with, or crumble, a discarded or jumped-off support.
     *
     * Landing set y = surface_y - h + PLAYER_FLOOR_SINK; adding h back and
     * subtracting PLAYER_FLOOR_SINK can differ from surface_y in the last bits of a
     * float, so "still on this surface" allows a tiny tolerance instead of
     * exact equality. Other surfaces sit whole pixels away. vy is exactly 0
     * after a landing (it is assigned, not computed), so that test stays. */
    const float support_tolerance = 0.01f;   /* logical px */
    const float feet = player->y + player->h - PLAYER_FLOOR_SINK;
    if (*out_fp_landed_idx >= 0 &&
        (!player->on_ground || player->vy != 0.0f ||
         fabsf(feet - float_platforms[*out_fp_landed_idx].y) > support_tolerance))
        *out_fp_landed_idx = -1;
    if (*out_bridge_landed_idx >= 0 &&
        (!player->on_ground || player->vy != 0.0f ||
         fabsf(feet - bridges[*out_bridge_landed_idx].base_y) > support_tolerance))
        *out_bridge_landed_idx = -1;

    /*
     * Advance the sprite animation based on the resolved physics state.
     * Convert dt (seconds) to milliseconds for the frame timer.
     */
    player_animate(player, dt * 1000.0f);
}
