/*
 * input_backend.c — Adapt raylib/GLFW input without moving gameplay into it.
 *
 * Callbacks preserve ordered commands (including text and quick clicks).
 * Sampled state answers "is this control still held?". Saved bindings use a
 * separate legacy number space, translated explicitly below. Read the header
 * for queue lifecycle; gameplay routing lives in game_events/game_input.
 */
#include "input_backend.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../shared/graphics.h"  /* display_viewport */
#include "../shared/platform.h"
#ifndef MANGO_RAYLIB_MEMORY
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#endif

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
EM_JS(void, input_web_scope_open, (void), {
    if (Module.__mangoKeyboardCleanup) Module.__mangoKeyboardCleanup();
    Module.__mangoKeyboardCleanup = globalThis.SuperMangoKeyboard.bind(window, Module.canvas, GLFW);
});
EM_JS(void, input_web_scope_close, (void), {
    if (Module.__mangoKeyboardCleanup) Module.__mangoKeyboardCleanup();
    Module.__mangoKeyboardCleanup = null;
});
#endif

/* Events wait here only until the next frame drains them. 256 holds about
 * 250 ms of a 1000 Hz mouse, should a frame stall that long; once the 256-slot
 * ring fills, trailing pointer motion coalesces in place and new discrete
 * events or post-press pointer moves evict the oldest redundant motion or key
 * auto-repeat entry instead of dropping releases or leaving pointer state
 * stale. Each event is about 56 bytes (~14 KiB total). */
#define INPUT_CAPACITY 256
#define INPUT_QUEUE_SIZE_BUDGET (16 * 1024)
/* The queue is a ring: s_count events start at s_events[s_first]. */
static InputEvent s_events[INPUT_CAPACITY];
_Static_assert(sizeof(s_events) <= INPUT_QUEUE_SIZE_BUDGET,
               "input event ring outgrew its 16 KiB size budget");
static unsigned int s_first, s_count;

/* Key codes run below 512 (GLFW_KEY_LAST is 348); one flag per key code. */
#define INPUT_KEY_COUNT 512

/* s_ready: input_init ran and input_shutdown has not.  s_width/s_height:
 * the logical canvas size the pointer is mapped into.  s_focused: whether
 * the window had focus at the last poll.  s_gamepad: the gamepad in use,
 * 1 + its raylib index (0 = none).  s_suppressed[key]: 1 while a key that
 * was held when the window lost focus or input_clear_keys ran is ignored
 * until it is released, so a key held across a screen change does not act
 * again on the new screen. */
static int s_ready, s_width, s_height, s_focused = 1, s_gamepad;
static unsigned char s_suppressed[INPUT_KEY_COUNT];

#ifndef MANGO_RAYLIB_MEMORY
/* raylib exposes key and character queues separately. Chaining its backend's
 * public callbacks preserves text-before-Ctrl+S and per-event modifiers, as
 * well as mouse clicks pressed and released within one frame. The original
 * callbacks still maintain raylib's sampled key/mouse state. */
static GLFWwindow *s_input_window;
static GLFWkeyfun s_prior_key;
static GLFWcharfun s_prior_char;
static GLFWmousebuttonfun s_prior_button;
static GLFWcursorposfun s_prior_cursor;
static GLFWscrollfun s_prior_scroll;

static void key_callback(GLFWwindow *window, int key, int scancode, int action, int mods)
{
    /* Let raylib update its held-key state first. Our additional command keeps
     * the event's modifiers/repeat bit instead of sampling them later. */
    if (s_prior_key) s_prior_key(window, key, scancode, action, mods);
    if (key <= 0 || key >= INPUT_KEY_COUNT) return;
    if (action == GLFW_RELEASE) s_suppressed[key] = 0;
    else if (s_suppressed[key]) return;
    input_push(&(InputEvent){.type=action == GLFW_RELEASE ? INPUT_KEY_UP : INPUT_KEY_DOWN,
        .key=key, .binding=input_binding_from_key(key), .mods=mods,
        .repeat=action == GLFW_REPEAT});
}

static void char_callback(GLFWwindow *window, unsigned int codepoint)
{
    if (s_prior_char) s_prior_char(window, codepoint);
    /* Key identity and typed text differ on non-US layouts. GLFW delivers a
     * Unicode codepoint; encode it as UTF-8 bytes for the editor's text queue.
     * Aggregate initialization supplies the trailing NUL in the empty bytes. */
    InputEvent event = {.type = INPUT_TEXT};
    int bytes = 0;
    const char *text = CodepointToUTF8((int)codepoint, &bytes);
    if (bytes > 0 && bytes < (int)sizeof(event.text)) {
        memcpy(event.text, text, (size_t)bytes);
        input_push(&event);
    }
}

