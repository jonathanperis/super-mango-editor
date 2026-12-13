/*
 * game.h — Public interface for the game module.
 *
 * Defines:
 *   - The compile-time constants shared across all files, by including
 *     game_constants.h (files that need only those include it directly).
 *   - The GameState struct that holds everything the game needs.
 *   - Declarations for the three functions that drive the game.
 */

/*
 * #pragma once is a non-standard but universally supported header guard.
 * It tells the compiler: "include this file only once per translation unit,
 * even if #included multiple times". Prevents duplicate-definition errors.
 */
#pragma once

/*
 * Why one big GameState (and so many includes here)?
 *
 * This project deliberately keeps every piece of live game data in one
 * struct, stored by value: entity arrays, counts, timers, camera, input
 * latches. A learner can find any value by following gs->..., the whole
 * game can be reset or replaced by working on one object, and there is no
 * hidden global state or heap graph to trace.
 *
 * Inside, GameState is split into three named parts so the path to a value
 * also says what kind of state it is (see GameState at the end):
 *   gs->world.spiders[i]      the level being simulated
 *   gs->screen.paused         the game screen around it
 *   gs->assets.textures.coin  the sprites and sounds every level uses
 *                             (borrowed from AppSession, which owns them)
 * and gs->cache points at the session's asset cache, where the level's own
 * images and music are counted in and out.
 *
 * The cost is visible below: to embed `Spider spiders[MAX_SPIDERS]` the
 * compiler must know sizeof(Spider), so game.h has to include every header
 * that defines a struct or MAX_* constant used by GameState. Those, and
 * game_constants.h, game_assets.h and game_fwd.h, are the ONLY includes
 * allowed here. Helpers a .c file merely calls (clock_millis, str_copy from
 * shared/platform.h, collision helpers, ...) are included by that .c file
 * itself, so its dependencies stay visible where they are used.
 *
 * To keep that cost contained, only files that read GameState fields
 * include game.h. A header that just passes GameState * along includes
 * game_fwd.h (the name without the contents), and levels/level.h includes
 * the entity headers it needs directly, so editing GameState recompiles
 * the gameplay code and its tests, not the editor or the serializer.
 */

#include "shared/graphics.h"        /* Texture2D, RenderTexture2D, IntRect */
#include "shared/audio.h"           /* MusicTrack pointer */
#include "game_assets.h"            /* GameAssets: shared sprites and sounds */
#include "shared/asset_cache.h"     /* AssetCache: GameState borrows the session's */
#include "game_fwd.h"               /* the GameState typedef name */
#include <stdint.h>                 /* uint32_t, uint64_t fields */

#include "player/player.h"          /* Player struct — embedded by value in GameState */
#include "surfaces/platform.h"      /* Platform struct + MAX_PLATFORMS constant */
#include "effects/water.h"          /* Water struct — animated bottom strip */
#include "effects/fog.h"            /* FogSystem struct — atmospheric fog overlay */
#include "entities/spider.h"        /* Spider struct + MAX_SPIDERS constant */
#include "entities/fish.h"          /* Fish struct + MAX_FISH constant */
#include "collectibles/coin.h"      /* Coin struct + MAX_COINS constant */
#include "surfaces/vine.h"          /* VineDecor struct + MAX_VINES constant */
#include "surfaces/bouncepad.h"     /* Bouncepad struct + MAX_BOUNCEPADS_SMALL/MEDIUM/HIGH */
#include "screens/hud.h"            /* Hud struct — HUD display resources */
#include "effects/parallax.h"       /* ParallaxSystem — multi-layer scrolling background */
#include "surfaces/rail.h"          /* Rail, RailTile — rail path system */
#include "hazards/spike_block.h"    /* SpikeBlock — rail-riding hazard entity */
#include "surfaces/float_platform.h"/* FloatPlatform — hovering/crumble/rail surfaces */
#include "surfaces/bridge.h"        /* Bridge — tiled crumble walkway */
#include "entities/jumping_spider.h"/* JumpingSpider — jumping patrol enemy */
#include "entities/bird.h"          /* Bird — slow sine-wave sky patrol */
#include "entities/faster_bird.h"   /* FasterBird — fast sine-wave sky patrol */
#include "collectibles/health_star.h"/* HealthStar — yellow/green/red heart pickups */
#include "hazards/axe_trap.h"       /* AxeTrap — swinging/spinning axe hazard */
#include "hazards/circular_saw.h"   /* CircularSaw — fast rotating patrol hazard */
#include "hazards/blue_flame.h"     /* BlueFlame — erupting fire hazard from sea gaps */
#include "surfaces/ladder.h"        /* LadderDecor — climbable ladder */
#include "surfaces/rope.h"          /* RopeDecor — climbable rope */
#include "entities/faster_fish.h"   /* FasterFish — fast variant of jumping fish */
#include "collectibles/last_star.h" /* LastStar — end-of-level collectible */
#include "hazards/spike.h"          /* SpikeRow — static ground spike hazards */
#include "hazards/spike_platform.h" /* SpikePlatform — elevated spike hazard surface */
#include "core/debug.h"             /* DebugOverlay — debug collision/FPS/log overlay */

