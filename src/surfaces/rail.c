/*
 * rail.c — Rail path building, rendering, and traversal helpers.
 */

#include "../shared/graphics.h"
#include "../core/entity_utils.h" /* on_screen_x */
#include "../shared/raymath_inline.h" /* Clamp */
#include <stdio.h>
#include <math.h>
#include <stdint.h>

#include "rail.h"
#include "../levels/level.h"  /* RailPlacement — for rail_init_from_placements */

/* ------------------------------------------------------------------ */

/*
 * connection_to_src — Map a connection bitmask to a source rect in Rails.png.
 *
 * Rails.png (64×64) is a 4×4 grid of 16×16-px tiles.
 * Positions below use 1-based (row, col) notation matching the sprite sheet:
 *
 *   Two-direction tiles (path interiors and loop corners):
 *   (1,2) = col 1, row 0  →  EAST + SOUTH  (top-left  loop corner)
 *   (1,4) = col 3, row 0  →  WEST + SOUTH  (top-right loop corner)
 *   (3,2) = col 1, row 2  →  EAST + NORTH  (bot-left  loop corner)
 *   (3,4) = col 3, row 2  →  WEST + NORTH  (bot-right loop corner)
 *   (1,3) = col 2, row 0  →  EAST + WEST   (horizontal straight)
 *   (2,1) = col 0, row 1  →  NORTH + SOUTH (vertical straight)
 *
 *   Single-direction tiles (end caps — terminate an open rail):
 *   (4,2) = col 1, row 3  →  EAST  only    (horizontal left  end cap)
 *   (4,4) = col 3, row 3  →  WEST  only    (horizontal right end cap)
 *   (1,1) = col 0, row 0  →  SOUTH only    (vertical   top   end cap)
 *   (1,3) = col 2, row 0  →  NORTH only    (vertical   bot   end cap)
 */
IntRect rail_connection_src(uint8_t connections)
{
    int col, row;
    switch (connections & (RAIL_N | RAIL_E | RAIL_S | RAIL_W)) {
        /* ---- Two-direction: loop corners and straights ---- */
        case RAIL_E | RAIL_S:  col = 1; row = 0; break;  /* top-left  corner (1,2) */
        case RAIL_W | RAIL_S:  col = 3; row = 0; break;  /* top-right corner (1,4) */
        case RAIL_E | RAIL_N:  col = 1; row = 2; break;  /* bot-left  corner (3,2) */
        case RAIL_W | RAIL_N:  col = 3; row = 2; break;  /* bot-right corner (3,4) */
        case RAIL_E | RAIL_W:  col = 2; row = 0; break;  /* H-straight       (1,3) */
        case RAIL_N | RAIL_S:  col = 0; row = 1; break;  /* V-straight       (2,1) */
        /* ---- Single-direction: end caps ---- */
        case RAIL_E:           col = 1; row = 3; break;  /* H left  end cap  (4,2) */
        case RAIL_W:           col = 3; row = 3; break;  /* H right end cap  (4,4) */
        case RAIL_S:           col = 0; row = 0; break;  /* V top   end cap  (1,1) */
        case RAIL_N:           col = 2; row = 0; break;  /* V bot   end cap  (1,3) */
        default:               col = 1; row = 3; break;  /* fallback: H left cap   */
    }
    IntRect src = { col * RAIL_TILE_W, row * RAIL_TILE_H, RAIL_TILE_W, RAIL_TILE_H };
    return src;
}

/* ------------------------------------------------------------------ */

