/*
 * hit_test.c — Entity rectangles and click hit-testing for the editor.
 *
 * Key design decisions:
 *   - Rectangles use display sizes (the visible art), not sprite frame
 *     sizes, so click targets match what the designer sees on screen.
 *   - Entities are tested in reverse render order (topmost first) so
 *     overlapping entities resolve intuitively.
 *   - Counts come from editor_entity_count, which clamps to each array's
 *     capacity, so even a hand-edited level with a bad count cannot make
 *     the loops read past the end of an array.
 */

#include "hit_test.h"

#include "entity_meta.h" /* display sizes, editor_entity_count, rail helpers */
#include "../game_constants.h" /* GAME_H, FLOOR_Y, TILE_SIZE, FLOOR_GAP_W   */

static EditorRect rect(float x, float y, float w, float h)
{
    EditorRect r;
    r.x = x;
    r.y = y;
    r.w = w;
    r.h = h;
    return r;
}

int editor_placement_bounds(const LevelDef *level, EntityType type,
                            const PlacementData *pd, EditorRect *out)
{
    /* Fish swim in the water strip at the bottom of the screen, exactly
     * where the game puts them. */
    const float fish_y = level_fish_swim_y();

    if (!level || !pd || !out) return 0;

    switch (type) {
    /* ---- Enemies ---------------------------------------------------- */
    case ENT_SPIDER:  /* ground patrol: art sits on the floor */
        *out = rect(pd->spider.x, (float)(FLOOR_Y - SPIDER_ART_H),
                    SPIDER_FRAME_W, SPIDER_ART_H);
        return 1;
    case ENT_JUMPING_SPIDER:
        *out = rect(pd->jumping_spider.x, (float)(FLOOR_Y - SPIDER_ART_H),
                    SPIDER_FRAME_W, SPIDER_ART_H);
        return 1;
    case ENT_BIRD:  /* sine-wave patrol around base_y */
    case ENT_FASTER_BIRD:
        *out = rect(pd->bird.x, pd->bird.base_y, BIRD_FRAME_W, BIRD_ART_H);
        return 1;
    case ENT_FISH:
    case ENT_FASTER_FISH:
        *out = rect(pd->fish.x, fish_y, FISH_RENDER_W, FISH_RENDER_H);
        return 1;

    /* ---- Hazards ---------------------------------------------------- */
    case ENT_AXE_TRAP:
        *out = rect(pd->axe_trap.pillar_x, level_axe_trap_y(&pd->axe_trap),
                    AXE_DISPLAY_W, AXE_DISPLAY_H);
        return 1;
    case ENT_CIRCULAR_SAW:
        *out = rect(pd->circular_saw.x, level_circular_saw_y(&pd->circular_saw),
                    SAW_DISPLAY_W, SAW_DISPLAY_H);
        return 1;
    case ENT_SPIKE_ROW:
        *out = rect(pd->spike_row.x, (float)(FLOOR_Y - SPIKE_TILE_H),
                    (float)pd->spike_row.count * SPIKE_TILE_W, SPIKE_TILE_H);
        return 1;
    case ENT_SPIKE_PLATFORM:
        *out = rect(pd->spike_platform.x, pd->spike_platform.y,
                    (float)pd->spike_platform.tile_count * SPIKE_PLAT_PIECE_W,
                    SPIKE_PLAT_SRC_H);
        return 1;
    case ENT_SPIKE_BLOCK: {
        /* Rail rider: centred on its point along the rail. */
        float cx, cy;
        if (pd->spike_block.rail_index < 0 ||
            pd->spike_block.rail_index >= level->rail_count)
            return 0;
        editor_rail_placement_position_at(&level->rails[pd->spike_block.rail_index],
                                          pd->spike_block.t_offset, &cx, &cy);
        *out = rect(cx - SPIKE_DISPLAY_W / 2.0f, cy - SPIKE_DISPLAY_H / 2.0f,
                    SPIKE_DISPLAY_W, SPIKE_DISPLAY_H);
        return 1;
    }
    case ENT_BLUE_FLAME:  /* x is the gap; the flame is centred inside it */
        *out = rect(pd->blue_flame.x +
                        (float)(FLOOR_GAP_W - BLUE_FLAME_DISPLAY_W) / 2.0f,
                    (float)(FLOOR_Y - BLUE_FLAME_DISPLAY_H),
                    BLUE_FLAME_DISPLAY_W, BLUE_FLAME_DISPLAY_H);
        return 1;
    case ENT_FIRE_FLAME:
        *out = rect(pd->fire_flame.x +
                        (float)(FLOOR_GAP_W - BLUE_FLAME_DISPLAY_W) / 2.0f,
                    (float)(FLOOR_Y - BLUE_FLAME_DISPLAY_H),
                    BLUE_FLAME_DISPLAY_W, BLUE_FLAME_DISPLAY_H);
        return 1;

    /* ---- Collectibles ----------------------------------------------- */
    case ENT_COIN:
        *out = rect(pd->coin.x, pd->coin.y, COIN_DISPLAY_W, COIN_DISPLAY_H);
        return 1;
    case ENT_STAR_YELLOW:
        *out = rect(pd->star_yellow.x, pd->star_yellow.y,
                    HEALTH_STAR_DISPLAY_W, HEALTH_STAR_DISPLAY_H);
        return 1;
    case ENT_STAR_GREEN:
        *out = rect(pd->star_green.x, pd->star_green.y,
                    HEALTH_STAR_DISPLAY_W, HEALTH_STAR_DISPLAY_H);
        return 1;
    case ENT_STAR_RED:
        *out = rect(pd->star_red.x, pd->star_red.y,
                    HEALTH_STAR_DISPLAY_W, HEALTH_STAR_DISPLAY_H);
        return 1;
    case ENT_LAST_STAR:
        *out = rect(pd->last_star.x, pd->last_star.y,
                    LAST_STAR_DISPLAY_W, LAST_STAR_DISPLAY_H);
        return 1;
    case ENT_PLAYER_SPAWN:
        *out = rect(pd->last_star.x, pd->last_star.y,
                    PLAYER_FRAME_W, PLAYER_FRAME_H);
        return 1;

    /* ---- Surfaces --------------------------------------------------- */
    case ENT_BOUNCEPAD_SMALL:
    case ENT_BOUNCEPAD_MEDIUM:
    case ENT_BOUNCEPAD_HIGH:
        *out = rect(pd->bouncepad.x, (float)(FLOOR_Y - BOUNCEPAD_SRC_H),
                    BOUNCEPAD_W, BOUNCEPAD_SRC_H);
        return 1;
    case ENT_FLOAT_PLATFORM: {
        float w = (float)pd->float_platform.tile_count * FLOAT_PLATFORM_PIECE_W;
        float x = pd->float_platform.x;
        float y = pd->float_platform.y;
        /* RAIL mode ignores x/y: the platform is centred on its rail point,
         * exactly as canvas.c draws it. */
        if (pd->float_platform.mode == FLOAT_PLATFORM_RAIL &&
            pd->float_platform.rail_index >= 0 &&
            pd->float_platform.rail_index < level->rail_count) {
            editor_rail_placement_position_at(&level->rails[pd->float_platform.rail_index],
                                              pd->float_platform.t_offset, &x, &y);
            x -= w * 0.5f;
            y -= FLOAT_PLATFORM_H * 0.5f;
        }
        *out = rect(x, y, w, FLOAT_PLATFORM_H);
        return 1;
    }
    case ENT_BRIDGE:
        *out = rect(pd->bridge.x, pd->bridge.y,
                    (float)pd->bridge.brick_count * BRIDGE_TILE_W, BRIDGE_TILE_H);
        return 1;
    case ENT_VINE:
        *out = rect(pd->vine.x, pd->vine.y, VINE_W,
                    (float)(pd->vine.tile_count - 1) * VINE_STEP + VINE_H);
        return 1;
    case ENT_LADDER:
        *out = rect(pd->ladder.x, pd->ladder.y, LADDER_W,
                    (float)(pd->ladder.tile_count - 1) * LADDER_STEP + LADDER_H);
        return 1;
    case ENT_ROPE:
        *out = rect(pd->rope.x, pd->rope.y, ROPE_W,
                    (float)(pd->rope.tile_count - 1) * ROPE_STEP + ROPE_H);
        return 1;
    case ENT_RAIL: {  /* 16-px tile paths: a rectangle loop or a line */
        float h = (pd->rail.layout == RAIL_LAYOUT_RECT) ? (float)pd->rail.h * RAIL_TILE_H
                                                        : (float)RAIL_TILE_H;
        *out = rect((float)pd->rail.x, (float)pd->rail.y,
                    (float)pd->rail.w * RAIL_TILE_W, h);
        return 1;
    }

    /* ---- World geometry --------------------------------------------- */
    case ENT_PLATFORM: {  /* ground pillar growing up from the floor */
        int tile_w = (pd->platform.tile_width > 0) ? pd->platform.tile_width : 1;
        *out = rect(pd->platform.x, level_platform_top_y(pd->platform.tile_height),
                    (float)tile_w * TILE_SIZE, (float)pd->platform.tile_height * TILE_SIZE);
        return 1;
    }
    case ENT_FLOOR_GAP:
        *out = rect((float)pd->floor_gap, (float)FLOOR_Y,
                    FLOOR_GAP_W, (float)(GAME_H - FLOOR_Y));
        return 1;
    case ENT_CHECKPOINT:
        /* Checkpoints are thin markers; keep a forgiving target around
         * the pole, which stands on (x, y) and rises 20 px above it. */
        *out = rect(pd->checkpoint.x - 4.0f, pd->checkpoint.y - 20.0f, 9.0f, 24.0f);
        return 1;

    case ENT_COUNT:
        break;
    }
    return 0;
}

