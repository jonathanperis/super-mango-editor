/*
 * editor.h — Central header for the Super Mango level editor.
 *
 * The level editor is a standalone executable that shares data types with the
 * game (LevelDef, placement structs) but has its own window, main loop, and
 * raylib render target. It lets designers visually place entities on a scrollable
 * canvas, then save / load LevelDef files that the game engine can consume.
 *
 * This header defines:
 *   - EntityType enum — one value per placeable entity kind.
 *   - EditorTool enum — the current mouse interaction mode.
 *   - Selection, EntityTextures, EditorCamera structs.
 *   - EditorState — the single container for all editor resources.
 *   - Constants for the editor window layout.
 *   - Function declarations for the editor lifecycle.
 *
 * Include this header in every editor .c file.
 */

/*
 * #pragma once is a non-standard but universally supported header guard.
 * It tells the compiler: "include this file only once per translation unit,
 * even if #included multiple times".  Prevents duplicate-definition errors.
 */
#pragma once

#include "../shared/text.h"
#include "../shared/platform.h"
#include "../input/input_backend.h"
#include <stdint.h>        /* uint64_t — document save-point fingerprint */
#include "../levels/level.h" /* LevelDef — the data-driven level definition we edit */
#include "../shared/ui.h"  /* UIState — shared immediate-mode widgets */
#include "widget_ids.h"     /* EditorWidgetId: every fixed widget ID */
#include "undo.h"          /* UndoStack, PlacementData — undo system + clipboard */
#include "editor_validation.h" /* EditorValidationReport                         */
#include "../shared/serializer_io.h" /* SerializerFileFingerprint */

/* ------------------------------------------------------------------ */
/* Constants — editor window layout                                    */
/* ------------------------------------------------------------------ */

/*
 * EDITOR_W / EDITOR_H — the editor window size in pixels.
 *
 * The editor needs more screen real estate than the game (800x600) because
 * it displays both the level canvas and a side panel with the entity palette
 * and property inspector.  1280x720 is a common 16:9 resolution that fits
 * comfortably on most modern displays.
 */
#define EDITOR_W     1280
#define EDITOR_H      720

/*
 * CANVAS_W — width of the level-preview area on the left side of the window.
 * PANEL_W  — width of the entity palette / inspector panel on the right.
 *
 * These two must sum to EDITOR_W so they tile the window horizontally
 * with no gap:  896 + 384 = 1280.
 *
 * The canvas displays the scrollable level at zoom; the panel shows the
 * entity palette, selection properties, and file operations.
 */
#define CANVAS_W      896
#define PANEL_W       384
/* Width of the panels' and lists' scrollbars, in pixels. */
#define SCROLLBAR_W   5

/*
 * TOOLBAR_H — height of the top toolbar strip (tool selector, file buttons).
 * STATUS_H  — height of the bottom status bar (cursor coords, zoom level).
 * CANVAS_H  — remaining vertical space for the level canvas.
 *
 * The vertical layout stacks as:
 *   [    toolbar   ]  TOOLBAR_H (32 px)
 *   [              ]
 *   [    canvas    ]  CANVAS_H  (656 px)
 *   [              ]
 *   [  status bar  ]  STATUS_H  (32 px)
 *                     ──────────
 *                      720 px total
 */
#define TOOLBAR_H      32
#define STATUS_H       32
#define CANVAS_H      (EDITOR_H - TOOLBAR_H - STATUS_H)
#define EDITOR_PATH_MAX 1024
#define EDITOR_MAX_RECOVERY_ENTRIES 32
/*
 * Most entities one selection (and so one group move, delete, copy or
 * duplicate) can hold.  Every one costs a placement snapshot in the drag
 * and the clipboard, which live inside EditorState, so the limit keeps the
 * struct small enough to sit on a stack.
 */
#define EDITOR_MAX_SELECTION 64
/* A group action records at most one undo entry per selected entity, and
 * one undo step holds at most UNDO_GROUP_MAX entries (undo.h). */
_Static_assert(EDITOR_MAX_SELECTION <= UNDO_GROUP_MAX,
               "an undo step must fit a whole selection");

/*
 * EditorFocusArea — where the last left click landed.  A few keys mean
 * different things in different places: Backspace deletes the selected
 * entities only when the canvas has the focus, so a Backspace meant for a
 * field just committed with Enter cannot delete them by surprise.
 */
typedef enum {
    EDITOR_FOCUS_CANVAS = 0,   /* the level (also at start-up)            */
    EDITOR_FOCUS_PANEL,        /* a panel, the toolbar, the status bar... */
    EDITOR_FOCUS_MESSAGES      /* a validation or load-problem row: Ctrl+C
                                * copies its text                         */
} EditorFocusArea;

