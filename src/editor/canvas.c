/*
 * canvas.c — Level canvas renderer for the Super Mango level editor.
 *
 * This is the most complex rendering module in the editor.  It draws the
 * entire game world inside the editor viewport, reproducing every
 * entity at its exact game display size and derived Y position.  The result
 * is a WYSIWYG preview: what designers see here matches the running game.
 *
 * The world width is dynamic, calculated from screen_count:
 *   world_w = screen_count * GAME_W (default 4 screens = 1600 px)
 *
 * Rendering order (back to front):
 *   1. Sky: flat blue, then every background layer with parallax
 *   2. Platforms (pillars) — 9-slice tiled
 *   3. Floor — 9-slice tiled with sea gap edge caps
 *   4. Water strips in sea gaps
 *   5. Entities in game render order (rails, surfaces, collectibles,
 *      hazards, enemies)
 *   6. Fog layers (when the toolbar's Fog toggle is on), then the shading
 *      of everything outside the level
 *   7. Selection highlight
 *   8. Ghost preview (placement mode)
 *   9. Grid overlay (optional)
 *  10. The "cannot load this level yet" banner, when the level fails the
 *      game's checks but can still be drawn
 */

#include "canvas.h"
#include "editor_textures.h"  /* editor_platform_tile_texture */

#include <math.h>       /* floorf for the fog tiles                       */
#include <stdio.h>      /* snprintf for debug labels                      */
#include <string.h>    /* strcmp for platform texture selection          */

#include "editor.h"     /* EditorState, EntityType, CANVAS_W, TOOLBAR_H, etc. */
#include <rlgl.h>       /* rlDisableColorBlend / rlEnableColorBlend        */
#include "editor_campaign.h" /* the Campaign view drawn in the canvas's place  */
#include "entity_meta.h" /* Editor display dimensions and rail helpers          */
#include "hit_test.h"    /* editor_entity_bounds: sprites, selection outline     */
#include "editor_handles.h" /* patrol ranges and resize handles                  */
#include "tools.h"       /* editor_snap_point for the placement ghost           */
#include "editor_session.h" /* editor_document_hash */
#include "../levels/level_loader.h"
#include "../levels/level_validate.h" /* level_validate_preview */
#include "../shared/geometry.h" /* float_same_value */
#include "../surfaces/rail.h"    /* Rail, rail_init_from_placements: rail riders */
#include "../game_constants.h" /* GAME_W, GAME_H, FLOOR_Y, TILE_SIZE,
                                   FLOOR_GAP_W, GRAVITY; MAX_* via level.h */

/* ------------------------------------------------------------------ */
/* Helper: dynamic world width from editor's screen_count setting */
#define EDITOR_WORLD_W(es) \
    (level_screen_count(&(es)->level) * GAME_W)

/* World-to-screen coordinate transform helpers                        */
/* ------------------------------------------------------------------ */

/*
 * w2s_x — Convert a world-space x coordinate to a screen-space x.
 *
 * Subtracts the camera scroll offset and applies the zoom factor so that
 * the visible portion of the dynamic-width world maps onto the CANVAS_W-pixel
 * viewport.  The result can be negative (entity is off-screen left).
 */
static inline int w2s_x(const EditorState *es, float wx)
{
    return (int)((wx - es->camera.x) * es->camera.zoom);
}

/*
 * w2s_y — Convert a world-space y coordinate to a screen-space y.
 *
 * Subtracts the vertical scroll, applies zoom and adds TOOLBAR_H to offset
 * below the toolbar strip.  At 1x/2x the 300-px world fits and camera.y is
 * 0; at 3x/5x camera.y lets the designer scroll down to the floor.
 */
static inline int w2s_y(const EditorState *es, float wy)
{
    return (int)((wy - es->camera.y) * es->camera.zoom) + TOOLBAR_H;
}

/*
 * w2s_w / w2s_h — Scale a width or height from world pixels to screen pixels.
 *
 * Ensures that a 1-pixel minimum is returned so thin entities remain visible
 * at extreme zoom-out levels.
 */
static inline int w2s_w(const EditorState *es, int w)
{
    int sw = (int)(w * es->camera.zoom);
    return sw < 1 ? 1 : sw;
}

static inline int w2s_h(const EditorState *es, int h)
{
    int sh = (int)(h * es->camera.zoom);
    return sh < 1 ? 1 : sh;
}

/* ------------------------------------------------------------------ */
/* Internal rendering helpers — forward declarations                   */
/* ------------------------------------------------------------------ */

static void render_sky(EditorState *es);
static void render_fog(EditorState *es);
static void render_outside_world(EditorState *es);
static void render_platforms(EditorState *es);
static void render_floor(EditorState *es);
static void render_water(EditorState *es);
static void render_rails(EditorState *es);
static void render_float_platforms(EditorState *es);
static void render_spike_rows(EditorState *es);
static void render_spike_platforms(EditorState *es);
static void render_bridges(EditorState *es);
static void render_bouncepads(EditorState *es);
static void render_vines(EditorState *es);
static void render_ladders(EditorState *es);
static void render_ropes(EditorState *es);
static void render_checkpoints(EditorState *es);
static void render_sprites(EditorState *es, const EntityType *types, int count);
static void render_selection(EditorState *es);
static void render_patrol_ranges(EditorState *es);
static void render_handles(EditorState *es);
static void render_ghost(EditorState *es);
static void render_grid(EditorState *es);
static void render_screens(EditorState *es);

/* ------------------------------------------------------------------ */
/* Helper — draw an outlined rectangle (selection / ghost highlight)    */
/* ------------------------------------------------------------------ */

/*
 * draw_outline — Draw a rectangular outline with a given line thickness.
 *
 * raylib's DrawRectangleLinesEx draws four filled edges, so integer inputs
 * keep integer placement at every editor zoom level (DrawRectangleLines
 * would draw GL lines with a half-pixel offset instead).
 */
static void draw_outline(int x, int y, int w, int h, int thickness, Color color)
{
    DrawRectangleLinesEx((Rectangle){(float)x, (float)y, (float)w, (float)h},
                         (float)thickness, color);
}

/* ------------------------------------------------------------------ */
/* Helper — draw a filled rect with texture source crop                */
/* ------------------------------------------------------------------ */

/*
 * draw_tex — Draw a texture (or cropped region) at a world position.
 *
 * src can be NULL to draw the entire texture.  wx/wy are world-space
 * coordinates; dw/dh are world-space dimensions that get scaled to screen.
 */
static void draw_tex(EditorState *es, Texture2D *tex, const IntRect *src,
                     float wx, float wy, int dw, int dh)
{
    if (!tex) return;
    IntRect dst = {
        w2s_x(es, wx),
        w2s_y(es, wy),
        w2s_w(es, dw),
        w2s_h(es, dh)
    };
    sprite_draw(tex, src, &dst, 0, SPRITE_NORMAL, WHITE);
}

/* ------------------------------------------------------------------ */
/* Plain sprites — one picture per placement                           */
/* ------------------------------------------------------------------ */

/*
 * These types draw one sprite (or one cropped frame of it) in the
 * rectangle editor_entity_bounds gives, the same box a click tests
 * against.  render_sprites draws them in the order listed, so each table
 * is part of the back-to-front order in canvas_render.  Types that tile,
 * animate or draw a marker (platforms, rails, vines, checkpoints, ...)
 * keep their own render_* function.
 */
#define ARRAY_LEN(arr) ((int)(sizeof(arr) / sizeof((arr)[0])))

static const EntityType s_pickup_sprites[] = {
    ENT_COIN, ENT_STAR_YELLOW, ENT_STAR_GREEN, ENT_STAR_RED, ENT_LAST_STAR,
    ENT_PLAYER_SPAWN,   /* the first frame of the idle sheet */
};

static const EntityType s_hazard_and_enemy_sprites[] = {
    ENT_BLUE_FLAME, ENT_FIRE_FLAME, ENT_SPIKE_BLOCK, ENT_AXE_TRAP, ENT_CIRCULAR_SAW,
    ENT_FISH, ENT_FASTER_FISH, ENT_SPIDER, ENT_JUMPING_SPIDER, ENT_BIRD, ENT_FASTER_BIRD,
};

/* ------------------------------------------------------------------ */
/* canvas_render — Main entry point: draw the full level preview        */
/* ------------------------------------------------------------------ */

/* The preview and runtime checks of the current document, run again only
 * when the document has changed since they last ran. */
