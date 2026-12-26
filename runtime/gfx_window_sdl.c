// SDL3 window, Vulkan surface and swapchain for the Linux port of fe3h-pc-recomp. The twin of
// runtime/gfx_window.c (Win32): the same old API (vk.h: gfx_window_start/resize/handle, vk_present_image/
// blit/flip, gfx_vsync_*, gfx_window_apply_settings ...) so the rest of the runtime links unchanged.
//
// What it does: an SDL3 window on the desktop session (Wayland or X11, SDL picks), its Vulkan surface
// through SDL_Vulkan_CreateSurface, the swapchain with the FE3H_COLOR sRGB fix of patch 0001, the
// present blit + FSR hook + capture + thumbnails (carried over from gfx_window.c), the 60 Hz vsync
// thread, and the F11 fullscreen toggle. Input events go to input_sdl_event (input_sdl.c) and the
// menu's adapter (ui/menu_sdl.cpp).
//
// Origin note: the structure follows totk-pc-recomp's runtime/gfx_window_sdl.c @ a08476d (MIT,
// Copyright (c) 2026 Valiantsin Dzerakh) — window, events, DPI, fullscreen — with fe3h's own present
// pipeline (gfx_window.c, the c944f9f lineage this project tested) and the sRGB swapchain fix.
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "fs.h"
#include "gfx.h"
#include "host.h"
#include "input.h"
#include "input_sdl.h"
#include "nvn_api.h"
#include "platform/platform.h"

#include "ui/menu.h"
#include "vk.h"

#define FRAMES 3
#define MAX_IMAGES 8
#define VSYNC_HZ 60ull
#define VSYNC_NS (1000000000ull / VSYNC_HZ)

void menu_sdl_event(const SDL_Event *e);   // ui/menu_sdl.cpp
static int create_swapchain(void);

// ---- state (mirrors gfx_window.c's, one source of truth per OS build)
static SDL_Window *g_win;
static SDL_Thread *g_thread;
static SDL_Mutex *g_start_lock, *g_pl, *g_ql;
static VkSurfaceKHR g_surface;
static int g_started, g_wnd_failed, g_dirty, g_focused = 1, g_focus_msgs;
static int g_fullscreen, g_fs_saved_w, g_fs_saved_h;
static float g_dpi = 96.0f;
static char g_applied_size[32];
static int g_applied_fs = -1;

static VkSwapchainKHR g_sc;
static VkFormat g_sc_fmt;
static VkFormat g_sc_view_fmt;      // FE3H_COLOR: the UNORM twin when the swapchain is sRGB (patch 0001)
static int g_sc_want_srgb = -1;     // matches source VkFormat sRGB-ness unless FE3H_COLOR=unorm forces UNORM
static VkExtent2D g_sc_ext;
static int g_scaler;
static uint32_t g_sc_n;
static VkImage g_sc_img[MAX_IMAGES];
static VkImageView g_sc_view[MAX_IMAGES];
static VkSemaphore g_render_done[MAX_IMAGES];
static VkCommandPool g_pool;
static VkCommandBuffer g_cb[FRAMES];
static VkFence g_fence[FRAMES];
static VkSemaphore g_acquire[FRAMES];
static unsigned g_frame;
static const char *g_present_got = "";

static int g_capture;
static VkBuffer g_cap_buf;
static VmaAllocation g_cap_alloc;
static uint8_t *g_cap_ptr;
static VkDeviceSize g_cap_size;
static int g_cap_w, g_cap_h, g_cap_valid;

static int g_flip_on;
static uint32_t g_flip_idx;

// vsync
static SDL_Mutex *g_vs_lock;
static uint64_t g_vs_ev[16];
static int g_vs_nev;
static volatile long *g_vs_ctr[4];
static int g_vs_nctr;
static volatile int64_t g_ticks;
static uint64_t g_vs_start_ns;

// ---- locks (vk_queue_lock is the runtime's)
void vk_queue_lock(void) { SDL_LockMutex(g_ql); }
void vk_queue_unlock(void) { SDL_UnlockMutex(g_ql); }

static int vsync_main(void *arg) {
    (void)arg;
    uint64_t next = plat_now_ns();
    for (;;) {
        next += VSYNC_NS;
        uint64_t now = plat_now_ns();
        if (now < next) plat_sleep_ns(next - now);
        else next = now;
        SDL_LockMutex(g_vs_lock);
        g_ticks++;
        for (int i = 0; i < g_vs_nev; i++) kern_signal_system_event(g_vs_ev[i]);   // auto-clear system events (kernel.h, as gfx_window.c)
        for (int i = 0; i < g_vs_nctr; i++) __atomic_add_fetch(g_vs_ctr[i], 1, __ATOMIC_RELAXED);
        SDL_UnlockMutex(g_vs_lock);
    }
    return 0;
}