static InputEvent pointer_event(GLFWwindow *window, InputKind type)
{
    double x, y;
    glfwGetCursorPos(window, &x, &y);
    Vector2 point = input_pointer_to_logical((Vector2){(float)x,(float)y});
    return (InputEvent){.type=type,.x=(int)floorf(point.x),.y=(int)floorf(point.y),.mods=input_modifiers()};
}

static void button_callback(GLFWwindow *window, int button, int action, int mods)
{
    if (s_prior_button) s_prior_button(window, button, action, mods);
    InputEvent event = pointer_event(window, action == GLFW_PRESS ? INPUT_MOUSE_DOWN : INPUT_MOUSE_UP);
    event.button = button;
    event.mods = mods;
    input_push(&event);
}

static void cursor_callback(GLFWwindow *window, double x, double y)
{
    if (s_prior_cursor) s_prior_cursor(window, x, y);
    Vector2 point = input_pointer_to_logical((Vector2){(float)x,(float)y});
    input_push(&(InputEvent){.type=INPUT_MOUSE_MOVE,.x=(int)floorf(point.x),.y=(int)floorf(point.y),.mods=input_modifiers()});
}

static void scroll_callback(GLFWwindow *window, double x, double y)
{
    if (s_prior_scroll) s_prior_scroll(window, x, y);
    InputEvent event = pointer_event(window, INPUT_WHEEL);
    event.wheel = (float)y;
    /* macOS turns Shift+wheel into horizontal scrolling, so keep x too. */
    event.wheel_x = (float)x;
    input_push(&event);
}

static void callbacks_close(void)
{
    if (!s_input_window) return;
    glfwSetKeyCallback(s_input_window, s_prior_key);
    glfwSetCharCallback(s_input_window, s_prior_char);
    glfwSetMouseButtonCallback(s_input_window, s_prior_button);
    glfwSetCursorPosCallback(s_input_window, s_prior_cursor);
    glfwSetScrollCallback(s_input_window, s_prior_scroll);
    s_input_window = NULL;
}

static void callbacks_open(void)
{
    callbacks_close();
    if (!IsWindowReady()) return;
    s_input_window = glfwGetCurrentContext();
    s_prior_key = glfwSetKeyCallback(s_input_window, key_callback);
    s_prior_char = glfwSetCharCallback(s_input_window, char_callback);
    s_prior_button = glfwSetMouseButtonCallback(s_input_window, button_callback);
    s_prior_cursor = glfwSetCursorPosCallback(s_input_window, cursor_callback);
    s_prior_scroll = glfwSetScrollCallback(s_input_window, scroll_callback);
}
#endif

int input_binding_known(int b)
{
    /* These are version-1 profile wire IDs, not raylib key constants. Keep
     * each valid range explicit: holes are invalid, but a saved key may be
     * valid even when the current backend cannot deliver it. The settings
     * screen warns about those unavailable keys instead of resetting them. */
    if (b >= 4 && b <= 129) return 1;
    if (b >= 133 && b <= 164) return 1;
    if (b >= 176 && b <= 221) return 1;
    if (b >= 224 && b <= 231) return 1;
    if (b >= 257 && b <= 290) return 1;
    return 0;
}