static void canvas_check(EditorState *es)
{
    uint64_t hash = es->frame_document_hash_valid
                        ? es->validated_document_hash
                        : editor_document_hash(&es->level);
    if (es->canvas_check.valid && es->canvas_check.hash == hash) return;
    es->canvas_check.valid = 1;
    es->canvas_check.hash = hash;
    es->canvas_check.error[0] = '\0';
    es->canvas_check.preview_failed = level_validate_preview(
        &es->level, es->canvas_check.error, sizeof(es->canvas_check.error)) != 0;
    es->canvas_check.runtime_failed = !es->canvas_check.preview_failed &&
        level_validate_runtime(&es->level, es->canvas_check.error,
                               sizeof(es->canvas_check.error)) != 0;
}

int canvas_banner_contains(EditorState *es, int sx, int sy)
{
    if (!es || es->campaign || sx < 0 || sx >= CANVAS_W ||
        sy < CANVAS_BANNER_Y || sy >= CANVAS_BANNER_Y + CANVAS_BANNER_H) return 0;
    canvas_check(es);
    return es->canvas_check.runtime_failed;
}

void canvas_render(EditorState *es)
{
    const char *error = es->canvas_check.error;
    /* The Campaign view takes the canvas's place while it is open. */
    if (es->campaign) {
        editor_campaign_render(es);
        return;
    }
    /* Properties and Undo stay available while an invalid draft is corrected.
     * Never feed rejected counts/dimensions into the preview's tile loops;
     * any other mistake (a path, a speed, a coin outside the world) leaves
     * the level drawn, with a banner naming it. */
    canvas_check(es);
    if (es->canvas_check.preview_failed) {
        ui_label(&es->ui, 12, TOOLBAR_H + 12, "Preview paused: fix the field named below in the side panel, or press Ctrl+Z");
        ui_label(&es->ui, 12, TOOLBAR_H + 32, error);
        return;
    }
    int has_error = es->canvas_check.runtime_failed;
    /*
     * Set a clip rectangle so that nothing we draw bleeds outside the canvas
     * area into the toolbar, status bar, or side panel.
     */
    ui_clip_begin(&es->ui, 0, TOOLBAR_H, CANVAS_W, CANVAS_H);

    /* ---- Layer 1: Sky background ---- */
    render_sky(es);

    /* ---- Layer 2: Platforms (pillars) — behind the floor ---- */
    render_platforms(es);

    /* ---- Layer 3: Floor (9-slice with sea gap edge caps) ---- */
    render_floor(es);

    /* ---- Layer 4: Water in sea gaps ---- */
    render_water(es);

    /* ---- Layer 5: Entities in game render order (back to front) ---- */

    /* Rail paths — drawn first as background guides */
    render_rails(es);

    /* Surfaces — floating platforms, spikes, bridges, bouncepads */
    render_float_platforms(es);
    render_spike_rows(es);
    render_spike_platforms(es);
    render_bridges(es);
    render_bouncepads(es);

    /* Climbables — vines, ladders, ropes */
    render_vines(es);
    render_ladders(es);
    render_ropes(es);

    /* Collectibles and the player spawn, then the checkpoint markers */
    render_sprites(es, s_pickup_sprites, ARRAY_LEN(s_pickup_sprites));
    render_checkpoints(es);

    /* Hazards, then enemies (water enemies first, then ground, then air) */
    render_sprites(es, s_hazard_and_enemy_sprites, ARRAY_LEN(s_hazard_and_enemy_sprites));

    /* Fog over the level, when asked for; then the space outside it. */
    if (es->show_fog) render_fog(es);
    render_outside_world(es);

    /* ---- Layer 6: Patrol ranges, the selection highlight and the
     *      selected entity's resize handles ---- */
    render_patrol_ranges(es);
    render_selection(es);
    render_handles(es);

    /* ---- Layer 7: Ghost preview (placement mode) ---- */
    render_ghost(es);

    /* ---- Layer 8: Grid overlay (if enabled) ---- */
    if (es->show_grid) {
        render_grid(es);
    }
    render_screens(es);

    /* ---- Layer 9: what keeps the level from loading in the game ---- */
    if (has_error) {
        char banner[192];
        Color shade = ui_color(&es->ui, UI_COLOR_PANEL);
        shade.a = 230;
        /* Along the canvas's bottom edge, clear of the screen numbers at
         * the top; a click on it goes to the problem (editor_events.c). */
        snprintf(banner, sizeof(banner), "The game cannot load this level yet: %s (click to fix)", error);
        DrawRectangle(0, CANVAS_BANNER_Y, CANVAS_W, CANVAS_BANNER_H, shade);
        ui_label_color(&es->ui, 8, CANVAS_BANNER_Y + 5, banner, ui_color(&es->ui, UI_COLOR_ERROR));
    }

    /* Remove the clip rectangle so other UI elements can draw freely */
    ui_clip_end(&es->ui);
}

/* ------------------------------------------------------------------ */
/* canvas_screen_to_world — Reverse transform: screen -> world         */
/* ------------------------------------------------------------------ */

/*
 * Inverts the w2s_x / w2s_y transform.
 *
 *   world_x = screen_x / zoom + camera.x
 *   world_y = (screen_y - TOOLBAR_H) / zoom + camera.y
 *
 * This is the one place screen pixels become world pixels: mouse events,
 * the status-bar readout and the placement ghost all call it.
 */
void canvas_screen_to_world(const EditorState *es, int sx, int sy,
                            float *wx, float *wy)
{
    /* A zeroed EditorState (tests, early startup) has zoom 0; treat it as
     * 1x instead of dividing by zero. */
    float zoom = es->camera.zoom > 0.0f ? es->camera.zoom : 1.0f;
    *wx = (float)sx / zoom + es->camera.x;
    *wy = (float)(sy - TOOLBAR_H) / zoom + es->camera.y;
}

/* ------------------------------------------------------------------ */
/* Camera clamping and zoom                                            */
/* ------------------------------------------------------------------ */

/* Clamp one camera axis so the view never scrolls past the world. */
static float clamp_camera_axis(float value, float world_size, float view_size)
{
    float max = world_size - view_size;  /* negative when the world fits */
    if (value > max) value = max;
    if (value < 0.0f) value = 0.0f;
    return value;
}

void canvas_clamp_camera(EditorState *es)
{
    float zoom = es->camera.zoom > 0.0f ? es->camera.zoom : 1.0f;
    /* editor_world_width caps a hand-edited screen_count, so this is safe
     * to run every frame even while the level is invalid. */
    float world_w = editor_world_width(&es->level);
    es->camera.x = clamp_camera_axis(es->camera.x, world_w, CANVAS_W / zoom);
    es->camera.y = clamp_camera_axis(es->camera.y, (float)GAME_H, CANVAS_H / zoom);
}

void canvas_set_zoom(EditorState *es, float zoom, int anchor_sx, int anchor_sy)
{
    float wx, wy;

    if (zoom <= 0.0f) return;
    /* Remember which world point is under the anchor, change zoom, then
     * scroll so that same point is under the anchor again. */
    canvas_screen_to_world(es, anchor_sx, anchor_sy, &wx, &wy);
    es->camera.zoom = zoom;
    es->camera.x = wx - (float)anchor_sx / zoom;
    es->camera.y = wy - (float)(anchor_sy - TOOLBAR_H) / zoom;
    canvas_clamp_camera(es);
}

/* ------------------------------------------------------------------ */
/* canvas_contains — Hit test for the canvas rectangle                 */
/* ------------------------------------------------------------------ */

static const float s_zoom_presets[CANVAS_ZOOM_COUNT] = { 0.25f, 0.5f, 1.0f, 2.0f, 3.0f, 5.0f };
static const char *s_zoom_labels[CANVAS_ZOOM_COUNT] = {
    "Zoom: 1/4x", "Zoom: 1/2x", "Zoom: 1x", "Zoom: 2x", "Zoom: 3x", "Zoom: 5x"
};

float canvas_zoom_preset(int index)
{
    return index >= 0 && index < CANVAS_ZOOM_COUNT ? s_zoom_presets[index] : 1.0f;
}

const char *canvas_zoom_label(int index)
{
    return index >= 0 && index < CANVAS_ZOOM_COUNT ? s_zoom_labels[index] : "Zoom";
}

int canvas_zoom_index(float zoom)
{
    /* Zoom is only ever set from this table, so compare exactly. */
    for (int i = 0; i < CANVAS_ZOOM_COUNT; i++)
        if (float_same_value(s_zoom_presets[i], zoom)) return i;
    return -1;
}

void canvas_zoom_to_fit(EditorState *es)
{
    float world_w = editor_world_width(&es->level);
    float fit_w = (float)CANVAS_W / world_w, fit_h = (float)CANVAS_H / (float)GAME_H;
    float fit = fit_w < fit_h ? fit_w : fit_h;
    /* The largest preset that shows it all; a level too long even for the
     * smallest preset gets the exact zoom that fits it. */
    float zoom = fit;
    for (int i = 0; i < CANVAS_ZOOM_COUNT; i++)
        if (s_zoom_presets[i] <= fit) zoom = s_zoom_presets[i];
    es->camera.zoom = zoom;
    es->camera.x = 0.0f;
    es->camera.y = 0.0f;
    canvas_clamp_camera(es);
}

