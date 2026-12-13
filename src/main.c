/*
 * main.c — Turn command-line arguments into one application session.
 *
 * Read this file first, then core/app_session.c. The entry point chooses how
 * to start; AppSession owns the raylib window/audio, active screen and loop.
 * Keeping those jobs separate lets native and browser builds share the game.
 */
#include <errno.h>
#include "shared/platform.h"  /* clock_millis */
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "game.h"
#include "core/app_session.h"
#include "core/game_random.h"
#include "shared/asset_root.h"
#include "shared/serializer_io.h"  /* serializer_file_exists_utf8 */

static const char *argument(int argc, char **argv, int *index)
{
    /* argv strings belong to the C runtime. Return a borrowed pointer and
     * advance the caller's index so the value is not parsed as another flag. */
    if (*index + 1 >= argc || !argv[*index + 1][0] || argv[*index + 1][0] == '-')
        return NULL;
    return argv[++*index];
}

static int unsigned_argument(const char *text, unsigned int *result)
{
    if (!text || text[0] == '-') return -1;
    char *end;
    /* Unlike atoi, strtoul lets us reject overflow and trailing characters.
     * Check the range before narrowing unsigned long to unsigned int. */
    errno = 0;
    unsigned long value = strtoul(text, &end, 10);
    if (errno || end == text || *end || value > UINT_MAX) return -1;
    *result = (unsigned int)value;
    return 0;
}

#ifndef __EMSCRIPTEN__
/* Replace *path with an owned absolute copy when wanted (and *path is set).
 * Returns -1 only when that copy cannot be allocated. */
static int keep_typed_path(const char **path, int wanted, char **owned)
{
    if (!wanted || !*path) return 0;
    *owned = asset_root_absolute(*path);
    if (!*owned) return -1;
    *path = *owned;
    return 0;
}
#endif

/* --level, --profile, --experiment and --replay-dir. */
#define TYPED_PATH_COUNT 4

static void free_owned_paths(char **owned)
{
    for (int i = 0; i < TYPED_PATH_COUNT; i++) {
        free(owned[i]);
        owned[i] = NULL;
    }
}

/* What parse_args found: run the session, or end now with a status. */
typedef enum {
    ARGS_RUN,           /* the configuration is ready */
    ARGS_EXIT_SUCCESS,  /* --help printed the usage */
    ARGS_EXIT_FAILURE   /* a flag was wrong; the error is printed */
} ArgsResult;

/*
 * parse_args — Read every flag into *config.
 *
 * *seed_set records that --seed was given; *level_typed that --level was
 * (rather than a built-in default such as --sandbox's level). A flag's own
 * value is checked here; flags that only make sense together are checked
 * afterwards, by check_arg_combinations.
 */
