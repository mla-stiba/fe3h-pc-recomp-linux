// SDL3 input for the Linux port: the twin of runtime/input_win.c, against fe3h's input API
// (input.h: input_poll(uint64_t *buttons, int32_t *lx, *ly, *rx, *ry)). First pass: gamepad half is
// fe3h's own SDL3 shape (gamepad, rumble); the keyboard bindings and the capture/edge logic of
// input_win.c's poll_merged land in the next pass (the BIND_* key poll hook is marked below).
#include <SDL3/SDL.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "gfx.h"
#include "host.h"
#include "input.h"
#include "input_map.h"
#include "input_sdl.h"
#include "vk.h"
void gfx_window_apply_settings(void);   // gfx_window_sdl.c
void gfx_window_focus_changed(int on);   // gfx_window_sdl.c (oe messages)

static SDL_Mutex *lock;
static int state;                    // 0 not started, 1 running, -1 SDL failed
static SDL_Gamepad *pad;
static int pad_rumble, pad_east_a, pad_layout = -1;
static unsigned pad_layout_ver;
static int cur_active, cur_rel, cur_suspend, cur_captured;
static long mouse_dx, mouse_dy;
static int g_block, g_menu;
void *gfx_window_handle(void);       // gfx_window_sdl.c (vk.h's neutral handle)

static double mouse_sens_get(void) {
    double v = cfg_double("FE3H_MOUSE_SENS");
    return v < 0 ? 0 : v;
}

static void cursor_update(void) {
    const char *in = cfg_get("FE3H_INPUT");
    int want = cur_active && !cur_rel && !cur_suspend && g_block != 1 && g_menu != 1 &&
               mouse_sens_get() > 0 && !(in && !strcmp(in, "none")) &&
               (SDL_GetWindowFlags((SDL_Window *)gfx_window_handle()) & SDL_WINDOW_INPUT_FOCUS);
    if (want) {
        SDL_HideCursor();
        SDL_SetWindowRelativeMouseMode((SDL_Window *)gfx_window_handle(), 1);
        if (!cur_captured) mouse_dx = mouse_dy = 0;
        cur_captured = 1;
    } else {
        if (cur_captured) SDL_SetWindowRelativeMouseMode((SDL_Window *)gfx_window_handle(), 0);
        cur_captured = 0;
    }
}

void input_cursor_suspend(int on) { cur_suspend = on != 0; cursor_update(); }
int input_cursor_released(void) { return cur_rel != 0; }

void input_sdl_event(const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN:
        if (e->key.key == SDLK_ESCAPE && !cur_rel) { cur_rel = 1; cursor_update(); }
        if (e->key.key == SDLK_F11) {
            int fs = !(SDL_GetWindowFlags((SDL_Window *)gfx_window_handle()) & SDL_WINDOW_FULLSCREEN);
            cfg_set("FE3H_FULLSCREEN", fs ? "1" : "0");
            cfg_save();
            gfx_window_apply_settings();
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (cur_rel && e->button.button != SDL_BUTTON_RIGHT) { cur_rel = 0; cursor_update(); }
        break;
    case SDL_EVENT_MOUSE_MOTION:
        mouse_dx += cur_captured ? (long)e->motion.xrel : 0;
        mouse_dy += cur_captured ? (long)e->motion.yrel : 0;
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        cur_active = 1;
        gfx_window_focus_changed(1);
        cursor_update();
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        cur_active = 0;
        gfx_window_focus_changed(0);
        cur_rel = 0;
        cursor_update();
        break;
    }
}

void input_sdl_window(void) { cursor_update(); }
void input_sdl_idle(void) {}
static void scan_pads(void);

