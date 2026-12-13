/*
 * game_resume.c — Continue points: capture a level part-way, resume it later.
 *
 * Resuming deliberately reuses the life-loss path. reset_current_level puts
 * every enemy, hazard and surface back to its authored start and places the
 * player on (respawn_x, respawn_y), exactly what happens after a lost life;
 * coins collected so far stay collected, as they do after a lost life. So a
 * resumed run plays by the same rules as one that never stopped.
 */
#include "game_resume.h"

#include <math.h>
#include <string.h>

#include "game_checkpoint.h"
#include "game_completion.h"  /* game_level_seconds, game_level_steps_from_seconds */
#include "game_state.h"
#include "../levels/level.h"
#include "../shared/geometry.h"  /* float_same_value */
#include "../shared/platform.h"  /* str_copy */

void game_resume_capture(const GameState *gs, GameResume *resume)
{
    memset(resume, 0, sizeof(*resume));
    str_copy(resume->path, gs->screen.profile_level_key, sizeof(resume->path));
    resume->level_hash = gs->world.source_level_hash;
    resume->checkpoint = gs->world.checkpoint_index;
    resume->legacy_screen = gs->world.legacy_checkpoint_screen;
    resume->respawn_x = gs->world.respawn_x;
    resume->respawn_y = gs->world.respawn_y;
    resume->score = gs->world.score;
    resume->level_score_start = gs->world.level_score_start;
    resume->score_life_next = gs->world.score_life_next;
    /* Held to the range a stored point accepts (MAX_LIVES). */
    resume->lives = gs->world.lives < 0 ? 0 :
                    gs->world.lives > MAX_LIVES ? MAX_LIVES :
                    gs->world.lives;
    /* The profile stores the timer in seconds (format unchanged); the
     * game counts steps. game_level_steps_from_seconds turns it back. */
    resume->elapsed = game_level_seconds(gs);
    /* One bit per coin: bit i set means coins[i] was already collected. */
    for (int i = 0; i < gs->world.coin_count && i < 64; i++)
        if (!gs->world.coins[i].active) resume->coins |= (uint64_t)1 << i;
}

/*
 * resume_fits_level — Does the saved respawn point exist in this level?
 *
 * The hash check already proves the file is the same, so these checks only
 * guard against a hand-edited profile: the point must be one the game itself
 * could have saved for this level. That means an authored checkpoint's
 * exact position, the level start, or (in a level without authored
 * checkpoints) a column the automatic screen checkpoints could have chosen.
 */
static int resume_fits_level(const GameState *gs, const LevelDef *def, const GameResume *resume)
{
    float start_x, start_y;
    level_effective_spawn(def, &start_x, &start_y);

    /* Enforce bounds directly so invalid resumes fail even if a caller
     * constructs GameResume without game_profile_decode(). */
    if (resume->legacy_screen < 0 || resume->lives < 0 || resume->lives > MAX_LIVES ||
        resume->score < 0 || resume->level_score_start < 0 || resume->score_life_next < 0 ||
        !isfinite(resume->elapsed) || resume->elapsed < 0.0f)
        return 0;

    /* No coin index the level does not place. */
    for (int i = gs->world.coin_count; i < 64; i++)
        if (resume->coins & ((uint64_t)1 << i)) return 0;
    if (resume->level_score_start > resume->score) return 0;

    if (resume->checkpoint >= 0) {
        /* An authored checkpoint: the respawn is exactly its x/y. */
        if (resume->checkpoint >= def->checkpoint_count) return 0;
        return float_same_value(resume->respawn_x, def->checkpoints[resume->checkpoint].x) &&
               float_same_value(resume->respawn_y, def->checkpoints[resume->checkpoint].y);
    }
    if (def->checkpoint_count > 0) {
        /* Authored checkpoints exist but none was reached: the level start. */
        return float_same_value(resume->respawn_x, start_x) && float_same_value(resume->respawn_y, start_y);
    }
    /* Automatic screen checkpoints move only x, along the floor of the
     * screens already entered; y stays the start's. */
    if (!float_same_value(resume->respawn_y, start_y)) return 0;
    if (resume->legacy_screen >= gs->world.runtime.world_w / GAME_W) return 0;
    /* Still at the level start: no screen entered yet, or none of the
     * screens entered had a safe column to save. */
    if (float_same_value(resume->respawn_x, start_x)) return 1;
    /* Otherwise it must be a column the automatic checkpoints could have
     * chosen for a screen already entered: on the search grid and clear of
     * floor gaps, spikes and flames. */
    return game_checkpoint_automatic_point_valid(gs, resume->respawn_x,
                                                 resume->legacy_screen);
}

int game_resume_apply(GameState *gs, const GameResume *resume)
{
    const LevelDef *def = (const LevelDef *)gs->world.runtime.current_level;
    if (!def || !resume || !gs->screen.profile_level_key[0] ||
        resume->legacy_screen < 0 || resume->lives < 0 || resume->lives > MAX_LIVES ||
        resume->score < 0 || resume->level_score_start < 0 || resume->score_life_next < 0 ||
        !isfinite(resume->elapsed) || resume->elapsed < 0.0f ||
        strcmp(resume->path, gs->screen.profile_level_key) != 0 ||
        resume->level_hash != gs->world.source_level_hash ||
        !resume_fits_level(gs, def, resume)) return -1;

    gs->world.respawn_x = resume->respawn_x;
    gs->world.respawn_y = resume->respawn_y;
    gs->world.checkpoint_index = resume->checkpoint;
    gs->world.legacy_checkpoint_screen = resume->legacy_screen;
    gs->world.score = resume->score;
    gs->world.level_score_start = resume->level_score_start;
    gs->world.score_life_next = resume->score_life_next;
    gs->world.lives = resume->lives;
    gs->screen.completion.level_steps = game_level_steps_from_seconds(resume->elapsed);
    for (int i = 0; i < gs->world.coin_count; i++)
        gs->world.coins[i].active = (resume->coins & ((uint64_t)1 << i)) == 0;

    /* The same reset a lost life uses: player on the respawn point,
     * enemies and hazards back at their start, camera snapped there. */
    reset_current_level(gs, &gs->screen.loop.fp_prev_riding);
    /* "RESPAWN" on the HUD says where the run picked up again. */
    game_checkpoint_feedback_set(gs, CHECKPOINT_FEEDBACK_RESPAWN,
                                 game_checkpoint_clock_ms(gs), 1200);
    gs->screen.resumed = 1;
    return 0;
}
