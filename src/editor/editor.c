/*
 * editor.c — Build and release the standalone editor's owned resources.
 *
 * The editor runs in a separate process with its own window. It opens no
 * audio device. editor_frame.c shows the input → update → draw frame order;
 * editor_events.c translates commands into document/history operations.
 */
#include "editor.h"
#include "editor_recovery.h"  /* editor_recovery_offer_count */
#include "dialog_choice.h"    /* dialog_choice_attach */
#include "editor_campaign.h"  /* editor_campaign_free */
#include "editor_frame.h"
#include "editor_files.h"
#include "editor_session.h"
#include "editor_textures.h"
#include "entity_meta.h"     /* editor_select_none */
#include <stdio.h>

int editor_init(EditorState *es, int hidden)
{
    /* Resizable, down to EDITOR_W x EDITOR_H. The layout does not reflow:
     * panels keep their 1280x720 positions and the whole canvas scales by
     * the largest whole number the window fits (2x from 2560x1440). */
    if (display_open(EDITOR_W, EDITOR_H, "Super Mango Editor", hidden, 1)) return -1;
    input_open(EDITOR_W, EDITOR_H);
    /* The window/context must exist before GPU resources are loaded. Draw
     * editor panels into this fixed-size target, then scale it for display. */
    es->frame_target = LoadRenderTexture(EDITOR_W, EDITOR_H);
    if (!IsRenderTextureValid(es->frame_target)) goto fail;
    SetTextureFilter(es->frame_target.texture, TEXTURE_FILTER_POINT);
    SetTextureWrap(es->frame_target.texture, TEXTURE_WRAP_CLAMP);
    /* Prompts show the last frame behind them (dialog_choice.c). */
    es->prompt_backdrop = LoadRenderTexture(EDITOR_W, EDITOR_H);
    if (!IsRenderTextureValid(es->prompt_backdrop)) goto fail;
    SetTextureFilter(es->prompt_backdrop.texture, TEXTURE_FILTER_POINT);
    SetTextureWrap(es->prompt_backdrop.texture, TEXTURE_WRAP_CLAMP);
    es->font = font_load();
    if (!es->font) goto fail;

    /* Camera coordinates describe the level, while toolbar/panel coordinates
     * describe the editor canvas. A -1 selection means no entity is selected. */
    es->camera.x = 0;
    es->camera.y = 0;
    es->camera.zoom = 2;
    es->tool = TOOL_SELECT;
    editor_select_none(es);
    es->palette_type = ENT_COIN;
    es->show_grid = es->panel_open = es->config_open = es->palette_open = 1;
    es->palette_view.shown_type = -1;   /* nothing shown while placing yet */
    es->undo = undo_create();
    if (!es->undo) goto fail;
    /* Widgets borrow the font and call back before a document command so an
     * unfinished field edit can be applied, discarded or left active. */
    ui_init(&es->ui, es->font);
    /* Tooltips stay inside the logical canvas, not the scaled window. */
    es->ui.view_w = EDITOR_W;
    es->ui.view_h = EDITOR_H;
    /* Yes/no prompts draw in this window, over this editor. */
    dialog_choice_attach(es);
    es->ui.before_command = editor_before_command;
    es->ui.before_command_context = es;
    if (!hidden) {
        /* Render smoke uses task-owned data and must not discover the user's
         * recent documents or recovery files just to exercise drawing. */
        (void)editor_init_persistence_paths(es);
        editor_load_recent_files(es);
        editor_load_settings(es);
    }
    editor_textures_load(es);
    editor_level_init_defaults(&es->level);
    /* Preview exactly what the empty document names: its floor tile, and
     * no sky or water because it has no background or foreground layers. */
    editor_sync_config_resources(es);
    editor_set_document_save_point(es);
    es->running = 1;
    es->last_autosave_ms = (uint32_t)clock_millis();
    es->last_input_ms = es->last_autosave_ms;
    editor_set_status(es, editor_recovery_offer_count(es) > 1 ? "Recovery copies found: Ctrl+R to choose" :
        editor_recovery_offer_count(es) == 1 ? "Recovery copy found: Ctrl+R to recover" : "Ready");
    return 0;
fail:
    /* The caller supplies a zero-initialized EditorState. Cleanup accepts
     * empty slots as well as resources acquired before the failing step. */
    fprintf(stderr, "Editor startup failed: required graphics/font/history resource unavailable\n");
    editor_cleanup(es);
    return -1;
}

void editor_loop(EditorState *es)
{
    while (es->running) editor_run_frame(es);
}

void editor_cleanup(EditorState *es)
{
    dialog_choice_attach(NULL);
    editor_campaign_free(es);
    /* Release cached labels and textures while their GPU context is alive.
     * UIState borrows the font; it must not be used after font_unload. */
    ui_cleanup(&es->ui);
    editor_textures_cleanup(es);
    font_unload(es->font);
    es->font = NULL;
    undo_destroy(es->undo);
    es->undo = NULL;
    if (IsRenderTextureValid(es->frame_target))
        UnloadRenderTexture(es->frame_target);
    es->frame_target = (RenderTexture2D){0};
    if (IsRenderTextureValid(es->prompt_backdrop))
        UnloadRenderTexture(es->prompt_backdrop);
    es->prompt_backdrop = (RenderTexture2D){0};
    /* Restore backend callbacks before destroying the window they belong to. */
    input_close();
    if (IsWindowReady()) CloseWindow();
}