int canvas_contains(int sx, int sy)
{
    return sx >= 0 && sx < CANVAS_W &&
           sy >= TOOLBAR_H && sy < TOOLBAR_H + CANVAS_H;
}

int canvas_shows(const EditorState *es, const EditorRect *r)
{
    float zoom = es->camera.zoom > 0.0f ? es->camera.zoom : 1.0f;
    return r->x + r->w > es->camera.x && r->x < es->camera.x + CANVAS_W / zoom &&
           r->y + r->h > es->camera.y && r->y < es->camera.y + CANVAS_H / zoom;
}

void canvas_center_on(EditorState *es, const EditorRect *r)
{
    float zoom = es->camera.zoom > 0.0f ? es->camera.zoom : 1.0f;
    es->camera.x = r->x + r->w / 2.0f - (float)CANVAS_W / (2.0f * zoom);
    es->camera.y = r->y + r->h / 2.0f - (float)CANVAS_H / (2.0f * zoom);
    canvas_clamp_camera(es);
}

/* ================================================================== */
/* Internal rendering functions — one per visual layer / entity type    */
/* ================================================================== */

/* ---- Sky --------------------------------------------------------- */

/*
 * draw_parallax_layer — One background layer as the game draws it
 * (parallax_render): tiles at the image's own width, stretched to the
 * level's height, shifted by the camera times the layer's speed.  The
 * editor's camera stands in for the game's, so scrolling the canvas moves
 * each layer at its own rate, as playing does.
 */
static ImageMetrics canvas_layer_metrics(const Texture2D *tex, const ImageMetrics *stored,
                                         int has_stored)
{
    if (has_stored) return *stored;
    return (ImageMetrics){
        .opaque = 0,
        .first_row = 0,
        .row_count = tex->height,
        .first_col = 0,
        .col_count = tex->width,
        .opaque_from_row = tex->height,
    };
}

static void draw_parallax_layer(EditorState *es, Texture2D *tex, float speed,
                                const ImageMetrics *m, int draw_rows)
{
    if (draw_rows <= 0 || m->col_count <= 0) return;
    int tex_w = tex->width;
    float zoom = es->camera.zoom > 0.0f ? es->camera.zoom : 1.0f;
    float shift = (isfinite(speed) && isfinite(es->camera.x))
                  ? fmodf(es->camera.x * speed, (float)tex_w)
                  : 0.0f;
    if (!isfinite(shift)) shift = 0.0f;
    if (shift < 0.0f) shift += (float)tex_w;
    int offset = (int)shift;
    float view_w = (float)CANVAS_W / zoom;
    if (m->opaque) {
        rlDrawRenderBatchActive();
        rlDisableColorBlend();
    }
    /* `offset` and `tex_w` are whole pixels, so the counter stays an int.
     * A float counter would be exact here too, and clang-tidy flags it. */
    for (int dx = -offset; (float)dx < view_w; dx += tex_w) {
        if ((float)(dx + m->first_col + m->col_count) <= 0.0f ||
            (float)(dx + m->first_col) >= view_w) continue;
        IntRect dst = { (int)((float)dx * zoom), w2s_y(es, 0.0f),
                        w2s_w(es, tex_w), w2s_h(es, GAME_H) };
        sprite_draw_region(tex, m->first_col, m->first_row, m->col_count, draw_rows,
                           &dst, WHITE);
    }
    if (m->opaque) {
        rlDrawRenderBatchActive();
        rlEnableColorBlend();
    }
}

/*
 * render_sky — The backdrop: a flat blue fill where opaque sky does not
 * cover the canvas, then every visible background band in order.
 */
static void render_sky(EditorState *es)
{
    int layers = es->level.background_layer_count;
    if (layers > MAX_BACKGROUND_LAYERS) layers = MAX_BACKGROUND_LAYERS;

    Texture2D *texs[MAX_BACKGROUND_LAYERS] = {0};
    ImageMetrics metrics[MAX_BACKGROUND_LAYERS] = {0};
    int draw_rows[MAX_BACKGROUND_LAYERS] = {0};

    for (int i = 0; i < layers; i++) {
        Texture2D *t = (i == 0) ? es->textures.sky : es->preview_layers[i];
        if (!t || t->width <= 0 || t->height <= 0) continue;
        texs[i] = t;
        metrics[i] = canvas_layer_metrics(t, &es->preview_layer_metrics[i],
                                          es->preview_layer_has_metrics[i]);
        draw_rows[i] = metrics[i].row_count;
    }

    for (int i = 0; i < layers; i++) {
        if (draw_rows[i] <= 0) continue;
        float min_opaque_y = (float)GAME_H;
        for (int j = i + 1; j < layers; j++) {
            if (!texs[j] || metrics[j].opaque_from_row >= texs[j]->height) continue;
            float opaque_y = (float)metrics[j].opaque_from_row * (float)GAME_H / (float)texs[j]->height;
            if (opaque_y < min_opaque_y) min_opaque_y = opaque_y;
        }
        if (min_opaque_y <= 0.0f) {
            draw_rows[i] = 0;
        } else if (min_opaque_y < (float)GAME_H) {
            int keep_end = (int)ceilf(min_opaque_y * (float)texs[i]->height / (float)GAME_H) + 1;
            int vis_end = metrics[i].first_row + draw_rows[i];
            if (keep_end < vis_end) {
                draw_rows[i] = (keep_end > metrics[i].first_row)
                               ? (keep_end - metrics[i].first_row) : 0;
            }
        }
    }

    const Color sky_blue = {0x87, 0xCE, 0xEB, 255};
    int top = w2s_y(es, 0.0f);
    int bot = top + w2s_h(es, GAME_H);
    if (layers > 0 && texs[0] && metrics[0].opaque && top <= TOOLBAR_H) {
        if (bot < TOOLBAR_H + CANVAS_H) {
            int y = bot > TOOLBAR_H ? bot : TOOLBAR_H;
            DrawRectangle(0, y, CANVAS_W, (TOOLBAR_H + CANVAS_H) - y, sky_blue);
        }
    } else {
        DrawRectangle(0, TOOLBAR_H, CANVAS_W, CANVAS_H, sky_blue);
    }

    for (int i = 0; i < layers; i++)
        draw_parallax_layer(es, texs[i], es->level.background_layers[i].speed,
                            &metrics[i], draw_rows[i]);
}

/*
 * render_fog — The level's fog layers, when the toolbar's Fog toggle is
 * on: each image tiled at the game's fog width (two screens) across the
 * level's height, at the fog's full opacity (FOG_ALPHA_MAX in fog.c).  The
 * game drifts and fades them; the preview holds them still.
 */
#define PREVIEW_FOG_W     (GAME_W * 2)
#define PREVIEW_FOG_ALPHA 120
static void render_fog(EditorState *es)
{
    int fogs = es->level.fog_layer_count;
    float zoom = es->camera.zoom > 0.0f ? es->camera.zoom : 1.0f;
    if (fogs > MAX_FOG_TEXTURES) fogs = MAX_FOG_TEXTURES;
    for (int i = 0; i < fogs; i++) {
        Texture2D *tex = es->preview_fog[i];
        if (!tex) continue;
        ImageMetrics m = canvas_layer_metrics(tex, &es->preview_fog_metrics[i],
                                              es->preview_fog_has_metrics[i]);
        if (m.row_count <= 0 || m.col_count <= 0) continue;
        float start = floorf(es->camera.x / PREVIEW_FOG_W) * PREVIEW_FOG_W;
        float end = es->camera.x + (float)CANVAS_W / zoom;
        if (!isfinite(start) || !isfinite(end)) continue;
        /* `start` is a whole multiple of PREVIEW_FOG_W. */
        for (int wx = (int)start; (float)wx < end; wx += PREVIEW_FOG_W) {
            IntRect dst = { w2s_x(es, (float)wx), w2s_y(es, 0.0f),
                            w2s_w(es, PREVIEW_FOG_W), w2s_h(es, GAME_H) };
            sprite_draw_region(tex, m.first_col, m.first_row, m.col_count, m.row_count,
                               &dst, (Color){255, 255, 255, PREVIEW_FOG_ALPHA});
        }
    }
}

/*
 * render_outside_world — Darken the canvas beyond the level: left of x 0,
 * right of its last screen and below its height, so the level's edges
 * read at a glance at any zoom.
 */
