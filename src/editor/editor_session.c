/*
 * editor_session.c — Editor session state helpers.
 */

#include "editor_session.h"

#include "editor_clipboard.h"  /* editor_clipboard_forget_rails */
#include "file_dialog.h"
#include <stdarg.h>       /* va_list */
#include <stdio.h>        /* fprintf, snprintf, stderr, vsnprintf */
#include <string.h>       /* memset, strncpy */

#include "editor_validation.h" /* editor_validate_level */
#include "editor_campaign.h"   /* editor_campaign_finish_name */
#include "editor_files.h"      /* editor_path_for_display */
#include "editor_recovery.h"   /* recovery retirement */
#include "editor_undo_apply.h" /* staged property/config command capture */
#include "undo.h"              /* undo_clear */
#include "entity_meta.h"       /* editor_select_none */
#include "properties.h"        /* a shared field of a several-entity panel */

static int editor_test_finish_choice = -1;
static int editor_test_discard_choice = -1;
static int editor_test_overwrite_choice = -1;
static EditorExternalChoice editor_test_external_choice = (EditorExternalChoice)-1;
static int editor_test_skip_step_choice = -1;

#ifdef MANGO_TESTING
void editor_test_set_finish_field_choice(int button_id)
{
    editor_test_finish_choice = button_id;
}

void editor_test_set_discard_choice(int button_id)
{
    editor_test_discard_choice = button_id;
}

void editor_test_set_overwrite_choice(int button_id)
{
    editor_test_overwrite_choice = button_id;
}

void editor_test_set_external_choice(EditorExternalChoice choice)
{
    editor_test_external_choice = choice;
}

void editor_test_set_skip_step_choice(int button_id)
{
    editor_test_skip_step_choice = button_id;
}
#endif /* MANGO_TESTING */

void editor_set_status(EditorState *es, const char *fmt, ...)
{
    va_list ap;

    if (!es || !fmt) return;
    va_start(ap, fmt);
    vsnprintf(es->status_message, sizeof(es->status_message), fmt, ap);
    va_end(ap);
    /* Background work (autosave) checks this so it does not replace a
     * message the designer has probably not read yet. */
    es->status_set_ms = (uint32_t)clock_millis();
}

static void editor_hash_bytes(uint64_t *hash, const void *data, size_t size)
{
    const unsigned char *bytes = (const unsigned char *)data;

    for (size_t i = 0; i < size; i++) {
        *hash ^= bytes[i];
        *hash *= UINT64_C(1099511628211);
    }
}

static void editor_hash_string(uint64_t *hash, const char *value)
{
    size_t length = value ? strlen(value) : 0;

    editor_hash_bytes(hash, &length, sizeof(length));
    editor_hash_bytes(hash, value, length);
}

static void editor_hash_layers(uint64_t *hash, const LevelLayer *layers,
                               int count, int maximum)
{
    if (count < 0) count = 0;
    if (count > maximum) count = maximum;
    editor_hash_bytes(hash, &count, sizeof(count));
    for (int i = 0; i < count; i++) {
        editor_hash_string(hash, layers[i].path);
        editor_hash_bytes(hash, &layers[i].speed, sizeof(layers[i].speed));
    }
}

#define EDITOR_HASH_SCALAR(hash, value) \
    editor_hash_bytes((hash), &(value), sizeof(value))

#define EDITOR_HASH_ARRAY(hash, level, array, count, maximum) do { \
    int editor_hash_count = (level)->count; \
    if (editor_hash_count < 0) editor_hash_count = 0; \
    if (editor_hash_count > (maximum)) editor_hash_count = (maximum); \
    editor_hash_bytes((hash), &editor_hash_count, sizeof(editor_hash_count)); \
    for (int editor_hash_i = 0; editor_hash_i < editor_hash_count; editor_hash_i++) \
        editor_hash_bytes((hash), &(level)->array[editor_hash_i], \
                          sizeof((level)->array[editor_hash_i])); \
} while (0)

