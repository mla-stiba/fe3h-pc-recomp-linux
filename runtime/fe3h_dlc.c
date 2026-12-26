// FE3H add-on content (Expansion Pass, Cindered Shadows): the host half. The extracted waves live as
// romfs-dlc/<title id>/romfs/ folders (tools/extract_dlc.py) beside the game's own RomFS extraction, and
// this file answers the game's aoc questions from them:
//
//   nn::aoc::Initialize / Finalize                    -> scan FE3H_DLC_DIR (default: <index dir>/romfs-dlc)
//   nn::aoc::CountAddOnContent                        -> how many waves were found
//   nn::aoc::ListAddOnContent(out, offset, count)     -> their indexes (1..n, the folder order, sorted by id)
//   nn::fs::MountAddOnContent(name, ..., index)       -> mount_add(name, M_DLC, "<dlc dir>/<id>/romfs")
//   nn::fs::QueryMountAddOnContentCacheSize           -> 0 (nothing to stage: the folder is the content)
//
// Until this file the port stubbed aoc off ("no add-on content"), so the Expansion Pass never appeared.
// The mount kind is a new one (M_DLC): the DLC tree is read-only host files, like the RomFS patch folders,
// not a working-copy save mount. fs_host.c's path resolution already walks every mounted root the same way.
//
// Environment:
//   FE3H_DLC_DIR=<dir>   where the waves are (default: romfs-dlc next to romfs-index.bin); "0" = none
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cfg.h"
#include "host.h"

uint32_t fs_host_mount_addon(const char *name, int index);   // fs_host.c (M_DLC)
int fs_host_dlc_root(char *out, int n);                      // the directory FE3H_DLC_DIR names

static char dlc_dir[1024];
static int dlc_count;
static char dlc_ids[8][20];      // the folder names (title ids) in mount order

// Scan once, on Initialize (or the first count/list call). The folder names are the DLC title ids
// (tools/extract_dlc.py wrote romfs-dlc/010055D009F79001/...), so their sort order is the wave order.
static void scan(void) {
    static int scanned;
    if (scanned) return;
    scanned = 1;
    if (!fs_host_dlc_root(dlc_dir, sizeof dlc_dir)) {
        rt_log("aoc: no add-on content root (set FE3H_DLC_DIR or place romfs-dlc beside romfs-index.bin)");
        dlc_count = 0;
        return;
    }
    char pattern[1100];
    snprintf(pattern, sizeof pattern, "%s/*", dlc_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        rt_log("aoc: no add-on content in %s", dlc_dir);
        return;
    }
    char ids[8][20];
    int n = 0;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && strlen(fd.cFileName) == 16) {
            snprintf(ids[n], sizeof ids[n], "%s", fd.cFileName);
            if (++n == 8) break;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    // sort ascending: wave order (title ids grow with each wave)
    for (int i = 1; i < n; i++) {
        char keep[20];
        strcpy(keep, ids[i]);
        int j = i - 1;
        while (j >= 0 && strcmp(ids[j], keep) > 0) strcpy(ids[j + 1], ids[j]), j--;
        strcpy(ids[j + 1], keep);
    }
    for (int i = 0; i < n; i++) strcpy(dlc_ids[i], ids[i]);
    dlc_count = n;
    rt_log("aoc: %d add-on content wave%s in %s%s", n, n == 1 ? "" : "s", dlc_dir,
           n ? "" : " (none extracted; tools/extract_dlc.py)");
}

// ==== nn::aoc (the FE3H stubs in ov_system.c/ov_fe3h.c call these instead of answering "none")

void fe3h_aoc_initialize(void) { scan(); }

int fe3h_aoc_count(void) { scan(); return dlc_count; }

// int ListAddOnContent(AddOnContentIndex *out, int offset, int count): indexes are 1..n, offset 0-based.
int fe3h_aoc_list(void *out, int offset, int count) {
    scan();
    if (offset < 0 || count < 0) return -1;
    uint32_t *w = (uint32_t *)out;
    int n = 0;
    for (int i = offset; i < dlc_count && n < count; i++) w[n++] = (uint32_t)(i + 1);
    return n;
}

// ==== nn::fs::MountAddOnContent(const char *name, ..., AddOnContentIndex index)
// The game mounts each wave it lists (FE3H uses "ldlc:<n>"); index 1..n is the scan's order.
// The scanned folder name of wave index (1..count), for fs_host.c's mount root; NULL when out of range.
const char *fe3h_dlc_id(int index) {
    scan();
    if (index < 1 || index > dlc_count) return NULL;
    return dlc_ids[index - 1];
}

uint32_t fe3h_aoc_mount(const char *name, int index) {
    scan();
    if (index < 1 || index > dlc_count) return 0x202;   // FS_R_INVALID_ARGUMENT (module 2, description 2)
    return fs_host_mount_addon(name, index);
}