static void render_outside_world(EditorState *es)
{
    const Color shade = {0, 0, 0, 110};
    int left = w2s_x(es, 0.0f);
    int right = w2s_x(es, editor_world_width(&es->level));
    int top = w2s_y(es, 0.0f);
    int bottom = w2s_y(es, (float)GAME_H);
    if (left > 0) DrawRectangle(0, TOOLBAR_H, left, CANVAS_H, shade);
    if (right < CANVAS_W) DrawRectangle(right, TOOLBAR_H, CANVAS_W - right, CANVAS_H, shade);
    int l = left > 0 ? left : 0, r = right < CANVAS_W ? right : CANVAS_W;
    if (r > l && top > TOOLBAR_H) DrawRectangle(l, TOOLBAR_H, r - l, top - TOOLBAR_H, shade);
    if (r > l && bottom < TOOLBAR_H + CANVAS_H)
        DrawRectangle(l, bottom, r - l, TOOLBAR_H + CANVAS_H - bottom, shade);
}

/* ---- Platforms (pillars) ----------------------------------------- */

/*
 * render_platforms — Draw each ground pillar using 9-slice rendering.
 *
 * Mirrors the game's platforms_render: Grass_Oneway.png is a 48x48 sheet
 * divided into a 3x3 grid of 16x16 pieces.  Each piece has a structural
 * role (top/middle/bottom x left/center/right) and the renderer tiles
 * them to build pillars of arbitrary height.
 *
 * If the platform texture is unavailable, fall back to a solid brown rect.
 */
static void render_platforms(EditorState *es)
{
    const int P = TILE_SIZE / 3;  /* 9-slice piece size: 16 px */

    for (int i = 0; i < es->level.platform_count; i++) {
        const PlatformPlacement *pp = &es->level.platforms[i];

        /*
         * Derive world-space y and height from tile_height, matching
         * the game's platform_init formula:
         *   y = FLOOR_Y - tile_height * TILE_SIZE + 16
         *   h = tile_height * TILE_SIZE
         */
        float plat_x = pp->x;
        int   tw     = (pp->tile_width > 0) ? pp->tile_width : 1;
        int   plat_w = tw * TILE_SIZE;
        int   plat_h = pp->tile_height * TILE_SIZE;
        float plat_y = level_platform_top_y(pp->tile_height);

        /* A platform outside the view draws nothing: skip all its pieces. */
        EditorRect bounds = { plat_x, plat_y, (float)plat_w, (float)plat_h };
        if (!canvas_shows(es, &bounds)) continue;

        /* The platform's own tile image, loaded by path as the game does,
         * so any valid tile_path is shown as it will look in play. */
        Texture2D *tex = editor_platform_tile_texture(es, pp->tile_path);

        if (tex) {
            /* 9-slice tiling — walk every 16x16 piece inside the platform */
            for (int ty = 0; ty < plat_h; ty += P) {
                int piece_row;
                if (ty == 0)               piece_row = 0;  /* top: grass  */
                else if (ty + P >= plat_h) piece_row = 2;  /* bottom: base*/
                else                       piece_row = 1;  /* middle: dirt*/

                for (int tx = 0; tx < plat_w; tx += P) {
                    int piece_col;
                    if (tx == 0)                 piece_col = 0;  /* left  */
                    else if (tx + P >= plat_w)   piece_col = 2;  /* right */
                    else                         piece_col = 1;  /* center*/

                    IntRect src = { piece_col * P, piece_row * P, P, P };
                    IntRect dst = {
                        w2s_x(es, plat_x + (float)tx),
                        w2s_y(es, plat_y + (float)ty),
                        w2s_w(es, P),
                        w2s_h(es, P)
                    };
                    sprite_draw(tex, &src, &dst, 0, SPRITE_NORMAL, WHITE);
                }
            }
        } else {
            /* Fallback: solid brown rectangle */
            IntRect dst = {
                w2s_x(es, plat_x),
                w2s_y(es, plat_y),
                w2s_w(es, plat_w),
                w2s_h(es, plat_h)
            };
            DrawRectangle(dst.x,dst.y,dst.w,dst.h,(Color){0x8B,0x6B,0x4B,255});
        }
    }
}

/* ---- Floor (9-slice with sea gap handling) ----------------------- */

/*
 * render_floor — Draw the ground floor's visible stretch of the world.
 *
 * Replicates the game's 9-slice floor rendering:
 *   - Grass_Tileset.png is 48x48, divided into 3x3 grid of 16x16 pieces.
 *   - Three rows of pieces fill FLOOR_Y to GAME_H (48 px = 3 x 16).
 *   - Pieces inside sea gaps are skipped.
 *   - Pieces at gap boundaries use edge-cap columns for clean edges.
 */
static void render_floor(EditorState *es)
{
    const int P = TILE_SIZE / 3;  /* 9-slice piece size: 16 px */
    const int world_w = EDITOR_WORLD_W(es);

    /*
     * Only walk the pieces the canvas can show, resolving each column's
     * gap visibility and edge-cap slice once for all three floor rows.
     */
    float zoom = es->camera.zoom > 0.0f ? es->camera.zoom : 1.0f;
    int first_tx = ((int)(es->camera.x / (float)P) - 1) * P;
    int last_tx  = (int)(es->camera.x + (float)CANVAS_W / zoom) + P;
    if (first_tx < 0) first_tx = 0;
    if (last_tx > world_w) last_tx = world_w;

    for (int tx = first_tx; tx < last_tx; tx += P) {
        int in_gap = 0;
        int at_left_edge  = (tx <= 0);
        int at_right_edge = (tx + P >= world_w);
        int piece_col;

        for (int g = 0; g < es->level.floor_gap_count; g++) {
            int gx = es->level.floor_gaps[g];
            if (tx >= gx && tx + P <= gx + FLOOR_GAP_W) {
                in_gap = 1;
                break;
            }
            if (tx + P == gx)           at_right_edge = 1;
            if (tx == gx + FLOOR_GAP_W) at_left_edge  = 1;
        }
        if (in_gap) continue;

        if (at_left_edge && !at_right_edge)       piece_col = 0;
        else if (at_right_edge && !at_left_edge)  piece_col = 2;
        else                                      piece_col = 1;

        for (int ty = FLOOR_Y; ty < GAME_H; ty += P) {
            int piece_row;
            if (ty == FLOOR_Y)         piece_row = 0;  /* top:    grass edge */
            else if (ty + P >= GAME_H) piece_row = 2;  /* bottom: base edge  */
            else                       piece_row = 1;  /* middle: dirt fill  */

            IntRect src = { piece_col * P, piece_row * P, P, P };
            IntRect dst = {
                w2s_x(es, (float)tx),
                w2s_y(es, (float)ty),
                w2s_w(es, P),
                w2s_h(es, P)
            };
            sprite_draw(es->textures.floor_tile, &src, &dst, 0, SPRITE_NORMAL, WHITE);
        }
    }
}

/* ---- Water ------------------------------------------------------- */

/*
 * render_water — Draw a solid blue rect in each sea gap to represent water.
 *
 * The game's water strip sits at y = GAME_H - WATER_ART_H with a height of
 * WATER_ART_H (31 px).  We use a flat colour (#1A6BA0) here because the
 * canvas does not need animated water frames — just a clear visual indicator
 * that water exists in this gap.
 */
static void render_water(EditorState *es)
{

    for (int g = 0; g < es->level.floor_gap_count; g++) {
        float gx = (float)es->level.floor_gaps[g];
        float wy = (float)(GAME_H - WATER_ART_H);
        EditorRect bounds = { gx, wy, (float)FLOOR_GAP_W, (float)WATER_ART_H };
        if (!canvas_shows(es, &bounds)) continue;

        IntRect dst = {
            w2s_x(es, gx),
            w2s_y(es, wy),
            w2s_w(es, FLOOR_GAP_W),
            w2s_h(es, WATER_ART_H)
        };
        DrawRectangle(dst.x,dst.y,dst.w,dst.h,(Color){0x1A,0x6B,0xA0,255});
    }
}

/* ---- Rails ------------------------------------------------------- */

/*
 * render_rails — Draw rail paths as coloured outlines and 16x16 sub-tiles.
 */