int input_key_from_binding(int b)
{
    if (b >= 4 && b <= 29) return KEY_A + b - 4;
    if (b >= 30 && b <= 38) return KEY_ONE + b - 30;
    if (b >= 58 && b <= 69) return KEY_F1 + b - 58;
    if (b >= 89 && b <= 97) return KEY_KP_1 + b - 89;
    /* GLFW reports F13-F24 through raylib's key queue/state arrays too. */
    if (b >= 104 && b <= 115) return 302 + b - 104;
    switch (b) {
    case 39: return KEY_ZERO; case 40: return KEY_ENTER; case 41: return KEY_ESCAPE;
    case 42: return KEY_BACKSPACE; case 43: return KEY_TAB; case 44: return KEY_SPACE;
    case 45: return KEY_MINUS; case 46: return KEY_EQUAL; case 47: return KEY_LEFT_BRACKET;
    case 48: return KEY_RIGHT_BRACKET; case 49: return KEY_BACKSLASH;
    case 51: return KEY_SEMICOLON; case 52: return KEY_APOSTROPHE; case 53: return KEY_GRAVE;
    case 54: return KEY_COMMA; case 55: return KEY_PERIOD; case 56: return KEY_SLASH;
    case 57: return KEY_CAPS_LOCK; case 70: return KEY_PRINT_SCREEN; case 71: return KEY_SCROLL_LOCK;
    case 72: return KEY_PAUSE; case 73: return KEY_INSERT; case 74: return KEY_HOME;
    case 75: return KEY_PAGE_UP; case 76: return KEY_DELETE; case 77: return KEY_END;
    case 78: return KEY_PAGE_DOWN; case 79: return KEY_RIGHT; case 80: return KEY_LEFT;
    case 81: return KEY_DOWN; case 82: return KEY_UP; case 83: return KEY_NUM_LOCK;
    case 84: return KEY_KP_DIVIDE; case 85: return KEY_KP_MULTIPLY; case 86: return KEY_KP_SUBTRACT;
    case 87: return KEY_KP_ADD; case 88: return KEY_KP_ENTER; case 98: return KEY_KP_0;
    case 99: return KEY_KP_DECIMAL; case 101: return KEY_KB_MENU; case 103: return KEY_KP_EQUAL;
    case 224: return KEY_LEFT_CONTROL; case 225: return KEY_LEFT_SHIFT;
    case 226: return KEY_LEFT_ALT; case 227: return KEY_LEFT_SUPER;
    case 228: return KEY_RIGHT_CONTROL; case 229: return KEY_RIGHT_SHIFT;
    case 230: return KEY_RIGHT_ALT; case 231: return KEY_RIGHT_SUPER;
    default: return KEY_NULL;
    }
}

int input_binding_from_key(int key)
{
    if (!key) return 0;
    if (key >= KEY_A && key <= KEY_Z) return 4 + key - KEY_A;
    if (key >= KEY_ONE && key <= KEY_NINE) return 30 + key - KEY_ONE;
    if (key >= KEY_F1 && key <= KEY_F12) return 58 + key - KEY_F1;
    if (key >= KEY_KP_1 && key <= KEY_KP_9) return 89 + key - KEY_KP_1;
    if (key >= 302 && key <= 313) return 104 + key - 302;
    switch (key) {
    case KEY_ZERO: return 39; case KEY_ENTER: return 40; case KEY_ESCAPE: return 41;
    case KEY_BACKSPACE: return 42; case KEY_TAB: return 43; case KEY_SPACE: return 44;
    case KEY_MINUS: return 45; case KEY_EQUAL: return 46; case KEY_LEFT_BRACKET: return 47;
    case KEY_RIGHT_BRACKET: return 48; case KEY_BACKSLASH: return 49;
    case KEY_SEMICOLON: return 51; case KEY_APOSTROPHE: return 52; case KEY_GRAVE: return 53;
    case KEY_COMMA: return 54; case KEY_PERIOD: return 55; case KEY_SLASH: return 56;
    case KEY_CAPS_LOCK: return 57; case KEY_PRINT_SCREEN: return 70; case KEY_SCROLL_LOCK: return 71;
    case KEY_PAUSE: return 72; case KEY_INSERT: return 73; case KEY_HOME: return 74;
    case KEY_PAGE_UP: return 75; case KEY_DELETE: return 76; case KEY_END: return 77;
    case KEY_PAGE_DOWN: return 78; case KEY_RIGHT: return 79; case KEY_LEFT: return 80;
    case KEY_DOWN: return 81; case KEY_UP: return 82; case KEY_NUM_LOCK: return 83;
    case KEY_KP_DIVIDE: return 84; case KEY_KP_MULTIPLY: return 85; case KEY_KP_SUBTRACT: return 86;
    case KEY_KP_ADD: return 87; case KEY_KP_ENTER: return 88; case KEY_KP_0: return 98;
    case KEY_KP_DECIMAL: return 99; case KEY_KB_MENU: return 101; case KEY_KP_EQUAL: return 103;
    case KEY_LEFT_CONTROL: return 224; case KEY_LEFT_SHIFT: return 225;
    case KEY_LEFT_ALT: return 226; case KEY_LEFT_SUPER: return 227;
    case KEY_RIGHT_CONTROL: return 228; case KEY_RIGHT_SHIFT: return 229;
    case KEY_RIGHT_ALT: return 230; case KEY_RIGHT_SUPER: return 231;
    default: return 0;
    }
}

