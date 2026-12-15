/*
 * texture.c — Owned texture handles: load an image file, release it.
 *
 * graphics.h declares these three functions. They live in their own file,
 * apart from the window code in graphics.c, so the session test can link a
 * build of this one file that counts loads (MANGO_TESTING).
 */
#include "graphics.h"
#include <rlgl.h>  /* rlgl after raylib.h, which defines its Matrix type */

#ifdef MANGO_TESTING
/* Test builds count image loads and live handles (see graphics.h). */
static int s_test_loads;
static int s_test_live;
int texture_test_loads(void) { return s_test_loads; }
int texture_test_live(void) { return s_test_live; }
#endif

Texture2D *texture_own(Texture2D value)
{
    Texture2D *texture = malloc(sizeof(*texture));
    if (!texture) {
        UnloadTexture(value);
        return NULL;
    }
    *texture = value;
    /* Nearest-neighbor sampling keeps pixel-art edges sharp when scaled. */
    SetTextureFilter(value, TEXTURE_FILTER_POINT);
    SetTextureWrap(value, TEXTURE_WRAP_CLAMP);
#ifdef MANGO_TESTING
    s_test_live++;
#endif
    return texture;
}

Texture2D *texture_load(const char *path)
{
    Texture2D value = LoadTexture(path);
    if (!IsTextureValid(value)) return NULL;
#ifdef MANGO_TESTING
    s_test_loads++;
#endif
    return texture_own(value);
}

void texture_unload(Texture2D *texture)
{
    if (!texture) return;
    /* A UI cache eviction can occur before EndDrawing flushes queued draws. */
    rlDrawRenderBatchActive();
    UnloadTexture(*texture);
    free(texture);
#ifdef MANGO_TESTING
    s_test_live--;
#endif
}

static int compute_image_metrics(Image image, ImageMetrics *out)
{
    if (image.width <= 0 || image.height <= 0) return 0;
    Color *loaded = (image.format == PIXELFORMAT_UNCOMPRESSED_R8G8B8A8 && image.data)
                        ? NULL : LoadImageColors(image);  /* RGBA8, whatever the file held */
    const Color *pixels = loaded ? loaded : (const Color *)image.data;
    if (!pixels) return 0;

    const int w = image.width;
    const int h = image.height;
    int min_r = h, max_r = -1;
    int min_c = w, max_c = -1;
    /* Any row at or above the last row containing alpha < 255 breaks full
     * bottom-edge opacity; everything strictly below it is solid alpha 255. */
    int last_non_opaque_row = -1;

    for (int y = 0; y < h; y++) {
        const Color *row = &pixels[y * w];
        for (int x = 0; x < w; x++) {
            unsigned char a = row[x].a;
            if (a > 0) {
                if (y < min_r) min_r = y;
                if (y > max_r) max_r = y;
                if (x < min_c) min_c = x;
                if (x > max_c) max_c = x;
            }
            if (a < 255) {
                last_non_opaque_row = y;
            }
        }
    }

    if (loaded) UnloadImageColors(loaded);

    out->opaque          = (last_non_opaque_row < 0);
    out->first_row       = (max_r < 0) ? 0 : min_r;
    out->row_count       = (max_r < 0) ? 0 : (max_r - min_r + 1);
    out->first_col       = (max_c < 0) ? 0 : min_c;
    out->col_count       = (max_c < 0) ? 0 : (max_c - min_c + 1);
    out->opaque_from_row = last_non_opaque_row + 1;
    return 1;
}

Texture2D *texture_load_with_metrics(const char *path, ImageMetrics *out, int *has_metrics)
{
    *has_metrics = 0;
    Image image = LoadImage(path);
    if (!IsImageValid(image)) return NULL;
    *has_metrics = compute_image_metrics(image, out);
    Texture2D value = LoadTextureFromImage(image);
    UnloadImage(image);
    if (!IsTextureValid(value)) return NULL;
#ifdef MANGO_TESTING
    s_test_loads++;
#endif
    return texture_own(value);
}

int image_file_metrics(const char *path, ImageMetrics *out)
{
    if (!path || !out) return 0;
    Image image = LoadImage(path);
    if (!IsImageValid(image)) return 0;
    int ok = compute_image_metrics(image, out);
    UnloadImage(image);
    return ok;
}

int image_file_is_opaque(const char *path)
{
    ImageMetrics metrics;
    return image_file_metrics(path, &metrics) ? metrics.opaque : 0;
}

int image_file_visible_rows(const char *path, int *first_row, int *row_count)
{
    ImageMetrics metrics;
    if (!image_file_metrics(path, &metrics)) return 0;
    /* Preserve empty-image (0, 0) semantics and keep caller defaults on error. */
    if (first_row) *first_row = metrics.first_row;
    if (row_count) *row_count = metrics.row_count;
    return 1;
}

/* The texture of the most recent sprite or text draw, and how many times
 * a draw has used another one since texture_take_switches last ran. */
static unsigned int s_last_texture_id;
static int s_texture_switches;

void texture_note_use(unsigned int texture_id)
{
    if (texture_id == s_last_texture_id) return;
    s_last_texture_id = texture_id;
    s_texture_switches++;
}

int texture_take_switches(void)
{
    int switches = s_texture_switches;
    s_texture_switches = 0;
    /* The next frame's first draw counts as a switch too: it starts a batch. */
    s_last_texture_id = 0;
    return switches;
}
