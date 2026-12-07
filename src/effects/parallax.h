/*
 * parallax.h — Public interface for the multi-layer parallax background system.
 *
 * Each layer is a full-width PNG that tiles horizontally and scrolls at a
 * fraction of the camera speed.  Layers further back (lower speed factor)
 * move less than the game world, creating a sense of depth.
 *
 * Rendering order: layers are drawn back-to-front (index 0 = farthest).
 * Each layer is tiled seamlessly: the tile offset is computed as
 *   offset = (int)(cam_x × speed) % tex_w
 * and tiles are drawn from -offset leftward to cover GAME_W.
 *
 * speed = 0.0  → completely static (sky never moves)
 * speed = 0.5  → layer moves at half the camera speed
 * speed = 1.0  → layer moves with the world (not used for backgrounds)
 *
 * To add or remove background layers, edit the `[[background_layers]]`
 * entries in the active TOML level file; `parallax_init` loads those paths
 * into this fixed-size runtime system.
 */
#pragma once

#include "../shared/asset_cache.h"  /* AssetCache — layers are held from it */
#include "../shared/graphics.h"
#include "effect_defs.h"              /* MAX_BACKGROUND_LAYERS */

/* ------------------------------------------------------------------ */

/*
 * ParallaxLayer — data for one background layer.
 *
 * texture  : GPU image; NULL when the asset failed to load (layer is skipped).
 * tex_w/h  : natural size of the PNG in pixels, queried after loading.
 * speed    : fraction of cam_x used as the horizontal scroll offset.
 *            0.0 = static, 0.5 = half speed, 1.0 = full world speed.
 * opaque   : 1 when every pixel of the PNG has alpha 255 (the sky). Read
 *            once, at load time; such a layer is drawn without blending.
 * first_row, row_count : the band of PNG rows that has any visible pixel (also
 *            trimmed above any later layer's contiguous opaque bottom band).
 * first_col, col_count : the band of PNG columns that has any visible pixel.
 * opaque_from_row      : lowest PNG row from which all remaining rows to the
 *            bottom are full-width alpha 255 (tex_h if none).
 */
typedef struct {
    Texture2D *texture;        /* held from the asset cache; NULL = failed load */
    int          tex_w;        /* natural width  of the loaded PNG in pixels    */
    int          tex_h;        /* natural height of the loaded PNG in pixels    */
    float        speed;        /* parallax fraction: how fast this layer scrolls*/
    int          opaque;       /* 1 = no transparent pixel; drawn unblended     */
    int          first_row;    /* first PNG row to draw                         */
    int          row_count;    /* number of PNG rows to draw                    */
    int          first_col;    /* first PNG column with a visible pixel         */
    int          col_count;    /* columns from first_col to last visible column */
    int          opaque_from_row; /* contiguous bottom-opaque start (tex_h = none)*/
} ParallaxLayer;

/*
 * ParallaxSystem — all layers and the active layer count. Each layer holds
 * one reference to its image in the asset cache.
 * Stored by value inside GameState — no heap allocation needed.
 */
typedef struct {
    ParallaxLayer layers[MAX_BACKGROUND_LAYERS];
    int           count;    /* number of layers actually configured            */
} ParallaxSystem;

/* ------------------------------------------------------------------ */

/*
 * parallax_init — Load all configured layer textures.
 *
 * Layer paths and speed factors are defined in a static table inside
 * parallax.c.  Each layer is non-fatal: a missing PNG prints a warning
 * and leaves that layer's texture NULL (it will be skipped at render time).
 *
 * The images come from cache, so a level reloaded with the same layers
 * reads no file. cache may be NULL: each layer is then loaded privately.
 */
void parallax_init(ParallaxSystem *ps, AssetCache *cache);

/*
 * parallax_init_from_def — Load layers from level definition data.
 *
 * Instead of reading from the hardcoded LAYER_CONFIG table, this function
 * accepts parallel arrays of PNG paths and speed factors extracted from a
 * LevelDef.  Each layer is non-fatal: a missing PNG prints a warning and
 * leaves that layer's texture NULL (skipped at render time).
 *
 * count must be <= MAX_BACKGROUND_LAYERS; excess entries are silently ignored.
 */
void parallax_init_from_def(ParallaxSystem *ps, AssetCache *cache,
                            const char (*paths)[64], const float *speeds, int count);

/*
 * parallax_layer_offset — How far a layer's tiles are shifted left.
 *
 * Returns (int)(cam_x × speed) wrapped into [0, tex_w): the first tile is
 * drawn at x = -offset and the rest follow every tex_w pixels. A layer that
 * failed to load (tex_w <= 0) returns 0. Pure arithmetic, so tests can
 * check the scroll factors and wrapping without drawing anything.
 */
int parallax_layer_offset(const ParallaxLayer *layer, int cam_x);

/*
 * parallax_render — Draw all layers back-to-front with horizontal tiling.
 *
 * cam_x is the integer camera offset for this frame (from game_frame).
 * Each layer computes its own scroll offset as (int)(cam_x × speed) % tex_w,
 * then tiles the texture to cover the full GAME_W canvas width. Opaque
 * layers are drawn without blending, and each layer draws only its band of
 * visible rows.
 */
void parallax_render(const ParallaxSystem *ps, int cam_x);

/*
 * parallax_cleanup — Give every layer's image back to the asset cache.
 *
 * Pass the cache the layers were loaded from. Must be called before the
 * renderer is destroyed. NULL textures (failed loads) are safely skipped.
 */
void parallax_cleanup(ParallaxSystem *ps, AssetCache *cache);