/* ------------------------------------------------------------------ */
/* Constants                                                           */
/* ------------------------------------------------------------------ */

/*
 * Window size, logical resolution, TILE_SIZE, FLOOR_Y, GRAVITY, floor-gap
 * and level limits, and camera tuning live in game_constants.h, so files
 * that need only those numbers can include it without the rest of this
 * header.
 */
#include "game_constants.h"

typedef enum {
    CHECKPOINT_FEEDBACK_NONE = 0,
    CHECKPOINT_FEEDBACK_SAVED,
    CHECKPOINT_FEEDBACK_RESPAWN
} CheckpointFeedbackKind;

/* ------------------------------------------------------------------ */
/* GameState — the single source of truth for everything the game owns */
/* ------------------------------------------------------------------ */

/*
 * Camera — tracks the horizontal scroll position of the viewport.
 *
 * cam.x is the left edge of the visible window in world coordinates.
 * To convert a world-space x to a screen-space x: screen_x = world_x - cam.x
 * The camera lerps toward a target that keeps the player centered, with a
 * directional lookahead offset. It clamps at the world boundaries so the
 * black void beyond WORLD_W is never shown.
 */
typedef struct {
    float x;   /* left edge of the visible window in world-space logical pixels */
} GameCamera;

typedef struct {
    const void *current_level;  /* pointer to the active LevelDef          */
    int         fog_enabled;    /* 1 = fog rendering active, 0 = disabled */
    int         water_enabled;  /* 1 = water strip rendered, 0 = disabled */
    int         world_w;        /* level width in pixels                  */
} LevelRuntime;

typedef struct {
    int score_per_life;  /* score threshold for bonus life      */
    int coin_score;      /* points awarded per coin collected   */
} GameRules;

/*
 * GameLoopState — bookkeeping for the fixed-step frame loop (game_timing.c).
 *
 * Real time between frames is added to `accumulator`; the simulation then
 * consumes it in steps of exactly 1/TARGET_FPS seconds. Leftover time (less
 * than one step) waits for the next frame.
 */
/*
 * GameMoverPrev — where each moving thing was before the latest fixed step.
 *
 * Drawing reads it so a fast display can place a sprite between two steps;
 * the simulation never does. One array per kind, holding only the floats
 * that are blended, in the order the kind's row of s_movers lists them
 * (core/game_movers.c). The comment beside each array names them.
 */
typedef struct {
    float spiders[MAX_SPIDERS];                         /* x                 */
    float jumping_spiders[MAX_JUMPING_SPIDERS][2];      /* x, y              */
    float birds[MAX_BIRDS];                             /* x (y follows it)  */
    float faster_birds[MAX_FASTER_BIRDS];               /* x                 */
    float fish[MAX_FISH][2];                            /* x, y              */
    float faster_fish[MAX_FASTER_FISH][2];              /* x, y              */
    float spike_blocks[MAX_SPIKE_BLOCKS][3];            /* x, y, spin angle  */
    float float_platforms[MAX_FLOAT_PLATFORMS][2];      /* x, y              */
    float circular_saws[MAX_CIRCULAR_SAWS][3];          /* x, y, spin angle  */
    float axe_traps[MAX_AXE_TRAPS];                     /* angle, degrees    */
    float blue_flames[MAX_BLUE_FLAMES][2];              /* y, angle          */
    float fire_flames[MAX_FIRE_FLAMES][2];              /* y, angle          */
    float bridges[MAX_BRIDGES][MAX_BRIDGE_BRICKS];      /* each brick's drop */
} GameMoverPrev;

