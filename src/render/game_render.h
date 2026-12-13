/*
 * game_render.h — Rendering system public interface.
 *
 * Handles all game rendering including the 33 render layers,
 * parallax backgrounds, entities, player, effects, HUD, and overlays.
 */
#pragma once

#include "../game_fwd.h"  /* GameState, used by pointer only */

/* ------------------------------------------------------------------ */
/* Main render function                                               */
/* ------------------------------------------------------------------ */

/*
 * game_render_frame — Draw every layer for one frame.
 *
 * Called from game_loop_frame after the update phase (or alone on frames
 * that take zero simulation steps) so the last frame stays visible.
 * cam_x is the integer camera offset (world → screen conversion).
 */
/* Returns 1 only after the frame was presented successfully. */
int game_render_frame(GameState *gs, int cam_x, float dt);

/* ------------------------------------------------------------------ */
/* Overlay rendering                                                  */
/* ------------------------------------------------------------------ */

/*
 * render_pause_overlay — Draw the gameplay pause screen.
 *
 * Shows a semi-transparent overlay on top of the last rendered gameplay frame
 * with resume controls.
 */
void render_pause_overlay(GameState *gs);

/*
 * render_game_over_overlay — Draw the game-over restart screen.
 *
 * Shows the final score and waits for player confirmation before restarting.
 */
void render_game_over_overlay(GameState *gs);

/*
 * render_level_complete_overlay — Draw the level complete screen.
 *
 * Shows semi-transparent black overlay with "Level Complete!" title,
 * final score, and exit hint. Called from game_render_frame when
 * gs->screen.completion.complete is true.
 */
void render_level_complete_overlay(GameState *gs);
