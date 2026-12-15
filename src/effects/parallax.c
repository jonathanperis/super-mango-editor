/*
 * parallax.c — Multi-layer parallax background: init, tiled render, cleanup.
 *
 * All layer PNG files are 384×216 RGBA.  The game canvas is 400×300.
 * Each layer is stretched to GAME_W × GAME_H per tile and repeated
 * horizontally so the seam never falls within the visible window.
 *
 * Scroll math per layer:
 *   parallax_x = cam_x × speed          (virtual position of this layer)
 *   offset     = (int)parallax_x % tex_w (wrap into one tile width)
 *   First tile drawn at x = -offset; subsequent tiles step by tex_w.
 *   Loop runs while dx < GAME_W, guaranteeing full coverage with no gaps.
 */

#include <math.h>       /* ceilf                                  */
#include <stdio.h>      /* fprintf, stderr                        */

#include "parallax.h"
#include "game_constants.h" /* GAME_W, GAME_H                         */
#include <rlgl.h>       /* rlDisableColorBlend; after raylib.h, which parallax.h includes */

/* ------------------------------------------------------------------ */
/* Layer configuration table                                          */
/* ------------------------------------------------------------------ */

/*
 * LAYER_CONFIG — defines every parallax layer in back-to-front order.
 *
 * To add a layer: append a new { path, speed } entry.
 * To remove a layer: delete its row.
 * To swap an asset (e.g. use the _lightened variant): change the path.
 * No other file needs to change.
 *
 * Speed guide:
 *   0.00 — completely static; good for the base sky gradient.
 *   0.08 — near-static; silhouetted mountains far in the distance.
 *   0.15 — slow drift; distant clouds behind the main cloud layer.
 *   0.25 — visible parallax; mid-ground cloud layer 1.
 *   0.38 — moderate; mid-ground cloud layer 2.
 *   0.50 — half camera speed; closest cloud layer before the gameplay plane.
 */
static const struct {
    const char *path;   /* PNG path relative to the repo root     */
    float       speed;  /* parallax scroll fraction (0 = static)  */
} LAYER_CONFIG[] = {
    { "assets/sprites/backgrounds/sky_blue.png",               0.00f },
    { "assets/sprites/backgrounds/clouds_bg.png",         0.08f },
    { "assets/sprites/backgrounds/glacial_mountains.png", 0.15f },
    { "assets/sprites/backgrounds/clouds_mg_3.png",       0.25f },
    { "assets/sprites/backgrounds/clouds_mg_2.png",       0.38f },
    { "assets/sprites/backgrounds/clouds_lonely.png",      0.44f },
    { "assets/sprites/backgrounds/clouds_mg_1.png",       0.50f },
};

/* Number of entries in LAYER_CONFIG, computed at compile time. */
#define LAYER_COUNT  (int)(sizeof(LAYER_CONFIG) / sizeof(LAYER_CONFIG[0]))

/* ------------------------------------------------------------------ */

/*
 * measure_layer — Populate alpha visibility bounds once from cached image
 * metrics. Falls back to full-texture bounds if metrics cannot be read.
 */
static void apply_layer_metrics(ParallaxLayer *layer, const ImageMetrics *metrics,
                                int has_metrics)
{
    layer->opaque          = 0;
    layer->first_row       = 0;
    layer->row_count       = layer->tex_h;
    layer->first_col       = 0;
    layer->col_count       = layer->tex_w;
    layer->opaque_from_row = layer->tex_h;

    if (!has_metrics) return;

    layer->opaque          = metrics->opaque;
    layer->first_row       = metrics->first_row;
    layer->row_count       = metrics->row_count;
    layer->first_col       = metrics->first_col;
    layer->col_count       = metrics->col_count;
    layer->opaque_from_row = metrics->opaque_from_row;
}

/*
 * trim_occluded_layers — Trim the bottom of each layer where any later layer's
 * contiguous full-width opaque bottom band completely covers it on screen.
 *
 * All layers stretch to GAME_H vertically and tile edge-to-edge horizontally,
 * so a later layer whose rows [opaque_from_row .. tex_h - 1] have alpha 255
 * hides everything below screen Y = opaque_from_row * GAME_H / tex_h. We keep
 * 1 extra row on earlier layers (when opaque_y > 0) to prevent 1-px subpixel
 * seams between differing vertical step scales.
 */
