/*
 * editor_campaign_internal.h — Internal data structures and slot/snapshot
 * helpers for editor_campaign.c.
 */
#pragma once

#include <stdlib.h>
#include <string.h>

#include "editor_campaign.h"
#include "../levels/level_path.h"
#include "../shared/serializer.h"

/* What one entry's level file held when the view read or last wrote it. */
typedef struct {
    char disk_name[LEVEL_NAME_CAPACITY];
    char disk_next[sizeof(((LevelDef *)0)->next_phase)];
    SerializerFileFingerprint fingerprint;
} CampaignDisk;

/* One line of the manifest file as the view read or last wrote it. */
typedef struct {
    char path[CAMPAIGN_LEVEL_PATH_SIZE];
} CampaignListed;

typedef struct {
    char next[sizeof(((LevelDef *)0)->next_phase)];  /* its next_phase before */
    char to[sizeof(((LevelDef *)0)->next_phase)];    /* ...and after          */
    int relinked;                                    /* 1 when it was changed */
} CampaignOldLink;

typedef enum {
    STEP_ADD,
    STEP_REMOVE,
    STEP_MOVE,
    STEP_RENAME,
    STEP_LINK,
    STEP_KIND_COUNT
} CampaignStepKind;

typedef struct {
    CampaignStepKind kind;
    int row;
    int to_row;
    char path[CAMPAIGN_LEVEL_PATH_SIZE];
    int loaded;
    char old_name[LEVEL_NAME_CAPACITY];
    char new_name[LEVEL_NAME_CAPACITY];
    char next[sizeof(((LevelDef *)0)->next_phase)];
    int renamed;
    int relinked;
    CampaignOldLink *old_links;
    int rows;
} CampaignStep;

typedef struct {
    CampaignStep steps[CAMPAIGN_HISTORY_MAX];
    int count;
    int applied;
} CampaignHistory;

struct EditorCampaign {
    char manifest_path[EDITOR_PATH_MAX];
    SerializerFileFingerprint manifest_fingerprint;
    CampaignCatalog catalog;
    CampaignDisk *disk;
    CampaignListed *listed;
    size_t listed_count;
    size_t capacity;
    CampaignHistory history;
    int undo_blocked;
    int selected;
    UIScroll scroll;
    int close_armed;
    int revert_armed;
    char problem[160];
};

/* Transactionally expand catalog/disk/listed arrays to fit `count` entries. */
static int reserve(EditorCampaign *c, size_t count)
{
    CampaignLevel *levels;
    CampaignDisk *disk;
    CampaignListed *listed;
    size_t capacity = c->capacity ? c->capacity : 8;

    if (count <= c->capacity) return 0;
    while (capacity < count) capacity *= 2;
    levels = calloc(capacity, sizeof(*levels));
    disk = calloc(capacity, sizeof(*disk));
    listed = calloc(capacity, sizeof(*listed));
    if (!levels || !disk || !listed) {
        free(levels);
        free(disk);
        free(listed);
        return -1;
    }
    if (c->capacity > 0) {
        if (c->catalog.levels)
            memcpy(levels, c->catalog.levels, c->capacity * sizeof(*levels));
        if (c->disk)
            memcpy(disk, c->disk, c->capacity * sizeof(*disk));
        if (c->listed)
            memcpy(listed, c->listed, c->capacity * sizeof(*listed));
    }
    free(c->catalog.levels);
    free(c->disk);
    free(c->listed);
    c->catalog.levels = levels;
    c->disk = disk;
    c->listed = listed;
    c->capacity = capacity;
    return 0;
}

static void remember_disk(const CampaignLevel *entry, CampaignDisk *disk)
{
    char resolved[EDITOR_PATH_MAX];

    memset(disk, 0, sizeof(*disk));
    if (!entry->loaded) return;
    memcpy(disk->disk_name, entry->level.name, sizeof(disk->disk_name));
    memcpy(disk->disk_next, entry->level.next_phase, sizeof(disk->disk_next));
    if (level_resolve_path(entry->path, resolved, sizeof(resolved)) == 0)
        (void)serializer_fingerprint_utf8(resolved, &disk->fingerprint);
}

static int level_changed(const EditorCampaign *c, size_t i)
{
    const CampaignLevel *entry = &c->catalog.levels[i];
    return entry->loaded &&
           (strcmp(entry->level.name, c->disk[i].disk_name) != 0 ||
            strcmp(entry->level.next_phase, c->disk[i].disk_next) != 0);
}

static void remember_list(EditorCampaign *c)
{
    for (size_t i = 0; i < c->catalog.count; i++)
        memcpy(c->listed[i].path, c->catalog.levels[i].path, sizeof(c->listed[i].path));
    c->listed_count = c->catalog.count;
}