static void render_rails(EditorState *es)
{

    for (int i = 0; i < es->level.rail_count; i++) {
        const RailPlacement *rp = &es->level.rails[i];
        float rx = (float)rp->x;
        float ry = (float)rp->y;
        int rw = rp->w * RAIL_TILE_W;
        int rh = rp->layout == RAIL_LAYOUT_RECT ? rp->h * RAIL_TILE_H : RAIL_TILE_H;
        /* Include the 2-px outline margin so edge-touching rails are never clipped. */
        EditorRect bounds = { rx - 2.0f, ry - 2.0f, (float)rw + 4.0f, (float)rh + 4.0f };
        if (!canvas_shows(es, &bounds)) continue;

        if (rp->layout == RAIL_LAYOUT_RECT) {
            /* Draw rectangle outline using four 2-px-thick edges */
            int sx = w2s_x(es, rx);
            int sy = w2s_y(es, ry);
            int sw = w2s_w(es, rw);
            int sh = w2s_h(es, rh);
            draw_outline(sx, sy, sw, sh, 2, (Color){0,0xAA,0,255});
        } else {
            /* RAIL_LAYOUT_HORIZ — horizontal line */
            int sx0 = w2s_x(es, rx);
            int sx1 = w2s_x(es, rx + (float)rw);
            int sy  = w2s_y(es, ry);

            /* Draw 2-pixel thick horizontal line */
            DrawRectangle(sx0,sy,sx1-sx0,2,(Color){0,0xAA,0,255});
        }

        /* Draw exact 16x16 rail connection sub-tiles matching rail.c */
        if (es->textures.rail) {
            if (rp->layout == RAIL_LAYOUT_RECT) {
                int tw = rp->w;
                int th = rp->h;
                IntRect vert_src = rail_connection_src(RAIL_N | RAIL_S);
                /* Top and bottom rows */
                for (int t = 0; t < tw; t++) {
                    uint8_t top_conn = t == 0 ? (RAIL_E | RAIL_S)
                                     : (t == tw - 1 ? (RAIL_W | RAIL_S) : (RAIL_E | RAIL_W));
                    uint8_t bot_conn = t == 0 ? (RAIL_E | RAIL_N)
                                     : (t == tw - 1 ? (RAIL_W | RAIL_N) : (RAIL_E | RAIL_W));
                    IntRect top_src = rail_connection_src(top_conn);
                    IntRect bot_src = rail_connection_src(bot_conn);
                    draw_tex(es, es->textures.rail, &top_src,
                             rx + (float)(t * RAIL_TILE_W), ry,
                             RAIL_TILE_W, RAIL_TILE_H);
                    draw_tex(es, es->textures.rail, &bot_src,
                             rx + (float)(t * RAIL_TILE_W),
                             ry + (float)((th - 1) * RAIL_TILE_H),
                             RAIL_TILE_W, RAIL_TILE_H);
                }
                /* Left and right columns (excluding corners) */
                for (int t = 1; t < th - 1; t++) {
                    draw_tex(es, es->textures.rail, &vert_src,
                             rx, ry + (float)(t * RAIL_TILE_H),
                             RAIL_TILE_W, RAIL_TILE_H);
                    draw_tex(es, es->textures.rail, &vert_src,
                             rx + (float)((tw - 1) * RAIL_TILE_W),
                             ry + (float)(t * RAIL_TILE_H),
                             RAIL_TILE_W, RAIL_TILE_H);
                }
            } else {
                /* HORIZ — open rail tiles matching build_horiz_rail */
                int tw = rp->w;
                for (int t = 0; t < tw; t++) {
                    uint8_t conn;
                    if (t == 0) conn = RAIL_E;
                    else if (t == tw - 1) conn = rp->end_cap ? RAIL_W : (RAIL_E | RAIL_W);
                    else conn = RAIL_E | RAIL_W;
                    IntRect src = rail_connection_src(conn);
                    draw_tex(es, es->textures.rail, &src,
                             rx + (float)(t * RAIL_TILE_W), ry,
                             RAIL_TILE_W, RAIL_TILE_H);
                }
            }
        }
    }
}

/*
 * slice3_piece — Select 3-slice piece:
 *   0 = left cap (and 1-tile fallback, matching float_platform_render)
 *   1 = centre fill
 *   2 = right cap
 */
static inline int slice3_piece(int index, int count)
{
    if (index == 0) return 0;
    if (index == count - 1) return 2;
    return 1;
}

static void draw_3slice_strip(EditorState *es, Texture2D *tex, int count,
                              float x, float y, int piece_w, int src_y, int h)
{
    for (int t = 0; t < count; t++) {
        IntRect src = { slice3_piece(t, count) * piece_w, src_y, piece_w, h };
        draw_tex(es, tex, &src, x + (float)(t * piece_w), y, piece_w, h);
    }
}

/* ---- Floating platforms ------------------------------------------ */

/*
 * render_float_platforms — Draw floating / crumble / rail platforms.
 */
static void render_float_platforms(EditorState *es)
{
    for (int i = 0; i < es->level.float_platform_count; i++) {
        const FloatPlatformPlacement *fp = &es->level.float_platforms[i];
        float fx = fp->x;
        float fy = fp->y;

        /* RAIL mode: compute position directly without stack rail arrays. */
        if (fp->mode == FLOAT_PLATFORM_RAIL) {
            if (fp->rail_index >= 0 && fp->rail_index < es->level.rail_count) {
                editor_rail_placement_position_at(&es->level.rails[fp->rail_index],
                                                  fp->t_offset, &fx, &fy);
                fx -= (float)(fp->tile_count * FLOAT_PLATFORM_PIECE_W) * 0.5f;
                fy -= (float)FLOAT_PLATFORM_H * 0.5f;
            }
        }
        int   total_w = fp->tile_count * FLOAT_PLATFORM_PIECE_W;
        EditorRect bounds = { fx, fy, (float)total_w, (float)FLOAT_PLATFORM_H };
        if (!canvas_shows(es, &bounds)) continue;

        if (es->textures.float_platform) {
            draw_3slice_strip(es, es->textures.float_platform, fp->tile_count,
                              fx, fy, FLOAT_PLATFORM_PIECE_W, 0, FLOAT_PLATFORM_H);
        } else {
            /* Fallback: grey rectangle */
            IntRect dst = {
                w2s_x(es, fx), w2s_y(es, fy),
                w2s_w(es, total_w), w2s_h(es, FLOAT_PLATFORM_H)
            };
            DrawRectangle(dst.x,dst.y,dst.w,dst.h,(Color){128,128,128,255});
        }
    }
}

/* ---- Spike rows -------------------------------------------------- */

/*
 * render_spike_rows — Draw ground spike strips.
 *
 * Each spike row sits at y = FLOOR_Y - SPIKE_TILE_H = 236, and is
 * count x SPIKE_TILE_W (16) pixels wide.  Each tile is 16x16.
 */
static void render_spike_rows(EditorState *es)
{
    float spike_y = (float)(FLOOR_Y - SPIKE_TILE_H);

    for (int i = 0; i < es->level.spike_row_count; i++) {
        const SpikeRowPlacement *sr = &es->level.spike_rows[i];
        EditorRect bounds = {
            sr->x, spike_y, (float)(sr->count * SPIKE_TILE_W), (float)SPIKE_TILE_H
        };
        if (!canvas_shows(es, &bounds)) continue;

        for (int t = 0; t < sr->count; t++) {
            draw_tex(es, es->textures.spike, NULL,
                     sr->x + (float)(t * SPIKE_TILE_W), spike_y,
                     SPIKE_TILE_W, SPIKE_TILE_H);
        }
    }
}

/* ---- Spike platforms --------------------------------------------- */

/*
 * render_spike_platforms — Draw elevated spike hazard surfaces.
 *
 * Each platform is tile_count x SPIKE_PLAT_PIECE_W pixels wide.
 * Source rect crops to rows SPIKE_PLAT_SRC_Y..+SPIKE_PLAT_SRC_H
 * for the visible art content.
 */
static void render_spike_platforms(EditorState *es)
{
    for (int i = 0; i < es->level.spike_platform_count; i++) {
        const SpikePlatformPlacement *sp = &es->level.spike_platforms[i];
        EditorRect bounds = {
            sp->x, sp->y, (float)(sp->tile_count * SPIKE_PLAT_PIECE_W),
            (float)SPIKE_PLAT_SRC_H
        };
        if (!canvas_shows(es, &bounds)) continue;
        draw_3slice_strip(es, es->textures.spike_platform, sp->tile_count,
                          sp->x, sp->y, SPIKE_PLAT_PIECE_W,
                          SPIKE_PLAT_SRC_Y, SPIKE_PLAT_SRC_H);
    }
}

/* ---- Bridges ----------------------------------------------------- */

/*
 * render_bridges — Draw tiled crumble walkways.
 *
 * Each bridge is brick_count x BRIDGE_TILE_W pixels wide, each tile 16x16.
 */
