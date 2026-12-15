/*
 * editor_textures.c — Editor entity texture loading and cleanup helpers.
 */

#include "editor_textures.h"

#include <stddef.h>    /* offsetof */
#include <stdio.h>     /* fprintf, stderr */

#include "../shared/graphics.h" /* DESTROY_TEX */

/*
 * editor_textures_load — Load all entity sprite sheets from assets/.
 *
 * Called once from editor_init after the renderer is created.  Loads are
 * non-fatal: missing sprites print warnings and leave NULL pointers so canvas
 * and palette rendering can fall back to placeholders.
 */
/* Every slot's file, filled as editor_textures_load runs. */
typedef struct { size_t offset; const char *path; } TexturePath;
static TexturePath s_paths[64];
static int s_path_count;

const char *editor_texture_path(size_t texture_offset)
{
    for (int i = 0; i < s_path_count; i++)
        if (s_paths[i].offset == texture_offset) return s_paths[i].path;
    return NULL;
}

static void remember_path(size_t offset, const char *path)
{
    for (int i = 0; i < s_path_count; i++)
        if (s_paths[i].offset == offset) return;
    if (s_path_count < (int)(sizeof(s_paths) / sizeof(s_paths[0])))
        s_paths[s_path_count++] = (TexturePath){offset, path};
}

void editor_textures_load(EditorState *es)
{
    #define LOAD_TEX(field, path) \
        do { \
            remember_path(offsetof(EntityTextures, field), path); \
            es->textures.field = texture_load(path); \
            if (!es->textures.field) { \
                fprintf(stderr, "Warning: could not load %s\n", path); \
            } \
        } while (0)

    /* The sky and floor previews are not loaded here: they show the open
     * document's own layers and floor tile, so editor_sync_config_resources
     * loads them once there is a document (and again whenever it changes). */

    /* Static geometry. */
    /* The default grass tile. A platform that names another image gets
     * it by path, on first use (editor_platform_tile_texture). */
    LOAD_TEX(platform,         "assets/sprites/levels/grass_platform.png");

    /* Enemies — ground, air, and water patrol types. */
    LOAD_TEX(spider,           "assets/sprites/entities/spider.png");
    LOAD_TEX(jumping_spider,   "assets/sprites/entities/jumping_spider.png");
    LOAD_TEX(bird,             "assets/sprites/entities/bird.png");
    LOAD_TEX(faster_bird,      "assets/sprites/entities/faster_bird.png");
    LOAD_TEX(fish,             "assets/sprites/entities/fish.png");
    LOAD_TEX(faster_fish,      "assets/sprites/entities/faster_fish.png");

    /* Collectibles — coins, stars. */
    LOAD_TEX(coin,             "assets/sprites/collectibles/coin.png");
    LOAD_TEX(star_yellow,      "assets/sprites/collectibles/star_yellow.png");
    LOAD_TEX(star_green,       "assets/sprites/collectibles/star_green.png");
    LOAD_TEX(star_red,         "assets/sprites/collectibles/star_red.png");
    LOAD_TEX(last_star,        "assets/sprites/collectibles/last_star.png");

    /* Hazards — traps that damage the player on contact. */
    LOAD_TEX(axe_trap,         "assets/sprites/hazards/axe_trap.png");
    LOAD_TEX(circular_saw,     "assets/sprites/hazards/circular_saw.png");
    LOAD_TEX(blue_flame,       "assets/sprites/hazards/blue_flame.png");
    LOAD_TEX(fire_flame,       "assets/sprites/hazards/fire_flame.png");
    LOAD_TEX(spike,            "assets/sprites/hazards/spike.png");
    LOAD_TEX(spike_platform,   "assets/sprites/hazards/spike_platform.png");
    LOAD_TEX(spike_block,      "assets/sprites/hazards/spike_block.png");

    /* Surfaces — platforms, bridges, bouncepads. */
    LOAD_TEX(float_platform,   "assets/sprites/surfaces/float_platform.png");
    LOAD_TEX(bridge,           "assets/sprites/surfaces/bridge.png");
    LOAD_TEX(bouncepad_small,  "assets/sprites/surfaces/bouncepad_small.png");
    LOAD_TEX(bouncepad_medium, "assets/sprites/surfaces/bouncepad_medium.png");
    LOAD_TEX(bouncepad_high,   "assets/sprites/surfaces/bouncepad_high.png");

    /* Climbables — vertical traversal. */
    LOAD_TEX(vine_green,       "assets/sprites/surfaces/vine_green.png");
    LOAD_TEX(vine_brown,       "assets/sprites/surfaces/vine_brown.png");
    LOAD_TEX(ladder,           "assets/sprites/surfaces/ladder.png");
    LOAD_TEX(rope,             "assets/sprites/surfaces/rope.png");

    /* Rail paths — spike blocks and platforms ride on these. */
    LOAD_TEX(rail,             "assets/sprites/surfaces/rail.png");

    /* Player — used for spawn point preview in the editor. */
    LOAD_TEX(player,           "assets/sprites/player/player.png");

    #undef LOAD_TEX
}

/*
 * editor_textures_cleanup — Destroy all editor preview textures.
 *
 * Textures must be released before the graphics context. DESTROY_TEX clears
 * owned slots after unloading their GPU handles.
 */
