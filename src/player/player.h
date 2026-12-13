/*
 * player.h — Public interface for the player module.
 *
 * Defines the Player data structure and declares the five functions
 * that manage a player's full lifecycle: init, input, update, render, cleanup.
 */
#pragma once

#include "../shared/graphics.h"
#include "../shared/audio.h"
#include "../shared/asset_cache.h"      /* AssetCache — player_init asks it for the sprite sheet */
#include "../surfaces/platform.h"       /* Platform, MAX_PLATFORMS — needed for player_update signature */
#include "../surfaces/bouncepad.h"      /* Bouncepad — needed for player_update signature */
#include "../surfaces/float_platform.h" /* FloatPlatform — needed for player_update signature */
#include "../surfaces/bridge.h"         /* Bridge — needed for player_update signature */
#include "../hazards/spike_platform.h"  /* SpikePlatform — needed for player_update signature */
#include "../surfaces/vine.h"           /* VineDecor — needed for climbing input + update  */
#include "../surfaces/ladder.h"         /* LadderDecor — climbable, same mechanics as vine */
#include "../surfaces/rope.h"           /* RopeDecor — climbable, same mechanics as vine   */

/* Width and height of one sprite frame in the sheet (pixels).  The player
 * is drawn at this size, so it is also the player's on-screen size: the
 * editor draws the spawn marker this big, and level_start.c centres a
 * start point's sprite in its tile column with it. */
#define PLAYER_FRAME_W 48
#define PLAYER_FRAME_H 48

/*
 * Physics-box insets from the 48×48 frame to the visible character art.
 * Pixel analysis: art occupies x=15..32 (18 px), y=18..33 (16 px).
 * Public because level_start.c tests a start point against platforms with
 * the same box the player collides with.
 */
#define PLAYER_PHYS_PAD_X   15
#define PLAYER_PHYS_PAD_TOP 18

/*
 * PLAYER_FLOOR_SINK — pixels the player overlaps with the floor top.
 * Transparent padding at the bottom of the 48×48 frame would otherwise make
 * the character appear to float above the grass.
 *
 * Public because the level loader uses it too: it places the player on the
 * level's spawn point with the same formula a landing uses
 * (surface_y - h + PLAYER_FLOOR_SINK).
 */
#define PLAYER_FLOOR_SINK 16

/*
 * JUMP_VY — upward velocity a jump starts with, in px/s (negative = up).
 *
 * Public because the level validator compares bouncepads against it: a
 * player standing on a pad cannot jump (the pad keeps relaunching them), so
 * every pad must launch at least as hard as a normal jump.
 */
#define JUMP_VY  (-325.0f)

/*
 * PLAYER_HURT_TIME — seconds of invincibility after a hit. apply_damage sets
 * hurt_timer to this; while it counts down the sprite blinks and no hazard
 * or enemy can hurt the player again.
 */
#define PLAYER_HURT_TIME  1.5f

/*
 * PLAYER_KNOCKBACK_GRAB_LOCK — seconds after a hit during which the player
 * cannot grab a vine, ladder or rope. A hit knocks a climbing player off;
 * without this short pause, holding Up would grab the same climbable again
 * on the very next step and cancel the knockback.
 */
#define PLAYER_KNOCKBACK_GRAB_LOCK  0.25f

/*
 * PLAYER_JUMP_GRAB_LOCK — seconds after jump-dismounting a climbable during
 * which holding Up cannot immediately snap back onto a climbable.
 */
#define PLAYER_JUMP_GRAB_LOCK       0.20f

/*
 * AnimState — which animation sequence is currently playing.
 * The value maps directly to the sheet row (see ANIM_ROW[] in player.c).
 */
typedef enum {
    ANIM_IDLE = 0,  /* standing still:       sheet row 0, 4 frames */
    ANIM_WALK,      /* running left/right:   sheet row 1, 4 frames */
    ANIM_JUMP,      /* rising after a jump:  sheet row 2, 2 frames */
    ANIM_FALL,      /* falling under gravity: sheet row 3, 1 frame */
    ANIM_CLIMB      /* climbing a vine:      sheet row 4, 2 frames */
} AnimState;