static void render_bridges(EditorState *es)
{
    for (int i = 0; i < es->level.bridge_count; i++) {
        const BridgePlacement *br = &es->level.bridges[i];
        EditorRect bounds = {
            br->x, br->y, (float)(br->brick_count * BRIDGE_TILE_W),
            (float)BRIDGE_TILE_H
        };
        if (!canvas_shows(es, &bounds)) continue;

        for (int t = 0; t < br->brick_count; t++) {
            IntRect src = { 0, 0, BRIDGE_TILE_W, BRIDGE_TILE_H };
            draw_tex(es, es->textures.bridge, &src,
                     br->x + (float)(t * BRIDGE_TILE_W), br->y,
                     BRIDGE_TILE_W, BRIDGE_TILE_H);
        }
    }
}

/* ---- Bouncepads -------------------------------------------------- */

/*
 * render_bouncepads — Draw all three bouncepad variants.
 *
 * All bouncepads share the same frame dimensions (48 px wide).
 * The visible art is cropped to rows BOUNCEPAD_SRC_Y..+BOUNCEPAD_SRC_H (14..31, 18 px).
 * Frame 2 (x = 96) is the idle/compressed state shown in the editor.
 * y = FLOOR_Y - BOUNCEPAD_SRC_H = 252 - 18 = 234.
 */
static void render_bouncepads(EditorState *es)
{
    float bp_y = (float)(FLOOR_Y - BOUNCEPAD_SRC_H);

    /* Source rect for frame 2 (idle): x = 2 * BOUNCEPAD_W = 96 */
    IntRect src = { 2 * BOUNCEPAD_W, BOUNCEPAD_SRC_Y, BOUNCEPAD_W, BOUNCEPAD_SRC_H };

    /* Small bouncepads (green) */
    for (int i = 0; i < es->level.bouncepad_small_count; i++) {
        EditorRect bounds = {
            es->level.bouncepads_small[i].x, bp_y,
            (float)BOUNCEPAD_W, (float)BOUNCEPAD_SRC_H
        };
        if (!canvas_shows(es, &bounds)) continue;
        draw_tex(es, es->textures.bouncepad_small, &src,
                 es->level.bouncepads_small[i].x, bp_y,
                 BOUNCEPAD_W, BOUNCEPAD_SRC_H);
    }

    /* Medium bouncepads (wood) */
    for (int i = 0; i < es->level.bouncepad_medium_count; i++) {
        EditorRect bounds = {
            es->level.bouncepads_medium[i].x, bp_y,
            (float)BOUNCEPAD_W, (float)BOUNCEPAD_SRC_H
        };
        if (!canvas_shows(es, &bounds)) continue;
        draw_tex(es, es->textures.bouncepad_medium, &src,
                 es->level.bouncepads_medium[i].x, bp_y,
                 BOUNCEPAD_W, BOUNCEPAD_SRC_H);
    }

    /* High bouncepads (red) */
    for (int i = 0; i < es->level.bouncepad_high_count; i++) {
        EditorRect bounds = {
            es->level.bouncepads_high[i].x, bp_y,
            (float)BOUNCEPAD_W, (float)BOUNCEPAD_SRC_H
        };
        if (!canvas_shows(es, &bounds)) continue;
        draw_tex(es, es->textures.bouncepad_high, &src,
                 es->level.bouncepads_high[i].x, bp_y,
                 BOUNCEPAD_W, BOUNCEPAD_SRC_H);
    }
}

/* ---- Vines ------------------------------------------------------- */

/*
 * render_vines — Draw hanging vine decorations.
 *
 * Each vine is tile_count tiles tall, with each tile displayed at
 * VINE_W x VINE_H and stacked with VINE_STEP vertical spacing.
 * Source rect crops to (0, VINE_SRC_Y, VINE_W, VINE_SRC_H).
 */
static void render_vines(EditorState *es)
{
    IntRect src = { 0, VINE_SRC_Y, VINE_W, VINE_SRC_H };

    for (int i = 0; i < es->level.vine_count; i++) {
        const VinePlacement *v = &es->level.vines[i];
        if (v->tile_count <= 0) continue;
        EditorRect bounds = {
            v->x, v->y, (float)VINE_W,
            (float)((v->tile_count - 1) * VINE_STEP + VINE_H)
        };
        if (!canvas_shows(es, &bounds)) continue;

        /* Select texture by vine type: 0 = green, 1 = brown */
        Texture2D *tex = (v->vine_type == 1)
            ? es->textures.vine_brown
            : es->textures.vine_green;

        for (int t = 0; t < v->tile_count; t++) {
            float tile_y = v->y + (float)(t * VINE_STEP);
            draw_tex(es, tex, &src,
                     v->x, tile_y, VINE_W, VINE_H);
        }
    }
}

/* ---- Ladders ----------------------------------------------------- */

/*
 * render_ladders — Draw climbable ladders.
 *
 * Each ladder is tile_count tiles tall, with each tile displayed at
 * LADDER_W x LADDER_H and stacked with LADDER_STEP vertical spacing.
 * Source rect crops to (0, LADDER_SRC_Y, LADDER_W, LADDER_SRC_H).
 */
static void render_ladders(EditorState *es)
{
    IntRect src = { 0, LADDER_SRC_Y, LADDER_W, LADDER_SRC_H };

    for (int i = 0; i < es->level.ladder_count; i++) {
        const LadderPlacement *ld = &es->level.ladders[i];
        if (ld->tile_count <= 0) continue;
        EditorRect bounds = {
            ld->x, ld->y, (float)LADDER_W,
            (float)((ld->tile_count - 1) * LADDER_STEP + LADDER_H)
        };
        if (!canvas_shows(es, &bounds)) continue;

        for (int t = 0; t < ld->tile_count; t++) {
            float tile_y = ld->y + (float)(t * LADDER_STEP);
            draw_tex(es, es->textures.ladder, &src,
                     ld->x, tile_y, LADDER_W, LADDER_H);
        }
    }
}

/* ---- Ropes ------------------------------------------------------- */

/*
 * render_ropes — Draw climbable ropes.
 *
 * Each rope is tile_count tiles tall, with each tile displayed at
 * ROPE_W x ROPE_H and stacked with ROPE_STEP vertical spacing.
 * Source rect crops to (ROPE_SRC_X, ROPE_SRC_Y, ROPE_SRC_W, ROPE_SRC_H).
 */
static void render_ropes(EditorState *es)
{
    IntRect src = { ROPE_SRC_X, ROPE_SRC_Y, ROPE_SRC_W, ROPE_SRC_H };

    for (int i = 0; i < es->level.rope_count; i++) {
        const RopePlacement *rp = &es->level.ropes[i];
        if (rp->tile_count <= 0) continue;
        EditorRect bounds = {
            rp->x, rp->y, (float)ROPE_W,
            (float)((rp->tile_count - 1) * ROPE_STEP + ROPE_H)
        };
        if (!canvas_shows(es, &bounds)) continue;

        for (int t = 0; t < rp->tile_count; t++) {
            float tile_y = rp->y + (float)(t * ROPE_STEP);
            draw_tex(es, es->textures.rope, &src,
                     rp->x, tile_y, ROPE_W, ROPE_H);
        }
    }
}

/* ---- Plain sprites ----------------------------------------------- */

/*
 * render_sprites — Draw every placement of each listed type, in order.
 *
 * Where and how big each sprite is comes from editor_entity_bounds:
 * fish sit in the water strip, flames are centred in their gap, a spike
 * block rides its rail.  Which sprite, and which part of it, comes from
 * the type's preview row in entity_meta.c (the Place tool's ghost uses
 * the same row).  A spike block whose rail is missing has no bounds and
 * is skipped.
 */
static void render_sprites(EditorState *es, const EntityType *types, int count)
{
    for (int t = 0; t < count; t++) {
        EntityType type = types[t];
        const EditorEntityPreview *preview = editor_entity_preview(type);
        Texture2D *tex = editor_entity_texture(&es->textures, type);
        /* A type without a preview row draws its whole texture. */
        const IntRect *src = (preview && preview->crop) ? &preview->src : NULL;

        for (int i = 0; i < editor_entity_count(&es->level, type); i++) {
            EditorRect r;
            if (!editor_entity_bounds(&es->level, type, i, &r)) continue;
            if (!canvas_shows(es, &r)) continue;
            draw_tex(es, tex, src, r.x, r.y, (int)r.w, (int)r.h);
        }
    }
}

/* ---- Authored checkpoints ---------------------------------------- */