static void vsync_ensure(void) {
    static int on;
    if (!on) {
        on = 1;
        g_vs_lock = SDL_CreateMutex();
        g_vs_start_ns = plat_now_ns();
        SDL_CreateThread(vsync_main, "vsync", NULL);
    }
}

void gfx_vsync_bind(uint64_t system_event) {
    vsync_ensure();
    SDL_LockMutex(g_vs_lock);
    for (int i = 0; i < g_vs_nev; i++) if (g_vs_ev[i] == system_event) { SDL_UnlockMutex(g_vs_lock); return; }
    if (g_vs_nev < 16) g_vs_ev[g_vs_nev++] = system_event;
    SDL_UnlockMutex(g_vs_lock);
}

void gfx_vsync_bind_counter(volatile long *counter) {
    vsync_ensure();
    SDL_LockMutex(g_vs_lock);
    for (int i = 0; i < g_vs_nctr; i++) if (g_vs_ctr[i] == counter) { SDL_UnlockMutex(g_vs_lock); return; }
    if (g_vs_nctr < 4) g_vs_ctr[g_vs_nctr++] = counter;
    SDL_UnlockMutex(g_vs_lock);
}

uint64_t gfx_vsync_ticks(void) { return (uint64_t)__atomic_load_n(&g_ticks, __ATOMIC_RELAXED); }
uint64_t gfx_vsync_time_ns(uint64_t tick) { return g_vs_start_ns + tick * VSYNC_NS; }

int gfx_window_focused(void) { return g_focused; }
void *gfx_window_handle(void) { return g_win; }   // vk.h's neutral handle (SDL_Window*)
unsigned gfx_window_focus_messages(void) { return (unsigned)__atomic_load_n(&g_focus_msgs, __ATOMIC_RELAXED); }

// The probe's GetClientRect through the shim (gfx_window_probe.c's resize check)
int fe3h_sdl_client_size(int *w, int *h) {
    if (!g_win) { *w = *h = 0; return 0; }
    SDL_GetWindowSizeInPixels(g_win, w, h);
    return 1;
}

float gfx_window_sdl_density(void) {
    return g_dpi / 96.0f;   // menu.cpp's density on SDL (totk's ui/menu_sdl.cpp asks this)
}
unsigned gfx_window_dpi(void) { return (unsigned)g_dpi; }

int gfx_window_monitor_size(int *w, int *h) {
    if (!g_win) return 0;
    SDL_DisplayID d = SDL_GetDisplayForWindow(g_win);
    const SDL_DisplayMode *m = SDL_GetDesktopDisplayMode(d);
    if (!m) return 0;
    *w = m->w;
    *h = m->h;
    return 1;
}

double gfx_window_refresh_hz(void) {
    if (!g_win) return 60;
    SDL_DisplayID d = SDL_GetDisplayForWindow(g_win);
    const SDL_DisplayMode *m = SDL_GetDesktopDisplayMode(d);
    return m && m->refresh_rate > 0 ? (double)m->refresh_rate : 60.0;
}

const char *gfx_window_present_mode(void) { return __atomic_load_n(&g_present_got, __ATOMIC_RELAXED); }

// ---- settings (FE3H_WINDOW_SIZE / FE3H_FULLSCREEN), as gfx_window.c's
static void cfg_window_size(int *w, int *h) {
    int x = 0, y = 0;
    if (sscanf(cfg_value("FE3H_WINDOW_SIZE"), "%dx%d", &x, &y) != 2 || x < 640 || y < 360 || x > 7680 || y > 4320)
        sscanf(cfg_meta("WINDOW_SIZE")->def, "%dx%d", &x, &y);
    *w = x;
    *h = y;
}

static void apply_settings_locked(void) {
    if (!g_win) return;
    int w, h;
    cfg_window_size(&w, &h);
    int fs = cfg_bool("FE3H_FULLSCREEN");
    if (fs != g_applied_fs) {
        g_applied_fs = fs;
        SDL_SetWindowFullscreen(g_win, fs);
    }
    if (strcmp(cfg_value("FE3H_WINDOW_SIZE"), g_applied_size)) {
        snprintf(g_applied_size, sizeof g_applied_size, "%s", cfg_value("FE3H_WINDOW_SIZE"));
        if (!fs) SDL_SetWindowSize(g_win, w, h);
        g_dirty = 1;
    }
}

