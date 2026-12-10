/*
 * water.c — Animated water strip rendered at the bottom of the canvas.
 *
 * See water.h for sprite layout details and rendering strategy.
 */
#include "water.h"
#include "game_constants.h" /* GAME_W, GAME_H */
#include <math.h>
#include <stdio.h>
#include <string.h>

#define WATER_DEFAULT_PATH "assets/sprites/foregrounds/water.png"

/* ─── internal helpers ────────────────────────────────────────────── */

/*
 * Each frame in Water.png has its 16-px art at x=16..31 inside a 48-px
 * slot — 16 px transparent on each side.  Rendering the full 48-px slot
 * leaves 32 px of empty space between wave crests.
 *
 * Crop source to the exact 16-px art band and tile every 16 px, cycling
 * through frames 0-7.  Pattern repeats every 128 px.  As scroll_x
 * advances rightward the entire pattern shifts, wrapping seamlessly so
 * the canvas is always gapless.
 */
static void draw_strip(Texture2D *tex, float scroll_x)
{
    int dest_y    = GAME_H - WATER_ART_H;
    int period    = WATER_PERIOD;                      /* 128 px          */
    int pattern_x = (int)scroll_x % period - period;   /* start off left  */

    while (pattern_x < GAME_W) {
        for (int f = 0; f < WATER_FRAMES; f++) {
            int dest_x = pattern_x + f * WATER_ART_W;
            if (dest_x + WATER_ART_W <= 0) continue;   /* off left edge   */
            if (dest_x >= GAME_W)          break;       /* off right edge  */

            IntRect src = {
                f * WATER_FRAME_W + WATER_ART_DX,
                WATER_ART_Y,
                WATER_ART_W,
                WATER_ART_H
            };
            IntRect dst = { dest_x, dest_y, WATER_ART_W, WATER_ART_H };
            sprite_draw(tex, &src, &dst, 0, SPRITE_NORMAL, WHITE);
        }
        pattern_x += period;
    }
}

/* ─── public API ──────────────────────────────────────────────────── */

int water_init(Water *w, AssetCache *cache)
{
    memset(w, 0, sizeof(*w));
    w->default_strip = asset_cache_texture_acquire(cache, WATER_DEFAULT_PATH);
    if (!w->default_strip) {
        fprintf(stderr, "water_init: cannot load " WATER_DEFAULT_PATH "\n");
        return -1;
    }
    return 0;
}

/*
 * water_apply_layers — Swap in a level's foreground strips and speeds.
 *
 * Every non-empty path is acquired before old layers are released so a
 * shared texture stays in the cache without unloading/reloading.
 */
void water_apply_layers(Water *w, AssetCache *cache,
                        const char (*paths)[64], const float *speeds, int count)
{
    if (!paths || count <= 0) count = 0;
    if (count > MAX_BACKGROUND_LAYERS) count = MAX_BACKGROUND_LAYERS;

    Texture2D *next[MAX_BACKGROUND_LAYERS] = {0};
    for (int i = 0; i < count; i++) {
        if (paths[i][0] == '\0') continue;
        next[i] = asset_cache_texture_acquire(cache, paths[i]);
        if (!next[i]) {
            fprintf(stderr, "water_apply_layers: cannot load %s\n", paths[i]);
        }
    }

    for (int i = 0; i < w->layer_count; i++) {
        asset_cache_texture_release(cache, w->layers[i]);
        w->layers[i] = NULL;
    }

    for (int i = 0; i < count; i++) {
        w->layers[i] = next[i];
        w->speeds[i] = (speeds && speeds[i] > 0.0f)
                     ? WATER_SCROLL_SPEED * speeds[i]
                     : WATER_SCROLL_SPEED;
        w->scroll_x[i] = 0.0f;
    }
    for (int i = count; i < MAX_BACKGROUND_LAYERS; i++) {
        w->speeds[i] = 0.0f;
        w->scroll_x[i] = 0.0f;
    }
    w->layer_count = count;
}

void water_update(Water *w, float dt)
{
    w->default_scroll_x = fmodf(w->default_scroll_x + WATER_SCROLL_SPEED * dt,
                                (float)WATER_PERIOD);
    for (int i = 0; i < w->layer_count; i++) {
        w->scroll_x[i] = fmodf(w->scroll_x[i] + w->speeds[i] * dt,
                               (float)WATER_PERIOD);
    }
}

void water_render(const Water *w)
{
    int drew_layer = 0;
    for (int i = 0; i < w->layer_count; i++) {
        if (!w->layers[i]) continue;
        draw_strip(w->layers[i], w->scroll_x[i]);
        drew_layer = 1;
    }
    if (!drew_layer && w->default_strip) {
        draw_strip(w->default_strip, w->default_scroll_x);
    }
}

void water_cleanup(Water *w, AssetCache *cache)
{
    for (int i = 0; i < w->layer_count; i++) {
        asset_cache_texture_release(cache, w->layers[i]);
        w->layers[i] = NULL;
        w->speeds[i] = 0.0f;
        w->scroll_x[i] = 0.0f;
    }
    w->layer_count = 0;
    asset_cache_texture_release(cache, w->default_strip);
    w->default_strip = NULL;
    w->default_scroll_x = 0.0f;
}
