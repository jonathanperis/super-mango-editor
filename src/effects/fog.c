/*
 * fog.c — Atmospheric fog/mist overlay that pans sky layers across the screen.
 *
 * Fog textures are loaded from level-defined paths (fog_layers in LevelDef),
 * chosen at random, and panned slowly across the logical canvas. Each wave
 * lasts 6–10 s at default speed 1.0, scaled by the layer's speed (clamped
 * to 2–30 s). The image is rendered at 2× the canvas width so its edges
 * are always outside the viewport — you only ever see a cropped interior
 * portion drifting past. The next wave always starts 1 s before the current
 * one ends.
 */

#include <stdio.h>
#include "../core/game_random.h"

#include "fog.h"
#include "game_constants.h" /* GAME_W, GAME_H (logical canvas)  */

/* ------------------------------------------------------------------ */
/* Tuning constants                                                    */
/* ------------------------------------------------------------------ */

/* Total pan duration range for one fog wave, in seconds, and safety clamps */
#define FOG_DURATION_MIN        6.0f
#define FOG_DURATION_MAX       10.0f
#define FOG_DURATION_CLAMP_MIN  2.0f
#define FOG_DURATION_CLAMP_MAX 30.0f

/*
 * Maximum alpha applied to the fog overlay (0 = invisible, 255 = opaque).
 * 120 / 255 ≈ 47% opacity — enough to be visible without hiding the game.
 */
#define FOG_ALPHA_MAX  120

/*
 * FOG_FADE_RATIO — fraction of the total duration used for fade-in and fade-out.
 * 0.4 means the first 40% of the animation fades in and the last 40% fades out.
 * Because each instance has a random duration, the actual fade time in seconds
 * is computed per-instance at render time: fade_time = duration × FOG_FADE_RATIO.
 */
#define FOG_FADE_RATIO  0.4f

/*
 * FOG_W — render width of each fog layer in logical pixels.
 *
 * Setting this to 2×GAME_W means the image is always wider than the screen.
 * The image pans within the range [-(FOG_W − GAME_W), 0], so its left and
 * right edges are always outside the viewport and never visibly cut in.
 * The fade-in/fade-out ensure the boundary pixels are transparent at the
 * exact moment they would reach the screen edge.
 */
#define FOG_W  (GAME_W * 2)

/*
 * How many seconds before the end of a wave the next wave is spawned.
 * 1.0 s overlap ensures there is always at least one visible fog layer.
 */
#define FOG_OVERLAP  1.0f

/* ------------------------------------------------------------------ */

/*
 * fog_spawn — activate a free slot with a randomly chosen texture,
 * direction, and duration.
 *
 * Called from fog_init (first wave) and from fog_update (overlap waves).
 * If all slots are occupied, the spawn is silently skipped — this should
 * not happen with FOG_MAX = 4 and the durations used here.
 */
static void fog_spawn(FogSystem *fog)
{
    /* Find the first inactive slot in the pool */
    for (int i = 0; i < FOG_MAX; i++) {
        if (fog->instances[i].active) continue;

        FogInstance *inst = &fog->instances[i];

        /* Random texture: pick from however many were loaded for this level */
        inst->tex_index = (int)(game_random_cosmetic() % (unsigned int)fog->tex_count);

        /* Random direction: +1 (left→right) or -1 (right→left) */
        inst->dir = (game_random_cosmetic() % 2) ? +1 : -1;

        /*
         * Random duration between FOG_DURATION_MIN and FOG_DURATION_MAX,
         * scaled by the chosen texture's drift speed and clamped so overlap
         * waves never exhaust FOG_MAX.
         */
        float t    = game_random_cosmetic_unit();
        float base = FOG_DURATION_MIN + t * (FOG_DURATION_MAX - FOG_DURATION_MIN);
        float dur  = base / fog->speeds[inst->tex_index];
        if (dur < FOG_DURATION_CLAMP_MIN) dur = FOG_DURATION_CLAMP_MIN;
        if (dur > FOG_DURATION_CLAMP_MAX) dur = FOG_DURATION_CLAMP_MAX;
        inst->duration = dur;

        /*
         * Starting x position for the pan.
         *
         * The image is FOG_W = 2×GAME_W wide. It pans within the range
         * [-(FOG_W - GAME_W), 0] = [-GAME_W, 0], keeping both edges off-screen.
         *   dir = +1 → pan right: start at -GAME_W (left edge off-screen left)
         *   dir = -1 → pan left:  start at  0       (right edge off-screen right)
         */
        inst->x            = (inst->dir > 0) ? -(float)(FOG_W - GAME_W) : 0.0f;
        inst->elapsed      = 0.0f;
        inst->spawned_next = 0;
        inst->active       = 1;
        return;
    }
    /* All slots full — skip this spawn (no crash, no visual glitch) */
}