const char *input_binding_name_buf(int binding, char *out, size_t size)
{
    if (!out || size == 0) return "";
    int key = input_key_from_binding(binding);
    if (!key) {
        snprintf(out, size, "Legacy key %d (unavailable)", binding);
        return out;
    }
    if (binding >= 4 && binding <= 29) {
        snprintf(out, size, "%c", 'A' + binding - 4);
        return out;
    }
    if (key >= KEY_F1 && key <= 313) {
        snprintf(out, size, "F%d", key - KEY_F1 + 1);
        return out;
    }
    const char *fixed = NULL;
    switch (key) {
    case KEY_SPACE: fixed = "Space"; break;
    case KEY_LEFT_SHIFT: fixed = "Left Shift"; break;
    case KEY_RIGHT_SHIFT: fixed = "Right Shift"; break;
    case KEY_LEFT_CONTROL: fixed = "Left Ctrl"; break;
    case KEY_RIGHT_CONTROL: fixed = "Right Ctrl"; break;
    case KEY_LEFT_ALT: fixed = "Left Alt"; break;
    case KEY_RIGHT_ALT: fixed = "Right Alt"; break;
    case KEY_LEFT_SUPER: fixed = "Left Super"; break;
    case KEY_RIGHT_SUPER: fixed = "Right Super"; break;
    case KEY_BACKSPACE: fixed = "Backspace"; break;
    default: break;
    }
    if (fixed) {
        snprintf(out, size, "%s", fixed);
        return out;
    }
    if (IsWindowReady()) {
        const char *name = GetKeyName(key);
        if (name && name[0]) {
            snprintf(out, size, "%s", name);
            return out;
        }
    }
    snprintf(out, size, "Key %d", binding);
    return out;
}

const char *input_binding_name(int binding)
{
    static char label[64];
    return input_binding_name_buf(binding, label, sizeof(label));
}

int input_pad_button(int b)
{
    static const int buttons[PAD_COUNT] = {
        GAMEPAD_BUTTON_RIGHT_FACE_DOWN, GAMEPAD_BUTTON_RIGHT_FACE_RIGHT,
        GAMEPAD_BUTTON_RIGHT_FACE_LEFT, GAMEPAD_BUTTON_RIGHT_FACE_UP,
        GAMEPAD_BUTTON_MIDDLE_LEFT, GAMEPAD_BUTTON_MIDDLE, GAMEPAD_BUTTON_MIDDLE_RIGHT,
        GAMEPAD_BUTTON_LEFT_THUMB, GAMEPAD_BUTTON_RIGHT_THUMB,
        GAMEPAD_BUTTON_LEFT_TRIGGER_1, GAMEPAD_BUTTON_RIGHT_TRIGGER_1,
        GAMEPAD_BUTTON_LEFT_FACE_UP, GAMEPAD_BUTTON_LEFT_FACE_DOWN,
        GAMEPAD_BUTTON_LEFT_FACE_LEFT, GAMEPAD_BUTTON_LEFT_FACE_RIGHT
    };
    return b >= 0 && b < PAD_COUNT ? buttons[b] : 0;
}

const char *input_pad_name(int b)
{
    static const char *const names[PAD_COUNT] = {
        "A", "B", "X", "Y", "Back", "Guide", "Start", "Left stick", "Right stick",
        "Left shoulder", "Right shoulder", "D-pad up", "D-pad down", "D-pad left", "D-pad right",
        "Misc (unavailable)", "Paddle 1 (unavailable)", "Paddle 2 (unavailable)",
        "Paddle 3 (unavailable)", "Paddle 4 (unavailable)", "Touchpad (unavailable)"
    };
    return b >= 0 && b < PAD_COUNT ? names[b] : "?";
}

int input_ready(void)
{
    return s_ready;
}

void input_clear(void)
{
    s_first = s_count = 0;
}