uint64_t editor_document_hash(const LevelDef *level)
{
    uint64_t hash = UINT64_C(14695981039346656037);

    if (!level) return hash;

    editor_hash_string(&hash, level->name);
    editor_hash_string(&hash, level->description);
    editor_hash_string(&hash, level->generated_by);
    EDITOR_HASH_SCALAR(&hash, level->screen_count);
    EDITOR_HASH_ARRAY(&hash, level, floor_gaps, floor_gap_count, MAX_FLOOR_GAPS);
    EDITOR_HASH_ARRAY(&hash, level, checkpoints, checkpoint_count, MAX_CHECKPOINTS);
    EDITOR_HASH_ARRAY(&hash, level, rails, rail_count, MAX_RAILS);
    {
        int n = level->platform_count;
        if (n < 0) n = 0;
        if (n > MAX_PLATFORMS) n = MAX_PLATFORMS;
        editor_hash_bytes(&hash, &n, sizeof(n));
        for (int i = 0; i < n; i++) {
            EDITOR_HASH_SCALAR(&hash, level->platforms[i].x);
            EDITOR_HASH_SCALAR(&hash, level->platforms[i].tile_height);
            EDITOR_HASH_SCALAR(&hash, level->platforms[i].tile_width);
            editor_hash_string(&hash, level->platforms[i].tile_path);
        }
    }
    EDITOR_HASH_ARRAY(&hash, level, coins, coin_count, MAX_COINS);
    EDITOR_HASH_ARRAY(&hash, level, star_yellows, star_yellow_count, MAX_STAR_YELLOWS);
    EDITOR_HASH_ARRAY(&hash, level, star_greens, star_green_count, MAX_STAR_GREENS);
    EDITOR_HASH_ARRAY(&hash, level, star_reds, star_red_count, MAX_STAR_REDS);
    editor_hash_bytes(&hash, &level->last_star, sizeof(level->last_star));
    editor_hash_string(&hash, level->next_phase);
    EDITOR_HASH_ARRAY(&hash, level, spiders, spider_count, MAX_SPIDERS);
    EDITOR_HASH_ARRAY(&hash, level, jumping_spiders, jumping_spider_count,
                      MAX_JUMPING_SPIDERS);
    EDITOR_HASH_ARRAY(&hash, level, birds, bird_count, MAX_BIRDS);
    EDITOR_HASH_ARRAY(&hash, level, faster_birds, faster_bird_count, MAX_FASTER_BIRDS);
    EDITOR_HASH_ARRAY(&hash, level, fish, fish_count, MAX_FISH);
    EDITOR_HASH_ARRAY(&hash, level, faster_fish, faster_fish_count, MAX_FASTER_FISH);
    EDITOR_HASH_ARRAY(&hash, level, axe_traps, axe_trap_count, MAX_AXE_TRAPS);
    EDITOR_HASH_ARRAY(&hash, level, circular_saws, circular_saw_count, MAX_CIRCULAR_SAWS);
    EDITOR_HASH_ARRAY(&hash, level, spike_rows, spike_row_count, MAX_SPIKE_ROWS);
    EDITOR_HASH_ARRAY(&hash, level, spike_platforms, spike_platform_count,
                      MAX_SPIKE_PLATFORMS);
    EDITOR_HASH_ARRAY(&hash, level, spike_blocks, spike_block_count, MAX_SPIKE_BLOCKS);
    EDITOR_HASH_ARRAY(&hash, level, blue_flames, blue_flame_count, MAX_BLUE_FLAMES);
    EDITOR_HASH_ARRAY(&hash, level, fire_flames, fire_flame_count, MAX_FIRE_FLAMES);
    EDITOR_HASH_ARRAY(&hash, level, float_platforms, float_platform_count,
                      MAX_FLOAT_PLATFORMS);
    EDITOR_HASH_ARRAY(&hash, level, bridges, bridge_count, MAX_BRIDGES);
    EDITOR_HASH_ARRAY(&hash, level, bouncepads_small, bouncepad_small_count,
                      MAX_BOUNCEPADS_SMALL);
    EDITOR_HASH_ARRAY(&hash, level, bouncepads_medium, bouncepad_medium_count,
                      MAX_BOUNCEPADS_MEDIUM);
    EDITOR_HASH_ARRAY(&hash, level, bouncepads_high, bouncepad_high_count,
                      MAX_BOUNCEPADS_HIGH);
    EDITOR_HASH_ARRAY(&hash, level, vines, vine_count, MAX_VINES);
    EDITOR_HASH_ARRAY(&hash, level, ladders, ladder_count, MAX_LADDERS);
    EDITOR_HASH_ARRAY(&hash, level, ropes, rope_count, MAX_ROPES);

    editor_hash_layers(&hash, level->background_layers,
                       level->background_layer_count, MAX_BACKGROUND_LAYERS);
    editor_hash_layers(&hash, level->foreground_layers,
                       level->foreground_layer_count, MAX_BACKGROUND_LAYERS);
    editor_hash_layers(&hash, level->fog_layers,
                       level->fog_layer_count, MAX_FOG_TEXTURES);
    EDITOR_HASH_SCALAR(&hash, level->player_start_x);
    EDITOR_HASH_SCALAR(&hash, level->player_start_y);
    editor_hash_string(&hash, level->music_path);
    EDITOR_HASH_SCALAR(&hash, level->music_volume);
    editor_hash_string(&hash, level->floor_tile_path);
    EDITOR_HASH_SCALAR(&hash, level->initial_hearts);
    EDITOR_HASH_SCALAR(&hash, level->initial_lives);
    EDITOR_HASH_SCALAR(&hash, level->score_per_life);
    EDITOR_HASH_SCALAR(&hash, level->coin_score);
    editor_hash_bytes(&hash, &level->physics, sizeof(level->physics));
    return hash;
}