typedef struct {
    double prev_time;      /* GetTime() seconds when the previous frame began   */
    double accumulator;    /* real seconds waiting to be simulated              */
    int    clock_started;  /* 0 = no previous frame time yet (first frame)      */
    int    fp_prev_riding; /* float platform player stood on last step          */
    int    smoke_frames_run; /* frames actually executed by a smoke run         */
    /* Render-only: positions before the latest fixed step, so a frame between
     * two steps can be drawn between them. The simulation never reads these
     * (game_timing_render_view and the layer renderers do). */
    float  prev_player_x, prev_player_y, prev_camera_x;
    int    has_prev;         /* 1 once a step has recorded the values above   */
    GameMoverPrev movers;  /* the moving world objects (core/game_movers.h) */
} GameLoopState;

/*
 * GameRoute — requests leaving the current GameState.
 *
 * GameState owns gameplay only.  AppSession consumes these requests after the
 * frame has rendered and performs every cross-screen transition.
 */
typedef enum {
    GAME_ROUTE_NONE = 0,
    GAME_ROUTE_NEXT_LEVEL,
    GAME_ROUTE_REPLAY,
    GAME_ROUTE_LEVEL_SELECT,
    GAME_ROUTE_EXIT,
    GAME_ROUTE_FATAL,
    GAME_ROUTE_SMOKE_EXIT
} GameRoute;

/* GameCompletionState.next_phase_failed: why Next Level did not open. */
enum {
    NEXT_PHASE_LOAD_FAILED = 1, /* the next file did not load              */
    NEXT_PHASE_UNAVAILABLE = 2  /* the campaign lists it as unavailable    */
};

typedef struct {
    int   complete;           /* 1 = last star collected; show overlay     */
    uint32_t level_steps;     /* active level timer, in fixed steps; read it
                                 as seconds with game_level_seconds()      */
    int   level_coin_total;   /* coins present when current level loaded   */
    int   coins_collected;    /* coins collected at completion summary     */
    int   coin_total;         /* total coins shown at completion summary   */
    float elapsed;            /* elapsed seconds shown at summary          */
    int   pending_next_phase; /* Enter/Start loads next phase              */
    int   next_phase_failed;  /* NEXT_PHASE_*: Next Level refused, hide it, say so */
    char  next_phase[256];    /* next TOML path shown/loaded               */
} GameCompletionState;

/*
 * PlatformTileCache — the level's list of platform tile images, one entry
 * per distinct path.
 *
 * Many pillars in a level share one tileset (02_lugio_02 draws 23 of them
 * from stone_platform.png). Decoding that PNG once per pillar wasted load
 * time and GPU memory, so level_loader.c keeps one entry per path: the entry
 * holds one reference to the image in the asset cache (gs->cache) and every
 * Platform::tex naming that path borrows the pointer.
 * An entry whose image failed to load keeps texture == NULL, so the warning
 * prints once per level load and the file is not read again until the next.
 */
#define PLATFORM_TILE_PATH_SIZE 64  /* same capacity as PlatformPlacement::tile_path */
typedef struct {
    char       path[PLATFORM_TILE_PATH_SIZE];
    Texture2D *texture;   /* held from the asset cache; NULL when loading failed */
    int        in_use;    /* scratch mark while a new level is applied   */
} PlatformTile;

typedef struct {
    PlatformTile tiles[MAX_PLATFORMS]; /* at most one per platform */
    int          count;
} PlatformTileCache;

/* TextureResources, AudioResources and GameAssets are in game_assets.h. */

/*
 * GameWorld — the level being played.
 *
 * Everything here describes the level as it is played: what is in it,
 * where it is, and how the player is doing. The fixed-step update reads
 * and writes it, and a lost life or Retry resets parts of it. "What
 * happens to a spider each frame" happens to gs->world.spiders[i]. The
 * level's own scenery images (parallax layers,
 * fog, water strip, platform tiles) are held here too, because they are
 * acquired and replaced together with the level. "Held" means the world has
 * one reference to each in the asset cache (gs->cache), which owns them.
 */