void input_open(int w, int h)
{
    s_width = w;
    s_height = h;
    s_ready = 1;
    s_focused = 1;
    s_gamepad = 0;
    memset(s_suppressed, 0, sizeof(s_suppressed));
    input_clear();
#ifndef MANGO_RAYLIB_MEMORY
    callbacks_open();
#endif
#ifdef __EMSCRIPTEN__
    input_web_scope_open();
#endif
}
void input_close(void)
{
#ifndef MANGO_RAYLIB_MEMORY
    callbacks_close();
#endif
#ifdef __EMSCRIPTEN__
    input_web_scope_close();
#endif
    input_clear();
    s_ready = 0;
    s_gamepad = 0;
}
static int evict_one_noise(void)
{
    /* Prefer dropping a key auto-repeat or an intermediate pointer move (one
     * followed immediately by another move) so every drag keeps its final
     * position; fall back to the oldest move when no redundant move remains. */
    unsigned int drop = INPUT_CAPACITY;
    for (unsigned int i = 0; i < s_count; i++) {
        unsigned int idx = (s_first + i) % INPUT_CAPACITY;
        if (s_events[idx].type == INPUT_KEY_DOWN && s_events[idx].repeat) {
            drop = i;
            break;
        }
        if (s_events[idx].type == INPUT_MOUSE_MOVE) {
            if (i + 1 < s_count &&
                s_events[(s_first + i + 1) % INPUT_CAPACITY].type == INPUT_MOUSE_MOVE) {
                drop = i;
                break;
            }
            if (drop == INPUT_CAPACITY) drop = i;
        }
    }
    if (drop == INPUT_CAPACITY) return 0;
    if (drop == 0) {
        s_first = (s_first + 1) % INPUT_CAPACITY;
    } else {
        for (unsigned int j = drop; j + 1 < s_count; j++) {
            s_events[(s_first + j) % INPUT_CAPACITY] =
                s_events[(s_first + j + 1) % INPUT_CAPACITY];
        }
    }
    s_count--;
    return 1;
}

int input_push(const InputEvent *event)
{
    /* Copy the event by value: callers can safely pass a stack-local event.
     * Modulo wraps around the fixed ring; no allocation occurs per command.
     * Identical consecutive moves coalesce immediately. Once the ring is full,
     * a trailing move coalesces in place; otherwise the oldest pointer move or
     * key auto-repeat is evicted in FIFO order so discrete press/release events
     * and the latest pointer position after them are never lost during a stall. */
    if (!s_ready || !event) return 0;
    if (event->type == INPUT_MOUSE_MOVE && s_count > 0) {
        unsigned int last = (s_first + s_count - 1) % INPUT_CAPACITY;
        if (s_events[last].type == INPUT_MOUSE_MOVE &&
            ((s_events[last].x == event->x && s_events[last].y == event->y &&
              s_events[last].mods == event->mods) ||
             s_count == INPUT_CAPACITY)) {
            s_events[last] = *event;
            return 1;
        }
    }
    if (s_count == INPUT_CAPACITY) {
        int is_repeat = (event->type == INPUT_KEY_DOWN && event->repeat);
        if (is_repeat || !evict_one_noise()) return 0;
    }
    s_events[(s_first + s_count++) % INPUT_CAPACITY] = *event;
    return 1;
}
int input_poll(InputEvent *event)
{
    if (!s_count) return 0;
    *event = s_events[s_first];
    s_first = (s_first+1) % INPUT_CAPACITY;
    s_count--;
    return 1;
}

void input_clear_keys(void)
{
    input_clear();
    if (!IsWindowReady()) return;
    for (int key = 1; key < INPUT_KEY_COUNT; key++) s_suppressed[key] = IsKeyDown(key);
    while (GetKeyPressed()) {}
    while (GetCharPressed()) {}
}

int input_key_down(int binding)
{
    int key = input_key_from_binding(binding);
    if (!key || !IsWindowReady()) return 0;
    if (s_suppressed[key]) {
        if (!IsKeyDown(key)) s_suppressed[key] = 0;
        return 0;
    }
    return IsKeyDown(key);
}

Vector2 input_mouse(void)
{
    if (!IsWindowReady()) return (Vector2){0};
    return input_pointer_to_logical(GetMousePosition());
}

Vector2 input_pointer_to_logical(Vector2 mouse)
{
    /* Invert display_present with the same viewport: remove the letterbox
     * margin, then divide by the scale. Do this once before widgets/world
     * hit testing. */
    if (s_width <= 0 || s_height <= 0) return (Vector2){-1, -1};
    Rectangle view = display_viewport(GetScreenWidth(), GetScreenHeight(), s_width, s_height);
    if (view.width <= 0 || view.height <= 0) return (Vector2){-1, -1};
    float scale = view.width / s_width;
    if (scale <= 0.0f) return (Vector2){-1, -1};
    return (Vector2){(mouse.x-view.x)/scale, (mouse.y-view.y)/scale};
}

