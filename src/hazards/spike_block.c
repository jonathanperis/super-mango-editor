/*
 * spike_block.c — SpikeBlock: a rail-riding hazard that pushes the player.
 */

#include "../shared/graphics.h"
#include <stdio.h>

#include "spike_block.h"
#include "../surfaces/rail.h"
#include "../game_constants.h" /* GAME_W, GAME_H, GRAVITY — waiting and falling off a rail */
#include "../core/entity_utils.h" /* on_screen_x */

/* ------------------------------------------------------------------ */

/*
 * spike_block_init — Place one SpikeBlock on a rail at starting offset t0.
 *
 * rail  : the Rail this block will travel on; stored as a non-owning pointer.
 * t0    : starting position in [0, rail->count).  Different starting offsets
 *         for different blocks prevent all blocks from being synchronised.
 * speed : rail traversal speed in tiles per second (spike_block.h lists typical values).
 */
void spike_block_init(SpikeBlock *sb, const Rail *rail, float t0, float speed)
{
    sb->rail      = rail;
    sb->t         = t0;
    sb->speed     = speed;
    sb->direction = 1;    /* always start moving forward / rightward */
    /*
     * Open rails with no end cap (fall-off mode) start in the waiting state:
     * the block holds still at t=0 until the camera reaches it, so the player
     * always sees the block begin its run from the left end rather than finding
     * it mid-track or already gone.
     * Closed loops and bouncing rails are always running, so they start active.
     */
    sb->waiting   = (!rail->closed && !rail->end_cap) ? 1 : 0;
    sb->detached  = 0;    /* starts riding the rail, not in free-fall */
    sb->fall_vx   = 0.0f;
    sb->fall_vy   = 0.0f;
    sb->w          = SPIKE_DISPLAY_W;
    sb->h          = SPIKE_DISPLAY_H;
    sb->active     = 1;
    sb->spin_angle = 0.0f;

    /*
     * Set the initial world position from the rail immediately so the block
     * is never drawn at (0,0) on the first frame before update runs.
     */
    float cx, cy;
    rail_get_world_pos(rail, t0, &cx, &cy);
    sb->x = cx - sb->w * 0.5f;
    sb->y = cy - sb->h * 0.5f;
}

/* ------------------------------------------------------------------ */

/*
 * spike_block_update — Advance one block for this frame.
 *
 * Three distinct states:
 *
 *   1. Detached (free-fall)
 *      The block has left an open rail with no end cap.  We apply GRAVITY
 *      to fall_vy each frame, move x/y by the velocity vector, and deactivate
 *      the block once it has scrolled 128 px below the logical canvas (GAME_H).
 *
 *   2. Closed loop
 *      rail_advance wraps t continuously in [0, count); direction stays +1.
 *
 *   3. Open line
 *      t advances by speed × direction × dt.  At each endpoint:
 *        • Near end (t ≤ 0)        → always bounce (start cap always present).
 *        • Far  end (t ≥ count−1)  → bounce if end_cap = 1; detach if end_cap = 0.
 *      On detach, fall_vx is set to the rail's pixel speed in the current
 *      direction (speed tiles/s × RAIL_TILE_W px/tile).  fall_vy starts at 0
 *      and gravity accumulates from the next frame onward.
 */