typedef struct GameWorld {
    /* ---- Which level, and its level-wide settings ------------------- */
    char          level_path[GAME_LEVEL_PATH_MAX]; /* TOML level to load (--level flag) */
    void         *level_def;   /* owned active LevelDef backing storage   */
    uint64_t      source_level_hash; /* source bytes corresponding to active LevelDef */
    LevelRuntime  runtime;     /* active LevelDef pointer, level width, effect flags */
    GameRules     rules;       /* score/life and collectible rule values             */

    /* ---- The player and the camera that follows them -------------------- */
    Player        player;      /* the player, stored by value (not a pointer) */
    GameCamera    camera;      /* viewport scroll position; updated every frame*/

    /* ---- Scenery and music: acquired with the level, held here ----------- */
    ParallaxSystem parallax;   /* multi-layer scrolling background            */
    Texture2D    *floor_tile;  /* the level's floor tileset; NULL = the shared
                                  default, gs->assets.textures.floor_tile    */
    Water         water;        /* animated water strip at the bottom of screen*/
    FogSystem     fog;         /* atmospheric fog overlay — topmost layer      */
    MusicTrack   *music;       /* the level's music stream; NULL = silence    */

    /* ---- Static geometry ------------------------------------------------- */
    Platform      platforms[MAX_PLATFORMS]; /* one-way pillar definitions     */
    int           platform_count;           /* how many platforms are active  */
    PlatformTileCache platform_tiles;       /* holds the textures platforms borrow */
    int           floor_gaps[MAX_FLOOR_GAPS]; /* left-edge x of each floor gap     */
    int           floor_gap_count;           /* number of active floor gaps       */
    Rail          rails[MAX_RAILS];/* level rail loop definitions                 */
    int           rail_count;      /* number of active rail loops                 */

    /* ---- Enemies --------------------------------------------------------- */
    Spider        spiders[MAX_SPIDERS]; /* ground-patrol enemy instances      */
    int           spider_count;         /* number of active spiders           */
    JumpingSpider jumping_spiders[MAX_JUMPING_SPIDERS]; /* jump-patrol enemies*/
    int           jumping_spider_count; /* number of active jumping spiders   */
    Bird          birds[MAX_BIRDS]; /* slow sine-wave sky patrol enemies      */
    int           bird_count;       /* number of active birds                 */
    FasterBird    faster_birds[MAX_FASTER_BIRDS]; /* fast sky patrol enemies  */
    int           faster_bird_count; /* number of active faster birds         */
    Fish          fish[MAX_FISH]; /* jumping water enemy instances             */
    int           fish_count;      /* number of active fish                     */
    FasterFish    faster_fish[MAX_FASTER_FISH]; /* fast jumping fish enemies   */
    int           faster_fish_count;     /* number of faster fish placed       */

    /* ---- Hazards --------------------------------------------------------- */
    SpikeBlock    spike_blocks[MAX_SPIKE_BLOCKS]; /* rail-riding hazard instances */
    int           spike_block_count;              /* number of active blocks      */
    AxeTrap       axe_traps[MAX_AXE_TRAPS]; /* swinging/spinning axe hazards  */
    int           axe_trap_count;        /* number of axe traps placed         */
    CircularSaw   circular_saws[MAX_CIRCULAR_SAWS]; /* fast patrol saw hazards */
    int           circular_saw_count;    /* number of circular saws placed     */
    BlueFlame     blue_flames[MAX_BLUE_FLAMES]; /* erupting fire hazards from gaps */
    int           blue_flame_count;     /* number of blue flames placed        */
    BlueFlame     fire_flames[MAX_FIRE_FLAMES]; /* erupting fire hazards (fire variant) */
    int           fire_flame_count;     /* number of fire flames placed        */
    SpikeRow      spike_rows[MAX_SPIKE_ROWS]; /* static ground spike hazards  */
    int           spike_row_count;       /* number of spike rows placed        */
    SpikePlatform spike_platforms[MAX_SPIKE_PLATFORMS]; /* elevated spike surfs*/
    int           spike_platform_count;  /* number of spike platforms placed   */

    /* ---- Surfaces and climbables ------------------------------------------ */
    FloatPlatform  float_platforms[MAX_FLOAT_PLATFORMS];    /* hovering surface instances        */
    int            float_platform_count;                    /* number of float platforms placed  */
    Bridge        bridges[MAX_BRIDGES];/* tiled crumble walkway instances      */
    int           bridge_count;        /* number of active bridges             */
    Bouncepad     bouncepads_medium[MAX_BOUNCEPADS_MEDIUM]; /* wood pads             */
    int           bouncepad_medium_count;     /* number of medium bouncepads         */
    Bouncepad     bouncepads_small[MAX_BOUNCEPADS_SMALL];   /* green pads            */
    int           bouncepad_small_count;      /* number of small bouncepads          */
    Bouncepad     bouncepads_high[MAX_BOUNCEPADS_HIGH];     /* red pads              */
    int           bouncepad_high_count;       /* number of high bouncepads           */
    VineDecor     vines[MAX_VINES]; /* static scenery vine instances               */
    int           vine_count;       /* number of vine decorations placed           */
    LadderDecor   ladders[MAX_LADDERS]; /* climbable ladder instances             */
    int           ladder_count;    /* number of ladders placed                    */
    RopeDecor     ropes[MAX_ROPES];/* climbable rope instances                    */
    int           rope_count;      /* number of ropes placed                      */

    /* ---- Collectibles ---------------------------------------------------- */
    Coin          coins[MAX_COINS]; /* collectible coin instances             */
    int           coin_count;       /* number of coins placed                */
    HealthStar    star_yellows[MAX_STAR_YELLOWS]; /* yellow health stars           */
    int           star_yellow_count;     /* number of star yellows placed       */
    HealthStar    star_greens[MAX_STAR_GREENS];   /* green health stars            */
    int           star_green_count;      /* number of star greens placed        */
    HealthStar    star_reds[MAX_STAR_REDS];       /* red health stars              */
    int           star_red_count;        /* number of star reds placed          */
    LastStar      last_star;             /* end-of-level collectible           */

    /* ---- Health, lives and score ------------------------------------------ */
    int           hearts;      /* current hit points (0–MAX_HEARTS)           */
    int           lives;       /* remaining lives; <0 triggers game over      */
    int           score;       /* cumulative score from collecting coins      */
    int           score_life_next; /* next bonus threshold; 0 = score ceiling reached */
    int           level_score_start; /* score when this level began (profile results) */

    /* ---- Checkpoints and simulated time ----------------------------------- */
    float         respawn_x;      /* resolved respawn placement x               */
    float         respawn_y;      /* resolved respawn placement y               */
    int           checkpoint_index; /* authored checkpoint index, -1 before one */
    CheckpointFeedbackKind checkpoint_feedback_kind; /* explicit HUD cue reason */
    uint32_t      checkpoint_feedback_until; /* cue expiry, game_checkpoint_clock_ms time */
    int           legacy_checkpoint_screen; /* last automatic screen boundary   */
    uint32_t      sim_steps;   /* fixed steps simulated since the level was
                                  applied; a pause runs none, so it stops  */
} GameWorld;