/* ------------------------------------------------------------------ */

/*
 * fog_init — Load fog textures from level-defined paths and kick off the
 * first fog wave.
 *
 * paths  : array of PNG file paths provided by the level definition.
 * speeds : optional drift speed multipliers per layer (NULL or <= 0.0f = 1.0f).
 * count  : number of entries in paths; clamped to MAX_FOG_TEXTURES.
 *
 * Texture loading is non-fatal: a missing asset prints a warning and
 * leaves its pointer NULL. fog_render silently skips NULL entries so the
 * game continues to run normally without the missing layer.
 *
 * If count is 0, no textures are loaded and no fog waves will spawn —
 * fog_update and fog_render become safe no-ops.
 */
void fog_init(FogSystem *fog, AssetCache *cache,
              const char (*paths)[64], const float *speeds, int count)
{
    /*
     * No seeding here: main.c seeds the random generator at start-up (from
     * --seed, or the clock when none is given). Reseeding here would
     * discard --seed and also change enemy randomness whenever a level
     * reloads its fog textures.
     */

    /* Zero-init the instance pool so every slot starts as inactive */
    for (int i = 0; i < FOG_MAX; i++) {
        fog->instances[i].active = 0;
    }

    /* Zero-init all texture slots (NULL = no texture loaded) */
    for (int i = 0; i < MAX_FOG_TEXTURES; i++) {
        fog->textures[i]  = NULL;
        fog->speeds[i]    = 1.0f;
        fog->first_row[i] = 0;
        fog->row_count[i] = 0;
    }

    /* Clamp to the maximum the array can hold */
    if (count > MAX_FOG_TEXTURES) count = MAX_FOG_TEXTURES;
    fog->tex_count = count;

    for (int i = 0; i < count; i++) {
        fog->speeds[i] = (speeds && speeds[i] > 0.0f) ? speeds[i] : 1.0f;
        /*
         * Get the image from the asset cache, which decodes the PNG and
         * uploads it to GPU memory only the first time it is asked for.
         * Returns NULL on failure (file not found, corrupt PNG, etc.).
         */
        fog->textures[i] = asset_cache_texture_acquire(cache, paths[i]);
        if (!fog->textures[i]) {
            fprintf(stderr, "Warning: fog layer %s not loaded\n", paths[i]);
            continue;
        }

        /*
         * Find the band of rows that has anything to show, once (and reuse
         * cached ImageMetrics across level reloads), so fog_render can skip
         * the see-through rows above and below it. If the file cannot be read,
         * every row is drawn.
         */
        fog->first_row[i] = 0;
        fog->row_count[i] = fog->textures[i]->height;
        ImageMetrics metrics;
        if (asset_cache_texture_metrics(cache, paths[i], &metrics)) {
            fog->first_row[i] = metrics.first_row;
            fog->row_count[i] = metrics.row_count;
        }

        /* Alpha blending is selected by the frame owner. */
    }

    /* Spawn the very first fog wave so the effect starts immediately */
    if (fog->tex_count > 0)
        fog_spawn(fog);
}

/* ------------------------------------------------------------------ */

/*
 * fog_update — advance every active instance by dt seconds.
 *
 * Movement math (pan, not slide):
 *   The image is FOG_W = 2×GAME_W wide, rendered starting at x.
 *   It pans across the range [-(FOG_W - GAME_W), 0] = [-GAME_W, 0].
 *   Both edges stay outside the viewport throughout the whole animation.
 *
 *   travel  = FOG_W - GAME_W  (= GAME_W = 400 px total pan distance)
 *   dir=+1: x goes from -travel → 0      (image drifts right)
 *   dir=-1: x goes from  0     → -travel (image drifts left)
 *
 *   x = start_x + dir × travel × (elapsed / duration)
 *
 * Next-wave trigger:
 *   When FOG_OVERLAP seconds remain, spawn the next wave — guarded by
 *   spawned_next so fog_spawn fires exactly once per instance.
 *
 * Deactivation:
 *   When elapsed >= duration the pan is complete; free the slot.
 */
