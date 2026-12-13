/*
 * game_movers.c — The table of things drawn between two simulation steps.
 * game_movers.h says what it is for.
 */
#include "game_movers.h"

#include <stddef.h>   /* offsetof, size_t */
#include <string.h>   /* memcpy */

#include "../game.h"
#include "entity_utils.h"  /* on_screen_x */
#include "game_timing.h"   /* GAME_INTERP_MAX_JUMP */

/* How one blended float behaves. */
typedef enum {
    VALUE_POSITION,   /* pixels: blend in a straight line, snap on a big jump */
    VALUE_ANGLE       /* degrees: blend along the shorter way round           */
} ValueKind;

/* The most floats one item (or one piece of it) blends: a saw's x, y and
 * spin. Raising it costs nothing at run time; each row says how many of
 * its slots it uses (value_count). */
#define MOVER_MAX_VALUES 3

/*
 * One row: where a kind's array is in GameWorld, and which floats of each
 * item are blended.
 *
 * Most items hold their floats directly (a spider's x). A bridge is a row
 * of bricks, each with its own y_offset, so an item can also be split into
 * `parts` equal pieces: the floats are then looked up inside each piece,
 * part_stride bytes apart, starting part_offset bytes into the item. For
 * every other kind parts is 1 and the two part fields are 0.
 *
 * offsetof gives the byte offset of a field inside its struct. Copying the
 * floats through those offsets (with memcpy, which needs no cast and no
 * particular alignment) lets one loop serve every struct type.
 */
typedef struct {
    const char *name;
    size_t items_offset;   /* offsetof(GameWorld, <array>)       */
    size_t count_offset;   /* offsetof(GameWorld, <count>)       */
    size_t item_size;      /* sizeof one item                    */
    int    max_items;      /* the array's capacity               */
    int    parts;          /* pieces per item (1, or bricks)     */
    size_t part_offset;    /* first piece inside the item        */
    size_t part_stride;    /* bytes from one piece to the next   */
    int    value_count;    /* floats blended per piece           */
    struct { size_t offset; ValueKind kind; } values[MOVER_MAX_VALUES];
    size_t prev_offset;    /* offsetof(GameMoverPrev, <array>)   */
    size_t prev_size;      /* sizeof that array, checked at start */
} Mover;

#define WORLD(field)  offsetof(GameWorld, field)
#define PREV(field)   offsetof(GameMoverPrev, field), sizeof(((GameMoverPrev *)0)->field)
#define WHOLE_ITEM    1, 0, 0     /* parts, part_offset, part_stride */

