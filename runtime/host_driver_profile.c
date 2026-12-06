// r20 (FE3H Linux): host driver tuning, ported from fefw-r19's diag/host_driver_profile.cpp (the same
// session's research: the iGPU ran GPU-bound with all waits at fence age 2, so the host driver's own
// overheads are the remaining lever). Process-local Mesa/RADV knobs only work before the first
// vkCreateInstance, and a player would have to remember them every launch; this applies them at boot,
// from one place. Every variable is only set when the player has not set it themselves (the player's
// env wins over the profile, the profile over the default), and FE3H_MESA_PROFILE=0 skips everything.
//
//   RADV_PERFTEST=localbos   descriptor rings in host memory: on an APU (the same DDR4 both sides)
//                            every descriptor rewrite saves its DMA copy. Pure win on Renoir/Vega.
//   mesa_no_dither=1         the swapchain is 8-bit SDR; the game asks for no dithering.
#include <stdlib.h>
#include <string.h>
#include <windows.h>   // the Linux port's Win32-compat shim pulls the host types; cfg/rt_log live in host.h
#include "host.h"
#include "cfg.h"

static void profile_set(const char *name, const char *value, const char *why) {
    if (getenv(name)) return;   // the player's own setting wins
#ifndef _WIN32
    setenv(name, value, 0);   // 0: never overwrite
    rt_log("vk: driver profile: %s = %s (%s)", name, value, why);
#endif
}

void host_driver_profile(void) {
    if (cfg_get("FE3H_MESA_PROFILE") && !strcmp(cfg_get("FE3H_MESA_PROFILE"), "0")) return;
    profile_set("RADV_PERFTEST", "localbos", "descriptor rings in host memory: no DMA copy on an iGPU");
    profile_set("mesa_no_dither", "1", "sdr8 swapchain, the game asks for no dithering");
}