/*
 * GameScreen — everything about this game screen that is not the level.
 *
 * AppSession shows one screen at a time: the start menu or a GameState.
 * This part holds the screen's canvas and HUD, its pause, game-over and
 * completion overlays, the route it asks the session to take, the frame
 * loop's clock, input latches, the replay script feeding it, the debug
 * tools, and the options the session opened it with.
 */
typedef struct {
    /* ---- Canvas, HUD and controller ------------------------------------- */
    RenderTexture2D frame_target; /* owned logical canvas; session owns window */
    Hud           hud;         /* HUD display: hearts, lives, score           */
    int           controller;  /* raylib device index + 1; zero means none    */

    /* ---- Flow: running, routes, overlays ------------------------------- */
    int           running;     /* active game frame flag; session owns routes  */
    GameRoute     route;       /* explicit request consumed by AppSession      */
    int           game_over;   /* 1 = game-over overlay awaiting restart      */
    int           paused;      /* 1 = pause overlay active; physics/music frozen */
    unsigned int  pause_reasons; /* bitmask of active pause reasons             */
    GameCompletionState completion; /* timer, summary, and next-phase state   */
    int           terminal_action_index; /* focused terminal action row        */
    GameLoopState loop;        /* frame loop scratch state for native/WASM loops */

    /* ---- Input ----------------------------------------------------------- */
    unsigned int  input_release_keyboard_mask;   /* keys held across a route    */
    unsigned int  input_release_controller_mask; /* buttons held across a route */
    int           input_release_latched;         /* physical input gate active   */

    /* ---- How the session opened this screen ---------------------------- */
    int           smoke_test_frames; /* >0 = exit after this many frames     */
    /* Why game_init could not open the level, for the menu to show (for
     * example "Missing file: spike.png"); "" when it did not say. */
    char          load_error[96];
    unsigned int  random_seed;
    /* --start-x / --start-checkpoint (levels/level_start.h): where the
     * first attempt at world.level_path starts.  start_kind is a
     * LevelStartKind; 0 is the level's own start. */
    int           start_kind;
    float         start_x;
    int           start_checkpoint;

    /* ---- Scripted replay input ------------------------------------------ */
    char          replay_script_path[256]; /* optional replay script name     */
    char          replay_dir[GAME_LEVEL_PATH_MAX]; /* replay script folder; "" = default */
    unsigned int  replay_input_mask; /* replay keys active for this frame    */
    unsigned int  replay_held_mask;  /* replay keys held across frames       */
    int           replay_frame; /* current deterministic replay frame     */
    struct GameReplayEvent *replay_events; /* owned parsed replay, NULL in normal play */
    int           replay_event_count;
    int           replay_cursor;

    /* ---- Player profile, settings, time trial ---------------------------- */
    struct GameProfile *profile; /* borrowed from the owning AppSession */
    struct SettingsMenu *settings_menu; /* borrowed; screen cleanup releases its textures */
    char profile_level_key[256];
    int profile_completion_recorded;
    int resumed;        /* 1 = this run started from a saved Continue point */
    /* 1 = this attempt began at a --start-x / --start-checkpoint point: a
     * playtest of part of the level, so it records no best result, ghost or
     * Continue point. Retry, Replay and Next Level start whole attempts. */
    int start_point_run;
    struct GameGhost *ghost; /* owned time-trial recorder and best run; NULL without a profile */

    /* ---- Debug tools ------------------------------------------------------ */
    int           debug_mode;  /* 1 = debug overlays active (--debug flag)   */
    DebugOverlay  debug;       /* FPS counter, collision vis, event log      */
    struct {
        int frozen, step_requested, slow_mode, physics_field, entity_index;
        int show_keys;                    /* F5 toggles the key help panel   */
        uint64_t tuning_visible_until;    /* clock_millis() deadline for the
                                             tuning line after F6/F7/-/+    */
        int authored_cached;              /* 1 = authored_physics is valid   */
        const void *authored_level;       /* cached LevelDef pointer         */
        uint64_t authored_hash;           /* cached source_level_hash        */
        float authored_physics[9];        /* baseline INSPECTOR_PHYSICS_COUNT*/
    } inspector;
    struct GameExperiment *experiment; /* owned opt-in capture/replay */
    /* Quick coin pickups raise the chime's pitch; audio only, read from
     * world.sim_steps and never by the simulation (collectibles/coin.h). */
    CoinStreak    coin_streak;
} GameScreen;

