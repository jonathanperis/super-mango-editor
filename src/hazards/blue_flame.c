/*
 * blue_flame.c — BlueFlame: an erupting hazard that rises from sea gaps.
 *
 * Each blue flame cycles through four states:
 *   1. WAITING  — hidden below the floor, counting down.
 *   2. RISING   — moving upward from the gap toward the apex.
 *   3. FLIPPING — paused at the apex, rotating 180° to face downward.
 *   4. FALLING  — descending back into the gap, sprite upside-down.
 *
 * The 2-frame animation (blue_flame.png, 96×48) plays during rise and fall
 * to give a flickering fire effect.
 */

#include "../shared/graphics.h"
#include <stdio.h>

#include "blue_flame.h"
#include "../game_constants.h" /* FLOOR_Y, TILE_SIZE, GAME_W, FLOOR_GAP_W */

/* ------------------------------------------------------------------ */

/*
 * blue_flames_update — Advance all blue flames through their eruption cycle.
 *
 * State transitions:
 *   WAITING  → timer expires     → RISING   (reset y to start_y)
 *   RISING   → y reaches APEX_Y  → FLIPPING (start 180° rotation)
 *   FLIPPING → rotation complete  → FALLING  (angle locked at 180°)
 *   FALLING  → y reaches start_y  → WAITING  (reset angle, restart timer)
 */
void blue_flames_update(BlueFlame *blue_flames, int count, float dt)
{
    for (int i = 0; i < count; i++) {
        BlueFlame *f = &blue_flames[i];
        if (!f->active) continue;

        /* Advance the 2-frame animation in all visible states */
        if (f->state != BLUE_FLAME_WAITING) {
            f->anim_timer += dt;
            if (f->anim_timer >= BLUE_FLAME_ANIM_SPEED) {
                f->anim_timer -= BLUE_FLAME_ANIM_SPEED;
                f->anim_frame = (f->anim_frame + 1) % BLUE_FLAME_FRAME_COUNT;
            }
        }

        switch (f->state) {
        case BLUE_FLAME_WAITING:
            f->timer -= dt;
            if (f->timer <= 0.0f) {
                f->state = BLUE_FLAME_RISING;
                f->y     = f->start_y;
                f->vy    = BLUE_FLAME_LAUNCH_VY;   /* fast initial upward impulse */
                f->angle = 0.0f;
                f->timer = 0.0f;
            }
            break;

        case BLUE_FLAME_RISING:
            /*
             * Physics-based rise: the blue flame decelerates as it climbs,
             * naturally easing into the apex like a projectile.
             * vy starts at BLUE_FLAME_LAUNCH_VY (negative = up) and
             * BLUE_FLAME_RISE_DECEL pulls it back toward zero each frame.
             */
            f->vy += BLUE_FLAME_RISE_DECEL * dt;
            f->y  += f->vy * dt;

            /* Transition to flipping at BLUE_FLAME_APEX_Y, or when upward
             * velocity runs out before reaching it. */
            if (f->y <= BLUE_FLAME_APEX_Y || f->vy >= 0.0f) {
                if (f->y < BLUE_FLAME_APEX_Y) f->y = BLUE_FLAME_APEX_Y;
                f->vy    = 0.0f;
                f->state = BLUE_FLAME_FLIPPING;
                f->timer = 0.0f;
            }
            break;

        case BLUE_FLAME_FLIPPING:
            /*
             * Quick 180° rotation at the apex.
             * Very fast (BLUE_FLAME_FLIP_DURATION = 0.12 s) so the blue flame
             * barely pauses before descending.
             */
            f->timer += dt;
            f->angle = 180.0f * (f->timer / BLUE_FLAME_FLIP_DURATION);

            if (f->timer >= BLUE_FLAME_FLIP_DURATION) {
                f->angle = 180.0f;
                f->vy    = 0.0f;   /* start falling from rest */
                f->state = BLUE_FLAME_FALLING;
            }
            break;

        case BLUE_FLAME_FALLING:
            /*
             * Gravity-based fall: accelerates downward like the player.
             * GRAVITY (800 px/s²) from game.h gives a natural weight.
             */
            f->vy += GRAVITY * dt;
            f->y  += f->vy * dt;

            if (f->y >= f->start_y) {
                f->y     = f->start_y;
                f->vy    = 0.0f;
                f->angle = 0.0f;
                f->state = BLUE_FLAME_WAITING;
                f->timer = BLUE_FLAME_WAIT_DURATION;
            }
            break;
        }
    }
}

/* ------------------------------------------------------------------ */

/*
 * blue_flames_render — Draw each visible blue flame with animation and rotation.
 *
 * blue_flame.png is a 96×48 sheet with two 48×48 frames side by side.
 * The source rect selects the current animation frame.
 *
 * Rotation around the sprite's centre creates a smooth flip at the apex.
 */
void blue_flames_render(const BlueFlame *blue_flames, int count,
                        Texture2D *tex, int cam_x)
{
    if (!tex) return;

    for (int i = 0; i < count; i++) {
        const BlueFlame *f = &blue_flames[i];
        if (!f->active) continue;

        /* Skip hidden blue flames (waiting state, fully below the floor) */
        if (f->state == BLUE_FLAME_WAITING) continue;

        /* Off-screen culling — skip blue flames outside the viewport */
        if (f->x + f->w < (float)cam_x ||
            f->x > (float)(cam_x + GAME_W))
            continue;

        /*
         * src — select the current animation frame from the 96×48 sheet.
         * Frame 0: {0, 0, 48, 48}    Frame 1: {48, 0, 48, 48}
         */
        IntRect src = {
            .x = f->anim_frame * BLUE_FLAME_FRAME_W,
            .y = 0,
            .w = BLUE_FLAME_FRAME_W,
            .h = BLUE_FLAME_FRAME_H,
        };

        /*
         * dst — destination on screen.
         * x − cam_x converts world space to screen space.
         */
        IntRect dst = {
            .x = (int)f->x - cam_x,
            .y = (int)f->y,
            .w = f->w,
            .h = f->h,
        };

        /* Rise at 0°, rotate at the apex, then fall at 180°. */
        sprite_draw(tex, &src, &dst, f->angle, SPRITE_NORMAL, WHITE);
    }
}

/* ------------------------------------------------------------------ */

/*
 * blue_flame_get_hitbox — Return the collision rect in world coordinates.
 *
 * The hitbox is inset to match the visible blue flame
 * area (the outer pixels are mostly glow/transparent).
 */
IntRect blue_flame_get_hitbox(const BlueFlame *blue_flame)
{
    /*
     * Content occupies x=17..30, y=17..31 within the 48×48 frame
     * (14×15 px art).  Inset the hitbox to match the visible blue flame core.
     */
    IntRect r = {
        .x = (int)blue_flame->x + 17,
        .y = (int)blue_flame->y + 17,
        .w = 14,
        .h = 15,
    };
    return r;
}