typedef struct {
    uint64_t id;
    uint64_t timestamp;
    unsigned long owner_pid;  /* process that wrote it; 0 = unknown (old file) */
    uint64_t owner_start;     /* when that process started; 0 = unknown     */
    char source_path[EDITOR_PATH_MAX];
    char snapshot_path[EDITOR_PATH_MAX];
    char metadata_path[EDITOR_PATH_MAX];
} EditorRecoveryEntry;

/*
 * What the editor knows about the file a plain Save would write.
 *   UNKNOWN            nothing: the next Save asks before replacing it
 *   EXPECTED_MISSING   a new document: Save creates the file, and refuses
 *                      if one appeared there meanwhile
 *   EXPECTED_EXISTING  opened or saved here: Save replaces the file while
 *                      it still matches source_fingerprint
 *   RECOVERED          a crash-recovery copy: the file at file_path was
 *                      not read by this session at all, so Save asks
 *                      "replace it with the recovered copy?" and creates
 *                      the file if it is gone
 */
typedef enum {
    EDITOR_SOURCE_UNKNOWN = 0,
    EDITOR_SOURCE_EXPECTED_MISSING,
    EDITOR_SOURCE_EXPECTED_EXISTING,
    EDITOR_SOURCE_RECOVERED
} EditorSourceState;

/* ------------------------------------------------------------------ */
/* EntityType — identifies every kind of placeable level entity         */
/* ------------------------------------------------------------------ */

/*
 * EntityType — one value per entity kind that can appear in a level.
 *
 * The palette UI iterates from 0 to ENT_COUNT-1 to display all available
 * entity types.  The numeric values also serve as indices into lookup
 * tables for entity names, thumbnail textures, and default sizes.
 *
 * ENT_COUNT is not a real entity — it is a sentinel that equals the total
 * number of entity types.  This is a common C pattern: placing a _COUNT
 * value at the end of an enum gives you the array size automatically,
 * and it updates itself whenever you add new values above it.
 *
 * NEW ENTITY CHECKLIST (the editor's half; the game's half is the list
 * above s_update_steps in core/game_update.c).  Several editor files
 * handle each type in an explicit switch, one case per type, so that a
 * reader can see what happens to a spider without following a table.
 * Adding ENT_<NEW> means a case (or a row) in every one of them:
 *
 *   entity_meta.c        its s_entity_meta row (names, category, capacity,
 *                        LevelDef storage, preview) and its slot in
 *                        s_palette_order
 *   hit_test.c           editor_entity_bounds (its box on the canvas) and
 *                        its place in s_hit_order
 *   tools_place.c        default_placement (what a click places)
 *   tools_bounds.c       editor_clamp_placement and get_entity_anchor
 *   editor_handles.c     patrol_fields, editor_entity_handles, get_sizes,
 *                        set_sizes and wanted_sizes, when it can be resized
 *   snapshot_equal.c     placement_same (what undo compares)
 *   properties_entities.c  a PropertyRow table in s_row_tables, or a
 *                        panel function in s_property_panels (properties.c)
 *   undo.h               its placement in the PlacementData union
 *   editor.h             its sprite's field in EntityTextures, and
 *   editor_textures.c    LOAD_TEX / DESTROY_TEX for it
 *
 * Most switches list ENT_COUNT and have no `default:`, so the compiler's
 * -Wswitch warning names every switch a new value is missing from; the
 * tables carry _Static_asserts that their length is ENT_COUNT.
 * docs/wiki/entity-walkthrough.md walks through each file.
 */
typedef enum {
    ENT_FLOOR_GAP = 0,     /* hole in the ground floor (exposes water)      */
    ENT_CHECKPOINT,        /* authored respawn marker                       */
    ENT_RAIL,              /* rail path (spike blocks / platforms ride on)  */
    ENT_PLATFORM,          /* ground pillar (static collision surface)      */
    ENT_COIN,              /* score pickup; score thresholds grant lives */
    ENT_STAR_YELLOW,       /* health-restoring star pickup                  */
    ENT_STAR_GREEN,        /* green health-restoring star pickup             */
    ENT_STAR_RED,          /* red health-restoring star pickup               */
    ENT_LAST_STAR,         /* end-of-level star (triggers level complete)   */
    ENT_SPIDER,            /* ground-patrol enemy (walks back and forth)    */
    ENT_JUMPING_SPIDER,    /* spider variant that leaps across sea gaps     */
    ENT_BIRD,              /* slow sine-wave sky patrol enemy               */
    ENT_FASTER_BIRD,       /* fast sine-wave sky patrol enemy               */
    ENT_FISH,              /* slow jumping water-lane enemy                 */
    ENT_FASTER_FISH,       /* fast jumping water-lane enemy                 */
    ENT_AXE_TRAP,          /* swinging / spinning axe hazard                */
    ENT_CIRCULAR_SAW,      /* fast rotating patrol hazard                   */
    ENT_SPIKE_ROW,         /* static ground spike strip                     */
    ENT_SPIKE_PLATFORM,    /* elevated spike hazard surface                 */
    ENT_SPIKE_BLOCK,       /* rail-riding spike block                       */
    ENT_BLUE_FLAME,        /* erupting fire hazard from sea gaps            */
    ENT_FIRE_FLAME,        /* erupting fire hazard (fire variant)           */
    ENT_FLOAT_PLATFORM,    /* hovering / crumble / rail platform            */
    ENT_BRIDGE,            /* tiled crumble walkway                         */
    ENT_BOUNCEPAD_SMALL,   /* green bouncepad (small jump)                  */
    ENT_BOUNCEPAD_MEDIUM,  /* wood bouncepad (medium jump)                  */
    ENT_BOUNCEPAD_HIGH,    /* red bouncepad (high jump)                     */
    ENT_VINE,              /* hanging climbable vine                        */
    ENT_LADDER,            /* climbable ladder                              */
    ENT_ROPE,              /* climbable rope                                */
    ENT_PLAYER_SPAWN,      /* player start position (single, always one)    */
    ENT_COUNT              /* sentinel — total number of entity types       */
} EntityType;

