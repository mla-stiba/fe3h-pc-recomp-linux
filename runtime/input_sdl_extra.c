// runtime/input_sdl_extra.c - r21: input_win.c's Linux half: the keyboard BIND_* poll, the menu's remapping
// helpers and the key-character table.
//
// input_sdl.c is the gamepad half (SDL gamepad, rumble, mouse camera) and left exactly three gaps that the
// in-game menu and the UI ask for: input_poll_ui/input_pad_read (menu.cpp, ov_probe.c - pad state without the
// game gates), input_map_snapshot/input_capture/input_pad_label/input_key_char (binds_page.cpp - the remapping
// rows), rumble_motor (cfg_probe.c's probe) and the BIND_* keyboard poll input_poll's own comment promised.
// The gamepad parts reuse input_sdl.c's open pad through the shared header; the keyboard part reads
// SDL_GetKeyboardState through a KEY_* -> SDL_Scancode table (the same layout input_win.c's key_vk encodes as
// VK_OEM_*), so a key works the same whether the menu or the game polls it.
//
// From totk-pc-recomp runtime/input_win.c @ c944f9f94520874f2a669add30dd08d29ee9f7b5 (MIT, Copyright (c) 2026
// Valiantsin Dzerakh), the SDL port of its non-SDL half.
#include <math.h>
#include <string.h>

#include <windows.h>   // the shim's types; SDL comes from input_sdl.h's own include
#include "cfg.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "input_sdl.h"

// input_sdl.c's open gamepad (its scan_pads keeps it current); NULL without one.
SDL_Gamepad *input_sdl_pad(void);

// ---- the keyboard table: KEY_* (input_map.h, US layout by position) -> SDL scancode