void gfx_window_apply_settings(void) {
    SDL_LockMutex(g_pl);
    apply_settings_locked();
    SDL_UnlockMutex(g_pl);
}

static void window_settings_live(void) {   // called at each present (cfg.c LIVE settings)
    const char *ws = cfg_value("FE3H_WINDOW_SIZE");
    int fs = cfg_bool("FE3H_FULLSCREEN");
    if (strcmp(ws, g_applied_size) || fs != g_applied_fs) gfx_window_apply_settings();
}

void gfx_window_request_close(void) {
    if (g_win) SDL_PushEvent(&(SDL_Event){.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED});
}

void gfx_window_mark_dirty(void) { __atomic_store_n(&g_dirty, 1, __ATOMIC_RELAXED); }

void gfx_window_focus_changed(int on) {   // input_sdl.c calls on focus events (oe messages)
    g_focused = on;
    oe_set_focus(on);
    oe_push_message(OE_MSG_FOCUS_STATE_CHANGED);
    g_focus_msgs++;
}

// ---- Vulkan surface: the extensions SDL needs, and the presentable check
const char *const *gfx_window_vk_extensions(uint32_t *n) {
    if (!SDL_WasInit(SDL_INIT_VIDEO)) {
        if (n) *n = 0;
        return NULL;
    }
    return SDL_Vulkan_GetInstanceExtensions(n);
}

int gfx_window_vk_presentable(VkInstance inst, VkPhysicalDevice pd, uint32_t family) {
    if (!g_surface) return 0;
    VkBool32 ok = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(pd, family, g_surface, &ok);
    return ok == VK_TRUE;
}

// ---- the window thread: events into input_sdl_event + menu_sdl_event, dirty on resize
// The probe's synthetic Win32 messages (gfx_window_probe.c through the shim): translated to the
// SDL paths — focus to gfx_window_focus_changed, keys and clicks into input_sdl_event.
void (*fe3h_sdl_send_message)(void *, unsigned, unsigned, long);
static void sdl_send_message(void *hwnd, unsigned msg, unsigned w, long l) {
    (void)hwnd; (void)l;
    if (msg == 0x1C) gfx_window_focus_changed(w != 0);   // WM_ACTIVATEAPP
    else if (msg == 0x100 || msg == 0x201) {             // WM_KEYDOWN / WM_LBUTTONDOWN
        SDL_Event e = {0};
        if (msg == 0x100) { e.type = SDL_EVENT_KEY_DOWN; e.key.key = w == 0x1B ? SDLK_ESCAPE : (SDL_Keycode)w; }
        else { e.type = SDL_EVENT_MOUSE_BUTTON_DOWN; e.button.button = SDL_BUTTON_LEFT; }
        input_sdl_event(&e);
    }
}

