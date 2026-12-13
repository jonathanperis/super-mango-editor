/*
 * editor_clipboard.c — Editor clipboard copy/paste helpers.
 */

#include "editor_clipboard.h"

#include "../levels/level_validate.h" /* level_validate_preview */
#include "../levels/level_loader.h" /* level_validate_runtime */
#include "../surfaces/rail.h" /* RAIL_TILE_W */
#include "editor_session.h" /* editor_set_status */
#include "entity_meta.h" /* central selection validity and entity storage */
#include "tools.h"       /* editor_clamp_placement, editor_add_placement */
#include "editor_undo_apply.h" /* editor_apply_undo_command (group rollback) */

/* How far a pasted copy moves, right and down, so it does not hide the
 * original (see offset_pasted_copy). */
#define PASTE_OFFSET 24.0f

/*
 * rider_rail_index — Point at the rail_index of an entity that rides a rail
 * (every spike block; float platforms in RAIL mode), or return NULL.
 */
static int *rider_rail_index(EntityType type, PlacementData *d)
{
    if (type == ENT_SPIKE_BLOCK) return &d->spike_block.rail_index;
    if (type == ENT_FLOAT_PLATFORM && d->float_platform.mode == FLOAT_PLATFORM_RAIL)
        return &d->float_platform.rail_index;
    return NULL;
}

static int same_rail(const RailPlacement *a, const RailPlacement *b)
{
    return a->layout == b->layout && a->x == b->x && a->y == b->y &&
           a->w == b->w && a->h == b->h && a->end_cap == b->end_cap;
}

/*
 * fill_item — Snapshot one entity of this level into a clipboard item,
 * remembering the rail it rides (or, for a rail, which rail it is) both by
 * position and by shape (see EditorClipboardItem in editor.h).
 */
static void fill_item(const LevelDef *level, Selection which,
                      EditorClipboardItem *item)
{
    int *rail_index;

    item->type = which.type;
    item->data = editor_snapshot_entity(level, which.type, which.index);
    item->rail_index = -1;
    item->has_rail = 0;
    item->rail_item = -1;
    if (which.type == ENT_RAIL) {
        item->rail_index = which.index;
        return;
    }
    rail_index = rider_rail_index(which.type, &item->data);
    if (rail_index && *rail_index >= 0 && *rail_index < level->rail_count) {
        item->rail_index = *rail_index;
        item->has_rail = 1;
        item->rail = level->rails[*rail_index];
    }
}

/*
 * fill_items — Snapshot the selection into items[] and link each rider to
 * the slot of its rail when that rail is part of the selection too, so a
 * pasted rider rides the pasted rail rather than the original.
 */
static int fill_items(EditorState *es, EditorClipboardItem *items)
{
    static Selection selected[EDITOR_MAX_SELECTION];
    int count;

    editor_selection_reconcile(es);
    count = editor_selection_items(es, selected, EDITOR_MAX_SELECTION);
    for (int i = 0; i < count; i++) fill_item(&es->level, selected[i], &items[i]);
    for (int i = 0; i < count; i++) {
        if (items[i].type == ENT_RAIL || !items[i].has_rail) continue;
        for (int j = 0; j < count; j++)
            if (items[j].type == ENT_RAIL && items[j].rail_index == items[i].rail_index)
                items[i].rail_item = j;
    }
    return count;
}

/*
 * editor_copy_selected — Snapshot every selected entity into the clipboard.
 *
 * Stores each entity's type and a PlacementData union so paste can
 * recreate it.  A rail rider also records which rail it rides (see
 * EditorClipboardItem in editor.h).
 */
void editor_copy_selected(EditorState *es)
{
    int count;

    if (!es) return;
    editor_selection_reconcile(es);
    if (!editor_selection_is_valid(es)) return;
    count = fill_items(es, es->clipboard);
    es->clipboard_count = count;
    if (count > 1) editor_set_status(es, "Copied %d entities", count);
}

void editor_cut_selected(EditorState *es)
{
    static EditorClipboardItem candidates[EDITOR_MAX_SELECTION];
    static uint8_t removed[EDITOR_MAX_SELECTION];
    static int remap[EDITOR_MAX_SELECTION];
    int count;
    int deleted;
    int kept = 0;

    if (!es) return;
    editor_selection_reconcile(es);
    if (!editor_selection_is_valid(es)) return;
    count = fill_items(es, candidates);
    if (count <= 0) return;

    deleted = tools_delete_selected_report(es, removed, EDITOR_MAX_SELECTION);
    if (deleted <= 0) return;

    for (int i = 0; i < count; i++) remap[i] = -1;
    for (int i = 0; i < count; i++) {
        if (!removed[i]) continue;
        remap[i] = kept;
        es->clipboard[kept] = candidates[i];
        kept++;
    }
    for (int i = 0; i < kept; i++) {
        if (es->clipboard[i].rail_item >= 0) {
            int mapped = remap[es->clipboard[i].rail_item];
            es->clipboard[i].rail_item = mapped;
        }
    }
    es->clipboard_count = kept;
}

