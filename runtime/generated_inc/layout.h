// PLACEHOLDER layout.h — the real one is generated per game version by recomp/layout.py into
// build/<version>/ when tools/build_game.py lifts the ExeFS (its -I order puts that first).
// This placeholder carries the v1.2.0 module sizes from docs/plan.md so the runtime compiles
// without a game dump; running with it stops at the loader's layout check.
#pragma once

#define MOD_MAIN_BASE 0x7000000000ull
#define MOD_MAIN_SIZE 0x218c390ull
#define MOD_SUBSDK0_BASE 0x7002200000ull
#define MOD_SUBSDK0_SIZE 0x86d73cull
#define MOD_SUBSDK1_BASE 0x7002c00000ull
#define MOD_SUBSDK1_SIZE 0x71ec54ull
#define MOD_SDK_BASE 0x7003400000ull
#define MOD_SDK_SIZE 0xc760ecull

#define MOD_COUNT 4
#define MOD_LIST(X) X(main, MAIN) X(subsdk0, SUBSDK0) X(subsdk1, SUBSDK1) X(sdk, SDK)
