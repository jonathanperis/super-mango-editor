/*
 * bridge.c — Tiled bridge with brick-by-brick crumble-fall.
 *
 * Each brick is an independent 16×16 tile that falls on its own schedule.
 * When the player stands on a brick for the first time, that brick starts a
 * timer and begins falling BRIDGE_FALL_DELAY seconds later. Bricks the
 * player never stands on stay put, so running across a bridge drops the
 * bricks one by one behind the player.
 */
#include "../shared/graphics.h"
#include <math.h>   /* fabsf */

#include "bridge.h"
#include "game_constants.h" /* FLOOR_Y, TILE_SIZE, GAME_H */
#include "../core/entity_utils.h" /* on_screen_x */

/* ------------------------------------------------------------------ */

int bridges_update(Bridge *bridges, int count, float dt,
                   int landed_idx, float player_left, float player_right)
{
    int touched_brick = -1;

    for (int bi = 0; bi < count; bi++) {
        Bridge *b = &bridges[bi];

        /*
         * If the player is standing on this bridge, find every brick
         * overlapping their physics box and start each untouched brick's
         * fall timer independently.
         */
        if (landed_idx == bi && player_right > player_left) {
            float player_cx = 0.5f * (player_left + player_right);
            for (int i = 0; i < b->brick_count && i < MAX_BRIDGE_BRICKS; i++) {
                float bx0 = b->x + (float)i * BRIDGE_TILE_W;
                float bx1 = bx0 + BRIDGE_TILE_W;
                if (player_right <= bx0 || player_left >= bx1) continue;
                BridgeBrick *touched = &b->bricks[i];
                if (touched->active && !touched->falling &&
                    touched->fall_delay < 0.0f) {
                    /*
                     * First contact — mark the brick as triggered
                     * immediately.  Set fall_delay to 0 to start the
                     * timer counting up toward BRIDGE_FALL_DELAY.
                     */
                    touched->fall_delay = 0.0f;
                    if (touched_brick < 0 || (player_cx >= bx0 && player_cx < bx1))
                        touched_brick = i;
                }
            }
        }

        /* ── advance each brick's fall state ──────────────────────── */
        for (int i = 0; i < b->brick_count; i++) {
            BridgeBrick *br = &b->bricks[i];
            if (!br->active) continue;

            if (!br->falling) {
                /* Only count down bricks that have been touched (delay >= 0) */
                if (br->fall_delay >= 0.0f) {
                    br->fall_delay += dt;
                    if (br->fall_delay >= BRIDGE_FALL_DELAY) {
                        br->falling = 1;
                        br->fall_vy = BRIDGE_FALL_INITIAL_VY;
                    }
                }
            } else {
                /* Smooth fall: gentle gravity per brick */
                br->fall_vy  += BRIDGE_FALL_GRAVITY * dt;
                br->y_offset += br->fall_vy * dt;

                if (b->base_y + br->y_offset > (float)(GAME_H + 64)) {
                    br->active = 0;
                }
            }
        }
    }

    return touched_brick;
}

/* ------------------------------------------------------------------ */

IntRect bridge_get_rect(const Bridge *b)
{
    IntRect r;
    r.x = (int)b->x;
    r.y = (int)b->base_y;
    r.w = b->brick_count * BRIDGE_TILE_W;
    r.h = BRIDGE_TILE_H;
    return r;
}

/* ------------------------------------------------------------------ */

int bridge_has_solid_at(const Bridge *b, float wx)
{
    if (!b || b->brick_count <= 0) return 0;
    if (wx < b->x || wx >= b->x + b->brick_count * BRIDGE_TILE_W)
        return 0;
    int idx = (int)((wx - b->x) / BRIDGE_TILE_W);
    if (idx < 0 || idx >= b->brick_count || idx >= MAX_BRIDGE_BRICKS) return 0;
    return b->bricks[idx].active && !b->bricks[idx].falling;
}

int bridge_has_solid_span(const Bridge *b, float left, float right)
{
    if (!b || b->brick_count <= 0 || right <= left) return 0;
    for (int i = 0; i < b->brick_count && i < MAX_BRIDGE_BRICKS; i++) {
        float bx0 = b->x + (float)i * BRIDGE_TILE_W;
        float bx1 = bx0 + BRIDGE_TILE_W;
        if (right > bx0 && left < bx1 &&
            b->bricks[i].active && !b->bricks[i].falling)
            return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */

void bridges_render(const Bridge *bridges, int count,
                    Texture2D *tex, int cam_x)
{
    if (!tex) return;

    for (int bi = 0; bi < count; bi++) {
        const Bridge *b = &bridges[bi];
        if (b->brick_count <= 0 ||
            !on_screen_x((int)b->x - cam_x, b->brick_count * BRIDGE_TILE_W))
            continue;

        for (int i = 0; i < b->brick_count; i++) {
            const BridgeBrick *br = &b->bricks[i];
            if (!br->active) continue;

            IntRect src = { 0, 0, BRIDGE_TILE_W, BRIDGE_TILE_H };
            IntRect dst = {
                (int)b->x + i * BRIDGE_TILE_W - cam_x,
                (int)(b->base_y + br->y_offset),
                BRIDGE_TILE_W,
                BRIDGE_TILE_H
            };
            if (!on_screen_x(dst.x, dst.w)) continue;
            sprite_draw(tex, &src, &dst, 0, SPRITE_NORMAL, WHITE);
        }
    }
}
