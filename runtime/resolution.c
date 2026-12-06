// FE3H game resolution: the size the game composes its frame in, above the shipped 1920x1080 (docked) and
// below it for GPUs that cannot hold 1080p. The port of Astral Chain Recomp's runtime/resolution.c
// (https://github.com/captainj-sparrow/astral-chain-pc-recomp, MIT), adapted to FE3H:
//
// - FE3H (Koei KTGL) renders 1920x1080 docked / 1280x720 handheld, one output size, no Astral-Chain-style
//   1600x900 scene ladder known; the scene follows the output at the game's own ratio until FE3H's ladder
//   is measured (tools/find_res_sites.py finds the sites; until then only the present-side scaling below
//   and the heap growth are active).
// - Settings, read at start: FE3H_OUTPUT_RES = <w>x<h> (default 1920x1080, the game's own) or one of the
//   menu's sizes (720p, 900p, 1080p, 1440p, 1800p, 2160p, ultrawide). FE3H_RENDER_SCALE = the 3D scene's
//   size relative to the output: "game" (default) or a percentage; above 100 the game supersamples.
// - The present side (gfx_window.c) is already resolution-agnostic: it blits the game's image to the
//   window, FSR-scaling when the window is larger (vk_fsr.c), so an output size the game draws itself
//   needs no present change.
// - The heap side: KTGL's render-target heap is sized for 1080p; a bigger output needs a bigger one.
//   FE3H's heap table is not Astral Chain's HeapDef byml (that was agl); until the FE3H table is found
//   this file only grows the application pool by the measured pixels (res_heap_extra_bytes), which the
//   FE3H stub already wired into memory.c, and logs what it did.
//
// Patch sets (active once tools/find_res_sites.py's output is confirmed into recomp/patches-v327680.txt):
//   set output FE3H_OUTPUT_RES 0 — the movz sites that load the output width/height; their replacements
//   read this module's page (res_out_w()/res_out_h()), so the game builds its targets at the chosen size.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"

#define BASE_W 1920u
#define BASE_H 1080u
#define MIN_W 1280u
#define MIN_H 720u
#define MAX_W 7680u
#define MAX_H 4320u

static struct {
    int decided;
    unsigned ow, oh;            // the output size in effect (the game's own until the patch set is on)
    unsigned want_w, want_h;    // what FE3H_OUTPUT_RES asked for
    int on;                     // the output patch set exists and is on
} R;

// res_output_grid: any 16:9 size the menu offers, as 32n x 18n (Astral Chain's rule; keeps the game's
// aspect checks happy). Returns 1 and fills w/h, or 0 for a value outside the rule.
int res_output_grid(const char *o, unsigned *w, unsigned *h) {
    unsigned a = 0, b = 0;
    char tail;
    if (!o || sscanf(o, "%ux%u%c", &a, &b, &tail) != 2) return 0;
    if (a < MIN_W || b < MIN_H || a > MAX_W || b > MAX_H) return 0;
    if (a % 32 || b % 18) return 0;
    if ((uint64_t)a * 9 != (uint64_t)b * 16) return 0;
    if (w) *w = a;
    if (h) *h = b;
    return 1;
}

void res_wanted(unsigned out[2]) {
    if (!R.decided) {
        R.decided = 1;
        R.want_w = BASE_W, R.want_h = BASE_H;
        const char *o = cfg_value("FE3H_OUTPUT_RES");
        unsigned w, h;
        if (res_output_grid(o, &w, &h)) R.want_w = w, R.want_h = h;
        else if (o && *o && strcmp(o, "1920x1080"))
            rt_log("resolution: FE3H_OUTPUT_RES='%s' is not a 16:9 size of 32n x 18n in %ux%u..%ux%u; "
                   "1920x1080", o, MIN_W, MIN_H, MAX_W, MAX_H);
        R.ow = BASE_W, R.oh = BASE_H;
        R.on = rt_patch_set("output") >= 0 && rt_patch_enabled(rt_patch_set("output"));
        if (R.on) R.ow = R.want_w, R.oh = R.want_h;
    }
    out[0] = R.want_w;
    out[1] = R.want_h;
}