static int window_main(void *arg) {
    fe3h_sdl_send_message = sdl_send_message;
    (void)arg;
    int w, h;
    cfg_window_size(&w, &h);
    g_win = SDL_CreateWindow("FE3H Recomp", w, h, SDL_WINDOW_VULKAN | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                                   SDL_WINDOW_RESIZABLE);
    if (!g_win) {
        rt_log("gfx: SDL_CreateWindow failed: %s", SDL_GetError());
        g_wnd_failed = 1;
        return 1;
    }
    g_applied_fs = cfg_bool("FE3H_FULLSCREEN");
    if (g_applied_fs) SDL_SetWindowFullscreen(g_win, 1);
    snprintf(g_applied_size, sizeof g_applied_size, "%s", cfg_value("FE3H_WINDOW_SIZE"));
    SDL_SetWindowPosition(g_win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    g_dpi = 96.0f * SDL_GetWindowDisplayScale(g_win);
    SDL_ShowWindow(g_win);
    SDL_Event e;
    while (SDL_WaitEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) {
            rt_log("gfx: window closed; exiting");
            fs_save_flush();
            vk_pipeline_save();
            prof_write();
            exit(0);
        }
        input_sdl_event(&e);          // input_sdl.c: keyboard, mouse, gamepad, focus, cursor
        menu_sdl_event(&e);           // menu_sdl.cpp handles F1/ESC to open and guards other events when closed
        if (e.type == SDL_EVENT_WINDOW_RESIZED || e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
            __atomic_store_n(&g_dirty, 1, __ATOMIC_RELAXED);
        if (e.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED)
            g_dpi = 96.0f * SDL_GetWindowDisplayScale(g_win);
        if (e.type == SDL_EVENT_WINDOW_RESTORED || e.type == SDL_EVENT_WINDOW_EXPOSED)
            __atomic_store_n(&g_dirty, 1, __ATOMIC_RELAXED);
    }
    return 0;
}

void gfx_window_start(void) {
    SDL_LockMutex(g_start_lock);
    if (!g_started) {
        if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS))
            rt_fatal("gfx: SDL_Init failed: %s", SDL_GetError());
        if (!vk_init()) rt_fatal("gfx: no usable Vulkan device (see the vk: lines above)");
        VkCtx *c = vk_ctx();
        g_ql = g_ql ? g_ql : SDL_CreateMutex();
        g_pl = g_pl ? g_pl : SDL_CreateMutex();
        if (!g_thread) g_thread = SDL_CreateThread(window_main, "window", NULL);
        for (int i = 0; i < 100 && !g_win && !g_wnd_failed; i++) plat_sleep_ns(10000000ull);
        if (g_wnd_failed || !g_win) rt_fatal("gfx: window creation failed");
        if (!SDL_Vulkan_CreateSurface(g_win, c->instance, NULL, &g_surface))
            rt_fatal("gfx: SDL_Vulkan_CreateSurface failed: %s", SDL_GetError());
        VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                       .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                       .queueFamilyIndex = c->gfx_family};
        if (vkCreateCommandPool(c->device, &pci, NULL, &g_pool) != VK_SUCCESS)
            rt_fatal("gfx: vkCreateCommandPool failed");
        VkCommandBufferAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                          .commandPool = g_pool,
                                          .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                          .commandBufferCount = FRAMES};
        if (vkAllocateCommandBuffers(c->device, &ai, g_cb) != VK_SUCCESS)
            rt_fatal("gfx: vkAllocateCommandBuffers failed");
        for (int i = 0; i < FRAMES; i++) {
            VkFenceCreateInfo fc = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
            vkCreateFence(c->device, &fc, NULL, &g_fence[i]);
            VkSemaphoreCreateInfo sc = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            vkCreateSemaphore(c->device, &sc, NULL, &g_acquire[i]);
        }
        g_frame = 0;
        g_started = 1;
        SDL_LockMutex(g_pl);
        create_swapchain();
        SDL_UnlockMutex(g_pl);
        int cw = 0, ch = 0;
        SDL_GetWindowSizeInPixels(g_win, &cw, &ch);
        rt_log("gfx: window %dx%d at DPI %u, swapchain %ux%u format %d", cw, ch, gfx_window_dpi(),
               g_sc_ext.width, g_sc_ext.height, (int)g_sc_fmt);
        vsync_ensure();
    }
    SDL_UnlockMutex(g_start_lock);
}

// ---- swapchain: fe3h's create_swapchain with the FE3H_COLOR sRGB fix (patch 0001)
static VkPresentModeKHR pick_present_mode(VkPhysicalDevice pd) {
    const char *want = cfg_value("FE3H_VK_PRESENT");
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(pd, g_surface, &n, NULL);
    VkPresentModeKHR modes[8];
    if (n > 8) n = 8;
    vkGetPhysicalDeviceSurfacePresentModesKHR(pd, g_surface, &n, modes);
    int have_mailbox = 0, have_immediate = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) have_mailbox = 1;
        if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR) have_immediate = 1;
    }
    // r20 (fefw-r19's pacing research): the game presents at 30 fps on a typically 60 Hz non-VRR panel —
    // FIFO gives every frame exactly two vblank intervals (33.3 ms even), which reads smoother than
    // mailbox's unpaced queue. Mailbox stays available for high-refresh VRR setups: ask for it.
    VkPresentModeKHR pick = VK_PRESENT_MODE_FIFO_KHR;
    if (want && !strcmp(want, "immediate") && have_immediate) pick = VK_PRESENT_MODE_IMMEDIATE_KHR;
    else if (want && !strcmp(want, "mailbox") && have_mailbox) pick = VK_PRESENT_MODE_MAILBOX_KHR;
    g_present_got = pick == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" :
                    pick == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate" : "fifo";
    return pick;
}

static void destroy_swapchain_locked(VkCtx *c) {
    if (g_sc) vkDestroySwapchainKHR(c->device, g_sc, NULL);
    g_sc = VK_NULL_HANDLE;
    for (uint32_t i = 0; i < MAX_IMAGES; i++) {
        if (g_sc_view[i]) vkDestroyImageView(c->device, g_sc_view[i], NULL);
        g_sc_view[i] = VK_NULL_HANDLE;
        if (g_render_done[i]) vkDestroySemaphore(c->device, g_render_done[i], NULL);
        g_render_done[i] = VK_NULL_HANDLE;
    }
}