int editor_entity_bounds(const LevelDef *level, EntityType type, int index,
                         EditorRect *out)
{
    PlacementData pd;

    if (!level || !out || index < 0 || index >= editor_entity_count(level, type))
        return 0;
    pd = editor_snapshot_entity(level, type, index);
    return editor_placement_bounds(level, type, &pd, out);
}

/*
 * Exact reverse of canvas_render's draw order (src/editor/canvas.c): the
 * entity drawn last is on top, so a click tests it first.  Enemies and
 * hazards come first; floor gaps and ground pillars, drawn first, come last.
 * Keep this list in step with canvas_render when either one changes.
 */
static const EntityType s_hit_order[] = {
    ENT_FASTER_BIRD, ENT_BIRD, ENT_JUMPING_SPIDER, ENT_SPIDER,
    ENT_FASTER_FISH, ENT_FISH,
    ENT_CIRCULAR_SAW, ENT_AXE_TRAP, ENT_SPIKE_BLOCK,
    ENT_FIRE_FLAME, ENT_BLUE_FLAME,
    ENT_CHECKPOINT, ENT_PLAYER_SPAWN,
    ENT_LAST_STAR, ENT_STAR_RED, ENT_STAR_GREEN, ENT_STAR_YELLOW, ENT_COIN,
    ENT_ROPE, ENT_LADDER, ENT_VINE,
    ENT_BOUNCEPAD_HIGH, ENT_BOUNCEPAD_MEDIUM, ENT_BOUNCEPAD_SMALL,
    ENT_BRIDGE, ENT_SPIKE_PLATFORM, ENT_SPIKE_ROW, ENT_FLOAT_PLATFORM,
    ENT_RAIL, ENT_FLOOR_GAP, ENT_PLATFORM
};