/*
 * Player — all the data needed to represent the player character.
 *
 * Position and velocity use float (not int) so that sub-pixel movement
 * accumulated via delta time doesn't get truncated each frame.
 * We only convert to int at the very last moment when drawing.
 */
typedef struct {
    float x;            /* horizontal position in pixels (top-left corner)  */
    float y;            /* vertical   position in pixels (top-left corner)   */
    float vx;           /* horizontal velocity: pixels per second            */
    float vy;           /* vertical   velocity: pixels per second (gravity)  */
    float speed;        /* horizontal max speed in pixels per second         */
    int   w;            /* display width  of one frame in pixels (48)        */
    int   h;            /* display height of one frame in pixels (48)        */
    int   on_ground;    /* 1 if standing on the floor, 0 if airborne         */
    AnimState anim_state;       /* which animation is active (idle/walk/jump/fall) */
    int       anim_frame_index; /* current frame index within the animation       */
    float     anim_timer_ms;    /* ms accumulated in the current frame */
    int       facing_left;      /* 1 = mirror sprite horizontally                 */
    int       on_vine;          /* 1 = currently climbing a climbable, 0 = normal  */
    int       vine_index;       /* index into the climbable array being climbed   */
    int       climb_source;     /* 0 = vine, 1 = ladder, 2 = rope                */
    int       jump_held;         /* 1 = jump key still held from last jump; prevents re-jump */
    int       jump_cut_armed;    /* 1 = releasing jump shortens this rise; only a jump arms it */
    float     coyote_timer;      /* seconds of post-edge jump grace remaining                 */
    float     jump_buffer_timer; /* seconds of pre-landing jump input grace remaining         */
    int       move_dir;          /* input direction this frame: -1 = left, 0 = none, +1 = right */
    int       is_running;        /* 1 if run key (Shift / RB) is held this frame, 0 = walking  */
    int       air_is_running;    /* run state captured when the player last left the ground;
                                  * governs air accel so mid-air Shift changes have no effect   */

    /* ---- Horizontal movement physics (tunable per-level via LevelDef) ---- *
     * Initialised from #define defaults in player_init; overridden by         *
     * level_load when LevelDef.physics fields are non-zero.                   */
    float walk_max_speed;      /* max walking speed (px/s)                        */
    float run_max_speed;       /* max running speed (px/s)                        */
    float walk_ground_accel;   /* ground acceleration while walking (px/s²)       */
    float run_ground_accel;    /* ground acceleration while running (px/s²)       */
    float ground_friction;     /* deceleration when no key held on ground (px/s²) */
    float ground_counter_accel;/* extra brake when pressing opposite dir (px/s²)  */
    float air_accel_walk;      /* air acceleration (walk arc) (px/s²)             */
    float air_accel_run;       /* air acceleration (run arc, less control) (px/s²)*/
    float air_friction;        /* passive air drag when no key held (px/s²)       */
    float     hurt_timer;        /* seconds remaining of invincibility blink; 0 = normal */
    float     climb_grab_cooldown; /* seconds after jump-dismount before re-grab */
    float     spawn_x;          /* level-defined spawn x (platform top-left)           */
    float     spawn_y;          /* level-defined spawn y (platform top; adjusted by -h + PLAYER_FLOOR_SINK) */
    IntRect      frame;   /* source rect: which part of the sheet to draw */
    Texture2D   *texture; /* sprite sheet held from the asset cache (one
                             reference); NULL until initialized */
} Player;

/* Get the player's sprite sheet from cache and set the initial position.
 * cache may be NULL: the sheet is then loaded for this Player alone. */
int player_init(Player *player, AssetCache *cache);

/* Restore tunable movement physics to engine defaults. */
void player_apply_default_physics(Player *player);

enum {
    PLAYER_INPUT_LEFT  = 1u << 0,
    PLAYER_INPUT_RIGHT = 1u << 1,
    PLAYER_INPUT_UP    = 1u << 2,
    PLAYER_INPUT_DOWN  = 1u << 3,
    PLAYER_INPUT_JUMP  = 1u << 4,
    PLAYER_INPUT_RUN   = 1u << 5,
};