static void scan_pads(void) {
    if (pad && SDL_GamepadConnected(pad)) return;
    if (pad) { SDL_CloseGamepad(pad); pad = NULL; rt_log("input: gamepad disconnected"); }
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    for (int i = 0; ids && i < n && !pad; i++) pad = SDL_OpenGamepad(ids[i]);
    SDL_free(ids);
    if (!pad) return;
    pad_rumble = SDL_GetBooleanProperty(SDL_GetGamepadProperties(pad), SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
    pad_east_a = SDL_GetGamepadButtonLabel(pad, SDL_GAMEPAD_BUTTON_EAST) == SDL_GAMEPAD_BUTTON_LABEL_A;
    rt_log("input: gamepad %s connected (rumble %d)", SDL_GetGamepadName(pad) ? SDL_GetGamepadName(pad) : "?", pad_rumble);
}

void input_sdl_keys(uint8_t down[KEY_COUNT]);   // input_sdl_extra.c: the keyboard table poll (binds' BIND_*)

static float stick_dead_get(void) {
    double v = cfg_double("FE3H_STICK_DEADZONE");
    v = v < 0 ? 0 : v > 50 ? 50 : v;
    return (float)v / 100.f;
}

static uint64_t pad_buttons(void) {
    struct { SDL_GamepadButton b; uint64_t bit; } map[] = {
        {SDL_GAMEPAD_BUTTON_SOUTH, B_A}, {SDL_GAMEPAD_BUTTON_EAST, B_B},
        {SDL_GAMEPAD_BUTTON_WEST, B_X}, {SDL_GAMEPAD_BUTTON_NORTH, B_Y},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, B_L}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, B_R},
                {SDL_GAMEPAD_BUTTON_BACK, B_MINUS}, {SDL_GAMEPAD_BUTTON_START, B_PLUS},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, B_STICK_L}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, B_STICK_R},
        {SDL_GAMEPAD_BUTTON_DPAD_UP, B_UP}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, B_DOWN},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, B_LEFT}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, B_RIGHT},
    };
    uint64_t bits = 0;
    for (size_t i = 0; i < sizeof map / sizeof *map; i++)
        if (SDL_GetGamepadButton(pad, map[i].b)) bits |= 1ull << map[i].bit;
    // triggers are axes in SDL3: past half-travel they press the button, as input_win.c does
    if (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > INT16_MAX / 2) bits |= 1ull << B_ZL;
    if (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > INT16_MAX / 2) bits |= 1ull << B_ZR;
    return bits;
}

// Ported from runtime/input_win.c script_load/script_apply: FE3H_INPUT_SCRIPT=<file> ("<tick> <button> [hold]"
// or "<tick> LSTICK|RSTICK <x> <y> [hold]") merged into the controller state for scripted testing.
typedef struct { uint64_t at, hold; int bit, stick, timed; int32_t x, y; int logged; char text[48]; } ScriptEv;
static const struct { const char *name; int bit; } script_buttons[] = {
    {"A", B_A}, {"B", B_B}, {"X", B_X}, {"Y", B_Y}, {"LCLICK", B_STICK_L}, {"RCLICK", B_STICK_R}, {"L", B_L}, {"R", B_R},
    {"ZL", B_ZL}, {"ZR", B_ZR}, {"PLUS", B_PLUS}, {"MINUS", B_MINUS}, {"LEFT", B_LEFT}, {"UP", B_UP}, {"RIGHT", B_RIGHT}, {"DOWN", B_DOWN},
};
static ScriptEv *script_ev;
static int script_n, script_state;

static void script_load(void) {
    script_state = 1;
    const char *path = cfg_get("FE3H_INPUT_SCRIPT");
    if (!path || !*path) return;
    FILE *f = fopen(path, "r");
    if (!f) { rt_log("input: cannot open FE3H_INPUT_SCRIPT %s", path); return; }
    char line[256];
    int cap = 0, ln = 0;
    while (fgets(line, sizeof line, f)) {
        ln++;
        char *h = strchr(line, '#');
        if (h) *h = 0;
        char name[32];
        double at;
        int off = 0, timed = line[0] == '@';
        if (sscanf(line + timed, "%lf %31s%n", &at, name, &off) < 2 || at < 0) continue;
        off += timed;
        double unit = timed ? 1000.0 : 1.0;
        ScriptEv e = {.at = (uint64_t)(at * unit + 0.5), .hold = timed ? 66667 : 4, .bit = -1, .timed = timed};
        long a, b;
        double c;
        if (!strcmp(name, "LSTICK") || !strcmp(name, "RSTICK")) {
            int n = sscanf(line + off, "%ld %ld %lf", &a, &b, &c);
            if (n < 2) { rt_log("input: script line %d: %s needs x y [hold]", ln, name); continue; }
            e.stick = name[0] == 'L' ? 1 : 2; e.x = (int32_t)a; e.y = (int32_t)b;
            if (n >= 3 && c > 0) e.hold = (uint64_t)(c * unit + 0.5);
            snprintf(e.text, sizeof e.text, "%s %d %d", name, e.x, e.y);
        } else {
            for (size_t i = 0; i < sizeof script_buttons / sizeof *script_buttons; i++)
                if (!strcmp(name, script_buttons[i].name)) e.bit = script_buttons[i].bit;
            if (e.bit < 0) { rt_log("input: script line %d: unknown button %s", ln, name); continue; }
            if (sscanf(line + off, "%lf", &c) == 1 && c > 0) e.hold = (uint64_t)(c * unit + 0.5);
            snprintf(e.text, sizeof e.text, "%s", name);
        }
        if (script_n == cap) {
            cap = cap ? cap * 2 : 32;
            script_ev = realloc(script_ev, (size_t)cap * sizeof *script_ev);
            if (!script_ev) { script_n = 0; fclose(f); return; }
        }
        script_ev[script_n++] = e;
    }
    fclose(f);
    rt_log("input: script %s, %d events", path, script_n);
}