static const SDL_Scancode key_sc[KEY_COUNT] = {
    [KEY_A] = SDL_SCANCODE_A, [KEY_B] = SDL_SCANCODE_B, [KEY_C] = SDL_SCANCODE_C, [KEY_D] = SDL_SCANCODE_D,
    [KEY_E] = SDL_SCANCODE_E, [KEY_F] = SDL_SCANCODE_F, [KEY_G] = SDL_SCANCODE_G, [KEY_H] = SDL_SCANCODE_H,
    [KEY_I] = SDL_SCANCODE_I, [KEY_J] = SDL_SCANCODE_J, [KEY_K] = SDL_SCANCODE_K, [KEY_L] = SDL_SCANCODE_L,
    [KEY_M] = SDL_SCANCODE_M, [KEY_N] = SDL_SCANCODE_N, [KEY_O] = SDL_SCANCODE_O, [KEY_P] = SDL_SCANCODE_P,
    [KEY_Q] = SDL_SCANCODE_Q, [KEY_R] = SDL_SCANCODE_R, [KEY_S] = SDL_SCANCODE_S, [KEY_T] = SDL_SCANCODE_T,
    [KEY_U] = SDL_SCANCODE_U, [KEY_V] = SDL_SCANCODE_V, [KEY_W] = SDL_SCANCODE_W, [KEY_X] = SDL_SCANCODE_X,
    [KEY_Y] = SDL_SCANCODE_Y, [KEY_Z] = SDL_SCANCODE_Z,
    [KEY_0] = SDL_SCANCODE_0, [KEY_1] = SDL_SCANCODE_1, [KEY_2] = SDL_SCANCODE_2, [KEY_3] = SDL_SCANCODE_3,
    [KEY_4] = SDL_SCANCODE_4, [KEY_5] = SDL_SCANCODE_5, [KEY_6] = SDL_SCANCODE_6, [KEY_7] = SDL_SCANCODE_7,
    [KEY_8] = SDL_SCANCODE_8, [KEY_9] = SDL_SCANCODE_9,
    [KEY_SPACE] = SDL_SCANCODE_SPACE, [KEY_TAB] = SDL_SCANCODE_TAB,
    [KEY_LSHIFT] = SDL_SCANCODE_LSHIFT, [KEY_LCTRL] = SDL_SCANCODE_LCTRL,
    [KEY_UP] = SDL_SCANCODE_UP, [KEY_DOWN] = SDL_SCANCODE_DOWN, [KEY_LEFT] = SDL_SCANCODE_LEFT,
    [KEY_RIGHT] = SDL_SCANCODE_RIGHT,
    [KEY_ENTER] = SDL_SCANCODE_RETURN, [KEY_BACKSPACE] = SDL_SCANCODE_BACKSPACE,
    [KEY_RSHIFT] = SDL_SCANCODE_RSHIFT, [KEY_RCTRL] = SDL_SCANCODE_RCTRL, [KEY_LALT] = SDL_SCANCODE_LALT,
    [KEY_CAPSLOCK] = SDL_SCANCODE_CAPSLOCK, [KEY_INSERT] = SDL_SCANCODE_INSERT, [KEY_DELETE] = SDL_SCANCODE_DELETE,
    [KEY_HOME] = SDL_SCANCODE_HOME, [KEY_END] = SDL_SCANCODE_END,
    [KEY_PAGEUP] = SDL_SCANCODE_PAGEUP, [KEY_PAGEDOWN] = SDL_SCANCODE_PAGEDOWN,
    [KEY_F2] = SDL_SCANCODE_F2, [KEY_F3] = SDL_SCANCODE_F3, [KEY_F4] = SDL_SCANCODE_F4, [KEY_F5] = SDL_SCANCODE_F5,
    [KEY_F6] = SDL_SCANCODE_F6, [KEY_F7] = SDL_SCANCODE_F7, [KEY_F9] = SDL_SCANCODE_F9, [KEY_F12] = SDL_SCANCODE_F12,
    [KEY_NUM0] = SDL_SCANCODE_KP_0, [KEY_NUM1] = SDL_SCANCODE_KP_1, [KEY_NUM2] = SDL_SCANCODE_KP_2,
    [KEY_NUM3] = SDL_SCANCODE_KP_3, [KEY_NUM4] = SDL_SCANCODE_KP_4, [KEY_NUM5] = SDL_SCANCODE_KP_5,
    [KEY_NUM6] = SDL_SCANCODE_KP_6, [KEY_NUM7] = SDL_SCANCODE_KP_7, [KEY_NUM8] = SDL_SCANCODE_KP_8,
    [KEY_NUM9] = SDL_SCANCODE_KP_9,
    [KEY_NUM_ADD] = SDL_SCANCODE_KP_PLUS, [KEY_NUM_SUB] = SDL_SCANCODE_KP_MINUS,
    [KEY_NUM_MUL] = SDL_SCANCODE_KP_MULTIPLY, [KEY_NUM_DIV] = SDL_SCANCODE_KP_DIVIDE,
    [KEY_NUM_DECIMAL] = SDL_SCANCODE_KP_PERIOD,
    [KEY_MINUS] = SDL_SCANCODE_MINUS, [KEY_EQUALS] = SDL_SCANCODE_EQUALS,
    [KEY_LBRACKET] = SDL_SCANCODE_LEFTBRACKET, [KEY_RBRACKET] = SDL_SCANCODE_RIGHTBRACKET,
    [KEY_SEMICOLON] = SDL_SCANCODE_SEMICOLON, [KEY_APOSTROPHE] = SDL_SCANCODE_APOSTROPHE,
    [KEY_COMMA] = SDL_SCANCODE_COMMA, [KEY_PERIOD] = SDL_SCANCODE_PERIOD, [KEY_SLASH] = SDL_SCANCODE_SLASH,
    [KEY_BACKSLASH] = SDL_SCANCODE_BACKSLASH, [KEY_GRAVE] = SDL_SCANCODE_GRAVE,
};

static int key_down(int key) {
    if (key <= KEY_NONE || key >= KEY_COUNT || key_sc[key] == 0) return 0;
    const bool *ks = SDL_GetKeyboardState(NULL);
    return ks && ks[key_sc[key]];
}