/* ------------------------------------------------------------------ */
/* EditorTool — the current mouse interaction mode                     */
/* ------------------------------------------------------------------ */

/*
 * EditorTool — determines what happens when the user clicks on the canvas.
 *
 * TOOL_SELECT : click an existing entity to select and inspect it.
 * TOOL_PLACE  : click empty space to stamp a new entity of the palette type.
 * TOOL_DELETE : click an existing entity to remove it from the level.
 *
 * The active tool is shown highlighted in the top toolbar.
 */
typedef enum {
    TOOL_SELECT = 0,
    TOOL_PLACE,
    TOOL_DELETE
} EditorTool;

/* ------------------------------------------------------------------ */
/* Selection — which entity (if any) is currently selected             */
/* ------------------------------------------------------------------ */

/*
 * Selection — tracks the currently selected entity in the level.
 *
 * type  : which EntityType array the selected entity belongs to.
 * index : position within that array, or -1 when nothing is selected.
 *
 * The inspector panel reads this to display editable properties.
 * Setting index to -1 is the "no selection" sentinel; every operation
 * that reads the selection must check for -1 first.
 */
typedef struct {
    EntityType type;
    int        index;  /* -1 = nothing selected */
} Selection;

/*
 * EditorClipboardItem — one copied entity (Ctrl+C copies the whole
 * selection, so the clipboard holds a list of these).
 *
 * A rail rider stores only a rail *index*, which goes stale when rails
 * are deleted or the copy is pasted into another level.  rail_index
 * follows the copied rider's rail in this document: removing or
 * re-inserting an earlier rail renumbers it, moving or resizing the rail
 * leaves it alone, and deleting that rail (or opening another document)
 * sets it to -1.  Paste uses it while it is valid.  rail keeps the rail's
 * shape for a paste into another level, where the rider attaches to a rail
 * with the same shape and position; has_rail drops to 0 once the rail is
 * deleted here, so the copy cannot attach to a look-alike rail instead.
 */
typedef struct {
    EntityType    type;
    PlacementData data;
    int           rail_index;  /* a rider's rail; a copied rail's own index */
    int           has_rail;
    RailPlacement rail;
    int           rail_item;   /* clipboard slot of the rail it rides when
                                  that rail was copied too, else -1 */
} EditorClipboardItem;

/* ------------------------------------------------------------------ */
/* EntityTextures — preloaded GPU textures for all entity thumbnails   */
/* ------------------------------------------------------------------ */

/*
 * EditorTileTexture — one platform tile image the canvas has asked for.
 *
 * A platform names its image by path (PlatformPlacement.tile_path). The
 * canvas loads each path once and keeps it here, whether or not it is one
 * of the images the Properties dropdown lists, so a level using a custom
 * tile is drawn with that tile, as the game draws it. texture is NULL for
 * a path that did not load; the canvas then draws the default grass.
 */
#define EDITOR_TILE_CACHE_SIZE MAX_PLATFORMS
typedef struct {
    char       path[64];   /* same capacity as PlatformPlacement.tile_path */
    Texture2D *texture;    /* owned; NULL = the file does not load         */
} EditorTileTexture;

/*
 * EntityTextures — one owned raylib texture slot per visual entity type.
 *
 * Loaded once at editor startup and shared across the palette panel,
 * canvas entity rendering, and tooltip previews.  Each texture is the
 * same sprite sheet used by the game engine, so WYSIWYG: what designers
 * see in the editor is exactly what appears in-game.
 *
 * texture_load creates a GPU texture, released by texture_unload before
 * closing the graphics context.
 * All pointers are NULL until editor_init runs; cleanup sets them back to NULL.
 */
