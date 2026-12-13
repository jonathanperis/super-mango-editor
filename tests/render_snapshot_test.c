/*
 * render_snapshot_test.c — The game's pixels, frame by frame.
 *
 * render/ is almost entirely executed by the other mechanics cases, but
 * executing a draw call says nothing about what it drew: a sprite drawn at
 * the wrong place, in the wrong colour or behind the wrong layer passes
 * them all. These cases draw a fixed scene and compare the frame with a
 * recorded snapshot (see render_snapshot.h): the HUD on its own, and one
 * whole level frame after a scripted run.
 *
 * Linked into gameplay-mechanics-test, which owns the window.
 */
#include <stdlib.h>
#include <string.h>

#include "game.h"
#include "core/game_overlay.h"   /* GAME_PAUSE_REASON_PLAYER */
#include "core/game_update.h"
#include "player/player.h"       /* PLAYER_INPUT_* */
#include "render/game_render.h"
#include "screens/hud.h"
#include "gameplay_mechanics_test.h"
#include "render_snapshot.h"
#include "check.h"

#include <rlgl.h>  /* rlDrawRenderBatchActive (after raylib.h) */

#define SNAPSHOT_LEVEL "tests/fixtures/runtime/hazards.toml"
#define SANDBOX_SNAPSHOT_LEVEL "tests/fixtures/determinism/sandbox.toml"

static int check_rendered_snapshot(GameState *gs, const char *name)
{
    int failed = 0;
    Image frame = {0};

    CHECK(game_render_frame(gs, (int)gs->world.camera.x, 0.0f) == 1);
#ifdef MANGO_MEMORY_TESTS
    frame = snapshot_grab_screen();
#endif
    CHECK(snapshot_check(name, frame) == 0);
done:
    UnloadImage(frame);
    return failed;
}

/*
 * The HUD with every part showing: two of three hearts, a few lives, a
 * five-digit score and a checkpoint label still on screen. Drawn alone on
 * a plain background, so a change here is the HUD's and nothing else's.
 */
int hud_frame_matches_its_snapshot(void)
{
    int failed = 0;
    GameState gs;
    Image frame = {0};

    CHECK(mechanics_open_level(&gs, SNAPSHOT_LEVEL, 0) == 0);
#ifdef MANGO_MEMORY_TESTS
    BeginDrawing();
    ClearBackground((Color){40, 60, 90, 255});
    hud_render(&gs.screen.hud, 2, 4, 12345, 1, 1, 5000u, 1000u);
    rlDrawRenderBatchActive();
    frame = snapshot_grab_screen();
    EndDrawing();
#endif
    CHECK(snapshot_check("hud", frame) == 0);
done:
    UnloadImage(frame);
    game_cleanup(&gs);
    return failed;
}

/*
 * A whole level frame: the hazards fixture after the player has run right
 * for a second and jumped, so the parallax, tiles, hazards mid-animation,
 * the player sprite and the HUD are all in it. Rendered and presented via
 * game_render_frame -> display_present().
 */
int level_frame_matches_its_snapshot(void)
{
    int failed = 0;
    GameState gs;

    CHECK(mechanics_open_level(&gs, SNAPSHOT_LEVEL, 0) == 0);
    mechanics_step(&gs, PLAYER_INPUT_RIGHT, 60);
    mechanics_step(&gs, PLAYER_INPUT_RIGHT | PLAYER_INPUT_JUMP, 12);
    CHECK(check_rendered_snapshot(&gs, "level_hazards") == 0);
    if (getenv("MANGO_SNAPSHOT_UPDATE")) {
        CHECK(fog_and_water_frame_matches_its_snapshot() == 0);
        CHECK(bridge_and_climb_frame_matches_its_snapshot() == 0);
        CHECK(overlay_frame_matches_its_snapshot() == 0);
    }
done:
    game_cleanup(&gs);
    return failed;
}

/* Fog overlay + scrolling water strip over the sandbox level. */
int fog_and_water_frame_matches_its_snapshot(void)
{
    int failed = 0;
    GameState gs;

    CHECK(mechanics_open_level(&gs, SANDBOX_SNAPSHOT_LEVEL, 0) == 0);
    mechanics_step(&gs, PLAYER_INPUT_RIGHT, 90);
    CHECK(check_rendered_snapshot(&gs, "level_fog_water") == 0);
done:
    game_cleanup(&gs);
    return failed;
}

/* Crumbling bridge and climbing sprite in frame together. */
int bridge_and_climb_frame_matches_its_snapshot(void)
{
    int failed = 0;
    GameState gs;

    CHECK(mechanics_open_level(&gs, SANDBOX_SNAPSHOT_LEVEL, 0) == 0);
    /* Position the player on the sandbox's x=1308 vine and nearby x=1350 bridge. */
    gs.world.player.x = 1350.0f;
    gs.world.player.y = 172.0f - (float)gs.world.player.h + PLAYER_FLOOR_SINK;
    gs.world.player.vy = 10.0f;
    gs.world.camera.x = 1200.0f;
    mechanics_step(&gs, PLAYER_INPUT_LEFT, 40);
    mechanics_step(&gs, PLAYER_INPUT_UP, 10);
    CHECK(check_rendered_snapshot(&gs, "level_bridge_climb") == 0);
done:
    game_cleanup(&gs);
    return failed;
}

/* Pause overlay drawn over the rendered hazards frame. */
int overlay_frame_matches_its_snapshot(void)
{
    int failed = 0;
    GameState gs;

    CHECK(mechanics_open_level(&gs, SNAPSHOT_LEVEL, 0) == 0);
    gs.screen.paused = 1;
    gs.screen.pause_reasons = GAME_PAUSE_REASON_PLAYER;
    CHECK(check_rendered_snapshot(&gs, "overlay_pause") == 0);
done:
    game_cleanup(&gs);
    return failed;
}