static int create_swapchain(void) {
    VkCtx *c = vk_ctx();
    int cw = 0, ch = 0;
    SDL_GetWindowSizeInPixels(g_win, &cw, &ch);
    VkSurfaceCapabilitiesKHR caps;
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(c->phys, g_surface, &caps) != VK_SUCCESS) return 0;
    VkExtent2D ext = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : (VkExtent2D){(uint32_t)cw, (uint32_t)ch};
    if (!ext.width || !ext.height) return 0;
    uint32_t nf = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(c->phys, g_surface, &nf, NULL);
    VkSurfaceFormatKHR fmts[64];
    if (nf > 64) nf = 64;
    vkGetPhysicalDeviceSurfaceFormatsKHR(c->phys, g_surface, &nf, fmts);
    if (!nf) return 0;
    // Match the swapchain format's transfer function to the presented source texture unless FE3H_COLOR=unorm.
    // Presenting R8G8B8A8_UNORM (0x25) into a *_SRGB swapchain applies double linear->sRGB gamma encoding
    // and washes out colors; matching UNORM->UNORM and SRGB->SRGB preserves exact output colors.
    int want_srgb = g_sc_want_srgb > 0 && strcmp(cfg_value("FE3H_COLOR"), "unorm") != 0;
    VkSurfaceFormatKHR sf = fmts[0];
    int found = 0;
    if (want_srgb) {
        for (uint32_t i = 0; i < nf && !found; i++)
            if (fmts[i].format == VK_FORMAT_B8G8R8A8_SRGB && fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { sf = fmts[i]; found = 1; }
        for (uint32_t i = 0; i < nf && !found; i++)
            if (fmts[i].format == VK_FORMAT_R8G8B8A8_SRGB && fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { sf = fmts[i]; found = 1; }
    }
    for (uint32_t i = 0; i < nf && !found; i++)
        if (fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM && fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { sf = fmts[i]; found = 1; }
    for (uint32_t i = 0; i < nf && !found; i++)
        if (fmts[i].format == VK_FORMAT_R8G8B8A8_UNORM && fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { sf = fmts[i]; found = 1; }
    g_sc_view_fmt = (sf.format == VK_FORMAT_B8G8R8A8_SRGB) ? VK_FORMAT_B8G8R8A8_UNORM
                   : (sf.format == VK_FORMAT_R8G8B8A8_SRGB) ? VK_FORMAT_R8G8B8A8_UNORM : sf.format;
    uint32_t count = caps.minImageCount + 1;
    if (caps.maxImageCount && count > caps.maxImageCount) count = caps.maxImageCount;
    if (count > MAX_IMAGES) count = MAX_IMAGES;
    vk_queue_lock();
    vkDeviceWaitIdle(c->device);
    VkSwapchainKHR old = g_sc, new_sc = VK_NULL_HANDLE;
    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & alpha)) {
        static const VkCompositeAlphaFlagBitsKHR order[] = {
            VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
            VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
            VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
        };
        for (size_t i = 0; i < sizeof order / sizeof *order; i++) {
            if (caps.supportedCompositeAlpha & order[i]) { alpha = order[i]; break; }
        }
    }
    VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                              (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    VkSwapchainCreateInfoKHR ci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = g_surface, .minImageCount = count,
        .imageFormat = sf.format, .imageColorSpace = sf.colorSpace, .imageExtent = ext, .imageArrayLayers = 1,
        .imageUsage = usage,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = caps.currentTransform,
        .compositeAlpha = alpha, .presentMode = pick_present_mode(c->phys), .clipped = VK_TRUE,
        .oldSwapchain = old};
    VkResult r = vkCreateSwapchainKHR(c->device, &ci, NULL, &new_sc);
    if (r != VK_SUCCESS) {
        rt_log("gfx: vkCreateSwapchainKHR failed (%d)", (int)r);
        vk_queue_unlock();
        return 0;
    }
    destroy_swapchain_locked(c);
    g_sc = new_sc;
    g_sc_fmt = sf.format;
    g_sc_want_srgb = want_srgb;
    g_sc_ext = ext;
    uint32_t img_n = 0;
    vkGetSwapchainImagesKHR(c->device, g_sc, &img_n, NULL);
    g_sc_n = img_n > MAX_IMAGES ? MAX_IMAGES : img_n;
    vkGetSwapchainImagesKHR(c->device, g_sc, &g_sc_n, g_sc_img);
    VkSemaphoreCreateInfo semi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < g_sc_n; i++) {
        vkCreateSemaphore(c->device, &semi, NULL, &g_render_done[i]);
        VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = g_sc_img[i],
                                    .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = g_sc_view_fmt,   // UNORM twin: raw sRGB bytes
                                    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (vkCreateImageView(c->device, &vi, NULL, &g_sc_view[i]) != VK_SUCCESS) g_sc_view[i] = VK_NULL_HANDLE;
    }
    vk_queue_unlock();
    __atomic_store_n(&g_dirty, 0, __ATOMIC_RELAXED);
    return 1;
}

