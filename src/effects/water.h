/*
 * water.h — Public interface for the animated water strip module.
 *
 * Sprite facts (Water.png, 384×64):
 *   - 8 animation frames, each 48×64 px in the sheet.
 *   - Actual art: x=16..31, y=17..47 per frame (16×31 px visible area).
 *   - 16 px transparent padding on both left AND right of every frame.
 *
 * Rendering strategy:
 *   - Source crop per tile: { frame*48+16, 17, 16, 31 }
 *   - Tiles placed every 16 px, cycling through frames 0-7 in order.
 *   - Pattern period = 8 x 16 = 128 px; scroll wraps at 128 px.
 *   - Scroll is rightward — continuous wave motion, no transparent gaps.
 */
#pragma once

#include "../shared/asset_cache.h"  /* AssetCache — the strips are held from it */
#include "../shared/graphics.h"
#include "effect_defs.h"              /* WATER_FRAMES, WATER_ART_*, WATER_PERIOD */

#define WATER_SCROLL_SPEED 40.0f /* rightward px/s                         */

/*
 * Water — the strip(s) drawn along the bottom.
 *
 * default_strip is water.png. It is held for the whole game even while a
 * level draws its own strips (lava, clouds, etc.): a game that let go of it
 * would make the next game load it again. layers[] holds the level's own
 * foreground strips in back-to-front draw order; when layer_count == 0 or no
 * layer texture loaded, default_strip is drawn at default_scroll_x.
 */
typedef struct {
    Texture2D *default_strip;                   /* water.png, held from cache    */
    Texture2D *layers[MAX_BACKGROUND_LAYERS];   /* level foreground strips, held */
    float      speeds[MAX_BACKGROUND_LAYERS];   /* rightward px/s per layer      */
    float      scroll_x[MAX_BACKGROUND_LAYERS]; /* rightward offset per layer    */
    int        layer_count;                     /* active level layers (0..max)  */
    float      default_scroll_x;                /* offset for default_strip      */
} Water;

/* Get the default strip from cache (NULL = load it for this Water alone).
 * Returns -1 when water.png cannot be loaded. */
int water_init(Water *w, AssetCache *cache);

/* Apply the level's foreground layers (paths and speed multipliers).
 * Non-empty paths are acquired before old layer textures are released so
 * shared strips remain cached. Speeds <= 0.0f (or NULL) use WATER_SCROLL_SPEED;
 * positive speeds scale WATER_SCROLL_SPEED * speeds[i]. Pass count = 0 to clear
 * level layers and restore default_strip. */
void water_apply_layers(Water *w, AssetCache *cache,
                        const char (*paths)[64], const float *speeds, int count);

void water_update(Water *w, float dt);

/* Draw all loaded foreground strips in list order, or default_strip as fallback. */
void water_render(const Water *w);

/* Give all held layer strips and default_strip back to cache. */
void water_cleanup(Water *w, AssetCache *cache);