typedef struct {
    Texture2D *sky;
    Texture2D *floor_tile;
    Texture2D *platform;       /* the default grass tile */
    Texture2D *spider;
    Texture2D *jumping_spider;
    Texture2D *bird;
    Texture2D *faster_bird;
    Texture2D *fish;
    Texture2D *faster_fish;
    Texture2D *coin;
    Texture2D *star_yellow;
    Texture2D *star_green;
    Texture2D *star_red;
    Texture2D *last_star;
    Texture2D *axe_trap;
    Texture2D *circular_saw;
    Texture2D *blue_flame;
    Texture2D *fire_flame;
    Texture2D *spike;
    Texture2D *spike_platform;
    Texture2D *spike_block;
    Texture2D *float_platform;
    Texture2D *bridge;
    Texture2D *bouncepad_small;
    Texture2D *bouncepad_medium;
    Texture2D *bouncepad_high;
    Texture2D *vine_green;
    Texture2D *vine_brown;
    Texture2D *ladder;
    Texture2D *rope;
    Texture2D *rail;
    Texture2D *player;
} EntityTextures;

/* ------------------------------------------------------------------ */
/* EditorCamera — viewport position and zoom within the level canvas   */
/* ------------------------------------------------------------------ */

/*
 * EditorCamera — controls what portion of the level is visible on the canvas.
 *
 * x    : horizontal scroll offset in world-space logical pixels.
 *         x = 0 shows the left edge of the level; increasing x pans right.
 * y    : vertical scroll offset in world-space logical pixels.  At 1x and
 *         2x the 300-px-tall world fits in the canvas and y stays 0; at 3x
 *         and 5x it does not, and y lets the designer pan down to the floor.
 * zoom : scale factor for rendering (1.0 = native logical size, 2.0 = 2x).
 *         The canvas maps world coordinates to screen coordinates via:
 *           screen_x = (world_x - camera.x) * zoom
 *           screen_y = (world_y - camera.y) * zoom + TOOLBAR_H
 *
 * All fields use float because the camera can pan smoothly at sub-pixel
 * granularity (same reason the game uses float for entity positions).
 * canvas_clamp_camera keeps x and y inside the world.
 */
typedef struct {
    float x;     /* horizontal scroll in world-space logical pixels */
    float y;     /* vertical scroll in world-space logical pixels   */
    float zoom;  /* render scale factor (1.0 = 1:1, 2.0 = double size) */
} EditorCamera;

/* ------------------------------------------------------------------ */
/* EditorState — the single source of truth for the entire editor      */
/* ------------------------------------------------------------------ */

/*
 * EditorState — all data the editor owns, passed by pointer everywhere.
 *
 * Mirrors the game's design pattern: one struct holds the window, renderer,
 * fonts, textures, level data, and UI state.  Every editor function takes
 * a pointer to EditorState so it can read and modify shared state without
 * global variables.
 *
 * In C, passing a struct by pointer (EditorState *es) lets the called
 * function modify the original struct in place.  If we passed by value,
 * the function would receive a copy and changes would be lost.
 */
/*
 * EditorDrag — moving entities with the Select tool (tools_drag.c).
 *
 * A drag starts at mouse-down on an entity.  The entity is remembered by
 * (type, index), and everything the drag moves (the grabbed entity alone,
 * or the whole multi-selection) is listed in items, with each one's
 * placement at mouse-down in befores.  Every motion event recomputes the
 * positions from those originals (no drift), and mouse-up records them as
 * the undo step's "before".
 *
 * grab_x/y is the cursor's offset from the entity's top-left corner at
 * mouse-down, so the entity does not jump to put its corner under the
 * cursor.  moved stays 0 until the cursor travels a few pixels, so a plain
 * click selects without changing anything.  All positions are world px.
 */
typedef struct {
    int            active;        /* 1 while a drag (or a resize) is in progress */
    int            moved;         /* 1 once the cursor passed the threshold    */
    EntityType     type;          /* entity grabbed (its corner snaps)          */
    int            index;
    int            count;         /* how many entities the drag moves         */
    Selection      items[EDITOR_MAX_SELECTION];
    PlacementData  befores[EDITOR_MAX_SELECTION];
    float          start_x;       /* entity top-left at mouse-down             */
    float          start_y;
    float          grab_x;        /* cursor minus entity top-left at mouse-down */
    float          grab_y;
    float          mouse_x;       /* cursor world position at mouse-down       */
    float          mouse_y;
} EditorDrag;

/*
 * EditorPaint — the Place tool's painted row (tools.c, tools_place.c).
 * While the button is held, dragging paints a row of the palette's entity,
 * one step apart, as one undo step.
 */
typedef struct {
    int            active;        /* 1 while the button that paints is held   */
    int            grouped;       /* an undo group is open for the row        */
    int            count;         /* entities placed by this press            */
    float          x, y;          /* where the last one went (world px)       */
    PlacementData  last;          /* the last one placed, as stored           */
} EditorPaint;