#undef EDITOR_HASH_ARRAY
#undef EDITOR_HASH_SCALAR

void editor_set_document_save_point(EditorState *es)
{
    if (!es) return;
    es->saved_document_hash = editor_document_hash(&es->level);
    es->saved_document_hash_valid = 1;
    es->modified = 0;
    editor_update_window_title(es);
}

void editor_set_recovered_dirty(EditorState *es)
{
    if (!es) return;
    es->saved_document_hash = ~editor_document_hash(&es->level);
    es->saved_document_hash_valid = 1;
    es->modified = 1;
    editor_update_window_title(es);
}

void editor_refresh_dirty(EditorState *es)
{
    if (!es) return;
    if (es->saved_document_hash_valid) {
        es->modified = editor_document_hash(&es->level) !=
                       es->saved_document_hash;
    } else {
        es->modified = 1;
    }
    editor_update_window_title(es);
}

/*
 * editor_restore_change_tracking — Re-arm the change tracking a panel had
 * set up before editor_finish_field_edit borrowed it.
 *
 * Panels arm tracking while they draw their widgets.  When a button or
 * dropdown in that panel asks to finish a field edit first, the field's
 * commit uses (and ends) that tracking.  Re-arming it afterwards, with no
 * snapshot pending, lets the command that asked (a layer "+ Add", say) take
 * its own before-snapshot and become its own undo step.
 */
static void editor_restore_change_tracking(EditorState *es, int kind,
                                           UIBeforeChangeFn before_change,
                                           void *context)
{
    editor_end_change_tracking(es);
    if (kind == 0) return;
    editor_begin_change_tracking(es, kind);
    es->ui.before_change = before_change;
    es->ui.before_change_context = context;
}

/*
 * editor_finish_field_edit — Settle the active text field before a command.
 *
 * Every command that changes the document or the view (a click elsewhere,
 * a shortcut, Save, Undo...) calls this first, so a half-typed value never
 * sits next to a document that moved on.  A value that parses is simply
 * applied, as leaving a field does in most programs: it becomes its own
 * undo step, clamped to the field's limits.  Only a value that cannot be
 * stored ("12a", "-") asks what to do: keep editing (the command waits)
 * or discard the typed text.
 *
 * Returns 1 when the command may go ahead, 0 when it must wait.
 */