void spike_block_update(SpikeBlock *sb, float dt, int reveal_x)
{
    if (!sb->active) return;

    /*
     * Advance the spin angle every frame, even while waiting or in free-fall,
     * so the block always looks alive.  Wrap within [0, 360) to avoid float
     * drift over time.
     */
    sb->spin_angle += SPIKE_SPIN_DEG_PER_SEC * dt;
    if (sb->spin_angle >= 360.0f) sb->spin_angle -= 360.0f;

    /* ---- Waiting state: hold at start until the rail can be seen ------- */
    /*
     * A fall-off rail (open, no end cap) keeps the block frozen at t=0 until
     * the player is close enough for the camera to show it.  This guarantees
     * the player always witnesses the block's full run from the left end,
     * making the hazard predictable and fair.
     *
     * reveal_x is the world x of the furthest-right pixel the camera could
     * be showing for the player's position (game_camera_reveal_right).  It
     * comes from the player, not from the camera itself: the camera's
     * lookahead is switched off by the Reduced motion setting, and a
     * setting must not decide when a hazard starts moving.  The block
     * starts at the left end of its rail and the player approaches from the
     * left, so it wakes as its left edge comes inside that limit.
     */
    if (sb->waiting) {
        if ((int)sb->x < reveal_x) {
            sb->waiting = 0;   /* about to be seen: begin moving */
        } else {
            return;            /* still out of sight: stay frozen */
        }
    }

    /* ---- State 1: free-fall after detaching from an open rail ---------- */
    if (sb->detached) {
        /*
         * Apply gravity: accelerate downward at GRAVITY px/s².
         * GRAVITY is defined in game_constants.h (800.0f).
         */
        sb->fall_vy += GRAVITY * dt;

        sb->x += sb->fall_vx * dt;
        sb->y += sb->fall_vy * dt;

        /*
         * Deactivate once the block has fallen 128 px below the bottom of
         * the logical canvas.  128 px gives a small margin so the block
         * finishes its exit animation before disappearing.
         */
        if (sb->y > (float)(GAME_H + 128)) {
            sb->active = 0;
        }
        return;
    }

    /* Guard missing/empty rail before reading tiles. */
    if (!sb->rail || sb->rail->count < 1) return;

    /* ---- State 2: closed loop ----------------------------------------- */
    if (sb->rail->closed) {
        sb->t = rail_advance(sb->rail, sb->t, sb->speed, dt);
    }
    /* ---- State 3: open line ------------------------------------------- */
    else {
        sb->t += sb->speed * (float)sb->direction * dt;

        if (sb->t >= (float)(sb->rail->count - 1)) {
            if (sb->rail->end_cap) {
                /*
                 * End cap present: bounce back toward the start.
                 * Clamp t exactly at the last tile so the block doesn't
                 * overshoot the visual end-cap tile.
                 */
                sb->t         = (float)(sb->rail->count - 1);
                sb->direction = -1;
            } else {
                /*
                 * No end cap: detach and enter free-fall.
                 * fall_vx inherits the horizontal pixel speed the block had
                 * on the rail (speed tiles/s × 16 px/tile × direction).
                 * fall_vy starts at 0; gravity will build it each frame.
                 */
                sb->detached = 1;
                sb->fall_vx  = sb->speed * (float)RAIL_TILE_W * (float)sb->direction;
                sb->fall_vy  = 0.0f;
                return;   /* skip rail_get_world_pos this frame */
            }
        } else if (sb->t <= 0.0f) {
            /* Near end: always bounce (start cap is always present) */
            sb->t         = 0.0f;
            sb->direction = 1;
        }
    }

    /*
     * For open rails, clamp t just below (count − 1) before the position
     * lookup to ensure the next-tile index j never wraps to tile[0].
     */
    float t_safe = sb->t;
    if (!sb->rail->closed && t_safe >= (float)(sb->rail->count - 1)) {
        t_safe = (float)(sb->rail->count - 1) - 0.0001f;
    }

    /*
     * Recompute world-space position.
     * rail_get_world_pos returns the interpolated centre; subtract half the
     * display size to get the top-left corner for the drawing rectangle.
     */
    float cx, cy;
    rail_get_world_pos(sb->rail, t_safe, &cx, &cy);
    sb->x = cx - sb->w * 0.5f;
    sb->y = cy - sb->h * 0.5f;
}

void spike_blocks_update(SpikeBlock *blocks, int count, float dt, int reveal_x)
{
    for (int i = 0; i < count; i++)
        spike_block_update(&blocks[i], dt, reveal_x);
}

/* ------------------------------------------------------------------ */

/*
 * spike_block_render — Draw one SpikeBlock at its current world position.
 *
 * Spike_Block.png is a single 16×16 frame used as the full source texture.
 * Passing NULL as the source rect means "use the entire
 * texture", which is correct for a single-frame sprite.
 */
void spike_block_render(const SpikeBlock *sb,
                        Texture2D *tex, int cam_x)
{
    if (!tex || !sb->active) return;

    /*
     * dst — destination on screen.
     * x − cam_x converts world space to screen space.
     * w/h are SPIKE_DISPLAY_W × SPIKE_DISPLAY_H (24×24 logical px).
     */
    IntRect dst = {
        .x = (int)sb->x - cam_x,
        .y = (int)sb->y,
        .w = sb->w,
        .h = sb->h,
    };
    /* Spinning about its centre, a corner reaches past the box by under
     * half its width on either side. */
    if (!on_screen_x(dst.x - sb->w / 2, sb->w * 2)) return;

    /*
     * Draw the full texture into dst with rotation.
     *
     *   angle  : spin_angle in degrees, advances each frame.
     *   center : NULL = rotate around the rect's own centre (natural pivot).
     *   flip   : no mirror; rotation alone drives the spin.
     *
     * The texture scales from 16×16 (source) to 24×24 (dst) using the nearest-
     * neighbour hint set in game_init, preserving the pixel-art look.
     */
    sprite_draw(tex, NULL, &dst, sb->spin_angle, SPRITE_NORMAL, WHITE);
}

void spike_blocks_render(const SpikeBlock *blocks, int count,
                         Texture2D *tex, int cam_x)
{
    if (!tex) return;
    for (int i = 0; i < count; i++)
        spike_block_render(&blocks[i], tex, cam_x);
}

/* ------------------------------------------------------------------ */

/*
 * spike_block_get_hitbox — Return the collision rect in world coordinates.
 *
 * The hitbox matches the display rect (top-left x,y; size w×h).
 * No inset is applied because the spike art fills the entire frame.
 */
IntRect spike_block_get_hitbox(const SpikeBlock *sb)
{
    IntRect r = {
        .x = (int)sb->x,
        .y = (int)sb->y,
        .w = sb->w,
        .h = sb->h,
    };
    return r;
}

/* ------------------------------------------------------------------ */