void fog_update(FogSystem *fog, float dt)
{
    for (int i = 0; i < FOG_MAX; i++) {
        FogInstance *inst = &fog->instances[i];
        if (!inst->active) continue;

        inst->elapsed += dt;

        /*
         * Pan position: linear interpolation across the travel range.
         * Dividing elapsed by duration gives progress 0.0 → 1.0 over the
         * animation, keeping movement frame-rate independent.
         */
        float travel  = (float)(FOG_W - GAME_W);
        float start_x = (inst->dir > 0) ? -travel : 0.0f;
        inst->x       = start_x + (float)inst->dir * travel * (inst->elapsed / inst->duration);

        /*
         * Trigger the next overlapping wave 1 s before this one finishes.
         * The spawned_next flag ensures we call fog_spawn exactly once per
         * instance, not every frame once the threshold is crossed.
         */
        if (!inst->spawned_next &&
            inst->elapsed >= inst->duration - FOG_OVERLAP) {
            inst->spawned_next = 1;
            fog_spawn(fog);
        }

        /* Free the slot once the image has fully left the opposite side */
        if (inst->elapsed >= inst->duration) {
            inst->active = 0;
        }
    }
}

/* ------------------------------------------------------------------ */

/*
 * fog_render — draw every active fog instance on top of the scene.
 *
 * Alpha envelope: each wave fades in linearly over the first FOG_FADE_TIME
 * seconds and fades out over the last FOG_FADE_TIME seconds, so waves
 * dissolve smoothly instead of appearing or disappearing abruptly.
 *
 *   0 .. FOG_FADE_TIME         → alpha ramps 0 → FOG_ALPHA_MAX  (fade in)
 *   FOG_FADE_TIME .. (d-fade)  → alpha stays at FOG_ALPHA_MAX   (full)
 *   (d-fade) .. d              → alpha ramps FOG_ALPHA_MAX → 0  (fade out)
 */
void fog_render(FogSystem *fog)
{
    for (int i = 0; i < FOG_MAX; i++) {
        FogInstance *inst = &fog->instances[i];
        if (!inst->active) continue;

        Texture2D *tex = fog->textures[inst->tex_index];
        if (!tex) continue;   /* asset failed to load — skip silently */

        /* Fade window in seconds: 40% of this instance's total duration */
        float fade_time = inst->duration * FOG_FADE_RATIO;

        /* Calculate the alpha value for this frame */
        float remaining = inst->duration - inst->elapsed;
        float alpha_f;

        if (inst->elapsed < fade_time) {
            /* Fading in: progress = elapsed / fade_time (0.0 → 1.0) */
            alpha_f = (inst->elapsed / fade_time) * (float)FOG_ALPHA_MAX;
        } else if (remaining < fade_time) {
            /* Fading out: progress = remaining / fade_time (1.0 → 0.0) */
            alpha_f = (remaining / fade_time) * (float)FOG_ALPHA_MAX;
        } else {
            /* Fully visible middle 20% of the animation */
            alpha_f = (float)FOG_ALPHA_MAX;
        }

        /* Per-draw tint leaves the shared texture unchanged. */
        Color tint = {255, 255, 255, (unsigned char)alpha_f};

        /*
         * Draw the fog texture at its current horizontal offset.
         * Width is FOG_W (= 2×GAME_W) so the image is always wider than the
         * screen; only a GAME_W-wide interior strip is ever visible at once.
         * Height fills the full canvas. Only the image's visible rows are
         * drawn, where they land in that stretch (see sprite_draw_rows).
         */
        IntRect dst = {
            .x = (int)inst->x,
            .y = 0,
            .w = FOG_W,
            .h = GAME_H,
        };
        sprite_draw_rows(tex, fog->first_row[inst->tex_index],
                         fog->row_count[inst->tex_index], &dst, tint);
    }
}

/* ------------------------------------------------------------------ */

/*
 * fog_cleanup — give every fog image back to the asset cache.
 *
 * Must be called before the renderer is destroyed. Setting each pointer
 * to NULL after releasing makes a second cleanup safe, because releasing
 * NULL does nothing.
 */
void fog_cleanup(FogSystem *fog, AssetCache *cache)
{
    for (int i = 0; i < fog->tex_count; i++) {
        asset_cache_texture_release(cache, fog->textures[i]);
        fog->textures[i]  = NULL;
        fog->speeds[i]    = 1.0f;
        fog->first_row[i] = 0;
        fog->row_count[i] = 0;
    }
    for (int i = 0; i < FOG_MAX; i++) {
        fog->instances[i].active = 0;
    }
    fog->tex_count = 0;
}