int editor_finish_field_edit(EditorState *es)
{
    const char *buttons[] = {"Keep Editing", "Discard"};
    int button_id = 0;
    int test_choice;
    int result;
    int kind;
    int shared;
    int outer_kind;
    UIBeforeChangeFn outer_before_change;
    void *outer_context;

    if (!es || es->ui.active_id == 0) return 1;

    /* A test answer is used up by this call whether or not it is needed,
     * so it can never linger and answer a later, unrelated prompt. */
    test_choice = editor_test_finish_choice;
    editor_test_finish_choice = -1;

    /* A name typed in the Campaign view is that view's edit: it becomes a
     * step in the view's own history, and the level's undo stack below
     * never hears of it. */
    if (editor_campaign_finish_name(es)) return 1;

    /* Apply the typed value under its own change tracking, then put back
     * whatever tracking the panel that asked had armed (see
     * editor_restore_change_tracking). */
    outer_kind = es->change_tracking_kind;
    outer_before_change = es->ui.before_change;
    outer_context = es->ui.before_change_context;
    kind = es->ui.active_id >= WIDGET_LEVEL_FIRST ? EDITOR_CHANGE_CONFIG
                                    : EDITOR_CHANGE_ENTITY;
    /* A field shared by several selected entities gives its value to all
     * of them, however it is left (properties.h); ask before the edit
     * ends, while the field is still the active one. */
    shared = properties_shared_field_active(es);
    editor_begin_change_tracking(es, kind);
    es->ui.before_change = editor_before_change;
    es->ui.before_change_context = es;
    result = ui_apply_active_edit(&es->ui);
    if (result == 2) {
        if (shared) properties_apply_shared_field(es);
        else        editor_commit_change(es);
    }
    if (result != 0) es->shared_field_id = 0;
    editor_restore_change_tracking(es, outer_kind, outer_before_change,
                                   outer_context);
    /* The field may have limited what was typed: say so (the command's
     * own status, set after this returns, may then replace it). */
    if (result != 0 && es->ui.edit_note[0] != '\0') {
        editor_set_status(es, "%s", es->ui.edit_note);
        es->ui.edit_note[0] = '\0';
    }
    if (result != 0) return 1;

    /* The value cannot be stored: ask.  The field is still active.  A
     * field with its own rule (a speed that must not be 0) left a note
     * saying which; the question repeats it. */
    char question[256];
    snprintf(question, sizeof(question),
             "The field holds a value that cannot be stored%s%s. "
             "Keep editing it, or discard what you typed?",
             es->ui.edit_note[0] ? ": " : "", es->ui.edit_note);
    es->ui.edit_note[0] = '\0';
    if (test_choice >= 0) {
        /* Test seam: 2 means Discard (the old dialog's button number);
         * anything else keeps editing. */
        button_id = test_choice == 2 ? 1 : 0;
    } else if (dialog_choice("Invalid Field Value", question,
                             buttons, 2, 0, 0, &button_id) != 0) {
        editor_set_status(es, "Command blocked: field edit confirmation failed");
        return 0;
    }
    if (button_id == 1) {
        ui_cancel_active_edit(&es->ui);
        editor_set_status(es, "Discarded the invalid field value");
        return 1;
    }
    editor_set_status(es, "Command blocked: invalid field value");
    return 0;
}

int editor_before_command(void *context)
{
    return editor_finish_field_edit((EditorState *)context);
}

void editor_level_init_defaults(LevelDef *level)
{
    if (!level) return;

    level_def_init_defaults(level);
    strncpy(level->name, "Untitled", sizeof(level->name) - 1);
    level->screen_count = LEVEL_DEFAULT_SCREEN_COUNT;
    level->player_start_x = 48.0f;
    level->player_start_y = 205.0f;
    strncpy(level->floor_tile_path, "assets/sprites/levels/grass_tileset.png",
            sizeof(level->floor_tile_path) - 1);
}

void editor_update_window_title(EditorState *es)
{
    char title[300];

    if (!es || !IsWindowReady()) return;

    if (es->file_path[0] != '\0') {
        /* 256 + the 21-byte prefix + " *" still fits title[300]. */
        char shown_path[256];
        editor_path_for_display(es->file_path, shown_path, sizeof(shown_path));
        snprintf(title, sizeof(title), "Super Mango Editor - %s%s",
                 shown_path, es->modified ? " *" : "");
    } else {
        snprintf(title, sizeof(title), "Super Mango Editor%s",
                 es->modified ? " *" : "");
    }
    SetWindowTitle(title);
}

void editor_clear_interaction_state(EditorState *es)
{
    if (!es) return;
    es->drag.active = 0;
    es->drag.moved = 0;
    es->drag.count = 0;
    es->resize.active = 0;
    es->paint.active = 0;
    es->paint.grouped = 0;
    es->paint.count = 0;
    es->box.active = 0;
    es->last_click_valid = 0;
}

void editor_reset_new_level(EditorState *es)
{
    if (!es || !editor_finish_field_edit(es)) return;
    editor_retire_current_recovery(es);
    editor_level_init_defaults(&es->level);
    es->load_report.count = 0;   /* a fresh document; an old Open no longer matters */
    es->load_report.total = 0;
    es->file_path[0] = '\0';
    es->file_target[0] = '\0';
    memset(&es->source_fingerprint, 0, sizeof(es->source_fingerprint));
    es->source_state = EDITOR_SOURCE_UNKNOWN;
    es->recovery_original_path[0] = '\0';
    (void)editor_set_recovery_document(es, NULL);
    undo_clear(es->undo);
    editor_clear_interaction_state(es);
    editor_set_document_save_point(es);
    editor_select_none(es);
    /* A copied rail rider can no longer name a rail in this document. */
    editor_clipboard_forget_rails(es);
    /* The canvas previews (sky, floor, water) follow the document; without
     * this the new level would keep showing the previous level's art. */
    editor_sync_config_resources(es);
    editor_set_status(es, "New level");
    editor_update_window_title(es);
}