static void render_checkpoints(EditorState *es)
{
    /* Where the pointer is in the world: the same for every checkpoint. */
    float cursor_x, cursor_y;
    float spawn_x, spawn_y;
    float zoom = es->camera.zoom > 0.0f ? es->camera.zoom : 1.0f;
    canvas_screen_to_world(es, es->mouse.x, es->mouse.y, &cursor_x, &cursor_y);
    level_effective_spawn(&es->level, &spawn_x, &spawn_y);
    (void)spawn_y;

    for (int i = 0; i < es->level.checkpoint_count; i++) {
        const CheckpointPlacement *cp = &es->level.checkpoints[i];
        /* Include the "CP NN" screen-space label width so flags just left of
         * the viewport keep drawing their visible label text. */
        EditorRect bounds = { cp->x - 5.0f, cp->y - 20.0f,
                              12.0f + 64.0f / zoom, 22.0f };
        if (!canvas_shows(es, &bounds)) continue;
        int hovered;
        int selected = editor_is_selected(es, ENT_CHECKPOINT, i);
        int invalid = cp->x <= spawn_x ||
                      cp->x > EDITOR_WORLD_W(es) - TILE_SIZE ||
                      cp->y < 0.0f || cp->y > (float)GAME_H;

        for (int g = 0; !invalid && g < es->level.floor_gap_count; g++) {
            float gap_x = (float)es->level.floor_gaps[g];
            if (cp->x < gap_x + (float)FLOOR_GAP_W &&
                gap_x < cp->x + (float)TILE_SIZE) {
                invalid = 1;
                break;
            }
        }
        for (int previous = 0; !invalid && previous < i; previous++) {
            if (es->level.checkpoints[previous].x == cp->x) {
                invalid = 1;
                break;
            }
        }

        hovered = cursor_x >= cp->x - 4.0f && cursor_x < cp->x + 5.0f &&
                  cursor_y >= cp->y - 20.0f && cursor_y < cp->y + 4.0f;

        /* Error red wins; hover/selection remain legible over the amber base. */
        Color color = invalid ? (Color){220, 92, 78, 255}
                                   : (selected ? (Color){74, 144, 217, 255}
                                               : (Color){225, 169, 65, 255});
        if (hovered && !invalid) color = (Color){255, 211, 104, 255};
        IntRect line = { w2s_x(es, cp->x), w2s_y(es, cp->y - 18.0f),
                          w2s_w(es, 2), w2s_h(es, 18) };
        IntRect tick = { w2s_x(es, cp->x - 5.0f), w2s_y(es, cp->y),
                          w2s_w(es, 12), w2s_h(es, 2) };
        DrawRectangle(line.x,line.y,line.w,line.h,color);
        DrawRectangle(tick.x,tick.y,tick.w,tick.h,color);

        if (es->font) {
            char label[16];
            snprintf(label, sizeof(label), "CP %d", i + 1);
            font_draw(es->font,label,w2s_x(es,cp->x)+4,w2s_y(es,cp->y-20.0f),color);
        }
    }
}

/* ---- Selection highlight ----------------------------------------- */

/*
 * render_selection — Draw a 2-pixel accent-coloured outline around the
 *                    currently selected entity.
 *
 * The rectangle comes from editor_entity_bounds, the same box a click
 * tests against, so the outline always shows the clickable area.
 */
static void render_selection(EditorState *es)
{
    EditorRect r;

    static Selection items[EDITOR_MAX_SELECTION];
    int count = editor_selection_items(es, items, EDITOR_MAX_SELECTION);

    /* A 2-pixel accent outline around every selected entity. */
    for (int i = 0; i < count; i++) {
        if (!editor_entity_bounds(&es->level, items[i].type, items[i].index, &r))
            continue;
        int sx = w2s_x(es, r.x) - 2;
        int sy = w2s_y(es, r.y) - 2;
        int sw = w2s_w(es, (int)r.w) + 4;
        int sh = w2s_h(es, (int)r.h) + 4;
        draw_outline(sx, sy, sw, sh, 2, ui_color(&es->ui, UI_COLOR_ACCENT));
    }

    /* The rubber band of a box selection in progress. */
    if (es->box.active) {
        float x0 = es->box.x0 < es->box.x1 ? es->box.x0 : es->box.x1;
        float x1 = es->box.x0 > es->box.x1 ? es->box.x0 : es->box.x1;
        float y0 = es->box.y0 < es->box.y1 ? es->box.y0 : es->box.y1;
        float y1 = es->box.y0 > es->box.y1 ? es->box.y0 : es->box.y1;
        int sx0 = w2s_x(es, x0);
        int sy0 = w2s_y(es, y0);
        int rw = w2s_x(es, x1) - sx0;
        int rh = w2s_y(es, y1) - sy0;
        if (rw < 1) rw = 1;
        if (rh < 1) rh = 1;
        draw_outline(sx0, sy0, rw, rh, 1, ui_color(&es->ui, UI_COLOR_ACCENT));
    }
}

/* ---- Patrol ranges ------------------------------------------------ */

/*
 * draw_patrol_range — One range as a thin line with a tick at each end.
 *
 * The line is a bright amber pixel row on a black one three pixels thick,
 * so it reads on a pale sky, on dark lava and on the floor alike.  alpha
 * (0..255) fades both: full for a selected entity, faint for the rest.
 * Everything is in screen pixels, so the line stays one pixel thin at any
 * zoom.
 */
#define PATROL_TICK_HALF_H 4   /* a tick reaches this far above and below the line */

static void draw_patrol_range(const EditorState *es, const EditorPatrolRange *range,
                              unsigned char alpha)
{
    Color line = { 255, 214, 64, alpha };
    Color edge = { 0, 0, 0, alpha };
    int x0 = w2s_x(es, range->x0);
    int x1 = w2s_x(es, range->x1);
    int y = w2s_y(es, range->y);
    int tick_top = y - PATROL_TICK_HALF_H;
    int tick_h = 2 * PATROL_TICK_HALF_H + 1;

    /* The dark edge first, one pixel bigger all round, then the line. */
    DrawRectangle(x0 - 1, y - 1, x1 - x0 + 2, 3, edge);
    DrawRectangle(x0 - 1, tick_top - 1, 3, tick_h + 2, edge);
    DrawRectangle(x1 - 2, tick_top - 1, 3, tick_h + 2, edge);
    DrawRectangle(x0, y, x1 - x0, 1, line);
    DrawRectangle(x0, tick_top, 1, tick_h, line);
    DrawRectangle(x1 - 1, tick_top, 1, tick_h, line);
}

/*
 * render_patrol_ranges — Show where every patrolling enemy and saw turns
 * round: faintly for all of them, at full strength for the selected ones
 * (drawn last, so they lie on top).  Ranges outside the view are skipped.
 */
static void render_patrol_ranges(EditorState *es)
{
    static const EntityType patrollers[] = {
        ENT_SPIDER, ENT_JUMPING_SPIDER, ENT_BIRD, ENT_FASTER_BIRD,
        ENT_FISH, ENT_FASTER_FISH, ENT_CIRCULAR_SAW,
    };
    const unsigned char faint = 96, full = 255;

    /* Pass 0 draws the unselected ranges, pass 1 the selected ones. */
    for (int pass = 0; pass < 2; pass++) {
        for (int t = 0; t < ARRAY_LEN(patrollers); t++) {
            EntityType type = patrollers[t];
            for (int i = 0; i < editor_entity_count(&es->level, type); i++) {
                EditorPatrolRange range;
                EditorRect area;
                int selected = editor_is_selected(es, type, i);
                if (selected != pass) continue;
                if (!editor_patrol_range(&es->level, type, i, &range)) continue;
                /* The line and its ticks, as a box, to ask the canvas
                 * whether any of it is in view. */
                area.x = range.x0;
                area.w = range.x1 - range.x0;
                area.y = range.y - (float)PATROL_TICK_HALF_H;
                area.h = (float)(2 * PATROL_TICK_HALF_H + 1);
                if (!canvas_shows(es, &area)) continue;
                draw_patrol_range(es, &range, selected ? full : faint);
            }
        }
    }
}

/* ---- Resize handles ----------------------------------------------- */

/*
 * render_handles — The small squares the Select tool can drag on the one
 * selected entity (editor_handles.c says where they are).  White with a
 * black edge, like the range line, to read on any background; the one
 * under the pointer or being dragged is filled with the accent colour.
 * EDITOR_HANDLE_SIZE_PX screen pixels wide at every zoom.
 */
static void render_handles(EditorState *es)
{
    EditorHandle handles[EDITOR_HANDLE_MAX];
    EditorHandleKind hot = EDITOR_HANDLE_NONE;
    float cursor_x, cursor_y;
    int count;

    if (!editor_handles_shown(es)) return;
    count = editor_entity_handles(&es->level, es->selection.type,
                                  es->selection.index, handles);
    canvas_screen_to_world(es, es->mouse.x, es->mouse.y, &cursor_x, &cursor_y);
    if (es->resize.active) hot = (EditorHandleKind)es->resize.handle;
    else if (canvas_contains(es->mouse.x, es->mouse.y))
        hot = editor_handle_at(es, cursor_x, cursor_y);

    for (int i = 0; i < count; i++) {
        int half = EDITOR_HANDLE_SIZE_PX / 2;
        int x = w2s_x(es, handles[i].x) - half;
        int y = w2s_y(es, handles[i].y) - half;
        Color fill = handles[i].kind == hot ? ui_color(&es->ui, UI_COLOR_ACCENT) : WHITE;
        DrawRectangle(x - 1, y - 1, EDITOR_HANDLE_SIZE_PX + 2, EDITOR_HANDLE_SIZE_PX + 2, BLACK);
        DrawRectangle(x, y, EDITOR_HANDLE_SIZE_PX, EDITOR_HANDLE_SIZE_PX, fill);
    }
}

