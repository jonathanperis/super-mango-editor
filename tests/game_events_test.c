#include <stdio.h>

#include "check.h"
#include "input/input_backend.h"

#include "core/game_overlay.h"
#include "core/game_terminal.h"
#include "input/game_events.h"
#include "input/game_input.h"
#include "input/game_web_input.h"
#include "screens/settings_menu.h"

static int restart_calls;
static int load_next_phase_calls;
int input_backend_contract_test(void);
int input_queue_capacity_test(void);
int display_viewport_test(void);
int display_window_fit_test(void);
int input_gamepad_mapping_test(void);

/* Inspector ownership has production-path coverage in the simulation test. */
int game_inspector_event(GameState *gs, const InputEvent *event)
{
    (void)gs; (void)event; return 0;
}

int game_load_next_phase(GameState *gs)
{
    (void)gs;
    load_next_phase_calls++;
    return 0;
}

void game_restart_after_game_over(GameState *gs)
{
    restart_calls++;
    gs->screen.game_over = 0;
}

static int expect_int(const char *name, int actual, int expected)
{
    if (actual != expected) {
        fprintf(stderr, "game_events_test: %s got %d expected %d\n",
                name, actual, expected);
        return 1;
    }
    return 0;
}

static void reset_counters(void)
{
    restart_calls = 0;
    load_next_phase_calls = 0;
}

static int push_controller_button(int button)
{
    InputEvent event = {.type=INPUT_PAD_DOWN,.button=button};
    return input_push(&event) == 1 ? 0 : 1;
}

static int push_key(int key)
{
    InputEvent event = {.type=INPUT_KEY_DOWN,.key=key,.binding=input_binding_from_key(key)};
    return input_push(&event) == 1 ? 0 : 1;
}

static int controller_back_exits_game_over_overlay(void)
{
    GameState gs = {0};
    gs.screen.running = 1;
    gs.screen.game_over = 1;

    reset_counters();
    if (push_controller_button(PAD_BACK) != 0) return 1;
    game_handle_events(&gs);

    if (expect_int("Back routes game-over exit", gs.screen.route, GAME_ROUTE_EXIT) != 0) return 1;
    if (expect_int("Back does not restart game-over", restart_calls, 0) != 0) return 1;
    return 0;
}

static int controller_back_exits_completion_overlay(void)
{
    GameState gs = {0};
    gs.screen.running = 1;
    gs.screen.completion.complete = 1;

    reset_counters();
    if (push_controller_button(PAD_BACK) != 0) return 1;
    game_handle_events(&gs);

    if (expect_int("Back routes completion exit", gs.screen.route, GAME_ROUTE_EXIT) != 0) return 1;
    if (expect_int("Back does not load next phase", load_next_phase_calls, 0) != 0) return 1;
    return 0;
}

static int controller_start_respects_completion_priority_over_game_over(void)
{
    GameState gs = {0};
    gs.screen.running = 1;
    gs.screen.game_over = 1;
    gs.screen.completion.complete = 1;

    reset_counters();
    if (push_controller_button(PAD_START) != 0) return 1;
    game_handle_events(&gs);

    if (expect_int("Start confirms replay", gs.screen.route, GAME_ROUTE_REPLAY) != 0) return 1;
    if (expect_int("Start did not restart lower-priority game-over", restart_calls, 0) != 0) return 1;
    return 0;
}

static int completion_navigation_and_first_route_wins(void)
{
    GameState gs = {0};
    gs.screen.completion.complete = 1;
    gs.screen.completion.pending_next_phase = 1;

    if (push_key(KEY_DOWN) != 0) return 1;
    game_handle_events(&gs);
    if (expect_int("down focuses replay", gs.screen.terminal_action_index, 1) != 0) return 1;

    if (push_key(KEY_ENTER) != 0) return 1;
    if (push_key(KEY_ESCAPE) != 0) return 1;
    game_handle_events(&gs);
    if (expect_int("first confirm route wins", gs.screen.route, GAME_ROUTE_REPLAY) != 0) return 1;
    return 0;
}

static int failed_next_level_keeps_completion_overlay(void)
{
    GameState gs = {0};
    gs.screen.completion.complete = 1;
    gs.screen.completion.pending_next_phase = 1;
    gs.screen.terminal_action_index = 0;

    if (push_key(KEY_ENTER) != 0) return 1;
    game_handle_events(&gs);
    if (expect_int("next routes explicitly", gs.screen.route, GAME_ROUTE_NEXT_LEVEL) != 0) return 1;
    if (expect_int("completion remains after request",
                   game_overlay_state(&gs), GAME_OVERLAY_LEVEL_COMPLETE) != 0) return 1;
    return 0;
}