Texture2D *editor_platform_tile_texture(EditorState *es, const char *tile_path)
{
    EditorTileTexture *slot;

    if (!es) return NULL;
    if (!tile_path || tile_path[0] == '\0') return es->textures.platform;
    /* Without a GL/window context textures cannot load yet; avoid caching
     * transient NULL failures as permanently missing. */
    if (!IsWindowReady()) return es->textures.platform;

    /* Already seen (loaded, or known not to load)? */
    for (int i = 0; i < es->tile_cache_count; i++) {
        slot = &es->tile_cache[i];
        if (strcmp(slot->path, tile_path) == 0)
            return slot->texture ? slot->texture : es->textures.platform;
    }
    /* A path longer than the level format allows cannot be a tile. */
    if (strlen(tile_path) >= sizeof(slot->path)) return es->textures.platform;

    /* Reuse any cleared empty slot before overwriting a live cached texture. */
    slot = NULL;
    for (int i = 0; i < es->tile_cache_count; i++) {
        if (es->tile_cache[i].path[0] == '\0') {
            slot = &es->tile_cache[i];
            break;
        }
    }
    if (!slot) {
        if (es->tile_cache_count < EDITOR_TILE_CACHE_SIZE) {
            slot = &es->tile_cache[es->tile_cache_count++];
        } else {
            slot = &es->tile_cache[es->tile_cache_next];
            es->tile_cache_next = (es->tile_cache_next + 1) % EDITOR_TILE_CACHE_SIZE;
            texture_unload(slot->texture);
            slot->texture = NULL;
        }
    }
    memcpy(slot->path, tile_path, strlen(tile_path) + 1);
    slot->texture = texture_load(tile_path);
    if (!slot->texture)
        fprintf(stderr, "Warning: platform tile %s does not load; showing the default\n",
                tile_path);
    return slot->texture ? slot->texture : es->textures.platform;
}

void editor_textures_clear_missing_tiles(EditorState *es)
{
    int keep = 0;

    if (!es) return;
    for (int i = 0; i < es->tile_cache_count; i++) {
        if (es->tile_cache[i].texture) {
            if (keep != i) es->tile_cache[keep] = es->tile_cache[i];
            keep++;
        }
    }
    for (int i = keep; i < es->tile_cache_count; i++) {
        es->tile_cache[i].path[0] = '\0';
        es->tile_cache[i].texture = NULL;
    }
    es->tile_cache_count = keep;
    if (es->tile_cache_next >= keep) es->tile_cache_next = 0;
}

void editor_textures_cleanup(EditorState *es)
{
    if (!es) return;
    DESTROY_TEX(es->textures.sky);
    es->preview_sky_path[0] = '\0';
    for (int i = 0; i < MAX_BACKGROUND_LAYERS; i++) {
        DESTROY_TEX(es->preview_layers[i]);
        es->preview_layer_paths[i][0] = '\0';
        es->preview_layer_has_metrics[i] = 0;
    }
    for (int i = 0; i < MAX_FOG_TEXTURES; i++) {
        DESTROY_TEX(es->preview_fog[i]);
        es->preview_fog_paths[i][0] = '\0';
        es->preview_fog_has_metrics[i] = 0;
    }
    DESTROY_TEX(es->textures.floor_tile);
    es->preview_floor_path[0] = '\0';
    DESTROY_TEX(es->textures.platform);
    for (int i = 0; i < es->tile_cache_count; i++) {
        DESTROY_TEX(es->tile_cache[i].texture);
        es->tile_cache[i].path[0] = '\0';
    }
    es->tile_cache_count = 0;
    es->tile_cache_next = 0;
    DESTROY_TEX(es->textures.spider);
    DESTROY_TEX(es->textures.jumping_spider);
    DESTROY_TEX(es->textures.bird);
    DESTROY_TEX(es->textures.faster_bird);
    DESTROY_TEX(es->textures.fish);
    DESTROY_TEX(es->textures.faster_fish);
    DESTROY_TEX(es->textures.coin);
    DESTROY_TEX(es->textures.star_yellow);
    DESTROY_TEX(es->textures.star_green);
    DESTROY_TEX(es->textures.star_red);
    DESTROY_TEX(es->textures.last_star);
    DESTROY_TEX(es->textures.axe_trap);
    DESTROY_TEX(es->textures.circular_saw);
    DESTROY_TEX(es->textures.blue_flame);
    DESTROY_TEX(es->textures.fire_flame);
    DESTROY_TEX(es->textures.spike);
    DESTROY_TEX(es->textures.spike_platform);
    DESTROY_TEX(es->textures.spike_block);
    DESTROY_TEX(es->textures.float_platform);
    DESTROY_TEX(es->textures.bridge);
    DESTROY_TEX(es->textures.bouncepad_small);
    DESTROY_TEX(es->textures.bouncepad_medium);
    DESTROY_TEX(es->textures.bouncepad_high);
    DESTROY_TEX(es->textures.vine_green);
    DESTROY_TEX(es->textures.vine_brown);
    DESTROY_TEX(es->textures.ladder);
    DESTROY_TEX(es->textures.rope);
    DESTROY_TEX(es->textures.rail);
    DESTROY_TEX(es->textures.player);
}