// ---- present: fe3h's present_image (blit + FSR hook + overlay + capture), SDL lock instead of CRITICAL_SECTION
static void sync_barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 s0,
                         VkAccessFlags2 a0, VkPipelineStageFlags2 s1, VkAccessFlags2 a1) {
    VkImageMemoryBarrier2 b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2, .srcStageMask = s0, .srcAccessMask = a0,
                               .dstStageMask = s1, .dstAccessMask = a1, .oldLayout = from, .newLayout = to,
                               .image = img, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    VkDependencyInfo d = {.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .imageMemoryBarrierCount = 1, .pImageMemoryBarriers = &b};
    vkCmdPipelineBarrier2(cb, &d);
}

static int fit_rect(int cw, int ch, int sw, int sh, int out[4]) {
    out[0] = 0, out[1] = 0, out[2] = sw, out[3] = sh;
    if (cw <= 0 || ch <= 0 || strcmp(cfg_value("FE3H_ASPECT"), "fit")) return 0;
    long long a = (long long)cw * sh, b = (long long)ch * sw;
    if (a < b) {
        int fw = (int)((a + ch / 2) / ch);
        if (fw >= sw - 1) return 0;
        out[0] = (sw - fw) / 2, out[2] = fw;
    } else if (a > b) {
        int fh = (int)(((long long)ch * sw + cw / 2) / cw);
        if (fh >= sh - 1) return 0;
        out[1] = (sh - fh) / 2, out[3] = fh;
    } else {
        return 0;
    }
    return 1;
}

static void free_capture(void) {
    VkCtx *c = vk_ctx();
    if (g_cap_buf) vmaDestroyBuffer(c->vma, g_cap_buf, g_cap_alloc);
    g_cap_buf = VK_NULL_HANDLE;
    g_cap_ptr = NULL;
    g_cap_valid = 0;
}

static int ensure_capture_buffer(void) {
    VkCtx *c = vk_ctx();
    VkDeviceSize need = (VkDeviceSize)g_sc_ext.width * g_sc_ext.height * 4;
    if (g_cap_buf && g_cap_size == need) return 1;
    free_capture();
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = need, .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT};
    VmaAllocationCreateInfo ai = {.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST,
                                  .flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT};
    VmaAllocationInfo info;
    if (vmaCreateBuffer(c->vma, &bi, &ai, &g_cap_buf, &g_cap_alloc, &info) != VK_SUCCESS) { g_cap_buf = VK_NULL_HANDLE; return 0; }
    g_cap_ptr = info.pMappedData;
    g_cap_size = need;
    return g_cap_ptr != NULL;
}

static void flip_locked(void) {
    if (!g_flip_on || !g_sc) return;
    VkCtx *c = vk_ctx();
    VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .swapchainCount = 1, .pSwapchains = &g_sc,
                           .pImageIndices = &g_flip_idx, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_render_done[g_flip_idx]};
    vk_queue_lock();
    VkResult r = vkQueuePresentKHR(c->gfx_queue, &pi);
    vk_queue_unlock();
    if (r != VK_SUCCESS) __atomic_store_n(&g_dirty, 1, __ATOMIC_RELAXED);
    g_flip_on = 0;
}