static void script_apply(uint64_t *b, int32_t sl[2], int32_t sr[2]) {
    if (!script_state) script_load();
    if (!script_n) return;
    uint64_t tick = frame_step_ticks();
    int64_t w = frame_step_world_us();
    for (int i = 0; i < script_n; i++) {
        ScriptEv *e = &script_ev[i];
        if (e->timed && w < 0) continue;
        uint64_t now = e->timed ? (uint64_t)w : tick;
        if (now < e->at || (now >= e->at + e->hold && (e->logged || !e->timed))) continue;
        if (!e->logged) {
            e->logged = 1;
            if (e->timed) rt_log("input: script at %.1f ms: %s", w / 1000.0, e->text);
            else rt_log("input: script tick %llu: %s", (unsigned long long)tick, e->text);
        }
        if (e->stick) { int32_t *s = e->stick == 1 ? sl : sr; s[0] = e->x; s[1] = e->y; }
        else *b |= 1ull << e->bit;
    }
}

void input_poll(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    *buttons = 0;
    *lx = *ly = *rx = *ry = 0;
    if (g_block == 1 || g_menu == 1) return;   // the gates input.h documents
    SDL_LockMutex(lock);
    if (!state) state = SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_EVENTS) ? 1 : -1;
    if (state == 1) scan_pads();
    if (state == 1 && pad) {
        *buttons = pad_buttons();
        float dead = stick_dead_get();
        int32_t l[2], r[2];
        input_pad_stick(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX),
                        -(int32_t)SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY), dead, l);
        input_pad_stick(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX),
                        -(int32_t)SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY), dead, r);
        *lx = l[0]; *ly = l[1]; *rx = r[0]; *ry = r[1];
    }
    SDL_UnlockMutex(lock);
    // r21: the keyboard BIND_* poll over SDL_GetKeyboardState (input_sdl_extra.c's table), the same merge
    // input_win.c does - the game's input_map (input_map.c) turns keys into actions
    {
        static unsigned seen = ~0u;
        unsigned v = cfg_version();
        if (v != seen) {
            seen = v;
            input_map_configure();
        }
        uint8_t k[KEY_COUNT];
        input_sdl_keys(k);
        *buttons |= input_map_buttons(k);
        int32_t stick[2];
        input_map_stick(k, 0, stick);   // the keyboard's left stick (the map's LSTICK_* actions)
        if (stick[0] || stick[1]) { *lx = stick[0]; *ly = stick[1]; }
        input_map_stick(k, 1, stick);   // the right, when a BIND gives it
        if (stick[0] || stick[1]) { *rx = stick[0]; *ry = stick[1]; }
    }
    if (cur_captured) {
        int32_t held[2] = {0, 0};
        input_mouse_stick((int32_t)mouse_dx, (int32_t)mouse_dy, 1.0 / 60.0, (float)mouse_sens_get(), held);
        mouse_dx = mouse_dy = 0;
        if (held[0] || held[1]) { *rx = held[0]; *ry = held[1]; }
    }
    int32_t sl[2] = {*lx, *ly}, sr[2] = {*rx, *ry};
    script_apply(buttons, sl, sr);
    *lx = sl[0]; *ly = sl[1]; *rx = sr[0]; *ry = sr[1];
}

