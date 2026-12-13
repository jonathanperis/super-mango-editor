/*
 * editor_test_helpers.h — Shared fixture, folder, and assertion helpers for
 * editor C test suites (editor_validation_test, editor_undo_recovery_test,
 * editor_ui_test).
 */
#ifndef MANGO_EDITOR_TEST_HELPERS_H
#define MANGO_EDITOR_TEST_HELPERS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "editor/editor.h"
#include "editor/editor_recovery.h"
#include "editor/editor_session.h"
#include "editor/undo.h"
#include "test_paths.h"

/* Create directory `path` if missing (ignoring existing directory errors). */
static inline void editor_test_make_dir(const char *path)
{
#ifdef _WIN32
    (void)_mkdir(path);
#else
    (void)mkdir(path, 0755);
#endif
}

/* Remove an empty directory `path`. */
static inline void editor_test_remove_dir(const char *path)
{
#ifdef _WIN32
    (void)_rmdir(path);
#else
    (void)rmdir(path);
#endif
}

/* Ensure the root scratch test output folder exists. */
static inline void editor_test_ensure_out_dir(void)
{
    editor_test_make_dir(MANGO_TEST_OUTDIR);
}

/* Ensure TEST_OUT/autosave exists. */
static inline void editor_test_ensure_autosave_dir(void)
{
    editor_test_ensure_out_dir();
    editor_test_make_dir(TEST_OUT "autosave");
}

/* Format and create a per-process scratch preference folder under `prefix`. */
static inline int editor_test_make_preference_root(char *root, size_t root_size,
                                                 const char *prefix)
{
    unsigned long process_id;
    int written;

#ifdef _WIN32
    process_id = (unsigned long)_getpid();
#else
    process_id = (unsigned long)getpid();
#endif
    written = snprintf(root, root_size, "%s%lu", prefix, process_id);
    if (written < 0 || (size_t)written >= root_size) return -1;
    editor_test_ensure_out_dir();
    editor_test_remove_dir(root);
#ifdef _WIN32
    return _mkdir(root);
#else
    return mkdir(root, 0755);
#endif
}

/* Delete persistence/recovery files owned by `state`; discovers on-disk copies
 * first when `discover_recoveries` is non-zero. */
static inline void editor_test_remove_state_files(EditorState *state,
                                                  int discover_recoveries)
{
    if (!state) return;
    if (discover_recoveries && state->preference_root[0] != '\0')
        (void)editor_discover_recoveries(state);
    for (int i = 0; i < state->recovery_entry_count; i++) {
        remove(state->recovery_entries[i].metadata_path);
        remove(state->recovery_entries[i].snapshot_path);
    }
    remove(state->autosave_path);
    remove(state->playtest_path);
    remove(state->recent_path);
    remove(state->settings_path);
}

/* Clean all files owned by `states` inside `root` and remove `root`. */
static inline void editor_test_cleanup_preference_root_of(
    const char *root, EditorState *const *states, int state_count,
    int discover_recoveries)
{
    if (!root || root[0] == '\0' || !states) return;
    for (int s = 0; s < state_count; s++)
        editor_test_remove_state_files(states[s], discover_recoveries);
    editor_test_remove_dir(root);
}

/* Clean all files owned by contiguous `states[0..state_count)` and `root`. */
static inline void editor_test_cleanup_preference_root(const char *root,
                                                       EditorState *states,
                                                       int state_count,
                                                       int discover_recoveries)
{
    if (!root || root[0] == '\0' || !states) return;
    for (int s = 0; s < state_count; s++)
        editor_test_remove_state_files(&states[s], discover_recoveries);
    editor_test_remove_dir(root);
}

/* Initialize a clean, valid blank EditorState with a fresh undo stack. */
static inline int editor_test_open_blank_document(EditorState *es)
{
    memset(es, 0, sizeof(*es));
    editor_level_init_defaults(&es->level);
    es->selection.index = -1;
    es->undo = undo_create();
    if (!es->undo) return -1;
    editor_set_document_save_point(es);
    return 0;
}

/* Destroy undo state owned by a bare test EditorState. */
static inline void editor_test_close_document(EditorState *es)
{
    if (!es) return;
    undo_test_limit_allocations(-1);
    undo_destroy(es->undo);
    es->undo = NULL;
}

/* Compare integer expectation and print contextual diagnostic on mismatch. */
static inline int editor_test_expect_int(const char *suite, const char *name,
                                         int actual, int expected)
{
    if (actual != expected) {
        fprintf(stderr, "%s: %s got %d expected %d\n",
                suite, name, actual, expected);
        return 1;
    }
    return 0;
}

/* Compare exact string expectation and print contextual diagnostic on mismatch. */
static inline int editor_test_expect_string(const char *suite, const char *name,
                                            const char *actual,
                                            const char *expected)
{
    if (strcmp(actual, expected) != 0) {
        fprintf(stderr, "%s: %s got '%s' expected '%s'\n",
                suite, name, actual, expected);
        return 1;
    }
    return 0;
}

/* Compare prefix expectation and print contextual diagnostic on mismatch. */
static inline int editor_test_expect_prefix(const char *suite, const char *name,
                                            const char *actual,
                                            const char *expected)
{
    size_t len = strlen(expected);

    if (strncmp(actual, expected, len) != 0) {
        fprintf(stderr, "%s: %s got '%s' expected prefix '%s'\n",
                suite, name, actual, expected);
        return 1;
    }
    return 0;
}

/* Compare float expectation within 0.001 tolerance. */
static inline int editor_test_expect_float(const char *suite, const char *name,
                                           float actual, float expected)
{
    float diff = actual - expected;
    if (diff < 0.0f) diff = -diff;
    if (diff > 0.001f) {
        fprintf(stderr, "%s: %s got %.3f expected %.3f\n",
                suite, name, actual, expected);
        return 1;
    }
    return 0;
}

#endif /* MANGO_EDITOR_TEST_HELPERS_H */