/*
 * build_rect_rail — Populate a Rail with a clockwise rectangular loop.
 *
 * x0, y0     : world-space top-left corner of the loop (logical pixels).
 * w_tiles    : number of tiles along the top and bottom edges (≥ 2).
 * h_tiles    : number of tiles along the left and right edges (≥ 2).
 *
 * Traversal order (clockwise, starts at top-left going right):
 *   1. Top row    — left  to right, w_tiles tiles (includes both corners)
 *   2. Right col  — top   to bottom, (h_tiles − 2) inner tiles
 *   3. Bottom row — right to left,   w_tiles tiles (includes both corners)
 *   4. Left col   — bottom to top,   (h_tiles − 2) inner tiles
 *
 * Each corner tile receives the bitmask matching its two open directions:
 *   top-left  → RAIL_E|RAIL_S   top-right → RAIL_W|RAIL_S
 *   bot-right → RAIL_W|RAIL_N   bot-left  → RAIL_E|RAIL_N
 *
 * Inner edge tiles receive the straight-line bitmask for their axis.
 */
static void build_rect_rail(Rail *r, int x0, int y0, int w_tiles, int h_tiles)
{
    int idx = 0;
    const int S = RAIL_TILE_W;   /* grid step: one tile side = 16 px */

    /* ── Top edge: left → right ──────────────────────────────────── */
    for (int i = 0; i < w_tiles; i++) {
        int conn;
        if      (i == 0)           conn = RAIL_E | RAIL_S;  /* top-left corner  */
        else if (i == w_tiles - 1) conn = RAIL_W | RAIL_S;  /* top-right corner */
        else                       conn = RAIL_E | RAIL_W;  /* H-straight       */
        r->tiles[idx].x           = (uint16_t)(x0 + i * S);
        r->tiles[idx].y           = (uint16_t)y0;
        r->tiles[idx].connections = (uint8_t)conn;
        idx++;
    }

    /* ── Right edge: top → bottom (inner tiles only) ─────────────── */
    for (int j = 1; j < h_tiles - 1; j++) {
        r->tiles[idx].x           = (uint16_t)(x0 + (w_tiles - 1) * S);
        r->tiles[idx].y           = (uint16_t)(y0 + j * S);
        r->tiles[idx].connections = (uint8_t)(RAIL_N | RAIL_S);
        idx++;
    }

    /* ── Bottom edge: right → left ───────────────────────────────── */
    for (int i = w_tiles - 1; i >= 0; i--) {
        int conn;
        if      (i == w_tiles - 1) conn = RAIL_W | RAIL_N;  /* bot-right corner */
        else if (i == 0)           conn = RAIL_E | RAIL_N;  /* bot-left corner  */
        else                       conn = RAIL_E | RAIL_W;  /* H-straight       */
        r->tiles[idx].x           = (uint16_t)(x0 + i * S);
        r->tiles[idx].y           = (uint16_t)(y0 + (h_tiles - 1) * S);
        r->tiles[idx].connections = (uint8_t)conn;
        idx++;
    }

    /* ── Left edge: bottom → top (inner tiles only) ──────────────── */
    for (int j = h_tiles - 2; j >= 1; j--) {
        r->tiles[idx].x           = (uint16_t)x0;
        r->tiles[idx].y           = (uint16_t)(y0 + j * S);
        r->tiles[idx].connections = (uint8_t)(RAIL_N | RAIL_S);
        idx++;
    }

    r->count  = idx;
    r->closed = 1;
}

/* ------------------------------------------------------------------ */

/*
 * build_horiz_rail — Populate a Rail with a single horizontal line of tiles.
 *
 * x0, y0   : world-space left edge of the line (logical pixels).
 * w_tiles  : number of tiles (≥ 2).
 * end_cap  : 1 = place a right end-cap tile at the far end; the riding object
 *                bounces back when it reaches it.
 *            0 = no end-cap; the riding object detaches at the far tile and
 *                enters free-fall, inheriting the rail speed as initial vx.
 *
 * Tile layout:
 *   tile[0]          : RAIL_E only      → left  end-cap  (always present)
 *   tile[1..n-2]     : RAIL_E | RAIL_W  → horizontal straight
 *   tile[n-1] if end_cap=1 : RAIL_W only → right end-cap
 *   tile[n-1] if end_cap=0 : RAIL_E | RAIL_W → straight (no visual cap)
 *
 * Physical width: w_tiles × RAIL_TILE_W logical pixels.
 */
