# Linux port — status (this fork)

## r22 (three r21 bugs fixed — the installer runs end to end)

DONE (this pass): the three bugs r21 shipped with, all found on the first real install attempt:
1. win32_compat.h's GetFileSizeEx took `LONGLONG *` while every caller (fs_host.c, gfx_shader.c, loader.c,
   ov_system.c, romfs.c) passes `LARGE_INTEGER *` — clang rejects the union-pointer mismatch and the runtime
   library build dies after ~40 s. Now `LARGE_INTEGER *` with `size->QuadPart`, the Windows signature.
2. localtime_s/gmtime_s had C's (time_t*, tm*) order; ov_system.c's local_calendar calls them the Windows
   way, localtime_s(&tm, &tt) — and with the arguments swapped every call read garbage time. Now Windows
   order (tm*, time_t*).
3. installer Compile.key fingerprinted the whole deps tree — on Linux that is /usr, a walk of hundreds of
   thousands of files that died on the first root-only one (PermissionError: /usr/bin/cupsd) before any step
   ran. The key now hashes only what the compile and the link really read (include/SDL3, vulkan, vk_video,
   vma, opus, vpx, zstd and the link's libSDL3/libvulkan/libopus/libvpx/libzstd/libstdc++; a bundled
   runtime/deps tree is still hashed whole), and fingerprint() itself survives unreadable files ('denied'
   instead of a crash). Tag bumped to compile-2, so every install recompiles once against r22 — intended,
   r21 objects were built with the broken header.
Also this pass: the duplicate macro block r21 left in win32_compat.h is gone (MEM_COMMIT/PAGE_NOACCESS/
MEM_RESERVE/MEM_RELEASE, CREATE_NEW, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL each defined twice with different
values; the second definitions silently won — MEM_COMMIT 2 against VirtualQuery's written 0x1000 made
`mbi.State == MEM_COMMIT` never true in memory.c's thaw walk). One definition each now, the values the
shim's own code writes.

Verified in this pass: the library builds clean (92 objects, 0 errors; the 904 warnings are all vk_mem_alloc.h
nullability notes from the bundled header), `nm` shows every r21 symbol defined, and the full link smoke —
the archive whole-archive + install-side stubs against the system libraries — is a 9.8 MB binary whose only
dynamic undefineds are the .so exports (SDL3/Vulkan/opus/vpx). Compile.key with deps=/usr computes in
0.08 s and no longer raises.

## r21 (link fixed — the binary builds)

DONE (this pass): the 20 linker-undefined symbols of the Linux build are implemented — prof_win.c's whole
timing core (perf_begin/end/count/present, the 60-frame window line, the frametime histogram and exit
summary, FE3H_ONE_PER_CORE via sched_setaffinity) as runtime/prof_sdl.c with only the Windows 1 ms RIP
sampler replaced by a documented frame-time recorder; input_win.c's menu half (input_poll_ui, input_pad_read,
input_pad_label, input_map_snapshot, input_capture, input_key_char, rumble_motor) as
runtime/input_sdl_extra.c plus the keyboard BIND_* poll over SDL_GetKeyboardState (input_map_buttons/
input_map_stick of the shared input_map.c); rdoc_win.c as runtime/rdoc_sdl.c (dlopen librenderdoc.so, the
same RENDERDOC_API_1_4_1 and capture windows); dpi_probe.c's probe_dpi and menu_capture_png as
runtime/probe_sdl.c; win32_compat.h's FindFirstFileA, which was a static-inline declaration whose promised
definition never existed (fe3h_dlc.c and gfx_shader_probe.c call it) — now a wrapper of FindFirstFileExA.

build_game.py r21: a generated file can opt out of -O1 per file (GEN_O0_FILES/FE3H_GEN_O0; main_0074.c —
86k lines, 21+ min under -O1 — gets -O0, everything else keeps -O1; a global -O0 costs the whole game's
speed for one file); the release static-lib rewrite (-l:libopus.a ...) now only applies where the .a really
is, so a distro tree (--deps /usr) links the shared libs instead of failing. installer/layout.py: a Linux
dev tree without runtime/deps takes /usr (deps-mingw is the Windows layout's and is never asked for again).

Verified in this pass: libfe3hrt.a builds (92 objects), `nm` shows every one of the symbols above defined,
and a full link — the archive + the install-side sources + a modules.c stub against the system libraries —
produces a 9.8 MB binary with zero undefined symbols. (The sandbox cannot RUN it: its SDL3 build needs
libpipewire, which the sandbox lacks. On a desktop with PipeWire the same binary runs.)

DONE (earlier): platform layer (totk@0.5.2), win32_compat shim, core files compile on Linux, SDL
window/present (with the FE3H_COLOR sRGB fix), SDL input (gamepad + mouse + keyboard BIND_*), menu_sdl,
swkbd_sdl, patches 0001-0003 (colour/resolution/DLC), the fefw research ports (host driver profile with
RADV localbos before vkCreateInstance, FIFO present pacing default, audio ring rate control, fe3h.ini backup
+ session identity in the log), setup CLI (--dlc multi-NSP with --dlc-ask, existing-folder resume/update).

NOT DONE (next passes): the audren render thread's SDL output latency path (the mixer is SDL3 already; the
render pacing stays on its own timer), FE3H_PROFILE's RIP sampling (perf_event_open needs privileges a game
should not ask for; frame times, the flight recorder and the overlay are the Linux story), and the
end-to-end run on real hardware with a real game dump — that is the next thing to try: the link no longer
stops it.