static const Mover s_movers[MOVER_KIND_COUNT] = {
    /* A spider walks the floor: only x is stored. */
    [MOVER_SPIDERS] = { "spiders", WORLD(spiders), WORLD(spider_count),
        sizeof(Spider), MAX_SPIDERS, WHOLE_ITEM,
        1, {{offsetof(Spider, x), VALUE_POSITION}}, PREV(spiders) },
    [MOVER_JUMPING_SPIDERS] = { "jumping_spiders", WORLD(jumping_spiders), WORLD(jumping_spider_count),
        sizeof(JumpingSpider), MAX_JUMPING_SPIDERS, WHOLE_ITEM,
        2, {{offsetof(JumpingSpider, x), VALUE_POSITION}, {offsetof(JumpingSpider, y), VALUE_POSITION}},
        PREV(jumping_spiders) },
    /* A bird's height is a sine of its x, rebuilt when it is drawn, so
     * blending x alone keeps the sprite on its wave. */
    [MOVER_BIRDS] = { "birds", WORLD(birds), WORLD(bird_count),
        sizeof(Bird), MAX_BIRDS, WHOLE_ITEM,
        1, {{offsetof(Bird, x), VALUE_POSITION}}, PREV(birds) },
    [MOVER_FASTER_BIRDS] = { "faster_birds", WORLD(faster_birds), WORLD(faster_bird_count),
        sizeof(FasterBird), MAX_FASTER_BIRDS, WHOLE_ITEM,
        1, {{offsetof(FasterBird, x), VALUE_POSITION}}, PREV(faster_birds) },
    [MOVER_FISH] = { "fish", WORLD(fish), WORLD(fish_count),
        sizeof(Fish), MAX_FISH, WHOLE_ITEM,
        2, {{offsetof(Fish, x), VALUE_POSITION}, {offsetof(Fish, y), VALUE_POSITION}}, PREV(fish) },
    [MOVER_FASTER_FISH] = { "faster_fish", WORLD(faster_fish), WORLD(faster_fish_count),
        sizeof(FasterFish), MAX_FASTER_FISH, WHOLE_ITEM,
        2, {{offsetof(FasterFish, x), VALUE_POSITION}, {offsetof(FasterFish, y), VALUE_POSITION}},
        PREV(faster_fish) },
    /* A spike block travels and spins: x, y, and its spin angle. */
    [MOVER_SPIKE_BLOCKS] = { "spike_blocks", WORLD(spike_blocks), WORLD(spike_block_count),
        sizeof(SpikeBlock), MAX_SPIKE_BLOCKS, WHOLE_ITEM,
        3, {{offsetof(SpikeBlock, x), VALUE_POSITION}, {offsetof(SpikeBlock, y), VALUE_POSITION},
            {offsetof(SpikeBlock, spin_angle), VALUE_ANGLE}},
        PREV(spike_blocks) },
    /* Float platforms also keep their own prev_x/prev_y for the landing
     * test; those are simulation state and are not what is used here. */
    [MOVER_FLOAT_PLATFORMS] = { "float_platforms", WORLD(float_platforms), WORLD(float_platform_count),
        sizeof(FloatPlatform), MAX_FLOAT_PLATFORMS, WHOLE_ITEM,
        2, {{offsetof(FloatPlatform, x), VALUE_POSITION}, {offsetof(FloatPlatform, y), VALUE_POSITION}},
        PREV(float_platforms) },
    /* So does a circular saw. */
    [MOVER_CIRCULAR_SAWS] = { "circular_saws", WORLD(circular_saws), WORLD(circular_saw_count),
        sizeof(CircularSaw), MAX_CIRCULAR_SAWS, WHOLE_ITEM,
        3, {{offsetof(CircularSaw, x), VALUE_POSITION}, {offsetof(CircularSaw, y), VALUE_POSITION},
            {offsetof(CircularSaw, spin_angle), VALUE_ANGLE}},
        PREV(circular_saws) },
    /* An axe hangs from a fixed pivot; what moves is its angle. */
    [MOVER_AXE_TRAPS] = { "axe_traps", WORLD(axe_traps), WORLD(axe_trap_count),
        sizeof(AxeTrap), MAX_AXE_TRAPS, WHOLE_ITEM,
        1, {{offsetof(AxeTrap, angle), VALUE_ANGLE}}, PREV(axe_traps) },
    /* A flame rises and falls in its gap and turns over at the top. */
    [MOVER_BLUE_FLAMES] = { "blue_flames", WORLD(blue_flames), WORLD(blue_flame_count),
        sizeof(BlueFlame), MAX_BLUE_FLAMES, WHOLE_ITEM,
        2, {{offsetof(BlueFlame, y), VALUE_POSITION}, {offsetof(BlueFlame, angle), VALUE_ANGLE}},
        PREV(blue_flames) },
    [MOVER_FIRE_FLAMES] = { "fire_flames", WORLD(fire_flames), WORLD(fire_flame_count),
        sizeof(BlueFlame), MAX_FIRE_FLAMES, WHOLE_ITEM,
        2, {{offsetof(BlueFlame, y), VALUE_POSITION}, {offsetof(BlueFlame, angle), VALUE_ANGLE}},
        PREV(fire_flames) },
    /* A bridge does not move, but each of its bricks falls on its own. */
    [MOVER_BRIDGES] = { "bridges", WORLD(bridges), WORLD(bridge_count),
        sizeof(Bridge), MAX_BRIDGES,
        MAX_BRIDGE_BRICKS, offsetof(Bridge, bricks), sizeof(BridgeBrick),
        1, {{offsetof(BridgeBrick, y_offset), VALUE_POSITION}}, PREV(bridges) },
};

/*
 * Each row's storage must hold exactly max_items x parts x value_count
 * floats. _Static_assert is checked by the compiler: a row and an array
 * that disagree stop the build, instead of a loop writing past the array.
 */