/* ---- Ghost preview (placement mode) ------------------------------ */

/*
 * render_ghost — Draw a semi-transparent preview of the entity to be placed.
 *
 * When the active tool is TOOL_PLACE the designer sees a 50% alpha preview
 * of the selected palette entity at the current cursor position.  This gives
 * immediate visual feedback before committing the placement.
 */
static void render_ghost(EditorState *es)
{
    if (es->tool != TOOL_PLACE) return;
    if (!canvas_contains(es->mouse.x, es->mouse.y)) return;

    /* Convert cursor position to world coordinates, snap, default, and clamp
     * identically to place_entity so the ghost sits where a click lands. */
    float wx, wy;
    canvas_screen_to_world(es, es->mouse.x, es->mouse.y, &wx, &wy);
    editor_snap_point(es, &wx, &wy);

    EntityType type = es->palette_type;
    PlacementData pd;
    EditorRect bounds;
    if (!editor_default_placement(type, wx, wy, &pd)) return;
    if (type == ENT_SPIKE_BLOCK && es->level.rail_count > 0) {
        int rail = editor_nearest_rail(&es->level, wx, wy);
        pd.spike_block.rail_index = rail >= 0 ? rail : 0;
    }
    editor_clamp_placement(&es->level, type, &pd);
    if (!editor_placement_bounds(&es->level, type, &pd, &bounds)) return;

    if (type == ENT_CHECKPOINT) {
        IntRect line = { w2s_x(es, pd.checkpoint.x), w2s_y(es, pd.checkpoint.y - 18.0f),
                          w2s_w(es, 2), w2s_h(es, 18) };
        IntRect tick = { w2s_x(es, pd.checkpoint.x - 5.0f), w2s_y(es, pd.checkpoint.y),
                          w2s_w(es, 12), w2s_h(es, 2) };
        DrawRectangle(line.x,line.y,line.w,line.h,(Color){225,169,65,128});
        DrawRectangle(tick.x,tick.y,tick.w,tick.h,(Color){225,169,65,128});
        return;
    }

    const EditorEntityPreview *preview = editor_entity_preview(type);
    Texture2D *tex = editor_entity_texture(&es->textures, type);
    if (tex && preview && type != ENT_RAIL) {
        IntRect src_rect = preview->src;
        int use_src = preview->crop;
        IntRect dst = {w2s_x(es,bounds.x),w2s_y(es,bounds.y),w2s_w(es,preview->w),w2s_h(es,preview->h)};
        sprite_draw(tex,use_src ? &src_rect : NULL,&dst,0,SPRITE_NORMAL,(Color){255,255,255,128});
        if ((int)bounds.w != preview->w || (int)bounds.h != preview->h) {
            draw_outline(w2s_x(es, bounds.x), w2s_y(es, bounds.y),
                         w2s_w(es, (int)bounds.w), w2s_h(es, (int)bounds.h),
                         1, (Color){255, 255, 255, 128});
        }
    } else {
        /* Fallback for non-textured entities (floor gaps, rails) */
        Color color = type == ENT_FLOOR_GAP ? (Color){0x1A,0x6B,0xA0,128} : (Color){0,0xAA,0,128};
        IntRect dst = {
            w2s_x(es, bounds.x), w2s_y(es, bounds.y),
            w2s_w(es, (int)bounds.w), w2s_h(es, (int)bounds.h)
        };
        DrawRectangle(dst.x,dst.y,dst.w,dst.h,color);
    }
}

/* ---- Grid overlay ------------------------------------------------ */

/*
 * render_grid — Draw grid lines, screen boundaries, and the FLOOR_Y line.
 *
 * Grid lines:
 *   TILE_SIZE (48 px) spacing in dark grey (#404040) at alpha 64.
 *
 * Screen boundaries:
 *   Vertical lines at x = 0, 400, 800, 1200 in blue (#4A90D9), 2 px wide.
 *   These show where each in-game screen starts.
 *
 * Floor line:
 *   Horizontal line at FLOOR_Y in red (#D94A4A), 2 px wide.
 *   Shows the top edge of the ground floor.
 */
/* The part of the canvas the level covers, in screen pixels: lines drawn
 * over the level stop at its edges instead of crossing the darkened space
 * around it. */
static void level_screen_rect(const EditorState *es, int *x0, int *y0, int *x1, int *y1)
{
    *x0 = w2s_x(es, 0.0f);
    *x1 = w2s_x(es, (float)EDITOR_WORLD_W(es));
    *y0 = w2s_y(es, 0.0f);
    *y1 = w2s_y(es, (float)GAME_H);
    if (*x0 < 0) *x0 = 0;
    if (*x1 > CANVAS_W) *x1 = CANVAS_W;
    if (*y0 < TOOLBAR_H) *y0 = TOOLBAR_H;
    if (*y1 > TOOLBAR_H + CANVAS_H) *y1 = TOOLBAR_H + CANVAS_H;
}

static void render_grid(EditorState *es)
{
    /* ---- TILE_SIZE grid, inside the level ---- */
    Color grid = {0x40,0x40,0x40,0x40};
    float zoom = es->camera.zoom > 0.0f ? es->camera.zoom : 1.0f;
    int world_w = EDITOR_WORLD_W(es);
    int first_wx = ((int)(es->camera.x / (float)TILE_SIZE) - 1) * TILE_SIZE;
    int last_wx  = (int)(es->camera.x + (float)CANVAS_W / zoom) + TILE_SIZE;
    int x0, y0, x1, y1;
    level_screen_rect(es, &x0, &y0, &x1, &y1);
    if (x1 <= x0 || y1 <= y0) return;
    if (first_wx < 0) first_wx = 0;
    if (last_wx > world_w) last_wx = world_w;

    /* Vertical grid lines (clamped to visible world X, like render_floor) */
    for (int wx = first_wx; wx <= last_wx; wx += TILE_SIZE) {
        int sx = w2s_x(es, (float)wx);
        if (sx < x0 || sx > x1) continue;

        DrawRectangle(sx,y0,1,y1-y0,grid);
    }

    /* Horizontal grid lines */
    for (int wy = 0; wy <= GAME_H; wy += TILE_SIZE) {
        int sy = w2s_y(es, (float)wy);
        if (sy < y0 || sy > y1) continue;

        DrawRectangle(x0,sy,x1-x0,1,grid);
    }

    /* ---- FLOOR_Y line (red, 2 px wide) ---- */

    int floor_sy = w2s_y(es, (float)FLOOR_Y);
    if (floor_sy >= y0 && floor_sy <= y1) {
        DrawRectangle(x0,floor_sy,x1-x0,2,(Color){0xD9,0x4A,0x4A,255});
    }
}

/*
 * render_screens — Each screen's left boundary (blue, 2 px) over the
 * level's height and its number at the top, as the game counts them.
 * Drawn with the grid on or off, so the screen in view can always be read.
 */
static void render_screens(EditorState *es)
{
    float zoom = es->camera.zoom > 0.0f ? es->camera.zoom : 1.0f;
    int total_screens = EDITOR_WORLD_W(es) / GAME_W;
    int first_screen = (int)(es->camera.x / (float)GAME_W) - 1;
    int last_screen  = (int)((es->camera.x + (float)CANVAS_W / zoom) / (float)GAME_W) + 1;
    int x0, y0, x1, y1;
    level_screen_rect(es, &x0, &y0, &x1, &y1);
    if (y1 <= y0) return;
    if (first_screen < 0) first_screen = 0;
    if (last_screen >= total_screens) last_screen = total_screens - 1;
    for (int screen = first_screen; screen <= last_screen; screen++) {
        int wx = screen * GAME_W;
        int sx = w2s_x(es, (float)wx);
        if (sx < -2 || sx > CANVAS_W + 2) continue;

        DrawRectangle(sx,y0,2,y1-y0,ui_color(&es->ui, UI_COLOR_ACCENT));
        char number[16];
        snprintf(number, sizeof(number), "%d", screen + 1);
        ui_label_color(&es->ui, sx + 5, y0 + 4, number, ui_color(&es->ui, UI_COLOR_ACCENT));
    }
}