/*
 * EditorResize — dragging one of a selected entity's handles
 * (editor_handles.c).
 *
 * With one entity selected and the Select tool active, the canvas draws
 * small square handles: the ends of a patrol range, the growing edge of a
 * tiled entity, a rail's corner.  A press on one starts a resize: `active`
 * is 1 until the button is released, and drag.active is 1 with it, so
 * everything that waits for a move to finish (keys, Undo, right-click, a
 * dropped file) waits for a resize too.
 *
 * handle is the EditorHandleKind grabbed, and before the entity as it was
 * at the press: every motion recomputes the value from it, Esc writes it
 * back, and the release records it as the undo step's "before".
 * grab_x/y is the pointer's offset from the handle's centre at the press
 * (world px), so the edge does not jump to the pointer, and press_x/y
 * where the press was.  moved stays 0 until the pointer has travelled a
 * few pixels, so a click on a handle changes nothing.
 */
typedef struct {
    int            active;
    int            handle;
    int            moved;
    EntityType     type;
    int            index;
    PlacementData  before;
    float          grab_x, grab_y;
    float          press_x, press_y;
} EditorResize;

/*
 * EditorBoxSelect — the rubber-band selection (tools.c).
 *
 * A Select-tool press on empty canvas starts a box from (x0, y0) to the
 * cursor (x1, y1), in world px; `active` is 1 until the release.  On
 * release every entity the box touches is selected; with Shift held they
 * are added to the current selection (additive).
 */
typedef struct {
    int   active;
    int   additive;
    float x0, y0, x1, y1;
} EditorBoxSelect;

/*
 * EditorEntityList — the Entities list (Ctrl+F, editor_entity_list.c).
 *
 * It takes the place of Level Config and the palette in the right column
 * while it is open.  Its rows are worked out from the level on every frame,
 * so nothing here names an entity: only the search text, and how far the
 * rows are scrolled (pixels).
 */
typedef struct {
    int      open;
    char     filter[48];
    UIScroll scroll;
} EditorEntityList;

/*
 * EditorNudge — the last arrow-key nudge (tools_nudge.c).  A quick run of
 * nudges of the same selection is one undo step: group is the undo group
 * of the last nudge, ms when it happened (clock_millis), and
 * selection_key which entities it moved.
 */
typedef struct {
    int      group;
    uint32_t ms;
    uint64_t selection_key;
} EditorNudge;

/*
 * EditorPlaytest — the game running as a child process (editor_playtest.c).
 *
 * running — 1 while the game is running.  While it is, the editor hides
 * its window and shows only a minimal "Stop" overlay; the game runs in its
 * own window.  When the user clicks Stop or the game exits, running
 * returns to 0 and the editor window is restored.
 *
 * pid (POSIX) is the game's process id, for kill/waitpid; process (Windows)
 * its process handle.
 */
typedef struct {
    int            running;
#ifndef _WIN32
    int            pid;            /* pid_t stored as int for portability */
#else
    intptr_t       process;        /* process handle while playtest runs */
#endif
} EditorPlaytest;

/*
 * EditorMouse — the pointer as the editor last saw it, updated from every
 * input event (editor_events.c), and the view panning it drives.
 *
 * x, y        : cursor position in window pixels.
 * down        : 1 while the left button is held; right_down the same for
 *               the right button.
 * panning     : a middle-drag, or a left drag with Space held, is sliding
 *               the view; pan_x/pan_y is where the pointer was at the last
 *               move, and pan_button the button whose release ends it.
 * space_held  : Space is down (and no field is typing).
 */
typedef struct {
    int x;
    int y;
    int down;
    int right_down;
    int panning;
    int pan_x, pan_y;
    int pan_button;
    int space_held;
} EditorMouse;

/* The Campaign view's state (editor_campaign.c); NULL while it is closed. */
typedef struct EditorCampaign EditorCampaign;

/* The palette's groups of entity types, top to bottom (entity_meta.c says
 * which type is in which). */
typedef enum {
    EDITOR_ENTITY_CATEGORY_WORLD = 0,
    EDITOR_ENTITY_CATEGORY_COLLECTIBLES,
    EDITOR_ENTITY_CATEGORY_ENEMIES,
    EDITOR_ENTITY_CATEGORY_HAZARDS,
    EDITOR_ENTITY_CATEGORY_SURFACES,
    EDITOR_ENTITY_CATEGORY_DECORATIONS,
    EDITOR_ENTITY_CATEGORY_COUNT
} EditorEntityCategory;

/*
 * EditorPaletteView — how the palette is folded (palette.c).
 *
 * category_open : 1 for each category whose rows are shown; all start
 *                 closed and a click on a header toggles one.
 * shown_type    : the type the palette last showed while placing (-1 =
 *                 none), and shown_place whether it was placing then.  A
 *                 change opens that type's category and scrolls to its row.
 */
typedef struct {
    int category_open[EDITOR_ENTITY_CATEGORY_COUNT];
    int shown_type;
    int shown_place;
} EditorPaletteView;