#define PREV_HOLDS(field, items, floats_each) \
    _Static_assert(sizeof(((GameMoverPrev *)0)->field) == (size_t)(items) * (floats_each) * sizeof(float), \
                   "GameMoverPrev." #field " does not match its s_movers row")
PREV_HOLDS(spiders,         MAX_SPIDERS,         1);
PREV_HOLDS(jumping_spiders, MAX_JUMPING_SPIDERS, 2);
PREV_HOLDS(birds,           MAX_BIRDS,           1);
PREV_HOLDS(faster_birds,    MAX_FASTER_BIRDS,    1);
PREV_HOLDS(fish,            MAX_FISH,            2);
PREV_HOLDS(faster_fish,     MAX_FASTER_FISH,     2);
PREV_HOLDS(spike_blocks,    MAX_SPIKE_BLOCKS,    3);
PREV_HOLDS(float_platforms, MAX_FLOAT_PLATFORMS, 2);
PREV_HOLDS(circular_saws,   MAX_CIRCULAR_SAWS,   3);
PREV_HOLDS(axe_traps,       MAX_AXE_TRAPS,       1);
PREV_HOLDS(blue_flames,     MAX_BLUE_FLAMES,     2);
PREV_HOLDS(fire_flames,     MAX_FIRE_FLAMES,     2);
PREV_HOLDS(bridges,         MAX_BRIDGES,         MAX_BRIDGE_BRICKS);

/* How many floats one item of a row stores. */
static int floats_per_item(const Mover *m)
{
    return m->parts * m->value_count;
}

/* The row's item count in this world, held to the array's capacity. */
static int item_count(const Mover *m, const GameWorld *world)
{
    int count;
    memcpy(&count, (const char *)world + m->count_offset, sizeof(count));
    if (count < 0) count = 0;
    if (count > m->max_items) count = m->max_items;
    return count;
}

const char *game_mover_name(GameMoverKind kind)
{
    if ((int)kind < 0 || kind >= MOVER_KIND_COUNT) return NULL;
    return s_movers[kind].name;
}

void game_movers_note(GameState *gs)
{
    const GameWorld *world = &gs->world;

    for (int kind = 0; kind < MOVER_KIND_COUNT; kind++) {
        const Mover *m = &s_movers[kind];
        const char *item = (const char *)world + m->items_offset;
        float *prev = (float *)((char *)&gs->screen.loop.movers + m->prev_offset);
        int count = item_count(m, world);

        /* A table row and its storage must agree, or this loop would write
         * past the array. The sizes are fixed at compile time, so a wrong
         * row fails on the first step of the first test that runs. */
        if ((size_t)m->max_items * (size_t)floats_per_item(m) * sizeof(float) != m->prev_size)
            continue;

        for (int i = 0; i < count; i++, item += m->item_size) {
            for (int p = 0; p < m->parts; p++) {
                const char *part = item + m->part_offset + (size_t)p * m->part_stride;
                for (int v = 0; v < m->value_count; v++)
                    memcpy(prev++, part + m->values[v].offset, sizeof(float));
            }
        }
    }
}

/* from + (to - from) * t along the shorter way round a circle of 360. */
static float blend_angle(float from, float to, float t)
{
    float d = to - from;
    while (d > 180.0f) d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    return to - d * (1.0f - t);
}

/* Check if a mover's horizontal range at now_x or prev_x overlaps the camera viewport. */
static int mover_span_visible(int cam_x, float x_now, float x_prev, int left_pad, int w)
{
    int min_x = (int)(x_now < x_prev ? x_now : x_prev) - left_pad;
    int max_x = (int)(x_now > x_prev ? x_now : x_prev) - left_pad + w;
    return on_screen_x(min_x - cam_x, max_x - min_x);
}

/* Return 1 when mover `kind` item is active and horizontally on screen (at now or prev). */
static int mover_is_visible(GameMoverKind kind, const void *item, const float *prev, int cam_x)
{
    switch (kind) {
    case MOVER_SPIDERS: {
        const Spider *s = (const Spider *)item;
        return mover_span_visible(cam_x, s->x, prev[0], 0, SPIDER_FRAME_W);
    }
    case MOVER_JUMPING_SPIDERS: {
        const JumpingSpider *s = (const JumpingSpider *)item;
        return mover_span_visible(cam_x, s->x, prev[0], 0, JSPIDER_FRAME_W);
    }
    case MOVER_BIRDS: {
        const Bird *b = (const Bird *)item;
        return mover_span_visible(cam_x, b->x, prev[0], 0, BIRD_FRAME_W);
    }
    case MOVER_FASTER_BIRDS: {
        const FasterBird *b = (const FasterBird *)item;
        return mover_span_visible(cam_x, b->x, prev[0], 0, FBIRD_FRAME_W);
    }
    case MOVER_FISH: {
        const Fish *f = (const Fish *)item;
        return mover_span_visible(cam_x, f->x, prev[0], 0, FISH_FRAME_W);
    }
    case MOVER_FASTER_FISH: {
        const FasterFish *f = (const FasterFish *)item;
        return mover_span_visible(cam_x, f->x, prev[0], 0, FISH_FRAME_W);
    }
    case MOVER_SPIKE_BLOCKS: {
        const SpikeBlock *sb = (const SpikeBlock *)item;
        if (!sb->active) return 0;
        int w = sb->w > 0 ? sb->w : SPIKE_DISPLAY_W;
        return mover_span_visible(cam_x, sb->x, prev[0], w / 2, w * 2);
    }
    case MOVER_FLOAT_PLATFORMS: {
        const FloatPlatform *fp = (const FloatPlatform *)item;
        if (!fp->active) return 0;
        int w = fp->w > 0 ? fp->w : FLOAT_PLATFORM_PIECE_W;
        return mover_span_visible(cam_x, fp->x, prev[0], 0, w);
    }
    case MOVER_CIRCULAR_SAWS: {
        const CircularSaw *saw = (const CircularSaw *)item;
        if (!saw->active) return 0;
        int w = saw->w > 0 ? saw->w : SAW_DISPLAY_W;
        return mover_span_visible(cam_x, saw->x, prev[0], w, w * 3);
    }
    case MOVER_AXE_TRAPS: {
        const AxeTrap *axe = (const AxeTrap *)item;
        return axe->active && on_screen_x((int)axe->x - AXE_DISPLAY_W * 2 - cam_x, AXE_DISPLAY_W * 4);
    }
    case MOVER_BLUE_FLAMES:
    case MOVER_FIRE_FLAMES: {
        const BlueFlame *bf = (const BlueFlame *)item;
        int w = bf->w > 0 ? bf->w : BLUE_FLAME_DISPLAY_W;
        return bf->active && on_screen_x((int)bf->x - w - cam_x, w * 3);
    }
    case MOVER_BRIDGES: {
        const Bridge *br = (const Bridge *)item;
        int any_active = 0;
        for (int b = 0; b < br->brick_count && b < MAX_BRIDGE_BRICKS; b++) {
            if (br->bricks[b].active) { any_active = 1; break; }
        }
        if (!any_active) return 0;
        int w = (br->brick_count > 0 ? br->brick_count : 1) * BRIDGE_TILE_W;
        return on_screen_x((int)br->x - cam_x, w);
    }
    default:
        return 1;
    }
}

const void *game_movers_shown(const GameState *gs, GameMoverKind kind, float t,
                              void *shown, size_t shown_size, int *count)
{
    const Mover *m;
    const void *items;
    const float *prev;
    const char *src;
    char *dst;
    int n, out = 0, cam_x, stride;

    *count = 0;
    if ((int)kind < 0 || kind >= MOVER_KIND_COUNT) return NULL;
    m = &s_movers[kind];
    items = (const char *)&gs->world + m->items_offset;
    n = item_count(m, &gs->world);
    *count = n;
    /* The latest step itself: nothing to blend, nothing to copy. */
    if (t >= 1.0f || n == 0 || !gs->screen.loop.has_prev) return items;
    if (!shown || shown_size < (size_t)n * m->item_size ||
        (size_t)m->max_items * (size_t)floats_per_item(m) * sizeof(float) != m->prev_size)
        return items;
    if (t < 0.0f) t = 0.0f;

    float cam_prev = gs->screen.loop.prev_camera_x;
    float cam_now = gs->world.camera.x;
    float cam_dx = cam_now - cam_prev;
    cam_x = (cam_dx > GAME_INTERP_MAX_JUMP || cam_dx < -GAME_INTERP_MAX_JUMP)
                ? (int)cam_now
                : (int)(cam_prev + cam_dx * t);

    src = items;
    dst = shown;
    prev = (const float *)((const char *)&gs->screen.loop.movers + m->prev_offset);
    stride = floats_per_item(m);
    for (int i = 0; i < n; i++, src += m->item_size, prev += stride) {
        if (!mover_is_visible(kind, src, prev, cam_x)) continue;
        memcpy(dst, src, m->item_size);
        const float *item_prev = prev;
        for (int p = 0; p < m->parts; p++, item_prev += m->value_count) {
            char *part = dst + m->part_offset + (size_t)p * m->part_stride;
            float now[MOVER_MAX_VALUES];
            int jumped = 0;

            for (int v = 0; v < m->value_count; v++)
                memcpy(&now[v], part + m->values[v].offset, sizeof(float));
            /* A respawn may move one axis far and not the other; both
             * belong to the same jump, so if either position did, every
             * position of this piece is shown where it is now. */
            for (int v = 0; v < m->value_count; v++) {
                float d = now[v] - item_prev[v];
                if (m->values[v].kind == VALUE_POSITION &&
                    (d > GAME_INTERP_MAX_JUMP || d < -GAME_INTERP_MAX_JUMP))
                    jumped = 1;
            }
            for (int v = 0; v < m->value_count; v++) {
                float value = now[v];
                if (m->values[v].kind == VALUE_ANGLE)
                    value = blend_angle(item_prev[v], now[v], t);
                else if (!jumped)
                    value = item_prev[v] + (now[v] - item_prev[v]) * t;
                memcpy(part + m->values[v].offset, &value, sizeof(float));
            }
        }
        dst += m->item_size;
        out++;
    }
    *count = out;
    return shown;
}