static int fmt_is_srgb(VkFormat f) {
    return f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

static void present_image(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4], int defer) {
    int general = layout == VK_IMAGE_LAYOUT_GENERAL;
    gfx_window_start();
    VkCtx *c = vk_ctx();
    SDL_LockMutex(g_pl);
    flip_locked();
    int want_srgb = strcmp(cfg_value("FE3H_COLOR"), "unorm") != 0 && fmt && fmt_is_srgb(fmt);
    if (g_sc_want_srgb >= 0 && g_sc_want_srgb != want_srgb) {
        g_sc_want_srgb = want_srgb;
        __atomic_store_n(&g_dirty, 1, __ATOMIC_RELAXED);
    } else if (g_sc_want_srgb < 0) {
        g_sc_want_srgb = want_srgb;
    }
    if (!g_sc || __atomic_load_n(&g_dirty, __ATOMIC_RELAXED)) {
        if (!create_swapchain() && !g_sc) goto out;
    }
    unsigned slot = g_frame % FRAMES;
    if (vkWaitForFences(c->device, 1, &g_fence[slot], VK_TRUE, 5000000000ull) != VK_SUCCESS) {
        rt_log("gfx: present fence wait timed out");
        goto out;
    }
    uint32_t idx = 0;
    VkResult r = vkAcquireNextImageKHR(c->device, g_sc, 1000000000ull, g_acquire[slot], VK_NULL_HANDLE, &idx);
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        __atomic_store_n(&g_dirty, 1, __ATOMIC_RELAXED);
        if (!create_swapchain()) goto out;
        r = vkAcquireNextImageKHR(c->device, g_sc, 1000000000ull, g_acquire[slot], VK_NULL_HANDLE, &idx);
    }
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) goto out;
    if (r == VK_SUBOPTIMAL_KHR) __atomic_store_n(&g_dirty, 1, __ATOMIC_RELAXED);
    vkResetFences(c->device, 1, &g_fence[slot]);

    int cx = 0, cy = 0, cw = w, ch = h;
    if (crop && crop[2] > 0 && crop[3] > 0) { cx = crop[0]; cy = crop[1]; cw = crop[2]; ch = crop[3]; }
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx + cw > w) cw = w - cx;
    if (cy + ch > h) ch = h - cy;
    window_settings_live();
    const char *menu_shot = NULL;
    MenuTarget mt = {c->instance, c->phys, c->device, c->gfx_family, c->gfx_queue, g_sc_view_fmt, g_sc_ext.width,
                     g_sc_ext.height, cw, ch, g_scaler};
    int overlay = g_sc_view[idx] &&
                  menu_overlay_frame(__atomic_load_n(&gfx_counters.frames, __ATOMIC_RELAXED), &mt, &menu_shot);
    int cap = (g_capture || menu_shot) && ensure_capture_buffer();

    VkCommandBuffer cb = g_cb[slot];
    vkResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vkBeginCommandBuffer(cb, &bi);
    VkImage dst = g_sc_img[idx];
    sync_barrier(cb, dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0,
                 VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const int rect[4] = {cx, cy, cw, ch};
    int to[4];
    if (fit_rect(cw, ch, (int)g_sc_ext.width, (int)g_sc_ext.height, to)) {
        VkClearColorValue black = {{0, 0, 0, 1}};
        VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
        sync_barrier(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    } else {
        to[0] = 0; to[1] = 0; to[2] = (int)g_sc_ext.width; to[3] = (int)g_sc_ext.height;
    }
    int fsr = general && vk_fsr_record(cb, slot, src, fmt, w, h, rect, dst, to);
    g_scaler = fsr ? 2 : cw != to[2] || ch != to[3];
    if (!fsr) {
        if (general)
            sync_barrier(cb, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkImageBlit region = {
            .srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .srcOffsets = {{cx, cy, 0}, {cx + cw, cy + ch, 1}},
            .dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, .dstOffsets = {{to[0], to[1], 0}, {to[0] + to[2], to[1] + to[3], 1}}};
        vkCmdBlitImage(cb, src, general ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region, VK_FILTER_LINEAR);
        if (general)
            sync_barrier(cb, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0,
                         VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0);
    }
    VkImageLayout last = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    VkPipelineStageFlags2 last_stage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    VkAccessFlags2 last_write = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    if (overlay) {
        sync_barrier(cb, dst, last, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, last_stage, last_write,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        VkRenderingAttachmentInfo ca = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = g_sc_view[idx],
                                        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                        .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
        VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, g_sc_ext}, .layerCount = 1,
                              .colorAttachmentCount = 1, .pColorAttachments = &ca};
        vkCmdBeginRendering(cb, &ri);
        menu_overlay_draw(cb);
        vkCmdEndRendering(cb);
        last = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        last_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        last_write = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    }
    if (cap) {
        sync_barrier(cb, dst, last, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, last_stage, last_write,
                     VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        VkBufferImageCopy bc = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                .imageExtent = {g_sc_ext.width, g_sc_ext.height, 1}};
        vkCmdCopyImageToBuffer(cb, dst, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_cap_buf, 1, &bc);
        last = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        last_stage = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        last_write = 0;
    }
    sync_barrier(cb, dst, last, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, last_stage, last_write, VK_PIPELINE_STAGE_2_NONE, 0);
    vkEndCommandBuffer(cb);

    VkSemaphoreSubmitInfo wait = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = g_acquire[slot],
                                  .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkSemaphoreSubmitInfo sig = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = g_render_done[idx],
                                 .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
    VkCommandBufferSubmitInfo cbi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, .commandBuffer = cb};
    VkSubmitInfo2 si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2, .waitSemaphoreInfoCount = 1, .pWaitSemaphoreInfos = &wait,
                        .commandBufferInfoCount = 1, .pCommandBufferInfos = &cbi, .signalSemaphoreInfoCount = 1,
                        .pSignalSemaphoreInfos = &sig};
    vk_queue_lock();
    r = vkQueueSubmit2(c->gfx_queue, 1, &si, g_fence[slot]);
    vk_queue_unlock();
    if (r != VK_SUCCESS) {
        rt_log("gfx: present submit failed (%d)", (int)r);
        goto out;
    }
    g_frame++;
    g_flip_on = 1;
    g_flip_idx = idx;
    if (!defer) flip_locked();
    if (cap) {
        vkWaitForFences(c->device, 1, &g_fence[slot], VK_TRUE, 5000000000ull);
        vmaInvalidateAllocation(c->vma, g_cap_alloc, 0, VK_WHOLE_SIZE);
        g_cap_w = (int)g_sc_ext.width;
        g_cap_h = (int)g_sc_ext.height;
        g_cap_valid = 1;
        if (menu_shot) {
            extern void menu_capture_png(const char *path, const uint8_t *px, int w, int h, int bgra);
            menu_capture_png(menu_shot, g_cap_ptr, g_cap_w, g_cap_h, g_sc_view_fmt == VK_FORMAT_B8G8R8A8_UNORM);
        }
    }