/* A window close in the same batch as a chosen route still leaves: it
 * replaces Next level, Replay and Level select, but not a fatal error. */
static int close_wins_over_a_pending_route(void)
{
    InputEvent quit = {.type=INPUT_QUIT};
    GameState gs = {0};
    gs.screen.completion.complete = 1;
    gs.screen.completion.pending_next_phase = 1;
    gs.screen.terminal_action_index = 0;

    if (push_key(KEY_ENTER) != 0 || input_push(&quit) != 1) return 1;
    game_handle_events(&gs);
    if (expect_int("close after Next level exits", gs.screen.route, GAME_ROUTE_EXIT) != 0) return 1;

    gs.screen.route = GAME_ROUTE_NONE;
    gs.screen.terminal_action_index = 1;
    if (push_key(KEY_ENTER) != 0 || input_push(&quit) != 1) return 1;
    game_handle_events(&gs);
    if (expect_int("close after Replay exits", gs.screen.route, GAME_ROUTE_EXIT) != 0) return 1;

    gs.screen.route = GAME_ROUTE_FATAL;
    if (input_push(&quit) != 1) return 1;
    game_handle_events(&gs);
    if (expect_int("close keeps a fatal route", gs.screen.route, GAME_ROUTE_FATAL) != 0) return 1;
    return 0;
}

static int game_over_retry_stays_in_place(void)
{
    GameState gs = {0};
    gs.screen.game_over = 1;

    reset_counters();
    if (push_key(KEY_ENTER) != 0) return 1;
    game_handle_events(&gs);
    if (expect_int("retry calls existing restart", restart_calls, 1) != 0) return 1;
    if (expect_int("retry clears game over", gs.screen.game_over, 0) != 0) return 1;
    if (expect_int("retry has no cross-screen route", gs.screen.route, GAME_ROUTE_NONE) != 0) return 1;
    return 0;
}

static int keyboard_escape_toggles_pause_in_active_gameplay(void)
{
    GameState gs = {0};
    gs.screen.running = 1;

    if (push_key(KEY_ESCAPE) != 0) return 1;
    game_handle_events(&gs);

    if (expect_int("Escape pauses active gameplay", gs.screen.paused, 1) != 0) return 1;
    if (expect_int("Escape sets player pause reason",
                   game_overlay_pause_reasons(&gs), GAME_PAUSE_REASON_PLAYER) != 0) return 1;
    return 0;
}

static int focus_regain_keeps_music_paused_under_settings(void)
{
    GameState gs = {0};
    SettingsMenu settings = {.open = 1};
    gs.screen.running = 1;
    gs.screen.settings_menu = &settings;

    InputEvent lost = {.type=INPUT_FOCUS,.focused=0};
    InputEvent gained = {.type=INPUT_FOCUS,.focused=1};
    if (input_push(&lost) != 1 || input_push(&gained) != 1) return 1;
    game_handle_events(&gs);
    if (expect_int("focus returns to unpaused game", gs.screen.paused, 0) != 0) return 1;
    if (expect_int("settings still silence music", game_music_should_play(&gs), 0) != 0) return 1;
    settings.open = 0;
    if (expect_int("closing settings allows music", game_music_should_play(&gs), 1) != 0) return 1;
    game_overlay_toggle_pause(&gs);
    if (expect_int("pause overlay silences music", game_music_should_play(&gs), 0) != 0) return 1;
    gs.screen.paused = gs.screen.pause_reasons = 0;
    gs.screen.game_over = 1;
    if (expect_int("game over keeps music", game_music_should_play(&gs), 1) != 0) return 1;
    return 0;
}

static int semantic_touch_input(void)
{
    GameState gs = {0};
    if (game_web_input_touch(-1, 1) || game_web_input_touch(GAME_TOUCH_COUNT, 1) ||
        game_web_input_touch(GAME_TOUCH_LEFT, 2)) return 1;
    if (!game_web_input_touch(GAME_TOUCH_RIGHT, 1) || !game_web_input_touch(GAME_TOUCH_JUMP, 1)) return 1;
    if (expect_int("two held touch actions", game_web_input_take_touch_mask(), PLAYER_INPUT_RIGHT | PLAYER_INPUT_JUMP)) return 1;
    if (!game_web_input_touch(GAME_TOUCH_JUMP, 0) || !game_web_input_touch(GAME_TOUCH_RIGHT, 0)) return 1;
    if (expect_int("released touch actions", game_web_input_take_touch_mask(), 0)) return 1;
    game_web_input_touch(GAME_TOUCH_JUMP, 1);
    game_web_input_touch(GAME_TOUCH_JUMP, 0);
    if (expect_int("quick tap is buffered", game_web_input_take_touch_mask(), PLAYER_INPUT_JUMP) ||
        expect_int("quick tap consumed once", game_web_input_take_touch_mask(), 0)) return 1;
    game_web_input_touch(GAME_TOUCH_LEFT, 1);
    game_input_arm_release_latch(&gs, NULL);
    if (expect_int("route latch clears touch", game_web_input_take_touch_mask(), 0)) return 1;
    input_clear();
    game_web_input_touch(GAME_TOUCH_PAUSE, 1);
    game_web_input_touch(GAME_TOUCH_PAUSE, 0);
    if (expect_int("pause is not a movement bit", game_web_input_take_touch_mask(), 0)) return 1;
    gs.screen.running = 1;
    game_handle_events(&gs);
    if (expect_int("touch pause dispatches semantic action", gs.screen.paused, 1)) return 1;
    game_web_input_clear_touch();
    input_clear();
    return 0;
}