/*
 * GameState — one game screen: its world, its screen state and its assets.
 *
 * The three parts answer "what kind of state is this?":
 *   gs->world    the level being played (player, entities, camera, score)
 *   gs->screen   the screen around it (HUD, overlays, routes, replay, debug)
 *   gs->assets   the sprites and sounds every level uses
 *
 * This GameState owns world and screen. The sprites in assets outlive it:
 * AppSession loads one GameAssets for the whole run and copies it into
 * every game it opens (session_make_game), so gs->assets holds the same
 * pointers as the session's copy, borrowed, and game_cleanup leaves them
 * alone. A GameState started without a session (the tests do this) finds
 * its assets empty, so game_init loads a private set and sets owns_assets;
 * only then does game_cleanup unload them.
 *
 * cache is the session's asset cache (shared/asset_cache.h). The files that
 * depend on the level, and the player sheet, HUD icon and font, are acquired
 * from it and released to it, so they too can outlive this GameState: a
 * Replay's new game finds them still loaded. The pointer is borrowed; NULL
 * (a game without a session) makes every acquire load a private copy.
 */
typedef struct GameState {
    GameWorld  world;
    GameScreen screen;
    GameAssets assets;       /* the shared sprites and sounds (see above)   */
    int        owns_assets;  /* 1 = game_init loaded assets; 0 = borrowed   */
    AssetCache *cache;       /* borrowed from AppSession; NULL = load directly */
} GameState;

#define GAME_STATE_SIZE_BUDGET (44 * 1024)
_Static_assert(sizeof(GameState) <= GAME_STATE_SIZE_BUDGET,
               "GameState outgrew its size budget; keep live world state compact");

/* ------------------------------------------------------------------ */
/* Function declarations                                               */
/* These tell the compiler "these functions exist". Any file that       */
/* includes this header can call them.                                  */
/* ------------------------------------------------------------------ */

/* Create the logical render target and load screen-owned resources. */
int game_init(GameState *gs);

/* Execute one game frame. Returns 1 only after presentation. */
int game_frame(GameState *gs);

/* Free every resource owned by the game in reverse-init order. */
void game_cleanup(GameState *gs);

/* Load the next phase/level when last_star is collected with next_phase set. */
int game_load_next_phase(GameState *gs);

/* Snapshot end-of-level stats and show the completion summary overlay. */
void game_complete_level(GameState *gs);