static ArgsResult parse_args(int argc, char **argv, AppSessionConfig *config,
                             int *seed_set, int *level_typed)
{
    for (int i = 1; i < argc; i++) {
        const char *option = argv[i];
        if (!strcmp(option, "--debug"))
            config->debug_mode = 1;
        else if (!strcmp(option, "--sandbox")) {
            config->level_path = "levels/00_sandbox_01.toml";
            *level_typed = 0;
        }
        else if (!strcmp(option, "--no-save"))
            config->profile_enabled = 0;
        else if (!strcmp(option, "--continue"))
            config->continue_last = 1;
        else if (!strcmp(option, "--level") || !strcmp(option, "--profile") ||
                 !strcmp(option, "--replay-script") || !strcmp(option, "--replay-dir") ||
                 !strcmp(option, "--experiment")) {
            const char *value = argument(argc, argv, &i);
            if (!value) {
                fprintf(stderr, "Error: %s requires a path\n", option);
                return ARGS_EXIT_FAILURE;
            }
            if (!strcmp(option, "--level")) {
                config->level_path = value;
                *level_typed = 1;
            }
            else if (!strcmp(option, "--profile"))
                config->profile_path = value;
            else if (!strcmp(option, "--replay-script"))
                config->replay_script_path = value;
            else if (!strcmp(option, "--replay-dir"))
                config->replay_dir = value;
            else {
                config->experiment_path = value;
                config->debug_mode = 1;
                config->profile_enabled = 0;
            }
        } else if (!strcmp(option, "--start-x") || !strcmp(option, "--start-checkpoint")) {
            /* Playtest from a point (the editor's "Playtest from here"):
             * a world x in whole pixels, or an authored checkpoint index.
             * Whether the level has that point is checked once it loads. */
            unsigned int value;
            const char *text = argument(argc, argv, &i);
            if (unsigned_argument(text, &value) || value > INT_MAX) {
                fprintf(stderr, "Error: %s requires a whole number\n", option);
                return ARGS_EXIT_FAILURE;
            }
            if (config->start.kind != LEVEL_START_DEFAULT) {
                fprintf(stderr, "Error: use only one of --start-x and --start-checkpoint\n");
                return ARGS_EXIT_FAILURE;
            }
            if (!strcmp(option, "--start-x")) {
                config->start.kind = LEVEL_START_AT_X;
                config->start.x = (float)value;
            } else {
                config->start.kind = LEVEL_START_AT_CHECKPOINT;
                config->start.checkpoint = (int)value;
            }
        } else if (!strcmp(option, "--seed") || !strcmp(option, "--smoke-test-frames")) {
            unsigned int value;
            const char *text = argument(argc, argv, &i);
            if (unsigned_argument(text, &value)) {
                fprintf(stderr, "Error: %s requires an unsigned integer\n", option);
                return ARGS_EXIT_FAILURE;
            }
            if (!strcmp(option, "--seed")) {
                config->random_seed = value;
                *seed_set = 1;
            }
            else {
                if (!value || value > INT_MAX) {
                    fprintf(stderr, "Error: --smoke-test-frames requires a positive integer\n");
                    return ARGS_EXIT_FAILURE;
                }
                config->smoke_test_frames = (int)value;
            }
        } else if (!strcmp(option, "--help")) {
            puts("Super Mango: --level PATH | --continue | --sandbox\n"
                 "  --profile PATH   explicit native player profile\n"
                 "  --no-save        memory-only settings/results\n"
                 "  --experiment PATH --level PATH   replay a captured experiment\n"
                 "  --level PATH --start-x PX | --start-checkpoint N   start there\n"
                 "Debug: F2 freeze, F3 step, F4 slow, F5 keys, F6 field, -/+ tune, F7 reset, F8 record, F9 export, F10 entity.\n"
                 "  --debug --seed N --smoke-test-frames N --replay-script NAME\n"
                 "  --replay-dir DIR  read replay scripts from DIR (default out/replays-smoke)\n"
                 "F1: settings (menu: gamepad Y; gameplay: Back).\n"
                 "--continue resumes the last stage at its saved Continue point.\n"
                 "Profiles: OS preference directory on native; localStorage on web.\n"
                 "Smoke/replay never reads or writes personal profiles.");
            return ARGS_EXIT_SUCCESS;
        } else if (option[0] == '-') {
            fprintf(stderr, "Error: unknown option '%s'\n", option);
            return ARGS_EXIT_FAILURE;
        } else {
            fprintf(stderr, "Error: unexpected argument '%s'\n", option);
            return ARGS_EXIT_FAILURE;
        }
    }
    return ARGS_RUN;
}

/*
 * check_arg_combinations — Refuse flags that cannot work together.
 *
 * Returns 0 when the combination is valid, or -1 after printing why not.
 */
static int check_arg_combinations(const AppSessionConfig *config, int level_typed)
{
    if (config->continue_last && config->level_path) {
        fprintf(stderr, "Error: --continue cannot combine with --level or --sandbox\n");
        return -1;
    }
    if (config->experiment_path && (!config->level_path || config->replay_script_path)) {
        fprintf(stderr, "Error: --experiment requires --level and cannot combine with --replay-script\n");
        return -1;
    }
    /* The folder only says where --replay-script looks; alone it would be
     * silently ignored, so refuse it the way --experiment refuses a
     * missing --level. */
    if (config->replay_dir && !config->replay_script_path) {
        fprintf(stderr, "Error: --replay-dir requires --replay-script\n");
        return -1;
    }
    /* A start point is for playtesting one level the user named; a replay
     * or an experiment must start where it was recorded. */
    if (config->start.kind != LEVEL_START_DEFAULT &&
        (!level_typed || config->replay_script_path || config->experiment_path)) {
        fprintf(stderr, "Error: --start-x and --start-checkpoint require --level and "
                        "cannot combine with --replay-script or --experiment\n");
        return -1;
    }
    return 0;
}