/* Forget which rails the clipboard's riders rode in this document (another
 * document is open now); their rail shapes still match a paste there. */
void editor_clipboard_forget_rails(EditorState *es)
{
    if (!es) return;
    for (int i = 0; i < es->clipboard_count; i++) es->clipboard[i].rail_index = -1;
}

void editor_clipboard_after_rail_remove(EditorState *es, int index)
{
    if (!es) return;
    for (int i = 0; i < es->clipboard_count; i++) {
        EditorClipboardItem *item = &es->clipboard[i];
        if (item->rail_index < 0) continue;
        if (item->rail_index == index) {
            /* The rail is gone; its old shape must not match a look-alike. */
            item->rail_index = -1;
            item->has_rail = 0;
        } else if (item->rail_index > index) {
            item->rail_index--;
        }
    }
}

void editor_clipboard_after_rail_insert(EditorState *es, int index)
{
    if (!es) return;
    for (int i = 0; i < es->clipboard_count; i++)
        if (es->clipboard[i].rail_index >= index) es->clipboard[i].rail_index++;
}

/*
 * offset_pasted_copy — Move a copied placement by PASTE_OFFSET right and
 * down, exactly as dragging it that far would (editor_move_placement):
 * things tied to the floor move only right, floor gaps one whole gap
 * width.  The one paste-only rule is for rail riders, which a drag leaves
 * where their rail puts them: a copy steps along its rail instead, so it
 * does not hide the original.
 */
static void offset_pasted_copy(EntityType type, PlacementData *d)
{
    if (type == ENT_SPIKE_BLOCK) {
        d->spike_block.t_offset += PASTE_OFFSET / (float)RAIL_TILE_W;
    } else if (type == ENT_FLOAT_PLATFORM && d->float_platform.mode == FLOAT_PLATFORM_RAIL) {
        d->float_platform.t_offset += PASTE_OFFSET / (float)RAIL_TILE_W;
    } else {
        *d = editor_move_placement(type, d, PASTE_OFFSET, PASTE_OFFSET);
    }
}

/*
 * rollback_group — Take back the entries of `group` already recorded, newest
 * first, and forget them (they must not come back with Redo).  Only a
 * failure plan_items could not foresee gets here.
 */
static void rollback_group(EditorState *es, int group)
{
    Command cmd;
    while (group != 0 && undo_top_group(es->undo) == group &&
           undo_take(es->undo, &cmd))
        editor_apply_undo_command(es, &cmd, 1);
    editor_refresh_dirty(es);
}

/*
 * plan_items — Work out every copy before adding any, on a scratch copy of
 * the level: the rail each rider rides, the offset and clamp, and whether
 * each add would succeed (room, rail, floor gap, validation).  Recording
 * the first copy in history would drop everything Redo could bring back,
 * so a group that cannot be added whole must be refused before that.
 *
 * Rails go first, so a rider whose rail was copied with it (rail_item)
 * can ride the new copy of that rail.  Any other rider re-attaches to the
 * rail it was copied from: in this document that rail is tracked by index,
 * so it is found even after it moved and never confused with an identical
 * rail; in another document a rail with the same shape and position is
 * used.  On success order[] lists the items in the order to add them and
 * planned[i] is the copy of item i; on failure the status bar says why.
 */
static int plan_items(EditorState *es, const EditorClipboardItem *items, int count,
                      const char *verb, const char *title,
                      int *order, PlacementData *planned)
{
    /* Static: a LevelDef is large, and the editor is single-threaded. */
    static LevelDef scratch;
    static int new_index[EDITOR_MAX_SELECTION];
    int ordered = 0;

    scratch = es->level;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < count; i++) {
            const EditorClipboardItem *item = &items[i];
            PlacementData d = item->data;
            PlacementData before;
            char why[192];
            int *rail_index;

            if ((item->type == ENT_RAIL) != (pass == 0)) continue;
            rail_index = rider_rail_index(item->type, &d);
            if (rail_index) {
                int found = -1;
                if (item->rail_item >= 0) {
                    found = new_index[item->rail_item];
                } else if (item->rail_index >= 0 && item->rail_index < scratch.rail_count) {
                    found = item->rail_index;
                }
                for (int r = 0; found < 0 && item->has_rail && r < scratch.rail_count; r++)
                    if (same_rail(&scratch.rails[r], &item->rail)) found = r;
                if (found < 0) {
                    editor_set_status(es, "%s blocked: the copied %s's rail is not in this level",
                                      title, editor_entity_type_name(item->type));
                    return 0;
                }
                *rail_index = found;
            }
            offset_pasted_copy(item->type, &d);
            editor_clamp_placement(&scratch, item->type, &d);
            new_index[i] = editor_insert_checked(&scratch, item->type, &d, verb,
                                                 &before, why, sizeof(why));
            if (new_index[i] < 0) {
                editor_set_status(es, "%s", why);
                return 0;
            }
            planned[i] = d;
            order[ordered++] = i;
        }
    }
    return 1;
}