// The BIND_* keyboard poll input_poll's comment promised: the held keys of the keyboard table, any layout -
// the game's own input_map (input_map.c, shared) maps them to actions. Called by input_poll_ui (the menu) and
// input_capture (the remapping rows); input_poll's game path ORs it in itself.
void input_sdl_keys(uint8_t down[KEY_COUNT]) {
    memset(down, 0, KEY_COUNT);
    const bool *ks = SDL_GetKeyboardState(NULL);
    if (!ks) return;
    for (int k = 1; k < KEY_COUNT; k++)
        if (key_sc[k] && ks[key_sc[k]]) down[k] = 1;
}

// ---- input_win.c's seven, on SDL state

void input_poll_ui(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    // the menu's poll: the game gates (input_block/input_menu) do not apply, so the pad state is read plain
    extern void input_sdl_poll_raw(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry);
    input_sdl_poll_raw(buttons, lx, ly, rx, ry);
}

int input_pad_read(uint64_t *buttons, int32_t *lx, int32_t *ly) {
    // the menu's binds page: the open gamepad's merged state (ov_probe.c's UI probe); 0 without a pad
    extern int input_sdl_pad_read(uint64_t *buttons, int32_t *lx, int32_t *ly);
    return input_sdl_pad_read(buttons, lx, ly);
}

uint16_t rumble_motor(float a, float curve, float strength) {
    // input_win.c's formula: the game asks for a motor intensity; the value is the 16-bit motor level
    if (!(a > 0) || !(strength > 0)) return 0;
    float v = powf(a > 1 ? 1 : a, curve) * strength * 65535.0f + 0.5f;
    return v >= 65535.0f ? 65535 : (uint16_t)v;
}

int input_pad_label(int pad_id) {
    // the open pad's face-button labels (binds_page shows the physical marks): SDL reports them directly
    SDL_Gamepad *p = input_sdl_pad();
    if (!p || pad_id < PAD_SOUTH || pad_id > PAD_NORTH) return PAD_LABEL_NONE;
    static const SDL_GamepadButton face[PAD_NORTH - PAD_SOUTH + 1] = {
        SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH};
    SDL_GamepadButtonLabel l = SDL_GetGamepadButtonLabel(p, face[pad_id - PAD_SOUTH]);
    switch (l) {
    case SDL_GAMEPAD_BUTTON_LABEL_A: return PAD_LABEL_A;
    case SDL_GAMEPAD_BUTTON_LABEL_B: return PAD_LABEL_B;
    case SDL_GAMEPAD_BUTTON_LABEL_X: return PAD_LABEL_X;
    case SDL_GAMEPAD_BUTTON_LABEL_Y: return PAD_LABEL_Y;
    case SDL_GAMEPAD_BUTTON_LABEL_CROSS: return PAD_LABEL_CROSS;
    case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE: return PAD_LABEL_CIRCLE;
    case SDL_GAMEPAD_BUTTON_LABEL_SQUARE: return PAD_LABEL_SQUARE;
    case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE: return PAD_LABEL_TRIANGLE;
    default: return PAD_LABEL_NONE;
    }
}

void input_map_snapshot(InputMap *m) {
    // the remapping page's source of truth: the shared table after any changed FE3H_BIND_* line. input_win.c
    // refreshes on cfg_version change (binds_refresh); here the same rule: the configure pass re-reads every
    // FE3H_BIND_* into the table, so a save in the menu shows on the next poll
    static unsigned seen = ~0u;
    unsigned v = cfg_version();
    if (v != seen) {
        seen = v;
        input_map_configure();
    }
    *m = input_map;
}