/* Resuming with A (also a Jump button) must not jump on the first step:
 * the press that resumed is latched until it is released. */
static int confirm_resume_latches_the_jump_button(void)
{
    GameState gs = {0};
    gs.screen.running = 1;

    if (push_key(KEY_ESCAPE) != 0) return 1;
    game_handle_events(&gs);
    if (expect_int("paused before resume", gs.screen.paused, 1) != 0) return 1;
    if (push_controller_button(PAD_A) != 0) return 1;
    game_handle_events(&gs);
    if (expect_int("A resumes", gs.screen.paused, 0) != 0) return 1;
    if (expect_int("resume press is latched", gs.screen.input_release_latched, 1) != 0) return 1;
    if (expect_int("A stays blocked until released",
                   (int)(gs.screen.input_release_controller_mask & GAME_INPUT_CONFIRM),
                   (int)GAME_INPUT_CONFIRM) != 0) return 1;
    return 0;
}

/*
 * A refused binding leaves a message ("Reserved/duplicate binding...").
 * Cancelling that capture with Esc, or closing the panel, used to keep it,
 * so a stale complaint stayed under the next unrelated row.
 */
static int settings_message_clears_on_cancel_and_close(void)
{
    SettingsMenu menu = {0};
    GameProfile profile = {0};
    InputEvent f1 = {.type=INPUT_KEY_DOWN,.key=KEY_F1};
    InputEvent enter = {.type=INPUT_KEY_DOWN,.key=KEY_ENTER};
    InputEvent tab = {.type=INPUT_KEY_DOWN,.key=KEY_TAB,.binding=input_binding_from_key(KEY_TAB)};
    InputEvent escape = {.type=INPUT_KEY_DOWN,.key=KEY_ESCAPE};
    profile.data.settings = (GameSettings)GAME_SETTINGS_DEFAULTS;

    settings_menu_event(&menu, &profile, &f1, PAD_BACK);
    menu.page = 1;
    menu.selected = BIND_JUMP;
    settings_menu_event(&menu, &profile, &enter, PAD_BACK);
    settings_menu_event(&menu, &profile, &tab, PAD_BACK);  /* Tab is reserved */
    if (expect_int("reserved key keeps capturing", menu.capture, 1) != 0 ||
        expect_int("reserved key explains", menu.message[0] != '\0', 1) != 0)
        return 1;
    settings_menu_event(&menu, &profile, &escape, PAD_BACK);
    if (expect_int("Esc cancels capture", menu.capture, 0) != 0 ||
        expect_int("Esc keeps the panel", menu.open, 1) != 0 ||
        expect_int("cancel clears message", menu.message[0], '\0') != 0)
        return 1;

    settings_menu_event(&menu, &profile, &enter, PAD_BACK);
    settings_menu_event(&menu, &profile, &tab, PAD_BACK);
    menu.capture = 0;  /* as if a pad capture had ended; close from the page */
    settings_menu_event(&menu, &profile, &escape, PAD_BACK);
    if (expect_int("Esc closes", menu.open, 0) != 0 ||
        expect_int("close clears message", menu.message[0], '\0') != 0)
        return 1;

    snprintf(menu.message, sizeof(menu.message), "stale");
    menu.page = 1;
    settings_menu_open(&menu);
    if (expect_int("open starts on main page", menu.page, 0) != 0 ||
        expect_int("open clears message", menu.message[0], '\0') != 0)
        return 1;
    settings_menu_cleanup(&menu);
    return 0;
}

/* The confirm test and controller adoption are shared by the menu, the
 * settings panel and gameplay; both must agree wherever they are used. */
