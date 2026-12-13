/*
 * editor_files_internal.h — Internal path-formatting and safety helpers
 * used within editor_files.c.
 */
#pragma once

#include <stddef.h>
#include <string.h>

#include "editor.h"
#include "editor_files.h"
#include "../shared/platform.h"

#define STATUS_PATH_MAX 64

/* Copy path into one recent-file row with explicit NUL termination. */
static void set_recent_row(char row[EDITOR_PATH_MAX], const char *path)
{
    size_t len = strlen(path);

    if (len >= EDITOR_PATH_MAX) len = EDITOR_PATH_MAX - 1;
    memcpy(row, path, len);
    row[len] = '\0';
}

/* Format path for a short status message, stripping "." working prefix. */
static const char *status_path(const char *path, char shown[STATUS_PATH_MAX])
{
    char folder[EDITOR_PATH_MAX];

    if (path && editor_absolute_path(".", folder, sizeof(folder)) == 0) {
        size_t prefix = strlen(folder) - 1;
        if (prefix > 1 && strncmp(path, folder, prefix) == 0 && path[prefix] != '\0')
            path += prefix;
    }
    editor_path_for_display(path, shown, STATUS_PATH_MAX);
    return shown;
}

/* Validate and copy a path suitable for Save/Save As writes. */
static int editor_checked_write_path(const char *path, char *out, size_t out_size)
{
    return path_copy_checked(out, path, out_size) == 0 ? 0 : -2;
}
