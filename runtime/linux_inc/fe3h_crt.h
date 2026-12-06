// Linux port: the MSVC CRT name variants the runtime uses outside windows.h-including files
// (cfg.c's _strdup maps by -D; these two take arguments, so they map to real functions here).
#pragma once
#include <stdlib.h>
#ifndef MAX_PATH
#define MAX_PATH 4096   // Windows' is 260; the runtime's paths fit both
#endif
#include <time.h>
#include <unistd.h>
static inline int fe3h_putenv_s(const char *name, const char *value) { return setenv(name, value, 1); }
static inline struct tm *fe3h_localtime_s(const time_t *t, struct tm *out) { return localtime_r(t, out); }

// The A-variants of the file calls the probes use (gfx_shader_probe.c, ...): the shim's windows.h has
// the W ones; these stand alone for files that include neither.
static inline int fe3h_delete_file_a(const char *path) { return unlink(path) == 0; }
static inline int fe3h_remove_directory_a(const char *path) { return rmdir(path) == 0; }