static int confirm_and_controller_helpers(void)
{
    InputEvent event = {.type=INPUT_KEY_DOWN,.key=KEY_KP_ENTER};
    if (expect_int("keypad Enter confirms", game_input_event_confirms(&event), 1) != 0) return 1;
    event.key = KEY_A;
    if (expect_int("A key does not confirm", game_input_event_confirms(&event), 0) != 0) return 1;
    event = (InputEvent){.type=INPUT_PAD_DOWN,.button=PAD_START};
    if (expect_int("Start confirms", game_input_event_confirms(&event), 1) != 0) return 1;
    event.button = PAD_B;
    if (expect_int("B does not confirm", game_input_event_confirms(&event), 0) != 0) return 1;
    event = (InputEvent){.type=INPUT_MOUSE_DOWN,.button=MOUSE_BUTTON_LEFT};
    if (expect_int("left click is not pad A", game_input_event_confirms(&event), 0) != 0) return 1;

    GameState gs = {0};
    gamepad_adopt_controller(&gs, 2);
    gamepad_adopt_controller(&gs, 3);
    if (expect_int("first controller kept", gs.screen.controller, 2) != 0) return 1;
    gs.screen.controller = 0;
    InputEvent added = {.type=INPUT_PAD_ADDED,.device=4};
    input_push(&added);
    game_handle_events(&gs);
    if (expect_int("hot-plugged controller adopted", gs.screen.controller, 4) != 0) return 1;
    return 0;
}

static int web_touch_works_without_open_input(void)
{
    input_close();
    return game_web_input_touch(GAME_TOUCH_JUMP, 1) != 0 ? 1 : 0;
}

#define EVENT_WRAPPER(fn) \
    static int run_##fn(void) { \
        input_open(GAME_W, GAME_H); \
        int rc = fn(); \
        input_close(); \
        return rc; \
    }

EVENT_WRAPPER(semantic_touch_input)
EVENT_WRAPPER(controller_back_exits_game_over_overlay)
EVENT_WRAPPER(controller_back_exits_completion_overlay)
EVENT_WRAPPER(controller_start_respects_completion_priority_over_game_over)
EVENT_WRAPPER(completion_navigation_and_first_route_wins)
EVENT_WRAPPER(failed_next_level_keeps_completion_overlay)
EVENT_WRAPPER(close_wins_over_a_pending_route)
EVENT_WRAPPER(game_over_retry_stays_in_place)
EVENT_WRAPPER(keyboard_escape_toggles_pause_in_active_gameplay)
EVENT_WRAPPER(confirm_resume_latches_the_jump_button)
EVENT_WRAPPER(focus_regain_keeps_music_paused_under_settings)
EVENT_WRAPPER(settings_message_clears_on_cancel_and_close)
EVENT_WRAPPER(confirm_and_controller_helpers)
#undef EVENT_WRAPPER

static int events_before_each(void)
{
    restart_calls = 0;
    load_next_phase_calls = 0;
    game_web_input_clear_touch();
    input_clear();
    return 0;
}

static void events_after_each(void)
{
    input_close();
    game_web_input_clear_touch();
    restart_calls = 0;
    load_next_phase_calls = 0;
}

int main(int argc, char **argv)
{
    static const TestCase cases[] = {
        TEST_CASE(input_backend_contract_test),
        TEST_CASE(input_queue_capacity_test),
        TEST_CASE(display_viewport_test),
        TEST_CASE(display_window_fit_test),
        TEST_CASE(input_gamepad_mapping_test),
        TEST_CASE(web_touch_works_without_open_input),
        {"semantic_touch_input", run_semantic_touch_input},
        {"controller_back_exits_game_over_overlay", run_controller_back_exits_game_over_overlay},
        {"controller_back_exits_completion_overlay", run_controller_back_exits_completion_overlay},
        {"controller_start_respects_completion_priority_over_game_over",
         run_controller_start_respects_completion_priority_over_game_over},
        {"completion_navigation_and_first_route_wins", run_completion_navigation_and_first_route_wins},
        {"failed_next_level_keeps_completion_overlay", run_failed_next_level_keeps_completion_overlay},
        {"close_wins_over_a_pending_route", run_close_wins_over_a_pending_route},
        {"game_over_retry_stays_in_place", run_game_over_retry_stays_in_place},
        {"keyboard_escape_toggles_pause_in_active_gameplay", run_keyboard_escape_toggles_pause_in_active_gameplay},
        {"confirm_resume_latches_the_jump_button", run_confirm_resume_latches_the_jump_button},
        {"focus_regain_keeps_music_paused_under_settings", run_focus_regain_keeps_music_paused_under_settings},
        {"settings_message_clears_on_cancel_and_close", run_settings_message_clears_on_cancel_and_close},
        {"confirm_and_controller_helpers", run_confirm_and_controller_helpers},
    };
    TestHooks hooks = {.before_each = events_before_each, .after_each = events_after_each};
    return test_run_cases("game_events", cases, sizeof(cases) / sizeof(cases[0]),
                          hooks, argc, argv);
}
