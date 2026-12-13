/*
 * player_climb.c — Grab-zone helpers for vine/ladder/rope climbing.
 */

#include "player_climb.h"

#include "player_animation.h"
#include "player_internal.h"
#include "player_surfaces.h"   /* player_clamp_world_x */

/* Extra pixels on each side of the climbable sprite that count as grabbable. */
#define PLAYER_CLIMB_GRAB_PAD 4

/*
 * player_vine_grab_rect — Return the axis-aligned grab zone for a vine.
 *
 * The grab zone is wider than the 16 px visual sprite (padded by
 * PLAYER_CLIMB_GRAB_PAD on each side) and spans the full vine height.
 */
IntRect player_vine_grab_rect(const VineDecor *v)
{
    int vine_total_h = (v->tile_count - 1) * VINE_STEP + VINE_H;
    return (IntRect){
        (int)v->x - PLAYER_CLIMB_GRAB_PAD,
        (int)v->y,
        VINE_W + 2 * PLAYER_CLIMB_GRAB_PAD,
        vine_total_h
    };
}

/*
 * player_ladder_grab_rect — Return the axis-aligned grab zone for a ladder.
 *
 * The ladder sprite uses its own width and vertical step constants, but the
 * horizontal forgiveness matches vines so grabbing either climbable feels the
 * same to the player.
 */
IntRect player_ladder_grab_rect(const LadderDecor *ld)
{
    int total_h = (ld->tile_count - 1) * LADDER_STEP + LADDER_H;
    return (IntRect){
        (int)ld->x - PLAYER_CLIMB_GRAB_PAD,
        (int)ld->y,
        LADDER_W + 2 * PLAYER_CLIMB_GRAB_PAD,
        total_h
    };
}

/*
 * player_rope_grab_rect — Return the axis-aligned grab zone for a rope.
 *
 * Ropes share the same forgiving horizontal pad as vines and ladders while
 * using rope-specific tile spacing to cover the full climbable height.
 */
IntRect player_rope_grab_rect(const RopeDecor *rp)
{
    int total_h = (rp->tile_count - 1) * ROPE_STEP + ROPE_H;
    return (IntRect){
        (int)rp->x - PLAYER_CLIMB_GRAB_PAD,
        (int)rp->y,
        ROPE_W + 2 * PLAYER_CLIMB_GRAB_PAD,
        total_h
    };
}

int player_try_grab_climbable(Player *player,
                              const VineDecor *vines, int vine_count,
                              const LadderDecor *ladders, int ladder_count,
                              const RopeDecor *ropes, int rope_count)
{
    IntRect phit = player_get_hitbox(player);
    int grabbed = 0;

    /* Check vines first so existing level ordering remains unchanged. */
    for (int i = 0; i < vine_count && !grabbed; i++) {
        IntRect vgrab = player_vine_grab_rect(&vines[i]);
        if (rect_intersects(&phit, &vgrab)) {
            player->on_vine      = 1;
            player->vine_index   = i;
            player->climb_source = 0;
            grabbed = 1;
        }
    }

    for (int i = 0; i < ladder_count && !grabbed; i++) {
        IntRect lgrab = player_ladder_grab_rect(&ladders[i]);
        if (rect_intersects(&phit, &lgrab)) {
            player->on_vine      = 1;
            player->vine_index   = i;
            player->climb_source = 1;
            grabbed = 1;
        }
    }

    for (int i = 0; i < rope_count && !grabbed; i++) {
        IntRect rgrab = player_rope_grab_rect(&ropes[i]);
        if (rect_intersects(&phit, &rgrab)) {
            player->on_vine      = 1;
            player->vine_index   = i;
            player->climb_source = 2;
            grabbed = 1;
        }
    }

    if (grabbed) {
        player->on_ground = 0;
        player->vy        = 0.0f;
        player->vx        = 0.0f;
    }

    return grabbed;
}

/*
 * player_climb_get_bounds — Return the grab rect, top y, and bottom y of the
 * currently climbed object, regardless of its type (vine/ladder/rope).
 *
 * player->climb_source selects which climbable array to read, and
 * player->vine_index selects the active element inside that array.  The update
 * path uses the outputs to clamp the player at the top and detach at the
 * bottom or when drifting outside the grab rectangle.
 */
void player_climb_get_bounds(const Player *player,
                             const VineDecor *vines, int vine_count,
                             const LadderDecor *ladders, int ladder_count,
                             const RopeDecor *ropes, int rope_count,
                             IntRect *out_grab, float *out_top,
                             float *out_bottom)
{
    IntRect grab = {0, 0, 0, 0};
    float top = 0.0f, bot = 0.0f;
    int idx = player ? player->vine_index : -1;

    if (player && idx >= 0) {
        if (player->climb_source == 0 && vines && idx < vine_count) {
            grab = player_vine_grab_rect(&vines[idx]);
            int vh = (vines[idx].tile_count - 1) * VINE_STEP + VINE_H;
            top = vines[idx].y;
            bot = vines[idx].y + (float)vh;
        } else if (player->climb_source == 1 && ladders && idx < ladder_count) {
            grab = player_ladder_grab_rect(&ladders[idx]);
            int lh = (ladders[idx].tile_count - 1) * LADDER_STEP + LADDER_H;
            top = ladders[idx].y;
            bot = ladders[idx].y + (float)lh;
        } else if (player->climb_source == 2 && ropes && idx < rope_count) {
            grab = player_rope_grab_rect(&ropes[idx]);
            int rh = (ropes[idx].tile_count - 1) * ROPE_STEP + ROPE_H;
            top = ropes[idx].y;
            bot = ropes[idx].y + (float)rh;
        }
    }

    if (out_grab)   *out_grab   = grab;
    if (out_top)    *out_top    = top;
    if (out_bottom) *out_bottom = bot;
}

int player_update_climbing(Player *player, float dt,
                           const VineDecor *vines, int vine_count,
                           const LadderDecor *ladders, int ladder_count,
                           const RopeDecor *ropes, int rope_count,
                           int world_w)
{
    if (!player->on_vine) {
        return 0;
    }

    player->coyote_timer = 0.0f;
    player->jump_buffer_timer = 0.0f;
    player->x += player->vx * dt;
    player->y += player->vy * dt;

    IntRect grab;
    float climb_top, climb_bottom;
    player_climb_get_bounds(player, vines, vine_count, ladders, ladder_count,
                            ropes, rope_count, &grab, &climb_top, &climb_bottom);
    IntRect phit = player_get_hitbox(player);

    /* Horizontal detach — vertical bounds are handled below. */
    const int x_overlap =
        (phit.x < grab.x + grab.w) && (phit.x + phit.w > grab.x);
    if (!x_overlap) {
        player->on_vine = 0;
        player->vy      = 0.0f;
        player_clamp_world_x(player, world_w);
        player_animate(player, dt * 1000.0f);
        return 1;
    }

    /* Vertical clamp at climbable top. */
    if (player->y + PLAYER_PHYS_PAD_TOP < climb_top) {
        player->y  = climb_top - (float)PLAYER_PHYS_PAD_TOP;
        player->vy = 0.0f;
    }

    /* Bottom detach — feet below climbable bottom when not climbing up → release. */
    float player_bottom = player->y + player->h - PLAYER_FLOOR_SINK;
    if (player->vy >= 0.0f && player_bottom > climb_bottom) {
        player->on_vine = 0;
        player->vy      = 0.0f;
    }

    /* Horizontal world clamp (same as the normal path, without its ceiling). */
    player_clamp_world_x(player, world_w);

    player_animate(player, dt * 1000.0f);
    return 1;
}