/*
 * EditorConfigFoldouts — which collapsible groups of the Level Config panel
 * are open (1) or closed (0): the physics overrides and the three layer
 * lists.  properties_config.c draws and toggles them; editor_layout.c
 * measures the panel with them.
 */
typedef struct {
    int physics;
    int background_layers;
    int foreground_layers;
    int fog_layers;
} EditorConfigFoldouts;

typedef struct {
    /* Editor owns its process-wide context and logical render target. */
    RenderTexture2D frame_target;
    TextFont *font;
    /* The last complete frame, shown dimmed behind an in-window prompt
     * (dialog_choice.c): after each frame it and frame_target trade places
     * (dialog_choice_keep_frame), so no pixels are copied. drawing_target
     * is the target texture mode is bound to while a frame is being drawn
     * (NULL between frames), so a prompt that opens mid-frame can leave it
     * and bind it again. */
    RenderTexture2D prompt_backdrop;
    RenderTexture2D *drawing_target;

    /* ---- Level data (the document being edited) ---------------------- */
    /*
     * level — a mutable copy of a LevelDef that the editor modifies.
     * When saving, this struct is serialised to disk.  When loading, the
     * file contents are deserialised into this struct.  Stored by value
     * (not pointer) so the editor owns the data and can freely mutate it.
     */
    LevelDef      level;

    /* ---- Preloaded textures for entity rendering --------------------- */
    EntityTextures textures;

    /*
     * Path each level-config preview texture (sky, floor, water) was last
     * loaded from; "" until a level's path has been loaded.  A config edit
     * such as renaming the level then reloads only textures whose path
     * actually changed.  64 bytes matches the LevelDef path fields.
     */
    char           preview_sky_path[64];
    char           preview_floor_path[64];
    /* Platform tile images loaded by path for the canvas
     * (editor_platform_tile_texture); tile_cache_next is the slot reused
     * once all are taken. */
    EditorTileTexture tile_cache[EDITOR_TILE_CACHE_SIZE];
    int            tile_cache_count;
    int            tile_cache_next;
    /* The other background layers (textures.sky is layer 0) and the fog
     * layers, loaded the same way so the canvas can draw them as the game
     * does; slot 0 of preview_layers is unused. */
    Texture2D     *preview_layers[MAX_BACKGROUND_LAYERS];
    char           preview_layer_paths[MAX_BACKGROUND_LAYERS][64];
    ImageMetrics   preview_layer_metrics[MAX_BACKGROUND_LAYERS];
    int            preview_layer_has_metrics[MAX_BACKGROUND_LAYERS];
    Texture2D     *preview_fog[MAX_FOG_TEXTURES];
    char           preview_fog_paths[MAX_FOG_TEXTURES][64];
    ImageMetrics   preview_fog_metrics[MAX_FOG_TEXTURES];
    int            preview_fog_has_metrics[MAX_FOG_TEXTURES];

    /* ---- Viewport ---------------------------------------------------- */
    EditorCamera   camera;

    /* ---- Tool and selection state ------------------------------------- */
    EditorTool     tool;          /* active interaction mode (select/place/delete)  */
    /*
     * The selection.  `selection` is the primary entity: the one the
     * properties panel shows and a drag grabbed (-1 = nothing selected).
     * selection_more lists the other selected entities of a multi-selection
     * (Shift+click, box select).  Code that changes the selection goes
     * through the editor_select_* helpers in entity_meta.c, which keep the
     * two consistent; index shifts after inserts and removals update both.
     */
    Selection      selection;
    Selection      selection_more[EDITOR_MAX_SELECTION - 1];
    int            selection_more_count;
    EntityType     palette_type;  /* entity type chosen in the palette for placing  */

    /* ---- Undo / redo ------------------------------------------------- */
    /*
     * undo — pointer to a heap-allocated UndoStack (defined in undo.h).
     * Using a pointer here instead of embedding by value keeps EditorState
     * small and allows undo.c to manage its own memory layout.  The editor
     * allocates this at init and frees it at cleanup.
     */
    UndoStack     *undo;

    /* ---- Clipboard (copy/paste) ---------------------------------------- */
    /*
     * clipboard — snapshots of the entities the last Ctrl+C copied (0 = the
     * clipboard is empty).  Ctrl+V adds a copy of each, offset from the
     * originals; see EditorClipboardItem for how rail riders keep their rail.
     */
    EditorClipboardItem clipboard[EDITOR_MAX_SELECTION];
    int            clipboard_count;

    /* ---- File I/O ----------------------------------------------------- */
    /*
     * file_path — the path to the currently open level file.
     * A fixed 1024-byte buffer avoids heap allocation for a simple file path.
     * An empty string (file_path[0] == '\0') means "untitled, never saved".
     */
    char           file_path[EDITOR_PATH_MAX];
    /*
     * file_target — the real file read when file_path was opened.  It
     * differs from file_path only when file_path is a symlink.  Save follows
     * that link only while it still points here: the user loaded this file,
     * so updating it is expected; any other target is a file they never saw.
     * Empty when the document did not come from reading file_path.
     */
    char           file_target[EDITOR_PATH_MAX];
    char           autosave_path[EDITOR_PATH_MAX];
    char           playtest_path[EDITOR_PATH_MAX];
    char           recovery_original_path[EDITOR_PATH_MAX];
    char           preference_root[EDITOR_PATH_MAX];
    char           recovery_root_path[EDITOR_PATH_MAX];
    uint64_t       recovery_document_id;
    uint64_t       pending_recovery_id;
    EditorRecoveryEntry recovery_entries[EDITOR_MAX_RECOVERY_ENTRIES];
    int            recovery_entry_count;
    char           recent_path[EDITOR_PATH_MAX];
    char           settings_path[EDITOR_PATH_MAX]; /* editor_settings.txt */
    char           recent_files[5][EDITOR_PATH_MAX];
    int            recent_file_count;
    char           status_message[160];
    uint32_t       status_set_ms;    /* clock_millis() when status_message was set */
    uint32_t       last_autosave_ms; /* last autosave *attempt*, success or not   */

    /*
     * The most recent version of this document that passed validation.
     * Recovery snapshots must be loadable, and loading validates, so while
     * the live level has errors autosave writes this copy instead.  The id
     * ties it to one document: a copy from a previously open file is never
     * written into another file's recovery slot.
     */
    LevelDef       last_valid_level;
    uint64_t       last_valid_document_id;
    int            last_valid_level_set;

    /* Save-point tracking.  Hash covers document content, not editor UI. */
    uint64_t       saved_document_hash;
    int            saved_document_hash_valid;
    SerializerFileFingerprint source_fingerprint;
    EditorSourceState source_state;

    /*
     * modified — dirty flag, set to 1 whenever the level changes.
     * Cleared to 0 on save.  The title bar shows an asterisk (*) and the
     * quit handler prompts to save when modified is true.
     */
    int            modified;

    /* One UI commit in flight; owned by editor_undo_apply.c. */
    int            change_tracking_kind;
    int            pending_change_valid;
    int            pending_widget_id;
    int            pending_entity_type;
    int            pending_entity_index;
    PlacementData  pending_entity_before;
    char           pending_text_before[256];
    LevelConfigSnapshot pending_config_before;

    /*
     * The shared field being typed into while several entities of one type
     * are selected (properties_entities.c remembers it when it draws the
     * active row).  Enter and Tab apply a value there to every selected
     * entity at once; any other way of leaving the field (a click on the
     * canvas, Ctrl+S, Undo...) goes through editor_finish_field_edit, which
     * reads these to do the same.  shared_field_id is the widget id, 0 when
     * no shared field is being edited.
     */
    int            shared_field_id;
    int            shared_field_type;     /* EntityType of the selection  */
    const char    *shared_field_key;      /* the TOML key, for the status */
    size_t         shared_field_offset;   /* where the value is ...       */
    size_t         shared_field_size;     /* ... and how many bytes       */

    /* 1 while the window's close request is being handled (the quit's
     * own questions: save, discard, a campaign's edits).  Closing the
     * window again while one of those is up just cancels it; closing it
     * while any other prompt is up cancels that prompt and then quits
     * as usual (dialog_choice.c). */
    int            quitting;
    /* 1 while an in-window prompt (dialog_choice.c) is showing: a second
     * one is never stacked on top of it. */
    int            prompt_open;

    EditorValidationReport validation_report;
    EditorLoadReport load_report;   /* why the last Open failed */

    /* The Campaign view (Ctrl+M / the Campaign button), drawn over the
     * canvas while it is open; NULL when it is closed. */
    EditorCampaign *campaign;
    uint64_t validated_document_hash;
    uint32_t last_validation_ms;
    int validation_cache_valid;
    /* Set by editor_run_frame() for the duration of canvas_render() so
     * canvas_check() reuses validated_document_hash instead of hashing the
     * whole level twice per frame (0 outside -> direct fallback hashes fresh). */
    int frame_document_hash_valid;
    /* canvas_render's preview and runtime checks of the document with this
     * hash (see canvas_check in canvas.c), so an unchanged level is not
     * checked again on every frame and every banner hover. */
    struct {
        int      valid;
        uint64_t hash;
        int      preview_failed;
        int      runtime_failed;
        char     error[128];   /* the first failed check's message */
    } canvas_check;

    /* ---- UI toggles --------------------------------------------------- */
    int            show_grid;     /* 1 = draw grid lines on the canvas         */
    int            show_fog;      /* 1 = draw the level's fog over the canvas  */
    int            high_contrast; /* 1 = ui.style is UI_STYLE_HIGH_CONTRAST     */
    /* 1 = placing and dragging snap to the TILE_SIZE grid (key S).  Holding
     * Shift inverts it for one click or drag.  input_mods are the modifier
     * keys of the latest mouse event, which tools and the ghost read. */
    int            snap_to_grid;
    int            input_mods;
    EditorFocusArea focus_area;   /* where the last left click landed */
    /* The validation list in the Level Config panel: its scroll in rows,
     * and the text of the row (or load-problem row) clicked last, which
     * Ctrl+C copies. */
    UIScroll       message_scroll;
    char           selected_message[EDITOR_VALIDATION_MESSAGE_LEN];
    int            running;       /* 1 = main loop active, 0 = exit requested  */
    int            frame_rate;    /* cap editor_pace_frames set last; 0 = none yet */
    uint32_t       last_input_ms; /* clock_millis() of the last input (editor_note_input) */
    int            minimap_dragging; /* a press on the overview strip is held */
    int            shortcut_sheet_open;  /* F1 shortcut list shown (editor_shortcuts.c) */
    int            shortcut_sheet_press; /* the click that closed it awaits its release */
    /* Side panels scrolled in pixels; each keeps its own trackpad remainder. */
    UIScroll       config_scroll;
    UIScroll       palette_scroll;
    /* The selection's properties, when taller than their panel: the
     * offset, the content height the last frame measured, and which
     * selection that was (a new one starts at the top). */
    UIScroll       props_scroll;
    int            props_content_h;
    long long      props_scroll_key;
    /* Trackpads report the wheel in fractions of a notch: Ctrl+wheel zoom
     * waits until they add up to one whole notch. */
    float          zoom_wheel_accum;
    int            panel_open;    /* 1 = properties panel expanded, 0 = collapsed  */
    int            config_open;   /* 1 = level config panel expanded, 0 = collapsed */
    EditorConfigFoldouts config_foldout; /* its collapsible groups            */
    int            palette_open;  /* 1 = palette panel expanded, 0 = collapsed      */
    EditorPaletteView palette_view; /* its open categories (palette.c)        */
    int            debug_play;   /* 1 = launch game with --debug when playing      */
    int            pending_action; /* EditorPendingAction queued by chrome buttons  */

    /* ---- Mouse state (updated every frame from input commands) -------- */
    EditorMouse    mouse;

    /* ---- Drag state (moving entities with the Select tool) ------------- */
    EditorDrag     drag;
    /* Place tool: painting a row of entities while the button is held. */
    EditorPaint    paint;
    /*
     * Where the last Select click landed (world px) when it selected
     * something without moving it.  A second click on that same spot steps
     * to the next entity underneath, like Alt+click does.
     */
    int            last_click_valid;
    float          last_click_x;
    float          last_click_y;

    /* ---- Resize handles (editor_handles.c) ----------------------------- */
    EditorResize   resize;

    /* ---- Entity list (editor_entity_list.c) ---------------------------- */
    EditorEntityList entity_list;

    /* ---- Box (rubber-band) selection ---------------------------------- */
    EditorBoxSelect box;

    /* ---- Arrow-key nudges (tools_nudge.c) ------------------------------ */
    EditorNudge    nudge;

    /* ---- Play-test state (editor_playtest.c) --------------------------- */
    EditorPlaytest playtest;

    /* ---- Immediate-mode UI state ------------------------------------- */
    /*
     * ui — per-frame input snapshot and retained state for the IMGUI widgets.
     *
     * Stores the renderer/font pointers (set once at init), per-frame input
     * (mouse position, clicks, key events, text input), and retained state
     * for active text fields and open dropdowns.  Every widget function
     * reads from this struct to decide what to draw and whether the user
     * interacted with it.
     */
    UIState        ui;
} EditorState;