_Static_assert(sizeof(s_hit_order) / sizeof(s_hit_order[0]) == ENT_COUNT,
               "hit-test order must list every editor entity type");

int editor_hit_test_all(const LevelDef *level, float wx, float wy,
                        Selection *out, int max)
{
    size_t type_count = sizeof(s_hit_order) / sizeof(s_hit_order[0]);
    int found = 0;

    if (!level || !out || max <= 0) return 0;

    for (size_t t = 0; t < type_count; t++) {
        EntityType type = s_hit_order[t];
        /* Within one type, later array entries are drawn later (on top). */
        for (int i = editor_entity_count(level, type) - 1; i >= 0; i--) {
            EditorRect r;
            if (!editor_entity_bounds(level, type, i, &r)) continue;
            /* Half-open box: the right and bottom edges belong to the
             * neighbour, so two touching entities never both claim a pixel. */
            if (wx >= r.x && wx < r.x + r.w && wy >= r.y && wy < r.y + r.h) {
                out[found].type = type;
                out[found].index = i;
                if (++found == max) return found;
            }
        }
    }
    return found;
}

Selection editor_hit_test(const LevelDef *level, float wx, float wy)
{
    Selection sel = { 0, -1 };   /* no hit: index stays -1 */
    (void)editor_hit_test_all(level, wx, wy, &sel, 1);
    return sel;
}