out:
    SDL_UnlockMutex(g_pl);
}

void vk_present_image(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4]) {
    present_image(src, layout, fmt, w, h, crop, 0);
}
void vk_present_blit(VkImage src, VkImageLayout layout, VkFormat fmt, int w, int h, const int crop[4]) {
    present_image(src, layout, fmt, w, h, crop, 1);
}
void vk_present_flip(void) {
    SDL_LockMutex(g_pl);
    flip_locked();
    SDL_UnlockMutex(g_pl);
}

void vk_present_capture(int on) { g_capture = on; }

int vk_present_captured(const uint8_t **px, int *w, int *h, VkFormat *fmt) {
    SDL_LockMutex(g_pl);
    int ok = g_cap_valid;
    if (ok) { *px = g_cap_ptr; *w = g_cap_w; *h = g_cap_h; *fmt = g_sc_view_fmt; }
    SDL_UnlockMutex(g_pl);
    return ok;
}

void vk_thumbs_enable(int n) { (void)n; }
void vk_thumbs_frame(uint64_t frame) { (void)frame; }
int vk_thumbs_read(uint64_t frame, uint8_t *rgba) { (void)frame; (void)rgba; return 0; }   // flight thumbnails: Win32-only debug (prof)

void gfx_window_resize(int cw, int ch) {
    gfx_window_start();
    if (!g_win) return;
    SDL_SetWindowSize(g_win, cw, ch);
    SDL_LockMutex(g_pl);
    create_swapchain();
    SDL_UnlockMutex(g_pl);
}

void gfx_window_release_vk(void) {
    VkCtx *c = vk_ctx();
    SDL_LockMutex(g_pl);
    if (c && g_started) {
        vk_queue_lock();
        vkDeviceWaitIdle(c->device);
        vk_queue_unlock();
        g_flip_on = 0;
        menu_vk_release();
        vk_fsr_release();
        free_capture();
        for (int i = 0; i < FRAMES; i++) {
            vkDestroySemaphore(c->device, g_acquire[i], NULL);
            vkDestroyFence(c->device, g_fence[i], NULL);
        }
        destroy_swapchain_locked(c);
        if (g_pool) vkDestroyCommandPool(c->device, g_pool, NULL);
        if (g_surface) vkDestroySurfaceKHR(c->instance, g_surface, NULL);
        g_sc = VK_NULL_HANDLE; g_surface = VK_NULL_HANDLE; g_pool = VK_NULL_HANDLE; g_sc_n = 0;
        g_started = 0;     // the window and its thread stay
    }
    SDL_UnlockMutex(g_pl);
}