/* ------------------------------------------------------------------ */
/* Editor lifecycle functions                                           */
/* ------------------------------------------------------------------ */

/*
 * editor_init — Create the editor window, renderer, and load all textures.
 *
 * Called once at startup.  Initialises every field in EditorState, opens
 * a raylib window at EDITOR_W x EDITOR_H, loads entity textures from the
 * shared assets/ directory, and opens the default font.
 *
 * es : pointer to the EditorState to initialise (caller allocates).
 *
 * Returns 0 on success, non-zero on fatal error.
 */
int editor_init(EditorState *es, int hidden);

int editor_load_level(EditorState *es, const char *path);

/*
 * editor_loop — Run the editor's main event/render loop until exit.
 *
 * Polls input commands (mouse, keyboard, window), updates tool interactions,
 * redraws the canvas and panel, and handles file I/O commands.
 * Returns when es->running is set to 0 (user closes the window or quits).
 *
 * es : pointer to the initialised EditorState.
 */
void editor_loop(EditorState *es);

/*
 * editor_cleanup — Release all editor resources in reverse init order.
 *
 * Frees textures, fonts, undo stack, renderer, and window.  Sets freed
 * pointers to NULL to prevent double-free errors (a project-wide safety
 * rule: every pointer is NULLed after its resource is destroyed).
 *
 * es : pointer to the EditorState to tear down.
 */
void editor_cleanup(EditorState *es);