int editor_can_persist(EditorState *es, const char *action)
{
    if (!es) return 0;
    editor_validate_level(&es->level, &es->validation_report);
    if (es->validation_report.error_count > 0) {
        const char *msg = es->validation_report.message_count > 0
                        ? es->validation_report.messages[0]
                        : "validation failed";
        editor_set_status(es, "%s blocked: %s", action, msg);
        fprintf(stderr, "%s blocked: %s\n", action, msg);
        return 0;
    }
    return 1;
}

int editor_confirm_discard_changes(EditorState *es, const char *action)
{
    const char *buttons[] = {"Cancel", "Discard", "Save"};
    char message[256];
    int button_id = 0;

    if (!es || !editor_finish_field_edit(es)) return 0;
    if (!es->modified) return 1;

    snprintf(message, sizeof(message),
             "Unsaved changes will be lost. Discard changes and %s?", action);

    if (editor_test_discard_choice >= 0) {
        button_id = editor_test_discard_choice;
        editor_test_discard_choice = -1;
    } else if (dialog_choice("Unsaved Changes", message, buttons, 3, 2, 0, &button_id) != 0) {
        editor_set_status(es, "%s cancelled: confirmation failed", action);
        return 0;
    }

    if (button_id == 1) return 1;
    if (button_id == 2) {
        /* Destructive action proceeds only after a successful save. */
        return editor_save_current_level(es) == 0;
    }

    editor_set_status(es, "%s cancelled", action);
    return 0;
}

int editor_confirm_overwrite(EditorState *es, const char *path)
{
    const char *buttons[] = {"Cancel", "Replace"};
    char shown[96];
    char message[320];
    int button_id = 0;

    if (!es || !path) return 0;

    if (editor_test_overwrite_choice >= 0) {
        int result = editor_test_overwrite_choice;
        editor_test_overwrite_choice = -1;
        return result != 0;
    }

    editor_path_for_display(path, shown, sizeof(shown));
    snprintf(message, sizeof(message), "Replace existing file?\n%s", shown);
    if (dialog_choice("Replace Existing File?", message, buttons, 2, 1, 0, &button_id) != 0) {
        editor_set_status(es, "Save failed: confirmation failed");
        return 0;
    }

    return button_id == 1;
}

int editor_confirm_skip_undo_step(EditorState *es, const char *path)
{
    /* In EditorSkipStepChoice order.  Three buttons, because the dialog's
     * default (what Enter chooses) must not be its cancel button, and it
     * must not be the one button that loses something either. */
    const char *buttons[] = {"Cancel", "Keep the step", "Skip this step"};
    /* The words below are under 320 bytes; the rest is room for the path.
     * They are kept short: the Windows dialog shows about seven lines. */
    char message[CAMPAIGN_LEVEL_PATH_SIZE + 320];
    int button_id = EDITOR_SKIP_STEP_CANCEL;

    if (!es || !path) return 0;

    if (editor_test_skip_step_choice >= 0) {
        int result = editor_test_skip_step_choice;
        editor_test_skip_step_choice = -1;
        return result == EDITOR_SKIP_STEP_SKIP;
    }

    snprintf(message, sizeof(message),
             "%s no longer loads, so Undo cannot put it back in the campaign.\n\n"
             "Skip this step? The level stays out of the campaign; unsaved changes to "
             "its row, and earlier edits of that row alone, are forgotten. Undo then "
             "goes on to the edits made before it.", path);
    /* Enter keeps the step, and so do Cancel, closing the dialog and a
     * dialog that cannot be shown: only the Skip button itself drops it. */
    if (dialog_choice("Skip This Undo Step?", message, buttons, 3, EDITOR_SKIP_STEP_KEEP,
                      EDITOR_SKIP_STEP_CANCEL, &button_id) != 0) {
        editor_set_status(es, "Undo step kept: confirmation failed");
        return 0;
    }
    return button_id == EDITOR_SKIP_STEP_SKIP;
}