/*
 * add_items — Add one offset copy of each item as a single undoable step
 * and select the copies.  Shared by Paste and Duplicate; verb ("paste")
 * goes into the refusal messages, title ("Paste") starts our own.  When
 * any copy cannot be added (a full array, a missing rail, a failed
 * validation...) nothing is added and the history, Redo included, is left
 * as it was.  On success out_data[i] holds the copy of item i.  Returns
 * how many copies were added (0 on failure).
 */
static int add_items(EditorState *es, const EditorClipboardItem *items, int count,
                     const char *verb, const char *title, PlacementData *out_data)
{
    static Selection added[EDITOR_MAX_SELECTION];
    static PlacementData planned[EDITOR_MAX_SELECTION];
    static int order[EDITOR_MAX_SELECTION];
    int added_count = 0;
    int group;

    if (!plan_items(es, items, count, verb, title, order, planned)) return 0;

    /* One entry per copy; without room for them, add nothing. */
    group = undo_group_begin(es->undo, count);
    if (group == 0) {
        editor_set_status(es, "%s cancelled: cannot allocate undo history", title);
        return 0;
    }
    /* The same adds, in the same order, on the same level as the plan:
     * plan_items already checked every insert on scratch, so skip duplicate
     * batch re-validation per item here. */
    for (int k = 0; k < count; k++) {
        int i = order[k];
        if (editor_commit_planned_placement(es, items[i].type, &planned[i]) != 0) {
            undo_group_end(es->undo);
            rollback_group(es, group);
            return 0;
        }
        added[added_count++] = es->selection;
        if (out_data) out_data[i] = planned[i];
    }
    undo_group_end(es->undo);
    (void)editor_select_items(es, added, added_count);
    return added_count;
}

/*
 * editor_duplicate_selection — Ctrl+D: copy the selection in place, one
 * paste offset along, without touching the clipboard.
 *
 * Each copy is moved by offset_pasted_copy (the same step Paste uses) and
 * the copies become the selection, so pressing Ctrl+D again duplicates the
 * copies and the row keeps stepping.  A rail rider stays on its own rail
 * (or rides the copy of its rail when that was selected too).  The player
 * spawn and the Last Star exist once per level and are refused.  Several
 * selected entities are copied as one undo step.
 */
void editor_duplicate_selection(EditorState *es)
{
    static EditorClipboardItem items[EDITOR_MAX_SELECTION];
    char error[128];
    int count;
    int added;

    if (!es) return;
    if (level_validate_preview(&es->level, error, sizeof(error)) != 0) {
        editor_set_status(es, "Duplicate blocked: fix level errors first (%s)", error);
        return;
    }
    count = fill_items(es, items);
    if (count == 0) {
        editor_set_status(es, "Nothing to duplicate: select an entity first");
        return;
    }
    for (int i = 0; i < count; i++) {
        if (editor_entity_type_is_singleton(items[i].type)) {
            editor_set_status(es, "%s is unique; it cannot be duplicated",
                              editor_entity_type_name(items[i].type));
            return;
        }
    }
    added = add_items(es, items, count, "duplicate", "Duplicate", NULL);
    if (added > 0)
        editor_set_status(es, added == 1 ? "Duplicated %d entity" : "Duplicated %d entities",
                          added);
}

/*
 * editor_paste_clipboard — Create new entities from the clipboard.
 *
 * Inserts a copy of each entity the last Ctrl+C copied, moved a little
 * (offset_pasted_copy) so it doesn't hide the original; each further paste
 * moves one more step, so repeated Ctrl+V lays out a row.  The copies are
 * selected for immediate repositioning.  The two singletons (Last Star,
 * Player Spawn) move instead and record a CMD_MOVE.
 *
 * The clipboard survives opening another level, so the copy may come from
 * a document with a different width or different rails.  It is clamped
 * into this level, and the paste is refused as a whole (with a status-bar
 * message) on a full array, a missing rail, or a result that fails
 * validation.
 */
void editor_paste_clipboard(EditorState *es)
{
    static PlacementData pasted[EDITOR_MAX_SELECTION];
    char error[128];
    int added;

    if (!es) return;
    if (es->clipboard_count <= 0) {
        editor_set_status(es, "Nothing to paste: copy an entity with Ctrl+C first");
        return;
    }
    if (level_validate_preview(&es->level, error, sizeof(error)) != 0) {
        editor_set_status(es, "Paste blocked: fix level errors first (%s)", error);
        return;
    }
    editor_selection_reconcile(es);
    added = add_items(es, es->clipboard, es->clipboard_count, "paste", "Paste", pasted);
    if (added == 0) return;
    /*
     * The next paste starts from these copies, so pressing Ctrl+V again
     * steps one more offset along instead of stacking a second copy on
     * exactly the same spot (which, for a floor gap, validation would even
     * refuse as a duplicate).
     */
    for (int i = 0; i < es->clipboard_count; i++) es->clipboard[i].data = pasted[i];
    if (added > 1) editor_set_status(es, "Pasted %d entities", added);
}