static void trim_occluded_layers(ParallaxSystem *ps)
{
    for (int i = 0; i < ps->count; i++) {
        ParallaxLayer *layer = &ps->layers[i];
        if (!layer->texture || layer->tex_h <= 0 || layer->row_count <= 0) continue;

        float min_opaque_y = (float)GAME_H;
        for (int j = i + 1; j < ps->count; j++) {
            const ParallaxLayer *later = &ps->layers[j];
            if (!later->texture || later->tex_w <= 0 || later->tex_h <= 0) continue;
            if (later->opaque_from_row >= later->tex_h) continue;

            float opaque_y = (float)later->opaque_from_row * (float)GAME_H / (float)later->tex_h;
            if (opaque_y < min_opaque_y) min_opaque_y = opaque_y;
        }

        if (min_opaque_y <= 0.0f) {
            layer->row_count = 0;
        } else if (min_opaque_y < (float)GAME_H) {
            int keep_end = (int)ceilf(min_opaque_y * (float)layer->tex_h / (float)GAME_H) + 1;
            int vis_end = layer->first_row + layer->row_count;
            if (keep_end < vis_end) {
                layer->row_count = (keep_end > layer->first_row)
                                   ? (keep_end - layer->first_row) : 0;
            }
        }
    }
}

/* ------------------------------------------------------------------ */

/*
 * parallax_init — Load every layer texture defined in LAYER_CONFIG.
 *
 * Each layer is loaded independently and non-fatally: if a PNG is missing
 * or corrupt, a warning is printed and that layer's texture is left NULL.
 * The game continues running; NULL layers are simply skipped at render time.
 *
 * Texture metadata supplies the natural pixel dimensions of each loaded
 * texture, which the render function uses to compute the tile offset and
 * ensure full horizontal coverage of the canvas.
 */
void parallax_init(ParallaxSystem *ps, AssetCache *cache)
{
    ps->count = LAYER_COUNT;

    for (int i = 0; i < LAYER_COUNT; i++) {
        ParallaxLayer *layer = &ps->layers[i];

        *layer = (ParallaxLayer){ .speed = LAYER_CONFIG[i].speed };

        /*
         * Get the image from the asset cache: decoded and uploaded to GPU
         * memory the first time, handed back as it is afterwards.
         * Returns NULL on failure (file not found, unsupported format, etc.).
         */
        ImageMetrics metrics = {0};
        int has_metrics = 0;
        layer->texture = asset_cache_texture_acquire_with_metrics(
            cache, LAYER_CONFIG[i].path, &metrics, &has_metrics);
        if (!layer->texture) {
            fprintf(stderr, "Warning: parallax layer %s not loaded\n", LAYER_CONFIG[i].path);
            continue;   /* leave tex_w/tex_h at 0; render will skip this layer */
        }

        /*
         * Read the dimensions retained with the texture handle.
         * These are stored per-layer so the render function can compute the
         * correct tile repeat period without knowing the source asset size.
         */
        layer->tex_w = layer->texture->width;
        layer->tex_h = layer->texture->height;
        apply_layer_metrics(layer, &metrics, has_metrics);
    }

    trim_occluded_layers(ps);
}

/* ------------------------------------------------------------------ */

/*
 * parallax_init_from_def — Load layers from level-definition path/speed arrays.
 *
 * Same logic as parallax_init but reads from caller-provided arrays instead
 * of the internal LAYER_CONFIG table.  Used when the LevelDef provides its
 * own parallax configuration.  count is clamped to MAX_BACKGROUND_LAYERS.
 */
void parallax_init_from_def(ParallaxSystem *ps, AssetCache *cache,
                            const char (*paths)[64], const float *speeds, int count)
{
    if (count > MAX_BACKGROUND_LAYERS) count = MAX_BACKGROUND_LAYERS;
    ps->count = count;

    for (int i = 0; i < count; i++) {
        ParallaxLayer *layer = &ps->layers[i];

        *layer = (ParallaxLayer){ .speed = speeds[i] };

        ImageMetrics metrics = {0};
        int has_metrics = 0;
        layer->texture = asset_cache_texture_acquire_with_metrics(
            cache, paths[i], &metrics, &has_metrics);
        if (!layer->texture) {
            fprintf(stderr, "Warning: parallax layer %s not loaded\n", paths[i]);
            continue;
        }

        layer->tex_w = layer->texture->width;
        layer->tex_h = layer->texture->height;
        apply_layer_metrics(layer, &metrics, has_metrics);
    }

    trim_occluded_layers(ps);
}

/* ------------------------------------------------------------------ */