/*
 * PlayerSurfaces — everything in the level the player can stand on, climb
 * or be launched by, as borrowed views of the arrays GameWorld owns.
 *
 * The player module needs nine arrays and the world's width. Passing each
 * array and its count as two more arguments gave player_update 24
 * parameters, and every call (a test wanting one platform, say) had to
 * spell out a long row of NULL, 0. One struct keeps the dependencies just
 * as explicit (they are all named below, and nothing else is reachable)
 * while a call says only what it has: fields left out of an initializer
 * are zero, which means "none of that kind".
 *
 *     PlayerSurfaces surfaces = { .platforms = &pillar, .platform_count = 1,
 *                                 .world_w = 400 };
 *
 * Nothing here is owned or changed: the arrays must stay alive for the
 * call, and the player functions only read them.
 */
typedef struct {
    const Platform      *platforms;        int platform_count;
    const FloatPlatform *float_platforms;  int float_platform_count;
    /* Bouncepads come as a short list of arrays (medium, small, high). */
    const BouncepadList *bouncepad_lists;  int bouncepad_list_count;
    const VineDecor     *vines;            int vine_count;
    const LadderDecor   *ladders;          int ladder_count;
    const RopeDecor     *ropes;            int rope_count;
    const Bridge        *bridges;          int bridge_count;
    const SpikePlatform *spike_platforms;  int spike_platform_count;
    const int           *floor_gaps;       int floor_gap_count;  /* gap left edges, px */
    int                  world_w;          /* level width in logical px */
} PlayerSurfaces;

/*
 * PlayerLanding — what player_update found under the player this step.
 * Each field is -1 when there is none of that kind.
 *
 *   bouncepad_list / bouncepad_index
 *       the pad that launched the player: which of surfaces->bouncepad_lists
 *       and which pad inside it. Naming the list and the index (rather
 *       than one number counted across all lists) means the caller needs
 *       no arithmetic on the lists' sizes to find the pad again.
 *   float_platform
 *       the float platform landed on; game_float_platforms_update uses it
 *       to drive the crumble timer and to carry a rail platform's rider.
 *   bridge
 *       the bridge stood on; game_bridges_update starts crumbling the
 *       brick under the player, so a bridge only crumbles when this
 *       landing test says the player stands on it.
 */
typedef struct {
    int bouncepad_list;
    int bouncepad_index;
    int float_platform;
    int bridge;
} PlayerLanding;

/* Sample keyboard, replay, and gamepad every frame and set vx/vy accordingly.
 * Device sampling belongs to the input module; replay uses the same action bits.
 * surfaces supplies the vines, ladders and ropes the player may grab. */
void player_handle_input(Player *player, SoundEffect *snd_jump,
                         unsigned int replay_input_mask,
                         unsigned int physical_input_mask,
                         const PlayerSurfaces *surfaces);

/*
 * Move the player by velocity × dt; resolve floor, one-way platform,
 * float-platform, and bouncepad collisions against `surfaces`.
 *
 * *landed receives what the player ended the step on (see PlayerLanding).
 *
 * prev_fp_landed_idx : the float platform *landed reported last step
 *   (pass -1 on the first step).  Used internally to "stay" on a platform that
 *   moved downward last step — the rider was carried down with it, so their
 *   feet start below the platform's previous top and the crossing test misses.
 */
void player_update(Player *player, float dt, SoundEffect *snd_jump,
                   const PlayerSurfaces *surfaces,
                   int prev_fp_landed_idx,
                   PlayerLanding *landed);

/* Draw the player sprite at its current position, offset by the camera.
 * reduced_motion swaps the hurt blink for a steady translucent sprite. */
void player_render(const Player *player, int cam_x, int reduced_motion);

/* The hurt look for this frame: 0 to skip the sprite (blink off), else 1
 * with *tint set (WHITE, or half alpha while hurt with reduced motion). */
int player_hurt_tint(const Player *player, int reduced_motion, Color *tint);

/* Return the player's tightly-inset physics hitbox (logical pixels). */
IntRect player_get_hitbox(const Player *player);

/* Reset the player's position and state without reloading the texture. */
void player_reset(Player *player);

/* Give the sprite sheet back to the cache player_init took it from. */
void player_cleanup(Player *player, AssetCache *cache);