static void build_horiz_rail(Rail *r, int x0, int y0, int w_tiles, int end_cap)
{
    /* First tile: left end-cap, opens rightward only */
    r->tiles[0].x           = (uint16_t)x0;
    r->tiles[0].y           = (uint16_t)y0;
    r->tiles[0].connections = (uint8_t)RAIL_E;

    /* Middle tiles: horizontal straight, opens both ways */
    for (int i = 1; i < w_tiles - 1; i++) {
        r->tiles[i].x           = (uint16_t)(x0 + i * RAIL_TILE_W);
        r->tiles[i].y           = (uint16_t)y0;
        r->tiles[i].connections = (uint8_t)(RAIL_E | RAIL_W);
    }

    /*
     * Last tile: right end-cap if end_cap=1 (opens leftward only, block
     * bounces), or straight if end_cap=0 (no visual stop, block detaches
     * and falls off the far end of the track).
     */
    int last = w_tiles - 1;
    r->tiles[last].x           = (uint16_t)(x0 + last * RAIL_TILE_W);
    r->tiles[last].y           = (uint16_t)y0;
    r->tiles[last].connections = (uint8_t)(end_cap ? RAIL_W : (RAIL_E | RAIL_W));

    r->count   = w_tiles;
    r->closed  = 0;
    r->end_cap = end_cap;
}

/* ------------------------------------------------------------------ */



/*
 * rail_init_from_placements — Build rails from a level-data array.
 *
 * Interprets each RailPlacement and delegates to the appropriate
 * static builder (build_rect_rail or build_horiz_rail).
 * level.h must be included before this function is called.
 */
void rail_init_from_placements(Rail *rails, int *count,
                               const RailPlacement *placements, int n)
{
    if (!rails || !count) return;
    if (!placements || n < 0) n = 0;
    if (n > MAX_RAILS) n = MAX_RAILS;
    for (int i = 0; i < n; i++) {
        if (rail_build(&rails[i], &placements[i]) != 0) {
            fprintf(stderr, "rail_init_from_placements: invalid rail placement %d\n", i);
        }
    }
    *count = n;
}

int rail_build(Rail *rail, const RailPlacement *p)
{
    *rail = (Rail){0};
    if (!p || p->w < 2 || p->w > MAX_RAIL_TILES ||
        p->x < 0 || p->x > UINT16_MAX - MAX_RAIL_TILES * RAIL_TILE_W ||
        p->y < 0 || p->y > UINT16_MAX - MAX_RAIL_TILES * RAIL_TILE_H)
        return -1;
    if (p->layout == RAIL_LAYOUT_RECT) {
        if (p->h < 2 || p->h > MAX_RAIL_TILES ||
            p->w * 2 + (p->h - 2) * 2 > MAX_RAIL_TILES) return -1;
        build_rect_rail(rail, p->x, p->y, p->w, p->h);
        rail->end_cap = 1;
    } else if (p->layout == RAIL_LAYOUT_HORIZ &&
               (p->end_cap == 0 || p->end_cap == 1)) {
        build_horiz_rail(rail, p->x, p->y, p->w, p->end_cap);
    } else return -1;
    return 0;
}

/* ------------------------------------------------------------------ */

/*
 * rails_render — Draw every tile of every rail loop.
 *
 * For each tile we call rail_connection_src() to pick the correct 16×16 cell
 * from Rails.png, then draws it at its world position
 * adjusted by the camera offset (world → screen: dst.x = tile.x − cam_x).
 */