// The host helpers the patched movz sites call (see the patch table): the output size the game draws.
static unsigned scene_ratio_num(void) {
    // FE3H_RENDER_SCALE: "game" keeps whatever the site's original would do (helpers return 0 = not set,
    // so the patch should leave the register alone — see the patch file's csel variant); a percentage
    // scales the output. Until FE3H's own scene ladder is measured, "game" is 100 %.
    const char *s = cfg_value("FE3H_RENDER_SCALE");
    if (!s || !strcmp(s, "game")) return 0;
    char *end;
    long v = strtol(s, &end, 10);
    if (end == s || v < 50 || v > 200) return 0;
    return (unsigned)v;
}

uint64_t res_heap_extra_bytes(void) {
    unsigned out[2];
    res_wanted(out);
    double pixels = (double)out[0] * out[1] / ((double)BASE_W * BASE_H);
    if (pixels <= 1.0) return 0;
    // Astral Chain's measured render-target cost: about 955 MiB at 4K, i.e. ~2.28x the 1080p budget's
    // pixel ratio (4K is 4x the pixels). Take the same per-pixel figure, rounded up to 2 MiB steps
    // (memory.c's granularity), and only above 1080p.
    double mib = 955.0 * (pixels - 1.0) / 3.0;
    uint64_t two_mib = 2ull << 20;
    uint64_t bytes = (uint64_t)(mib * 1024.0 * 1024.0);
    return (bytes + two_mib - 1) / two_mib * two_mib;
}

uint64_t res_heap_extra_kib(void) { return res_heap_extra_bytes() / 1024; }

int res_heapdef_build(const void *in, size_t n, void **out, size_t *out_n) {
    // FE3H's heap table is not agl's HeapDef byml; nothing to rewrite until it is found.
    (void)in, (void)n, (void)out, (void)out_n;
    return 0;
}

void res_heapdef_served(void) {}

void res_init(void) {
    unsigned out[2];
    res_wanted(out);
    int set = rt_patch_set("output");
    if (set < 0) {
        if (strcmp(cfg_value("FE3H_OUTPUT_RES"), "1920x1080"))
            rt_log("resolution: FE3H_OUTPUT_RES=%ux%u asked for, but this build has no output patch set "
                   "(tools/find_res_sites.py); the game keeps 1920x1080 and the present scales it", out[0], out[1]);
        return;
    }
    if (out[0] != BASE_W || out[1] != BASE_H)
        rt_log("resolution: output %ux%u (patch set 'output'), scene scale %s%%, render-target pool +%llu KiB",
               out[0], out[1], cfg_value("FE3H_RENDER_SCALE"),
               (unsigned long long)res_heap_extra_kib());
}

int res_is_16x9(unsigned w, unsigned h) {
    double r = h ? (double)w / h : 0, want = 16.0 / 9.0;
    return r > want * 0.99 && r < want * 1.01;
}

int res_wants_wide_overlay(const unsigned out[2]) {
    return !res_is_16x9(out[0], out[1]);
}

void res_sizes(unsigned out[2], unsigned scene[2]) {
    unsigned w[2];
    res_wanted(w);
    out[0] = R.on ? R.ow : BASE_W;
    out[1] = R.on ? R.oh : BASE_H;
    unsigned pct = scene_ratio_num();
    if (!pct || !R.on) {
        scene[0] = out[0], scene[1] = out[1];
        return;
    }
    scene[0] = out[0] * pct / 100;
    scene[1] = out[1] * pct / 100;
}

// ---- the host helpers the patched sites call (patches-v327680.txt `output` set, @fn: replacements).
// They write x1/x2 as Astral Chain's rt_res_scene_w1/h2 do; a site patching a `movz w8, #1920` calls
// rt_res_out_w, which sets w8 (x1 in the Cpu array is w8's full register: the lifter maps x registers 1:1,
// so the helper writes c->x[reg] where reg is the movz destination — see the patch file's comments).

void rt_res_out_w8(Cpu *c) { c->x[8] = R.on ? R.ow : BASE_W; }
void rt_res_out_h9(Cpu *c) { c->x[9] = R.on ? R.oh : BASE_H; }
void rt_res_out_w1(Cpu *c) { c->x[1] = R.on ? R.ow : BASE_W; }
void rt_res_out_h2(Cpu *c) { c->x[2] = R.on ? R.oh : BASE_H; }
