// SDL3 input (input_sdl.c): the event entry the window thread calls, and the small queries.
#pragma once
#include <SDL3/SDL.h>
void input_sdl_event(const SDL_Event *e);   // keyboard, mouse, gamepad, focus, cursor
void input_sdl_window(void);                       // cursor state refresh (resize/focus)
void input_sdl_idle(void);                         // pad rescan
float gfx_window_sdl_density(void);                // gfx_window_sdl.c: the menu's DPI scale