void input_block(int on) { g_block = on; cursor_update(); }
void input_menu(int on) { g_menu = on; cursor_update(); }

int input_rumble(uint16_t low, uint16_t high, uint32_t ms) {
    (void)ms;   // SDL's rumble carries its own duration; the caller's ms is respected below
    SDL_LockMutex(lock);
    int ok = 0;
    if (state == 1 && pad && pad_rumble) {
        int s = cfg_int("FE3H_RUMBLE_STRENGTH");
        if (s < 0) s = 80;
        if (s > 100) s = 100;
        ok = SDL_RumbleGamepad(pad, (Uint16)((float)low * s / 100.0f), (Uint16)((float)high * s / 100.0f), 500);
    }
    SDL_UnlockMutex(lock);
    return ok;
}

int input_rumble_triggers_enabled(void) { return 0; }
int input_motion_enabled(void) { return 0; }
void input_motion_axes(const float sdl_acc[3], const float sdl_gyro[3], double acc_g[3], double gyro[3]) {
    // no motion sensors on this first pass (input_win.c's sensor thread ports next)
    (void)sdl_acc; (void)sdl_gyro;
    memset(acc_g, 0, 3 * sizeof(double));
    memset(gyro, 0, 3 * sizeof(double));
}
void input_motion_start(void) {}
int input_motion_poll_hz(void) { return 200; }
int input_pad_layout(void) {
    unsigned ver = cfg_version();
    if (pad_layout >= 0 && ver == pad_layout_ver) return pad_layout;
    pad_layout_ver = ver;
    const char *l = cfg_value("FE3H_PAD_LAYOUT");
    if (l && !strcmp(l, "xbox")) pad_layout = PAD_LAYOUT_XBOX;
    else if (l && !strcmp(l, "nintendo")) pad_layout = PAD_LAYOUT_NINTENDO;
    else pad_layout = pad_east_a ? PAD_LAYOUT_NINTENDO : PAD_LAYOUT_XBOX;
    return pad_layout;
}


// ---- r21: the shared half input_sdl_extra.c (the menu's remapping helpers) calls

SDL_Gamepad *input_sdl_pad(void) { return pad; }

void input_sdl_poll_raw(uint64_t *buttons, int32_t *lx, int32_t *ly, int32_t *rx, int32_t *ry) {
    // input_poll without the game gates (input_block/input_menu): the menu polls while it is open
    *buttons = 0;
    *lx = *ly = *rx = *ry = 0;
    SDL_LockMutex(lock);
    if (!state) state = SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_EVENTS) ? 1 : -1;
    if (state == 1) scan_pads();
    if (state == 1 && pad) {
        *buttons = pad_buttons();
        float dead = stick_dead_get();
        int32_t l[2], r[2];
        input_pad_stick(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX),
                        -(int32_t)SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY), dead, l);
        input_pad_stick(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX),
                        -(int32_t)SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY), dead, r);
        *lx = l[0]; *ly = l[1]; *rx = r[0]; *ry = r[1];
    }
    SDL_UnlockMutex(lock);
}

int input_sdl_pad_read(uint64_t *buttons, int32_t *lx, int32_t *ly) {
    // input_win.c's input_pad_read: the open gamepad's state alone (ov_probe.c's UI probe), 0 without one
    *buttons = 0;
    *lx = *ly = 0;
    SDL_LockMutex(lock);
    if (!state) state = SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_EVENTS) ? 1 : -1;
    if (state == 1) scan_pads();
    int ok = state == 1 && pad && SDL_GamepadConnected(pad);
    if (ok) {
        *buttons = pad_buttons();
        float dead = stick_dead_get();
        int32_t l[2], r[2];
        input_pad_stick(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX),
                        -(int32_t)SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY), dead, l);
        input_pad_stick(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX),
                        -(int32_t)SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY), dead, r);
        *lx = l[0]; *ly = l[1];
        (void)r;
    }
    SDL_UnlockMutex(lock);
    return ok;
}

