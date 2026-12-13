#include <stdio.h>

#include "check.h"
#include "core/entity_utils.h"

static int expect_int(const char *name, int actual, int expected)
{
    if (actual != expected) {
        fprintf(stderr, "entity_utils_test: %s got %d expected %d\n", name, actual, expected);
        return 1;
    }
    return 0;
}

static int expect_float(const char *name, float actual, float expected)
{
    float diff = actual - expected;
    if (diff < 0.0f) diff = -diff;
    if (diff > 0.001f) {
        fprintf(stderr, "entity_utils_test: %s got %.3f expected %.3f\n", name, actual, expected);
        return 1;
    }
    return 0;
}

static int advances_animation_and_preserves_leftover_time(void)
{
    int frame = 0;
    float timer = 0.0f;

    if (expect_int("first advance wrap", animate_frame_ms(&frame, &timer, 0.120f, 100, 3), 0) != 0)
        return 1;
    if (expect_int("first frame", frame, 1) != 0) return 1;
    if (expect_float("leftover ms", timer, 20.0f) != 0) return 1;

    if (expect_int("second advance wrap", animate_frame_ms(&frame, &timer, 0.100f, 100, 3), 0) != 0)
        return 1;
    if (expect_int("second frame", frame, 2) != 0) return 1;

    if (expect_int("third advance wrap", animate_frame_ms(&frame, &timer, 0.100f, 100, 3), 1) != 0)
        return 1;
    if (expect_int("wrapped frame", frame, 0) != 0) return 1;

    return 0;
}

/* 61 fixed 1/60 s steps are 1016.7 ms: ten 100 ms frames. Truncating each
 * step to 16 ms (976 ms total) would advance only nine, ~4% slow. */
static int fixed_steps_keep_fractional_milliseconds(void)
{
    int frame = 0;
    float timer = 0.0f;
    for (int step = 0; step < 61; step++)
        animate_frame_ms(&frame, &timer, 1.0f / 60.0f, 100, 1000);
    if (expect_int("advances after 61 steps", frame, 10) != 0) return 1;
    if (expect_float("carried remainder ms", timer, 16.667f) != 0) return 1;
    return 0;
}

static int reverses_patrol_at_boundaries(void)
{
    float x = 88.0f;
    float vx = 50.0f;

    patrol_update(&x, &vx, 16.0f, 20.0f, 100.0f, 0.25f);
    if (expect_float("right snap x", x, 84.0f) != 0) return 1;
    if (expect_float("right reverse vx", vx, -50.0f) != 0) return 1;

    x = 22.0f;
    vx = -50.0f;
    patrol_update(&x, &vx, 16.0f, 20.0f, 100.0f, 0.25f);
    if (expect_float("left snap x", x, 20.0f) != 0) return 1;
    if (expect_float("left reverse vx", vx, 50.0f) != 0) return 1;

    return 0;
}

static int reverses_at_floor_gaps(void)
{
    int gaps[] = {100};
    float x = 80.0f;
    float vx = 40.0f;

    patrol_gap_reverse(&x, &vx, 0.0f, 48.0f, gaps, 1, 32);
    if (expect_float("right gap snap x", x, 52.0f) != 0) return 1;
    if (expect_float("right gap reverse vx", vx, -40.0f) != 0) return 1;

    x = 120.0f;
    vx = -40.0f;
    patrol_gap_reverse(&x, &vx, 0.0f, 16.0f, gaps, 1, 32);
    if (expect_float("left gap snap x", x, 132.0f) != 0) return 1;
    if (expect_float("left gap reverse vx", vx, 40.0f) != 0) return 1;

    return 0;
}

/* A turn flips the direction only: the level's speed (here 130 px/s, not a
 * type's built-in speed) survives both kinds of turn. */
static int turns_keep_the_authored_speed(void)
{
    int gaps[] = {100};
    float x = 88.0f;
    float vx = 130.0f;

    patrol_update(&x, &vx, 16.0f, 20.0f, 100.0f, 0.25f);
    if (expect_float("patrol turn keeps speed", vx, -130.0f) != 0) return 1;
    patrol_update(&x, &vx, 16.0f, 20.0f, 100.0f, 1.0f);
    if (expect_float("second patrol turn keeps speed", vx, 130.0f) != 0) return 1;

    x = 80.0f;
    vx = 130.0f;
    patrol_gap_reverse(&x, &vx, 0.0f, 48.0f, gaps, 1, 32);
    if (expect_float("gap turn keeps speed", vx, -130.0f) != 0) return 1;

    return 0;
}

static int computes_sound_falloff(void)
{
    if (expect_int("near volume", sound_volume_for_distance(0.0f, 400.0f, 128), 128) != 0)
        return 1;
    if (expect_int("mid volume", sound_volume_for_distance(200.0f, 400.0f, 128), 64) != 0)
        return 1;
    if (expect_int("far volume", sound_volume_for_distance(400.0f, 400.0f, 128), 0) != 0)
        return 1;

    return 0;
}

/* A sound pans toward the side of the screen its source is drawn on,
 * never past SOUND_PAN_MAX; raylib 6 puts -1 on the left. */
static int pans_with_screen_position(void)
{
    if (expect_float("centre pan", sound_pan_for_screen_x(1200.0f, 1000, 400.0f), 0.0f) != 0) return 1;
    if (expect_float("left edge pan", sound_pan_for_screen_x(1000.0f, 1000, 400.0f), -SOUND_PAN_MAX) != 0) return 1;
    if (expect_float("right edge pan", sound_pan_for_screen_x(1400.0f, 1000, 400.0f), SOUND_PAN_MAX) != 0) return 1;
    if (expect_float("quarter pan", sound_pan_for_screen_x(1100.0f, 1000, 400.0f), -SOUND_PAN_MAX / 2.0f) != 0) return 1;
    if (expect_float("off-screen left clamps", sound_pan_for_screen_x(900.0f, 1000, 400.0f), -SOUND_PAN_MAX) != 0) return 1;
    if (expect_float("off-screen right clamps", sound_pan_for_screen_x(1500.0f, 1000, 400.0f), SOUND_PAN_MAX) != 0) return 1;
    return 0;
}

int main(int argc, char **argv)
{
    static const TestCase cases[] = {
        TEST_CASE(advances_animation_and_preserves_leftover_time),
        TEST_CASE(pans_with_screen_position),
        TEST_CASE(fixed_steps_keep_fractional_milliseconds),
        TEST_CASE(reverses_patrol_at_boundaries),
        TEST_CASE(reverses_at_floor_gaps),
        TEST_CASE(turns_keep_the_authored_speed),
        TEST_CASE(computes_sound_falloff),
    };
    return test_run_cases("entity_utils", cases, sizeof(cases) / sizeof(cases[0]),
                          (TestHooks){0}, argc, argv);
}