int input_modifiers(void)
{
    return ((IsKeyDown(KEY_LEFT_SHIFT)||IsKeyDown(KEY_RIGHT_SHIFT)) ? INPUT_SHIFT : 0) |
        ((IsKeyDown(KEY_LEFT_CONTROL)||IsKeyDown(KEY_RIGHT_CONTROL)) ? INPUT_CTRL : 0) |
        ((IsKeyDown(KEY_LEFT_ALT)||IsKeyDown(KEY_RIGHT_ALT)) ? INPUT_ALT : 0) |
        ((IsKeyDown(KEY_LEFT_SUPER)||IsKeyDown(KEY_RIGHT_SUPER)) ? INPUT_SUPER : 0);
}

/* Whether device index can drive the game. On the desktop, raylib calls any
 * joystick GLFW sees "available", but reads buttons only through GLFW's
 * gamepad mappings (SDL_GameControllerDB). A device without one, such as a
 * flight stick, a racing wheel or a keyboard that also enumerates as a
 * joystick, never reports a press, so choosing it would leave the player
 * with a dead controller while a real gamepad sits at a later index. The
 * browser and the Memory test backend keep their own rule. */
static int gamepad_usable(int index)
{
    if (!IsGamepadAvailable(index)) return 0;
#if !defined(MANGO_RAYLIB_MEMORY) && !defined(__EMSCRIPTEN__)
    return glfwJoystickIsGamepad(index) == GLFW_TRUE;
#else
    return 1;
#endif
}

int input_first_gamepad(void)
{
    /* Keep the selected controller while it exists. A lower-index device
     * appearing later must not steal the current player's controls. */
    if (!IsWindowReady()) return 0;
    if (s_gamepad && gamepad_usable(s_gamepad-1)) return s_gamepad;
    for (int i = 0; i < 4; i++) if (gamepad_usable(i)) return i+1;
    return 0;
}

const char *input_gamepad_name(int controller)
{
    /* GetGamepadName indexes raylib's table without a bounds check, and
     * IsGamepadAvailable rejects an index outside it. */
    if (controller <= 0 || !IsWindowReady() || !IsGamepadAvailable(controller-1)) return NULL;
    const char *name = GetGamepadName(controller-1);
    return name ? name : "";
}

void input_collect(void)
{
    if (!s_ready || !IsWindowReady()) return;
    /* Bounded hidden-window smoke runs have no desktop focus to acquire. */
    int current_focus = IsWindowHidden() ? 1 : IsWindowFocused();
    if (current_focus != s_focused) {
        s_focused = current_focus;
        if (!s_focused)
            for (int key = 1; key < INPUT_KEY_COUNT; key++)
                s_suppressed[key] = IsKeyDown(key);
        input_push(&(InputEvent){.type=INPUT_FOCUS, .focused=s_focused});
    }
#ifndef __EMSCRIPTEN__
    /* Only desktop windows have an OS close request. raylib's Web version
     * of WindowShouldClose sleeps through Asyncify; calling it from our
     * browser-owned frame callback aborts the non-Asyncify build.
     *
     * Each click on the close button is reported once: raylib's desktop
     * PollInputEvents (run by EndDrawing) copies GLFW's close flag into
     * the value WindowShouldClose returns and then clears GLFW's flag, so
     * the next poll reads false unless the user clicks again.  That is
     * why "Cancel" on the quit prompt sticks, and why a prompt's own
     * frames do not see the click that opened it.  It holds because the
     * game, the editor and the editor's prompt each call input_collect
     * once per presented frame, so once per poll. */
    if (WindowShouldClose()) input_push(&(InputEvent){.type=INPUT_QUIT});
#endif
    int device = input_first_gamepad();
    if (device != s_gamepad) {
        if (s_gamepad) input_push(&(InputEvent){.type=INPUT_PAD_REMOVED,.device=s_gamepad});
        s_gamepad = device;
        if (device) input_push(&(InputEvent){.type=INPUT_PAD_ADDED,.device=device});
    }
    /* Commands were captured in callback order during EndDrawing's poll. */
    while (GetKeyPressed()) {}
    while (GetCharPressed()) {}
    for (int key = 1; key < INPUT_KEY_COUNT; key++) if (!IsKeyDown(key)) s_suppressed[key] = 0;
    if (device) for (int b = 0; b < PAD_COUNT; b++) {
        int button = input_pad_button(b);
        if (!button) continue;
        if (IsGamepadButtonPressed(device-1, button)) input_push(&(InputEvent){.type=INPUT_PAD_DOWN,.button=b,.device=device});
        if (IsGamepadButtonReleased(device-1, button)) input_push(&(InputEvent){.type=INPUT_PAD_UP,.button=b,.device=device});
    }
}