EditorExternalChoice editor_confirm_external_change(EditorState *es)
{
    const char *buttons[] = {"Cancel", "Replace", "Save As"};
    int button_id = 0;

    if (!es) return EDITOR_EXTERNAL_CANCEL;
    /* -1 is the "no scripted answer" sentinel, outside the enum on purpose. */
    if (editor_test_external_choice != (EditorExternalChoice)-1) { /* NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) */
        EditorExternalChoice result = editor_test_external_choice;
        editor_test_external_choice = (EditorExternalChoice)-1; /* NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) */
        return result;
    }
    if (dialog_choice("File Changed Externally", "The source file changed on disk. Replace it, save as another file, or cancel.",
                      buttons, 3, 2, 0, &button_id) != 0) {
        editor_set_status(es, "Save cancelled: external change confirmation failed");
        return EDITOR_EXTERNAL_CANCEL;
    }
    if (button_id == 1) return EDITOR_EXTERNAL_REPLACE;
    if (button_id == 2) return EDITOR_EXTERNAL_SAVE_AS;
    editor_set_status(es, "Save cancelled: file changed externally");
    return EDITOR_EXTERNAL_CANCEL;
}

EditorExternalChoice editor_confirm_recovered_save(EditorState *es)
{
    const char *buttons[] = {"Cancel", "Replace", "Save As"};
    char message[EDITOR_PATH_MAX + 160];
    char shown[96];
    int button_id = 0;

    if (!es) return EDITOR_EXTERNAL_CANCEL;
    /* The same scripted answer as the external-change prompt: a test (or
     * a caller) that says Replace means Replace for either question. */
    if (editor_test_external_choice != (EditorExternalChoice)-1) { /* NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) */
        EditorExternalChoice result = editor_test_external_choice;
        editor_test_external_choice = (EditorExternalChoice)-1; /* NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) */
        return result;
    }
    editor_path_for_display(es->file_path, shown, sizeof(shown));
    snprintf(message, sizeof(message),
             "This is a recovered copy of %s.\n\n"
             "Replace that file with the recovered copy, save the copy as another "
             "file, or cancel.", shown);
    /* Save As is the default: it never overwrites the original. */
    if (dialog_choice("Save Recovered Copy", message, buttons, 3, 2, 0, &button_id) != 0) {
        editor_set_status(es, "Save cancelled: confirmation failed");
        return EDITOR_EXTERNAL_CANCEL;
    }
    if (button_id == 1) return EDITOR_EXTERNAL_REPLACE;
    if (button_id == 2) return EDITOR_EXTERNAL_SAVE_AS;
    editor_set_status(es, "Save cancelled: recovered copy not saved");
    return EDITOR_EXTERNAL_CANCEL;
}

int editor_frame_rate_for(int hidden, int focused, int idle)
{
    if (hidden) return 0;
    if (!focused) return EDITOR_FPS_UNFOCUSED;
    return idle ? EDITOR_FPS_IDLE : EDITOR_FPS_FOCUSED;
}

void editor_note_input(EditorState *es)
{
    if (!es) return;
    es->last_input_ms = (uint32_t)clock_millis();
}

void editor_pace_frames(EditorState *es)
{
    if (!es) return;
#ifdef MANGO_RAYLIB_MEMORY
    /* The Memory backend's window never gains or loses focus for real. */
    (void)es;
#else
    /* An editor in the background redraws an unchanging frame 60 times a
     * second for nothing; 10 keeps hover and timers alive at a sixth of
     * the work. Not EnableEventWaiting: that would stop the frames that
     * autosave, tooltips and the playtest status check depend on. Those
     * timers read clock_millis, so they keep their time at any rate. */
    /* Nothing in the editor animates but the caret's half-second blink, so
     * a focused editor nobody touches for EDITOR_IDLE_MS redraws at half
     * rate. The first input after that waits at most one 33 ms frame, then
     * the rate is back to full. A held button is never idle: a drag may
     * rest without the pointer moving. */
    if (!IsWindowReady()) return;
    int idle = !es->mouse.down &&
               (uint32_t)clock_millis() - es->last_input_ms >= EDITOR_IDLE_MS;
    int rate = editor_frame_rate_for(IsWindowHidden(), IsWindowFocused(), idle);
    if (rate && rate != es->frame_rate) {
        SetTargetFPS(rate);
        es->frame_rate = rate;
    }
#endif
}
