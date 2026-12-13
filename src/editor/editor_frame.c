/*
 * editor_frame.c — One input/update/render iteration of the editor.
 *
 * Widgets are immediate-mode: call them every frame after collecting input.
 * Document state and an unfinished field edit survive between these calls.
 */
#include "editor_frame.h"
#include "canvas.h"
#include "dialog_choice.h"
#include "editor_chrome.h"
#include "editor_events.h"
#include "editor_handles.h"   /* which resize handle the pointer is on */
#include "editor_recovery.h"
#include "editor_panels.h"
#include "editor_playtest.h"
#include "editor_validation.h"
#include "editor_session.h"
#include "editor_shortcuts.h"
#include "../levels/level_loader.h" /* level_validate_runtime */

/* How often unchanged asset files are checked for again (see above). */
#define EDITOR_VALIDATION_RECHECK_MS 1000u

void editor_update_cursor(EditorState *es)
{
    int blocked = es->playtest.running || es->shortcut_sheet_open || es->campaign != NULL;
    if (es->shortcut_sheet_open) ui_set_cursor(&es->ui, MOUSE_CURSOR_DEFAULT);
    /* Moving entities: the four-way arrows, whatever is under them. */
    if (es->drag.active && !blocked) ui_set_cursor(&es->ui, MOUSE_CURSOR_RESIZE_ALL);
    /* A resize handle, grabbed or under the pointer: arrows along the way
     * it moves (a rail's corner moves both ways). */
    if (!blocked) {
        float world_x, world_y;
        EditorHandleKind handle = EDITOR_HANDLE_NONE;
        canvas_screen_to_world(es, es->mouse.x, es->mouse.y, &world_x, &world_y);
        if (es->resize.active) handle = (EditorHandleKind)es->resize.handle;
        else if (canvas_contains(es->mouse.x, es->mouse.y))
            handle = editor_handle_at(es, world_x, world_y);
        if (handle == EDITOR_HANDLE_CORNER)
            ui_set_cursor(&es->ui, MOUSE_CURSOR_RESIZE_NWSE);
        else if (handle == EDITOR_HANDLE_HEIGHT)
            ui_set_cursor(&es->ui, MOUSE_CURSOR_RESIZE_NS);
        else if (handle != EDITOR_HANDLE_NONE)
            ui_set_cursor(&es->ui, MOUSE_CURSOR_RESIZE_EW);
    }
    /* Sliding the view, or ready to (Space over the canvas): the same. */
    if ((es->mouse.panning || (es->mouse.space_held && canvas_contains(es->mouse.x, es->mouse.y))) &&
        !blocked)
        ui_set_cursor(&es->ui, MOUSE_CURSOR_RESIZE_ALL);
    ui_apply_cursor(&es->ui);
}

void editor_run_frame(EditorState *es)
{
    uint32_t now = (uint32_t)clock_millis();
    editor_pace_frames(es);
    /* Clear one-shot flags before draining commands. Otherwise the previous
     * click or Return key would be applied again on the following frame. */
    ui_begin_frame(&es->ui);
    es->ui.time_ms = now;   /* tooltips time how long the pointer rests */
    input_collect();
    InputEvent event;
    int got_input = 0;
    while (input_poll(&event)) {
        editor_handle_event(es, &event);
        got_input = 1;
    }
    if (got_input) editor_note_input(es);
    /* A file dropped on the window arrives outside the event queue. */
    editor_handle_dropped_files(es);

    /* Hover uses the latest sampled pointer. Commands above carry their own
     * event-time coordinates, so a quick click is not moved by later motion. */
    Vector2 mouse = input_mouse();
    es->mouse.x = es->ui.mouse_x = (int)mouse.x;
    es->mouse.y = es->ui.mouse_y = (int)mouse.y;
    /* Held after this frame's events: a text field drags out a selection. */
    es->ui.mouse_down = es->mouse.down;
    if (es->playtest.running
#ifndef _WIN32
        || es->playtest.pid > 0
#endif
    )
        editor_check_play_status(es);

    /* Validate edits immediately, but recheck unchanged external asset files
     * only once per second. Save/playtest still validate synchronously. */
    uint64_t hash = editor_document_hash(&es->level);
    if (!es->validation_cache_valid || hash != es->validated_document_hash ||
        now - es->last_validation_ms >= EDITOR_VALIDATION_RECHECK_MS) {
        editor_validate_level_reusing(&es->level, &es->validation_report,
                                      EDITOR_VALIDATION_RECHECK_MS);
        es->validated_document_hash = hash;
        es->last_validation_ms = now;
        es->validation_cache_valid = 1;
        /* Keep the newest valid version for autosave to fall back on if
         * a later edit leaves the level invalid. */
        if (es->validation_report.error_count == 0 ||
            level_validate_runtime(&es->level, NULL, 0) == 0)
            editor_remember_valid_level(es);
    }
    editor_maybe_autosave(es);
    /* Zoom, screen_count edits, undo and level loads can all change how
     * much world there is to show; re-clamp before drawing every frame. */
    canvas_clamp_camera(es);
    /* BeginDrawing resets raylib's frame state; BeginTextureMode redirects
     * subsequent draw calls to our logical editor canvas. Draw panels after
     * the world canvas so they appear above it (the painter's algorithm). */
    BeginDrawing();
    BeginTextureMode(es->frame_target);
    es->drawing_target = &es->frame_target;   /* a prompt may leave and return */
    ClearBackground((Color){0x1a, 0x1a, 0x1a, 255});
    if (es->playtest.running)
        editor_render_play_overlay(es);
    else {
        es->frame_document_hash_valid = es->validation_cache_valid;
        canvas_render(es);
        es->frame_document_hash_valid = 0;
        editor_render_toolbar(es);
        editor_render_side_panels(es);
        editor_render_status_bar(es);
        /* An open dropdown list goes on top of every panel drawn above. */
        ui_draw_overlays(&es->ui);
        /* The F1 shortcut list covers even that. */
        editor_shortcut_sheet_render(es);
    }
    /* The widgets drawn above said which cursor they want; set it once. */
    editor_update_cursor(es);
    es->drawing_target = NULL;
    /* Ends texture mode, presents the scaled target, then calls EndDrawing.
     * EndDrawing polls the next frame's input and owns frame pacing; adding
     * another event poll or sleep here would perform that job twice. */
    display_present(es->frame_target);
    /* Keep this complete frame for a prompt to show behind it: the two
     * targets trade places, so the next frame draws into the other one. */
    dialog_choice_keep_frame(es);
    editor_run_pending_action(es);
}
