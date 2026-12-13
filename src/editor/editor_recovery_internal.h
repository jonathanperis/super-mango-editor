/*
 * editor_recovery_internal.h — Internal path, hex-encoding, and metadata
 * helpers shared solely within editor_recovery.c.
 */
#pragma once

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "editor.h"
#include "editor_files.h"

#define EDITOR_RECOVERY_PREFIX "editor_recovery_"
/* An orphan snapshot younger than this may belong to an editor that is
 * between writing its .toml and its .meta; it is left alone. */
#define EDITOR_ORPHAN_MIN_AGE_S (5 * 60)

#define EDITOR_RECOVERY_SOURCE_HEX_MAX (2 * (EDITOR_PATH_MAX - 1) + 1)
#define EDITOR_RECOVERY_LINE_MAX \
    (2 + 16 + 1 + 20 + 1 + 20 + 1 + 20 + 1 + (EDITOR_RECOVERY_SOURCE_HEX_MAX - 1) + 1 + 1)

static int editor_recovery_build_path(const EditorState *es, uint64_t id,
                                      const char *suffix,
                                      char *path, size_t path_size)
{
    char name[80];
    size_t root_len;
    int written;

    if (!es || !path || path_size == 0 || es->recovery_root_path[0] == '\0')
        return -1;
    written = snprintf(name, sizeof(name), "%s%016llx%s",
                       EDITOR_RECOVERY_PREFIX, (unsigned long long)id, suffix);
    if (written < 0 || (size_t)written >= sizeof(name)) return -1;

    path[0] = '\0';
    root_len = strlen(es->recovery_root_path);
    if (root_len > 0 &&
        (es->recovery_root_path[root_len - 1] == '/' ||
         es->recovery_root_path[root_len - 1] == '\\')) {
        written = snprintf(path, path_size, "%s%s", es->recovery_root_path, name);
    } else {
#ifdef _WIN32
        written = snprintf(path, path_size, "%s\\%s", es->recovery_root_path, name);
#else
        written = snprintf(path, path_size, "%s/%s", es->recovery_root_path, name);
#endif
    }
    if (written < 0 || (size_t)written >= path_size ||
        (size_t)written >= EDITOR_PATH_MAX) {
        path[0] = '\0';
        return -1;
    }
    return 0;
}

static int editor_recovery_metadata_path(const EditorState *es, uint64_t id,
                                         char *path, size_t path_size)
{
    return editor_recovery_build_path(es, id, ".meta", path, path_size);
}

static int editor_recovery_snapshot_path(const EditorState *es, uint64_t id,
                                         char *path, size_t path_size)
{
    return editor_recovery_build_path(es, id, ".toml", path, path_size);
}

static int editor_path_has_recovery_suffix(const char *path, const char *suffix)
{
    const char *base;
    size_t length;
    size_t prefix_len = strlen(EDITOR_RECOVERY_PREFIX);
    size_t suffix_len = strlen(suffix);

    if (!path || path[0] == '\0') return 0;
    base = strrchr(path, '/');
    {
        const char *backslash = strrchr(path, '\\');
        if (!base || (backslash && backslash > base)) base = backslash;
    }
    base = base ? base + 1 : path;
    length = strlen(base);
    if (length != prefix_len + 16 + suffix_len ||
        strncmp(base, EDITOR_RECOVERY_PREFIX, prefix_len) != 0 ||
        strcmp(base + prefix_len + 16, suffix) != 0)
        return 0;
    for (size_t i = prefix_len; i < prefix_len + 16; i++) {
        unsigned char ch = (unsigned char)base[i];
        if (!((ch >= '0' && ch <= '9') ||
              (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F')))
            return 0;
    }
    return 1;
}

static int recovery_hex_value(unsigned char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static int recovery_hex_encode(const char *source, char *out, size_t out_size)
{
    static const char digits[] = "0123456789abcdef";
    size_t length;

    if (!source || !out || out_size == 0) return -1;
    length = strlen(source);
    if (length == 0) {
        if (out_size < 2) return -1;
        out[0] = '-';
        out[1] = '\0';
        return 0;
    }
    if (length > (out_size - 1) / 2) return -1;
    for (size_t i = 0; i < length; i++) {
        unsigned char ch = (unsigned char)source[i];
        out[i * 2] = digits[ch >> 4];
        out[i * 2 + 1] = digits[ch & 15];
    }
    out[length * 2] = '\0';
    return 0;
}

static int recovery_hex_decode(const char *encoded, char *out, size_t out_size)
{
    size_t length;

    if (!encoded || !out || out_size == 0) return -1;
    if (strcmp(encoded, "-") == 0) {
        out[0] = '\0';
        return 0;
    }
    length = strlen(encoded);
    if (length == 0 || (length & 1) != 0 || length / 2 >= out_size) return -1;
    for (size_t i = 0; i < length; i += 2) {
        int high = recovery_hex_value((unsigned char)encoded[i]);
        int low = recovery_hex_value((unsigned char)encoded[i + 1]);
        if (high < 0 || low < 0 || (high == 0 && low == 0)) return -1;
        out[i / 2] = (char)((high << 4) | low);
    }
    out[length / 2] = '\0';
    return 0;
}

static int editor_recovery_name_id(const char *name, uint64_t *id,
                                   const char *suffix)
{
    char *end;
    unsigned long long parsed;
    size_t suffix_len;
    size_t name_len;
    size_t prefix_len = strlen(EDITOR_RECOVERY_PREFIX);

    if (!name || !id || !suffix) return -1;
    suffix_len = strlen(suffix);
    name_len = strlen(name);
    if (name_len != prefix_len + 16 + suffix_len ||
        strncmp(name, EDITOR_RECOVERY_PREFIX, prefix_len) != 0 ||
        strcmp(name + name_len - suffix_len, suffix) != 0)
        return -1;
    for (size_t i = 0; i < 16; i++) {
        unsigned char ch = (unsigned char)name[prefix_len + i];
        if (!((ch >= '0' && ch <= '9') ||
              (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F')))
            return -1;
    }
    errno = 0;
    parsed = strtoull(name + prefix_len, &end, 16);
    if (errno == ERANGE || parsed == 0 || end != name + name_len - suffix_len)
        return -1;
    *id = (uint64_t)parsed;
    return 0;
}