int input_capture(int reset, int *id) {
    // the remapping rows' capture: one freshly pressed key, mouse button or pad button, Esc cancels
    static uint8_t prev_k[KEY_COUNT], prev_p[PAD_COUNT];
    static int prev_esc;
    uint8_t k[KEY_COUNT] = {0}, p[PAD_COUNT] = {0};
    input_sdl_keys(k);
    // Esc is not a bindable KEY_* in input_map.h (it closes the menu): read the scancode directly
    int esc;
    {
        const bool *ks = SDL_GetKeyboardState(NULL);
        esc = ks && ks[SDL_SCANCODE_ESCAPE];
    }
    SDL_Gamepad *pad = input_sdl_pad();
    if (pad && SDL_GamepadConnected(pad)) {
        static const SDL_GamepadButton pb[PAD_COUNT] = {
            [PAD_SOUTH] = SDL_GAMEPAD_BUTTON_SOUTH, [PAD_EAST] = SDL_GAMEPAD_BUTTON_EAST,
            [PAD_WEST] = SDL_GAMEPAD_BUTTON_WEST, [PAD_NORTH] = SDL_GAMEPAD_BUTTON_NORTH,
            [PAD_LSTICK] = SDL_GAMEPAD_BUTTON_LEFT_STICK, [PAD_RSTICK] = SDL_GAMEPAD_BUTTON_RIGHT_STICK,
            [PAD_L] = SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, [PAD_R] = SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
            [PAD_START] = SDL_GAMEPAD_BUTTON_START, [PAD_BACK] = SDL_GAMEPAD_BUTTON_BACK,
            [PAD_DPAD_LEFT] = SDL_GAMEPAD_BUTTON_DPAD_LEFT, [PAD_DPAD_UP] = SDL_GAMEPAD_BUTTON_DPAD_UP,
            [PAD_DPAD_RIGHT] = SDL_GAMEPAD_BUTTON_DPAD_RIGHT, [PAD_DPAD_DOWN] = SDL_GAMEPAD_BUTTON_DPAD_DOWN,
            [PAD_LPADDLE1] = SDL_GAMEPAD_BUTTON_LEFT_PADDLE1, [PAD_RPADDLE1] = SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1,
            [PAD_LPADDLE2] = SDL_GAMEPAD_BUTTON_LEFT_PADDLE2, [PAD_RPADDLE2] = SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2,
        };
        for (int i = PAD_SOUTH; i < PAD_COUNT; i++)
            if (pb[i]) p[i] = SDL_GetGamepadButton(pad, pb[i]);
        p[PAD_ZL] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > INT16_MAX / 2;
        p[PAD_ZR] = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > INT16_MAX / 2;
        // the mouse buttons are KEY_MOUSE_*: SDL reports them as buttons of the "mouse" gamepad-less state
    }
    {
        Uint32 mb = SDL_GetMouseState(NULL, NULL);
        k[KEY_MOUSE_L] = !!(mb & SDL_BUTTON_MASK(SDL_BUTTON_LEFT));
        k[KEY_MOUSE_R] = !!(mb & SDL_BUTTON_MASK(SDL_BUTTON_RIGHT));
        k[KEY_MOUSE_M] = !!(mb & SDL_BUTTON_MASK(SDL_BUTTON_MIDDLE));
        k[KEY_MOUSE_X1] = !!(mb & SDL_BUTTON_MASK(SDL_BUTTON_X1));
        k[KEY_MOUSE_X2] = !!(mb & SDL_BUTTON_MASK(SDL_BUTTON_X2));
    }
    int got = INPUT_CAPTURE_NONE;
    if (!reset) {
        if (esc && !prev_esc) got = INPUT_CAPTURE_CANCEL;
        for (int i = 1; i < KEY_COUNT && !got; i++)
            if (k[i] && !prev_k[i]) got = INPUT_CAPTURE_KEY, *id = i;
        for (int i = 1; i < PAD_COUNT && !got; i++)
            if (p[i] && !prev_p[i]) got = INPUT_CAPTURE_PAD, *id = i;
    }
    memcpy(prev_k, k, sizeof k);
    memcpy(prev_p, p, sizeof p);
    prev_esc = esc;
    return got;
}

uint32_t input_key_char(int key) {
    // the character on a US-layout key (binds_page's label): SDL knows the keycode of every scancode
    if (key <= KEY_NONE || key >= KEY_COUNT || key_sc[key] == 0) return 0;
    SDL_Keycode kc = SDL_GetKeyFromScancode(key_sc[key], SDL_KMOD_NONE, false);
    return (uint32_t)(kc >= 0x20 && kc < 0x80 ? kc : 0);
}