void rails_render(const Rail *rails, int count,
                  Texture2D *tex, int cam_x)
{
    if (!tex) return;

    for (int r = 0; r < count; r++) {
        const Rail *rail = &rails[r];
        if (rail->count <= 0) continue;
        int min_x = rail->tiles[0].x;
        int max_x = rail->tiles[0].x;
        for (int i = 1; i < rail->count; i++) {
            if ((int)rail->tiles[i].x < min_x) min_x = rail->tiles[i].x;
            if ((int)rail->tiles[i].x > max_x) max_x = rail->tiles[i].x;
        }
        if (!on_screen_x(min_x - cam_x, max_x - min_x + RAIL_TILE_W)) continue;

        for (int i = 0; i < rail->count; i++) {
            const RailTile *t = &rail->tiles[i];

            /*
             * dst — where to draw on screen.
             * Subtract cam_x so the rail scrolls with the camera.
             * Tile positions are already in logical pixels; no scaling needed.
             */
            IntRect dst = { (int)t->x - cam_x, (int)t->y, RAIL_TILE_W, RAIL_TILE_H };
            if (!on_screen_x(dst.x, dst.w)) continue;

            /*
             * src — the 16×16 region to cut from Rails.png.
             * Determined by the tile's connection bitmask.
             */
            IntRect src = rail_connection_src(t->connections);

            sprite_draw(tex, &src, &dst, 0, SPRITE_NORMAL, WHITE);
        }
    }
}

/* ------------------------------------------------------------------ */

/*
 * rail_get_world_pos — Interpolate the world-space centre at position t.
 *
 * t lives in [0, rail->count).  The integer part i selects the current
 * tile; j = (i+1) % count is the next tile.  The fractional part lerps
 * linearly between the two centres, giving smooth sub-tile movement.
 *
 * Centre of tile k: (tiles[k].x + RAIL_TILE_W/2, tiles[k].y + RAIL_TILE_H/2)
 */
void rail_get_world_pos(const Rail *r, float t, float *out_x, float *out_y)
{
    *out_x = *out_y = 0.0f;
    if (!r || r->count < 1 || r->count > MAX_RAIL_TILES || !isfinite(t)) return;
    if (r->closed) {
        t = fmodf(t, (float)r->count);
        if (t < 0.0f) t += (float)r->count;
        if (t >= (float)r->count) t = 0.0f;
    } else {
        t = Clamp(t, 0.0f, (float)(r->count - 1));
    }
    int   i    = (int)t;
    int   j    = (i + 1) % r->count;
    float frac = t - (float)i;

    float cx_i = (float)r->tiles[i].x + (float)RAIL_TILE_W / 2.0f;
    float cy_i = (float)r->tiles[i].y + (float)RAIL_TILE_H / 2.0f;
    float cx_j = (float)r->tiles[j].x + (float)RAIL_TILE_W / 2.0f;
    float cy_j = (float)r->tiles[j].y + (float)RAIL_TILE_H / 2.0f;

    /*
     * Linear interpolation (lerp): result = a + (b − a) × frac.
     * When frac=0 the position is exactly at tile i's centre;
     * when frac=1 it is exactly at tile j's centre.
     */
    *out_x = cx_i + (cx_j - cx_i) * frac;
    *out_y = cy_i + (cy_j - cy_i) * frac;
}

/* ------------------------------------------------------------------ */

/*
 * rail_advance — Advance t by speed × dt, with wrapping for closed rails.
 *
 * speed is in tiles per second (e.g. 2.0f = two tiles per second).
 * For a 28-tile loop at 2 tiles/s the block completes one circuit in 14 s.
 * Returns the new t value, wrapped to [0, count) for closed rails.
 */
float rail_advance(const Rail *r, float t, float speed, float dt)
{
    if (!r || r->count < 1 || !isfinite(t) || !isfinite(speed) || !isfinite(dt)) return 0.0f;
    double advanced = (double)t + (double)speed * (double)dt;
    if (r->closed) {
        double n = (double)r->count;
        t = (float)fmod(advanced, n);
        if (t < 0.0f) t += n;
        if (t >= n)   t  = 0.0f;
    } else {
        t = (float)advanced;
    }
    return t;
}