/*
 * parallax_render — Draw every layer with horizontal tiling and parallax offset.
 *
 * For each layer the horizontal scroll offset is:
 *
 *   parallax_x = cam_x × layer.speed
 *
 * This gives the "virtual camera position" for this layer.  Layers with a
 * low speed factor barely move as the camera scrolls, simulating distance.
 *
 * The tile offset (how many pixels the tile has shifted leftward):
 *
 *   offset = (int)parallax_x % tex_w
 *
 * Modulo wraps the offset back into [0, tex_w), guaranteeing seamless
 * repetition regardless of how far the player has scrolled.
 *
 * Tiles are drawn from x = -offset (the partial tile peeking in from the
 * left) stepping by tex_w until dx >= GAME_W.  The first tile covers the
 * left edge; the last covers whatever gap remains at the right edge.
 * The render target clips anything drawn outside [0, GAME_W).
 *
 * The destination rect stretches each tile to tex_w × GAME_H so the layer
 * fills the full canvas height.  (Natural height is 216 px; GAME_H is 300 px.)
 *
 * Overdraw: level 02 stacks seven layers, so every canvas pixel would be
 * read, blended and written seven times. Two things cut that down:
 *
 *   - Visible rows only. Most layers are clouds or mountains with clear sky
 *     above and below; measure_layer found the band of rows that has any
 *     visible pixel, and only that band is drawn (sprite_draw_rows), placed
 *     where it falls in the full 216 → 300 stretch. This saves about a
 *     third of the frame on the software renderer. A pixel row that lies
 *     exactly on a border between two texture rows can now pick the
 *     neighbouring row (about 0.5% of the pixels moved by one texture row);
 *     the optimization lessons page in the manual explains why.
 *   - An opaque layer (the sky) is drawn with blending off: blending a
 *     pixel of alpha 255 gives the source colour anyway, so reading the
 *     destination first is wasted work.
 */
int parallax_layer_offset(const ParallaxLayer *layer, int cam_x)
{
    if (!layer || layer->tex_w <= 0) return 0;
    /*
     * cam_x × speed gives the virtual pan distance.  The modulo wraps it
     * into one tile width so tiles repeat seamlessly.
     *
     * Adding tex_w before the final modulo ensures the result is always
     * non-negative even when cam_x × speed is negative (C's % keeps the
     * sign of the left operand, so -5 % 384 is -5, not 379).
     */
    int parallax_x = (int)(cam_x * layer->speed);
    return ((parallax_x % layer->tex_w) + layer->tex_w) % layer->tex_w;
}

/* A layer that loaded, and whose image is opaque in every pixel. */
static int layer_is_opaque(const ParallaxLayer *layer)
{
    return layer->texture && layer->tex_w > 0 && layer->opaque;
}

void parallax_render(const ParallaxSystem *ps, int cam_x)
{
    for (int i = 0; i < ps->count; i++) {
        const ParallaxLayer *layer = &ps->layers[i];

        /* Skip layers that failed to load or are completely occluded/empty */
        if (!layer->texture || layer->tex_w <= 0 ||
            layer->row_count <= 0 || layer->col_count <= 0) continue;

        /* Horizontal scroll offset for this layer, in [0, tex_w). */
        int offset = parallax_layer_offset(layer, cam_x);

        /*
         * Blending is a setting of the whole batch, not of one quad, so
         * an opaque layer hands over what is queued, turns blending off
         * for its own tiles, hands those over and turns it back on.
         */
        int opaque = layer_is_opaque(layer);
        if (opaque) {
            rlDrawRenderBatchActive();
            rlDisableColorBlend();
        }

        /*
         * Tile the texture horizontally to cover the full canvas width.
         *
         * dx starts at -offset: the leftmost tile is shifted partially
         * off-screen to the left so its visible right edge aligns seamlessly
         * with the next tile. Tiles whose visible column band falls entirely
         * outside [0, GAME_W) are skipped before submitting a quad.
         */
        for (int dx = -offset; dx < GAME_W; dx += layer->tex_w) {
            int draw_x = dx + layer->first_col;
            if (draw_x + layer->col_count <= 0 || draw_x >= GAME_W) continue;

            /*
             * dst — destination rect on the logical canvas.
             *   x = dx           : screen position (may be negative for the first tile)
             *   y = 0            : always anchored to the top of the canvas
             *   w = layer->tex_w : natural width; no horizontal scaling (1:1)
             *   h = GAME_H       : stretch to full canvas height (216 → 300 px)
             */
            IntRect dst = { dx, 0, layer->tex_w, GAME_H };

            /*
             * Draw only the layer's visible region (cropped vertically, pruned
             * behind later opaque bands, and cropped horizontally to non-empty
             * columns).
             */
            sprite_draw_region(layer->texture, layer->first_col, layer->first_row,
                               layer->col_count, layer->row_count, &dst, WHITE);
        }

        if (opaque) {
            rlDrawRenderBatchActive();
            rlEnableColorBlend();
        }
    }
}

/* ------------------------------------------------------------------ */

/*
 * parallax_cleanup — Release every layer's image to the asset cache.
 *
 * The cache owns the textures; each layer only gives back the reference it
 * acquired. Failed asset slots are NULL, and releasing NULL does nothing.
 */
void parallax_cleanup(ParallaxSystem *ps, AssetCache *cache)
{
    for (int i = 0; i < ps->count; i++) {
        asset_cache_texture_release(cache, ps->layers[i].texture);
        ps->layers[i] = (ParallaxLayer){0};
    }
    ps->count = 0;
}
