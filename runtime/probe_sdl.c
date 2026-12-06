// runtime/probe_sdl.c - r21: the Linux halves of runtime/dpi_probe.c's probe_dpi (main.c --probe-dpi) and the
// menu screenshot (gfx_window_sdl.c's menu_capture_png).
//
// probe_dpi: the Windows build verifies it is per-monitor-DPI-aware v2 and prints the scale; on Linux the
// windowing is SDL's, which is always "per-monitor aware" (a Wayland window sizes in pixels, the compositor
// scales) - the probe prints the SDL display's DPI and the primary mode, and passes when SDL gives a density
// above 1 (fractional scaling working) or exactly 1 (no scaling, nothing to be aware of). A density of 0
// (SDL's "unknown") fails the probe, as the Windows one fails without the awareness context.
//
// menu_capture_png: the F12 menu screenshot (gfx_window_sdl.c hands the presented pixels); it is boot.c's
// rt_write_png with the BGRA swap, the same save_shot does for --shot.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>
#include <windows.h>   // the shim's types

#include "host.h"
#include "vk.h"

int probe_dpi(void) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        printf("dpi: SDL video init failed (%s)\\n", SDL_GetError());
        printf("probe-dpi: FAIL (no video driver)\\n");
        return 1;
    }
    SDL_DisplayID d = SDL_GetPrimaryDisplay();
    const SDL_DisplayMode *m = d ? SDL_GetDesktopDisplayMode(d) : NULL;
    float dpi = d ? SDL_GetDisplayContentScale(d) : 0.0f;   // 1.0: no scaling, 2.0: 200%
    printf("dpi: sdl display %u, content scale %.2f (scale %.0f%%)\\n", (unsigned)d, dpi, dpi * 100);
    if (m)
        printf("dpi: primary desktop %dx%d @ %.0f Hz\\n", m->w, m->h, m->refresh_rate);
    // a window on Linux sizes in pixels and the compositor scales: the process is per-monitor aware by
    // construction; the probe fails only when SDL reports nothing
    int ok = d && dpi > 0;
    printf("probe-dpi: %s\\n", ok ? "PASS (SDL sizes windows in pixels; the compositor scales)" :
                                    "FAIL (SDL reports no display)");
    SDL_Quit();
    return !ok;
}

void menu_capture_png(const char *path, const uint8_t *px, int w, int h, int bgra) {
    // boot.c's rt_write_png (the FE3H_DUMP writer): a copy with the channels swapped when the swapchain is BGRA
    uint8_t *rgba = (uint8_t *)px;
    uint8_t *own = NULL;
    if (bgra) {
        own = (uint8_t *)malloc(4ull * w * h);
        if (!own) return;
        memcpy(own, px, 4ull * w * h);
        for (uint64_t i = 0; i < 4ull * w * h; i += 4) {
            uint8_t x = own[i];
            own[i] = own[i + 2];
            own[i + 2] = x;
        }
        rgba = own;
    }
    rt_write_png(path, rgba, (uint32_t)w, (uint32_t)h);
    free(own);
}