#ifndef __EMSCRIPTEN__
/*
 * enter_asset_folder — Move to the folder that holds assets/ and levels/.
 *
 * Every asset and level path is relative, so the game needs a working
 * folder that holds assets/ and levels/. Started from somewhere else (a
 * shortcut, a file manager, `../out/super-mango`), move to the folder of
 * the executable instead. Paths the user typed were meant relative to
 * the original folder, so make them absolute before moving. --level is
 * the exception when it does not exist there: then it most likely names
 * a bundled level such as levels/labs/01_collision.toml.
 *
 * The absolute copies go into owned_paths, which the caller frees.
 * Returns -1 only when a copy cannot be allocated.
 */
static int enter_asset_folder(AppSessionConfig *config, int level_typed, char **owned_paths)
{
    if (asset_root_contains("")) return 0;
    if (level_typed && !serializer_file_exists_utf8(config->level_path)) level_typed = 0;
    if (keep_typed_path(&config->level_path, level_typed, &owned_paths[0]) ||
        keep_typed_path(&config->profile_path, 1, &owned_paths[1]) ||
        keep_typed_path(&config->experiment_path, 1, &owned_paths[2]) ||
        keep_typed_path(&config->replay_dir, 1, &owned_paths[3])) {
        fprintf(stderr, "Error: out of memory while reading the command line\n");
        return -1;
    }
    if (asset_root_enter() != 0)
        fprintf(stderr, "Warning: assets/ and levels/ were not found here or "
                        "next to the executable\n");
    return 0;
}
#endif

int main(int argc, char **argv)
{
    /* The designated initializer enables saving and zero-initializes the
     * remaining members. A NULL level path selects the campaign menu. */
    AppSessionConfig config = {.profile_enabled = 1};
    int seed_set = 0;
    int level_typed = 0;  /* --level came from the user, not a built-in default */
    ArgsResult parsed = parse_args(argc, argv, &config, &seed_set, &level_typed);
    if (parsed == ARGS_EXIT_SUCCESS) return EXIT_SUCCESS;
    if (parsed == ARGS_EXIT_FAILURE) return EXIT_FAILURE;
    if (check_arg_combinations(&config, level_typed) != 0) return EXIT_FAILURE;
    if (config.smoke_test_frames > 0 && !config.level_path)
        config.level_path = "levels/00_sandbox_01.toml";

    /* Absolute copies of typed paths when the working folder moves below. */
    char *owned_paths[TYPED_PATH_COUNT] = {NULL, NULL, NULL, NULL};
    /* The browser preloads assets/ and levels/ at "/", its working folder,
     * so only a native build may need to move. */
#ifndef __EMSCRIPTEN__
    if (enter_asset_folder(&config, level_typed, owned_paths) != 0) {
        free_owned_paths(owned_paths);
        return EXIT_FAILURE;
    }
#endif

    /* A fixed seed makes enemy/decorative randomness reproducible. A normal
     * run without --seed varies its starting state using a monotonic clock. */
    if (!seed_set) config.random_seed = (unsigned int)clock_millis();
    game_random_seed(config.random_seed);
    /* session_create unwinds partially initialized resources on failure. */
    AppSession *session = session_create(&config);
    /* session_create copied every path it keeps (or opened the file). */
    free_owned_paths(owned_paths);
    if (!session) return EXIT_FAILURE;
    int result = session_run(session);
#ifndef __EMSCRIPTEN__
    /* Native session_run blocks until exit, so main can destroy its session.
     * The browser call returns after registering a callback; that callback
     * retains the session and eventually releases it during terminal cleanup. */
    session_destroy(&session);
#endif
    return result;
}
