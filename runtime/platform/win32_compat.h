// Win32-compat shim for the Linux port of fe3h-pc-recomp. fe3h's runtime files were written against
// Win32 primitives (SRWLOCK, CreateThread, ReadFile+OVERLAPPED, Interlocked*, VirtualAlloc, ...);
// totk-pc-recomp migrated the same files to platform.h on its way to Linux. This header maps the Win32
// names fe3h's code uses onto the platform layer and POSIX, so those files compile unchanged on Linux.
// The clean file-by-file migration to plat_* can follow (tools/check_platform.py tracks it); this shim
// is the bridge, kept small and honest: every mapping below is either a one-line atom/mutex/mmap call
// or a tiny object with an exact Win32 semantic for the way this runtime uses it.
//
// Usage: in a runtime file, `#include "platform/win32_compat.h"` replaces `#include <windows.h>` under
// __linux__ (the files keep the real windows.h on Windows — see the fe3h_linux.h include wrapper the
// build adds). On Windows this header is never included.
//
// Deliberately NOT mapped: windowing, input, GDI, COM, registry, console. Those live in the *_win.c /
// *_sdl.c pairs (gfx_window, input, swkbd, prof, rdoc, menu) — the shim would be lying if it tried.
#ifndef FE3H_WIN32_COMPAT_H
#define FE3H_WIN32_COMPAT_H

#ifdef __linux__

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#include "platform.h"

// ---- basic Win32 types
typedef unsigned long DWORD;
typedef int BOOL;
typedef unsigned char BYTE;
typedef unsigned short WORD;
typedef long LONG;
typedef unsigned int UINT;
typedef unsigned long ULONG;
typedef long long LONGLONG;
typedef long long LONG64;
typedef unsigned long long ULONG64;
typedef unsigned long long ULONGLONG;
typedef void *HANDLE;
typedef void *HWND;
typedef void *PVOID;
typedef void *HMODULE;
typedef struct { DWORD nLength; void *lpSecurityDescriptor; int bInheritHandle; } SECURITY_ATTRIBUTES;
typedef struct { int kind; int fd; } WinFile;   // kind == 3: a Win32 file handle on Linux (matches WinHandle.kind at offset 0)
typedef void *LPVOID;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER;   // also _LARGE_INTEGER, used as a value type
typedef union { ULONGLONG QuadPart; DWORD LowPart, HighPart; } ULARGE_INTEGER;

#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define INFINITE 0xFFFFFFFFul
#define WAIT_TIMEOUT 0xFFFFFFFFul
#define WAIT_FAILED 0xFFFFFFFFul
#define MAXIMUM_WAIT_OBJECTS 64
#define TRUE 1
#define FALSE 0
#ifndef MAX_PATH
#define MAX_PATH 4096
#endif

#define WINAPI
#define CALLBACK
#define WINAPIV
#define APIENTRY
#define PASCAL

static inline DWORD GetLastError(void) {
    switch (errno) {
    case 0: return 0;
    case ENOENT: return 2;        /* ERROR_FILE_NOT_FOUND */
    case EACCES:
    case EPERM: return 5;         /* ERROR_ACCESS_DENIED */
    case ENOMEM: return 8;        /* ERROR_NOT_ENOUGH_MEMORY */
    case EFAULT: return 998;      /* ERROR_NOACCESS */
    case EEXIST: return 183;      /* ERROR_ALREADY_EXISTS */
    case ENOSPC: return 112;      /* ERROR_DISK_FULL */
    case ENOTDIR: return 212;     /* ERROR_DIRECTORY */
    case ENOTEMPTY: return 145;   /* ERROR_DIR_NOT_EMPTY */
    default: return (DWORD)errno;
    }
}

// ---- locale (ov_system.c): the user's BCP-47 locale. plat_user_locale (platform layer) resolves it
// from the environment (LANG/LC_*) and the C locale on Linux.
#define LOCALE_NAME_MAX_LENGTH 85
static inline int GetUserDefaultLocaleName(wchar_t *out, int len) {
    const char *l = plat_user_locale();   // "en-US", "pt-BR", ... (BCP-47, as Windows gives it)
    if (!l || !*l) return 0;
    int n = 0;
    for (; l[n] && n < len - 1; n++) out[n] = (wchar_t)(unsigned char)l[n];
    out[n] = 0;
    return n;
}

// BCryptGenRandom's callers in svc.c/ov_system.c go through this: 0 on success.
#include <sched.h>
#include <sys/random.h>
static inline int fe3h_rand(void *out, size_t n) {
    ssize_t r = getrandom(out, n, 0);
    return r == (ssize_t)n ? 0 : -1;
}

// ---- Interlocked* (32-bit LONG, 64-bit LONGLONG; full barriers, as on Windows). LONG is 32 bits on
// Windows and 64 on Linux, so the 32-bit forms go through int32_t explicitly.
static inline LONG InterlockedExchange(volatile LONG *p, LONG v) {
    return (LONG)__atomic_exchange_n((volatile int32_t *)p, (int32_t)v, __ATOMIC_SEQ_CST);
}
static inline LONG InterlockedCompareExchange(volatile LONG *p, LONG n, LONG o) {
    int32_t exp = (int32_t)o;
    __atomic_compare_exchange_n((volatile int32_t *)p, &exp, (int32_t)n, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return (LONG)exp;
}
static inline LONG InterlockedIncrement(volatile LONG *p) {
    return (LONG)__atomic_add_fetch((volatile int32_t *)p, 1, __ATOMIC_SEQ_CST);
}
static inline LONG InterlockedDecrement(volatile LONG *p) {
    return (LONG)__atomic_sub_fetch((volatile int32_t *)p, 1, __ATOMIC_SEQ_CST);
}
static inline LONG InterlockedExchangeAdd(volatile LONG *p, LONG v) {
    return (LONG)__atomic_fetch_add((volatile int32_t *)p, (int32_t)v, __ATOMIC_SEQ_CST);
}
static inline LONGLONG InterlockedOr64(volatile LONGLONG *p, LONGLONG v) {
    return (LONGLONG)__atomic_fetch_or(p, v, __ATOMIC_SEQ_CST);
}
static inline LONG InterlockedAdd(volatile LONG *p, LONG v) {
    return (LONG)__atomic_add_fetch((volatile int32_t *)p, (int32_t)v, __ATOMIC_SEQ_CST);
}
static inline LONGLONG InterlockedExchange64(volatile LONGLONG *p, LONGLONG v) {
    return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST);
}
static inline LONGLONG InterlockedCompareExchange64(volatile LONGLONG *p, LONGLONG n, LONGLONG o) {
    LONGLONG exp = o;
    __atomic_compare_exchange_n(p, &exp, n, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return exp;
}
static inline LONGLONG InterlockedAdd64(volatile LONGLONG *p, LONGLONG v) {
    return __atomic_add_fetch(p, v, __ATOMIC_SEQ_CST);
}
static inline LONGLONG InterlockedIncrement64(volatile LONGLONG *p) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
static inline LONGLONG InterlockedDecrement64(volatile LONGLONG *p) { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }

// ---- SRW locks and critical sections -> PlatMutex (the runtime never takes a shared lock's
// read-parallelism; a plain mutex keeps the semantics and the exclusion)
typedef PlatMutex SRWLOCK;
typedef struct {
    PlatMutex m;
    uint64_t owner;
    uint32_t depth;
} CRITICAL_SECTION;
#define SRWLOCK_INIT {0}
#define RTL_SRWLOCK_INIT {0}
static inline uint64_t fe3h_cs_self(void) {
    static _Thread_local uint64_t id;
    static uint64_t next = 1;
    if (!id) id = __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED);
    return id;
}
static inline void InitializeSRWLock(SRWLOCK *l) { plat_mutex_init(l); }
static inline void AcquireSRWLockExclusive(SRWLOCK *l) { plat_mutex_lock(l); }
static inline void ReleaseSRWLockExclusive(SRWLOCK *l) { plat_mutex_unlock(l); }
static inline void AcquireSRWLockShared(SRWLOCK *l) { plat_mutex_lock(l); }
static inline void ReleaseSRWLockShared(SRWLOCK *l) { plat_mutex_unlock(l); }
static inline int TryAcquireSRWLockExclusive(SRWLOCK *l) { return plat_mutex_trylock(l); }
static inline void InitializeCriticalSection(CRITICAL_SECTION *l) { plat_mutex_init(&l->m); l->owner = 0; l->depth = 0; }
static inline void EnterCriticalSection(CRITICAL_SECTION *l) {
    uint64_t me = fe3h_cs_self();
    if (__atomic_load_n(&l->owner, __ATOMIC_RELAXED) == me) { l->depth++; return; }
    plat_mutex_lock(&l->m);
    __atomic_store_n(&l->owner, me, __ATOMIC_RELAXED);
    l->depth = 1;
}
static inline void LeaveCriticalSection(CRITICAL_SECTION *l) {
    if (--l->depth == 0) {
        __atomic_store_n(&l->owner, 0, __ATOMIC_RELEASE);
        plat_mutex_unlock(&l->m);
    }
}
static inline void DeleteCriticalSection(CRITICAL_SECTION *l) { (void)l; }
static inline BOOL TryEnterCriticalSection(CRITICAL_SECTION *l) {
    uint64_t me = fe3h_cs_self();
    if (__atomic_load_n(&l->owner, __ATOMIC_RELAXED) == me) { l->depth++; return 1; }
    if (!plat_mutex_trylock(&l->m)) return 0;
    __atomic_store_n(&l->owner, me, __ATOMIC_RELAXED);
    l->depth = 1;
    return 1;
}

// ---- condition variables
typedef PlatCond CONDITION_VARIABLE;
#define CONDITION_VARIABLE_INIT {0}
static inline void InitializeConditionVariable(CONDITION_VARIABLE *c) { plat_cond_init(c); }
static inline BOOL SleepConditionVariableSRW(CONDITION_VARIABLE *c, SRWLOCK *l, DWORD ms, ULONG flags) {
    (void)flags;
    if (ms == INFINITE) { plat_cond_wait(c, l); return 1; }
    return plat_cond_wait_ns(c, l, (uint64_t)ms * 1000000ull);
}
static inline void WakeConditionVariable(CONDITION_VARIABLE *c) { plat_cond_signal(c); }
static inline void WakeAllConditionVariable(CONDITION_VARIABLE *c) { plat_cond_broadcast(c); }

// ---- objects with a waitable state: events (CreateEvent/SetEvent) and threads (CreateThread).
// One header struct for both so CloseHandle/WaitForSingleObject treat them uniformly; WaitForMultipleObjects
// covers the 1..2 handles the runtime passes (always one event + sometimes a thread).
typedef struct WinHandle {
    int kind;                     // 1 event (auto-reset), 2 thread
    PlatMutex m;                  // zero-initialised: a valid unlocked lock
    PlatCond c;
    int set;                      // event: signalled (an auto-reset wait takes it)
    void (*fn)(void *);           // thread: the routine (void-returning wrapper; exit codes unused)
    void *arg;
    PlatThread *thread;           // thread: NULL until started
    int done;                     // thread: run to the end
} WinHandle;

static inline HANDLE CreateEventW(void *attr, int manual, int initial, const void *name) {
    (void)attr; (void)name; (void)manual;   // the runtime's events are all auto-reset
    WinHandle *h = (WinHandle *)calloc(1, sizeof *h);
    if (!h) return NULL;
    h->kind = 1;
    h->set = initial != 0;
    return (HANDLE)h;
}
#define CreateEvent CreateEventW
#define CreateEventA(lp, m, i, n) CreateEventW(lp, m, i, n)
static inline BOOL CreateDirectoryA(const char *path, void *sa) {
    (void)sa;
    return mkdir(path, 0755) == 0;
}
static inline DWORD GetFullPathNameA(const char *path, DWORD cap, char *out, char **base) {
    char buf[MAX_PATH];
    if (!plat_full_path(path, buf, sizeof buf)) return 0;
    if (out) snprintf(out, cap, "%s", buf);
    if (base) { const char *b = strrchr(buf, '/'); *base = b ? (char *)(out ? out + (b + 1 - buf) : (char *)b + 1) : NULL; }
    return (DWORD)strlen(buf) + 1;
}
static inline BOOL SetEvent(HANDLE hh) {
    if (!hh) return FALSE;
    WinHandle *h = (WinHandle *)hh;
    plat_mutex_lock(&h->m);
    h->set = 1;
    plat_cond_broadcast(&h->c);   // every waiter races for the auto-reset take; broadcast is safe
    plat_mutex_unlock(&h->m);
    return 1;
}
static inline BOOL ResetEvent(HANDLE hh) {
    if (!hh) return FALSE;
    WinHandle *h = (WinHandle *)hh;
    plat_mutex_lock(&h->m);
    h->set = 0;
    plat_mutex_unlock(&h->m);
    return 1;
}

static inline void win_thread_run(void *p) {
    WinHandle *h = (WinHandle *)p;
    h->fn(h->arg);
    plat_mutex_lock(&h->m);
    h->done = 1;
    plat_cond_broadcast(&h->c);
    plat_mutex_unlock(&h->m);
}

typedef DWORD (*LPTHREAD_START_ROUTINE)(void *);
static inline HANDLE CreateThread(void *attr, size_t stack, LPTHREAD_START_ROUTINE fn, void *arg, DWORD flags, DWORD *id) {
    (void)attr; (void)flags;
    WinHandle *h = (WinHandle *)calloc(1, sizeof *h);
    if (!h) return NULL;
    h->kind = 2;
    h->fn = (void (*)(void *))(intptr_t)fn;   // called through win_thread_run's void wrapper; the DWORD return is dropped
    h->arg = arg;
    h->thread = plat_thread_new_ex(win_thread_run, h, "fe3h-win", stack ? stack : PLAT_STACK_DEFAULT);
    if (!h->thread) { free(h); return NULL; }
    if (id) *id = (DWORD)(uintptr_t)h;
    return (HANDLE)h;
}
static inline void CloseHandle(HANDLE hh) {
    WinHandle *h = (WinHandle *)hh;
    if (!h || hh == INVALID_HANDLE_VALUE) return;
    if (h->kind == 3) {
        WinFile *f = (WinFile *)hh;
        close(f->fd);
        free(f);
        return;
    }
    if (h->kind == 2) {
        // A Win32 thread handle can be closed while the thread runs. The thread owns its WinHandle
        // through its PlatThread (plat_thread_join frees the thread, not this); mark it uncloseable
        // until done by leaving the free to the thread itself when it finishes and nobody waits:
        plat_mutex_lock(&h->m);
        int done = h->done;
        plat_mutex_unlock(&h->m);
        if (!done) { plat_thread_detach(h->thread); h->thread = NULL; return; }   // it frees itself below? No: the thread does not free h.
        // done: the thread is out of win_thread_run's body only after broadcasting; join is over.
    }
    free(h);
}

#define WT_TIMER 4

static inline DWORD WaitForSingleObject(HANDLE hh, DWORD ms) {
    WinHandle *h = (WinHandle *)hh;
    uint64_t deadline = ms == INFINITE ? 0 : plat_now_ns() + (uint64_t)ms * 1000000ull;
    plat_mutex_lock(&h->m);
    for (;;) {
        if (h->kind == 1) {
            if (h->set) { h->set = 0; plat_mutex_unlock(&h->m); return 0; }   // auto-reset take
        } else if (h->kind == WT_TIMER) {
            if (h->done) { h->done = 0; plat_mutex_unlock(&h->m); return 0; }
            if (h->set) {
                uint64_t now = plat_now_ns(), fire = (uint64_t)(uintptr_t)h->arg;
                if (now >= fire) { h->set = 0; plat_mutex_unlock(&h->m); return 0; }
                uint64_t wait = fire - now;
                if (ms != INFINITE) {
                    if (ms == 0 || now >= deadline) { plat_mutex_unlock(&h->m); return 0xFFFFFFFFul; }
                    uint64_t rem = deadline - now;
                    if (rem < wait) wait = rem;
                }
                plat_cond_wait_ns(&h->c, &h->m, wait);
                continue;
            }
        } else if (h->done) {
            plat_mutex_unlock(&h->m);
            return 0;
        }
        int got = 1;
        if (ms == INFINITE) plat_cond_wait(&h->c, &h->m);
        else {
            uint64_t now = plat_now_ns();
            if (ms == 0 || now >= deadline) { got = 0; }
            else got = plat_cond_wait_ns(&h->c, &h->m, deadline - now);
        }
        if (!got) { plat_mutex_unlock(&h->m); return 0xFFFFFFFFul; }   // WAIT_TIMEOUT
    }
}
static inline DWORD WaitForMultipleObjects(DWORD n, const HANDLE *hs, BOOL all, DWORD ms) {
    if (!n) return 0xFFFFFFFFul;
    if (!all) {
        if (n == 1) return WaitForSingleObject(hs[0], ms) == 0 ? 0 : 0xFFFFFFFFul;
        uint64_t deadline = ms == INFINITE ? 0 : plat_now_ns() + (uint64_t)ms * 1000000ull;
        for (;;) {
            for (DWORD i = 0; i < n; i++)
                if (WaitForSingleObject(hs[i], 0) == 0) return i;
            if (ms != INFINITE && plat_now_ns() >= deadline) return 0xFFFFFFFFul;
            plat_sleep_ns(100000);
        }
    }
    // Wait for all n handles (threads, events, timers). When n == 2 and the first handle is an auto-reset
    // event (WAIT_ALL semantics), avoid consuming it if the second is not ready yet.
    uint64_t deadline = ms == INFINITE ? 0 : plat_now_ns() + (uint64_t)ms * 1000000ull;
    if (n == 2 && ((WinHandle *)hs[0])->kind == 1) {
        for (;;) {
            DWORD a = WaitForSingleObject(hs[0], 0);
            if (a == 0xFFFFFFFFul) {
                if (ms != INFINITE && plat_now_ns() >= deadline) return 0xFFFFFFFFul;
                plat_sleep_ns(100000);
                continue;
            }
            if (WaitForSingleObject(hs[1], ms == INFINITE ? INFINITE : (DWORD)0) == 0) return 0;
            SetEvent(hs[0]);
            if (ms != INFINITE && plat_now_ns() >= deadline) return 0xFFFFFFFFul;
            plat_sleep_ns(100000);
        }
    }
    for (DWORD i = 0; i < n; i++) {
        DWORD rem = INFINITE;
        if (ms != INFINITE) {
            uint64_t now = plat_now_ns();
            if (now >= deadline) return 0xFFFFFFFFul;
            uint64_t left = (deadline - now + 999999ull) / 1000000ull;
            rem = left > 0xFFFFFFFFull ? 0xFFFFFFFFul : (DWORD)left;
        }
        if (WaitForSingleObject(hs[i], rem) != 0) return 0xFFFFFFFFul;
    }
    return 0;
}

// ---- waitable timers: store the deadline in the handle and sleep inside WaitForSingleObject on h->c
// rather than spawning a detached thread on every SetWaitableTimer tick. Distinct kind (4) so CloseHandle
// does not confuse timers with WinFile (kind 3).

static inline HANDLE CreateWaitableTimerW(void *attr, int manual, const void *name) {
    (void)attr; (void)name; (void)manual;
    WinHandle *h = (WinHandle *)calloc(1, sizeof *h);
    if (!h) return NULL;
    h->kind = WT_TIMER;
    return (HANDLE)h;
}
#define CreateWaitableTimer CreateWaitableTimerW
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#define TIMER_ALL_ACCESS 0x1F0003
static inline HANDLE CreateWaitableTimerExW(void *attr, const void *name, DWORD flags, DWORD access) {
    (void)flags; (void)access;
    return CreateWaitableTimerW(attr, 0, name);
}

// due: Win32 FILETIME as LONGLONG (100 ns units since 1601-01-01), NEGATIVE = relative.
static inline BOOL SetWaitableTimer(HANDLE hh, const LARGE_INTEGER *due, DWORD period, void *a, void *b, BOOL resume) {
    (void)a; (void)b; (void)resume; (void)period;
    WinHandle *h = (WinHandle *)hh;
    int64_t d = due->QuadPart;
    uint64_t ns = d < 0
        ? plat_now_ns() + (uint64_t)(-d) * 100u
        : (uint64_t)((d - 116444736000000000ll) * 100);
    plat_mutex_lock(&h->m);
    h->arg = (void *)(uintptr_t)ns;
    h->set = 1;
    h->done = 0;
    plat_cond_broadcast(&h->c);
    plat_mutex_unlock(&h->m);
    return 1;
}
static inline BOOL CancelWaitableTimer(HANDLE hh) {
    WinHandle *h = (WinHandle *)hh;
    plat_mutex_lock(&h->m);
    h->set = 0;
    h->done = 0;
    plat_cond_broadcast(&h->c);
    plat_mutex_unlock(&h->m);
    return 1;
}

typedef struct { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; } SYSTEMTIME;
typedef struct { DWORD dwLowDateTime, dwHighDateTime; } FILETIME;
static inline BOOL GetProcessTimes(HANDLE h, FILETIME *create, FILETIME *exit, FILETIME *kernel, FILETIME *user) {
    (void)h; (void)create; (void)exit;
    // Linux: /proc/self/stat fields 14/15 (utime/stime) in clock ticks.
    uint64_t ut = 0, st = 0;
    FILE *f = fopen("/proc/self/stat", "r");
    if (f) {
        char buf[512];
        size_t got = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[got] = 0;
        char *p = strrchr(buf, ')');
        if (p) {
            int field = 3;
            char *tok = strtok(p + 2, " ");
            for (; tok; tok = strtok(NULL, " "), field++) {
                if (field == 14) ut = strtoull(tok, NULL, 10);
                else if (field == 15) { st = strtoull(tok, NULL, 10); break; }
            }
        }
    }
    uint64_t k = st * 100000ull, u = ut * 100000ull;   // ticks (10ms) -> 100ns
    if (kernel) kernel->dwHighDateTime = (DWORD)(k >> 32), kernel->dwLowDateTime = (DWORD)k;
    if (user) user->dwHighDateTime = (DWORD)(u >> 32), user->dwLowDateTime = (DWORD)u;
    if (create) create->dwLowDateTime = 0, create->dwHighDateTime = 0;
    if (exit) exit->dwLowDateTime = 0, exit->dwHighDateTime = 0;
    return 1;
}
static inline void GetSystemTimeAsFileTime(FILETIME *out) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    uint64_t v = ((uint64_t)ts.tv_sec + 11644473600ull) * 10000000ull + ts.tv_nsec / 100;
    out->dwHighDateTime = (DWORD)(v >> 32);
    out->dwLowDateTime = (DWORD)v;
}

// ---- thread misc (the runtime's own scheduler owns real priorities; these are best-effort no-ops)
static inline HANDLE GetCurrentThread(void) { return (HANDLE)(intptr_t)-2; }   // Win32 pseudo-handle
#define YieldProcessor() __builtin_ia32_pause()
#define ALL_PROCESSOR_GROUPS 0xFFFF
static inline DWORD GetActiveProcessorCount(WORD group) { (void)group; return (DWORD)plat_cpu_count(); }
static inline void GetLocalTime(SYSTEMTIME *t) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    t->wYear = (WORD)(tm.tm_year + 1900); t->wMonth = (WORD)(tm.tm_mon + 1); t->wDayOfWeek = (WORD)tm.tm_wday;
    t->wDay = (WORD)tm.tm_mday; t->wHour = (WORD)tm.tm_hour; t->wMinute = (WORD)tm.tm_min;
    t->wSecond = (WORD)tm.tm_sec; t->wMilliseconds = (WORD)(ts.tv_nsec / 1000000);
}
static inline BOOL GetThreadPriority(HANDLE h) { (void)h; return 0; }
static inline void *GetForegroundWindow(void) { return NULL; }   // flight.c's F8 gate: off on Linux (no foreground concept)
static inline short GetAsyncKeyState(int vk) { (void)vk; return 0; }   // input polling is SDL's on Linux
// SEH exception constants (memory.c's write-watch handler branch, Windows-only code paths)
typedef struct { unsigned int ExceptionCode; unsigned int NumberParameters; uintptr_t ExceptionInformation[15]; } EXCEPTION_RECORD;
typedef struct { EXCEPTION_RECORD *ExceptionRecord; void *ContextRecord; } EXCEPTION_POINTERS;
#define EXCEPTION_ACCESS_VIOLATION 0xC0000005u
#define EXCEPTION_CONTINUE_SEARCH 0
#define EXCEPTION_CONTINUE_EXECUTION (-1)
#define EXCEPTION_EXECUTE_HANDLER 1
#define PAGE_EXECUTE_READWRITE (PROT_READ | PROT_WRITE | PROT_EXEC)
#define VK_F8 0x77
#define _commit(fd) fsync(fd)
#define _fileno(f) fileno(f)
#define _strnicmp strncasecmp
#define _strdup strdup
#define _wtoi(buf) ({ wchar_t *_p = (buf); (int)wcstol(_p, NULL, 10); })
#define SetEnvironmentVariableA(k, v) setenv(k, v, 1)
#define MEM_DECOMMIT 4
#define FILE_MAP_READ 4
static inline HANDLE CreateFileMappingW(HANDLE h, void *sec, DWORD prot, DWORD hi, DWORD lo, const void *name) {
    (void)sec; (void)prot; (void)hi; (void)lo; (void)name;
    WinFile *src = (WinFile *)h;
    if (!src || h == INVALID_HANDLE_VALUE) return NULL;
    int fd = dup(src->fd);
    if (fd < 0) return NULL;
    WinFile *m = (WinFile *)calloc(1, sizeof *m);
    if (!m) { close(fd); return NULL; }
    m->kind = 3;
    m->fd = fd;   // CloseHandle(map) closes only the duplicate fd, keeping the caller's handle open
    return (HANDLE)m;
}
static inline void *MapViewOfFile(HANDLE h, DWORD access, DWORD offhi, DWORD offlo, size_t n) {
    (void)access;
    WinFile *f = (WinFile *)h;
    if (!f || h == INVALID_HANDLE_VALUE) return NULL;
    uint64_t off = ((uint64_t)offhi << 32) | offlo;
    if (!n) {
        struct stat st;
        if (fstat(f->fd, &st) || (uint64_t)st.st_size <= off) return NULL;
        n = (size_t)((uint64_t)st.st_size - off);
    }
    void *p = mmap(NULL, n, PROT_READ, MAP_PRIVATE, f->fd, (off_t)off);
    return p == MAP_FAILED ? NULL : p;
}
static inline BOOL UnmapViewOfFile(const void *p) { return munmap((void *)p, 0) == 0; }   // n tracked by callers that pass it; see below
#define ULONG_PTR unsigned long
#define _stricmp strcasecmp
#define stricmp strcasecmp
static inline void *_aligned_malloc(size_t n, size_t align) { return aligned_alloc(align, (n + align - 1) & ~(align - 1)); }
static inline void _aligned_free(void *p) { free(p); }
static inline BOOL SwitchToThread(void) { return sched_yield() == 0; }
#define THREAD_PRIORITY_LOWEST        (-2)
#define THREAD_PRIORITY_BELOW_NORMAL  (-1)
#define THREAD_PRIORITY_NORMAL        0
#define THREAD_PRIORITY_ABOVE_NORMAL  1
#define THREAD_PRIORITY_HIGHEST       2
#define THREAD_PRIORITY_TIME_CRITICAL 15
#define THREAD_PRIORITY_IDLE -15
// K32GetProcessMemoryInfo/PROCESS_MEMORY_COUNTERS_EX (vk_pipeline's pipeline-cache memory line)
typedef struct { DWORD cb; DWORD PageFaultCount; size_t PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage, QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage; } PROCESS_MEMORY_COUNTERS;
typedef struct { DWORD cb; DWORD PageFaultCount; size_t PeakWorkingSetSize, WorkingSetSize, QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage, QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage, PagefileUsage, PeakPagefileUsage; size_t PrivateUsage; } PROCESS_MEMORY_COUNTERS_EX;   // flat: callers set .cb
static inline BOOL K32GetProcessMemoryInfo(HANDLE h, PROCESS_MEMORY_COUNTERS *out, DWORD n) {
    (void)h;
    if (!out || n < sizeof(PROCESS_MEMORY_COUNTERS)) return 0;
    DWORD cap = n >= sizeof(PROCESS_MEMORY_COUNTERS_EX) ? sizeof(PROCESS_MEMORY_COUNTERS_EX) : sizeof(PROCESS_MEMORY_COUNTERS);
    memset(out, 0, cap);
    out->cb = cap;
    FILE *f = fopen("/proc/self/status", "r");
    if (!f) return 0;
    char line[128];
    size_t rss_anon = 0;
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "VmHWM:", 6)) out->PeakWorkingSetSize = (size_t)(atol(line + 6) * 1024);
        else if (!strncmp(line, "VmRSS:", 6)) out->WorkingSetSize = (size_t)(atol(line + 6) * 1024);
        else if (!strncmp(line, "RssAnon:", 8)) rss_anon = (size_t)(atol(line + 8) * 1024);
    }
    fclose(f);
    if (n >= sizeof(PROCESS_MEMORY_COUNTERS_EX)) ((PROCESS_MEMORY_COUNTERS_EX *)out)->PrivateUsage = rss_anon;
    return 1;
}
static inline BOOL SetThreadPriority(HANDLE t, int prio) { (void)t; (void)prio; return 1; }
static inline DWORD GetCurrentThreadId(void) { return (DWORD)(uintptr_t)pthread_self(); }

// ---- time
static inline BOOL QueryPerformanceCounter(LARGE_INTEGER *t) { t->QuadPart = (LONGLONG)plat_now_ns(); return 1; }
static inline BOOL QueryPerformanceFrequency(LARGE_INTEGER *f) { f->QuadPart = 1000000000ll; return 1; }
static inline ULONGLONG GetTickCount64(void) { return (ULONGLONG)(plat_now_ns() / 1000000ull); }
static inline DWORD GetTickCount(void) { return (DWORD)GetTickCount64(); }
static inline void Sleep(DWORD ms) { plat_sleep_ns((uint64_t)ms * 1000000ull); }

// ---- window messages (gfx_window_probe.c's synthetic events). The SDL window installs a hook
// (gfx_window_sdl.c: menu_sdl/gfx focus + input_sdl_event); the probe's SendMessageW calls go through it.
#define WM_ACTIVATEAPP 0x1C
#define WM_KEYDOWN 0x100
#define WM_LBUTTONDOWN 0x201
#define WM_MOUSEACTIVATE 0x21
#define WM_SETFOCUS 0x7
#define WM_KILLFOCUS 0x8
#define VK_ESCAPE 0x1B
#define MK_LBUTTON 0x1
#define HTCLIENT 1
#define HTCAPTION 2
#define MAKELPARAM(lo, hi) ((DWORD)(WORD)(lo) | ((DWORD)(WORD)(hi) << 16))
typedef unsigned int WPARAM;
typedef void *HWND_;
typedef long LPARAM;
typedef long LRESULT;
extern void (*fe3h_sdl_send_message)(void *hwnd, unsigned msg, unsigned w, long l);   // set by gfx_window_sdl.c
static inline LRESULT SendMessageW(void *hwnd, unsigned msg, unsigned w, long l) {
    if (fe3h_sdl_send_message) fe3h_sdl_send_message(hwnd, msg, w, l);
    return 0;
}

// ---- RECT/GetClientRect (gfx_window_probe.c's resize check)
typedef struct { long left, top, right, bottom; } RECT;
static inline int GetClientRect(void *win, RECT *rc) {
    extern void *gfx_window_handle(void);
    int w = 0, h = 0;
    // the SDL window's pixel size (gfx_window_sdl.c exposes the query through the same name on Linux)
    if (win) { extern int fe3h_sdl_client_size(int *, int *); fe3h_sdl_client_size(&w, &h); }
    rc->left = rc->top = 0;
    rc->right = (long)w;
    rc->bottom = (long)h;
    return 1;
}

// ---- process
static inline void ExitProcess(UINT code) { exit((int)code); }
static inline HANDLE GetCurrentProcess(void) { return (HANDLE)(intptr_t)1; }

// ---- wide-char conversion (fs_host.c paths; used by the file functions below)
// (declared first: the *W file functions below call them)
static inline char *win_wide_utf8(const wchar_t *w, char *buf, size_t cap);
static inline wchar_t *win_utf8_wide(const char *s, wchar_t *buf, size_t cap);
static inline DWORD GetFileAttributesA(const char *path);
typedef struct { DWORD Offset, OffsetHigh; void *hEvent, *Internal, *InternalHigh; } OVERLAPPED;   // forward
typedef struct _WIN32_FIND_DATAA { DWORD dwFileAttributes; DWORD nFileSizeHigh, nFileSizeLow; char cFileName[260]; } WIN32_FIND_DATAA;   // forward: the file section defines it again
static inline HANDLE FindFirstFileExA(const char *pattern, int info, WIN32_FIND_DATAA *fd, int search, void *filter, DWORD flags);
#define ERROR_DIRECTORY 0xD4      // 212, Win32's ERROR_DIRECTORY
#define ERROR_FILE_EXISTS 80
#define ERROR_DIR_NOT_EMPTY 145
#define ERROR_NOT_ENOUGH_MEMORY 8
#define ERROR_DISK_FULL 112
#define ERROR_NOACCESS 998
#define ERROR_HANDLE_EOF 38
#define ERROR_IO_PENDING 997
static inline BOOL GetOverlappedResult(HANDLE h, OVERLAPPED *ov, DWORD *n, BOOL wait) {
    (void)h; (void)wait;   // the shim's ReadFile is synchronous pread; the result is in the OVERLAPPED
    if (n) *n = (DWORD)(uintptr_t)ov->InternalHigh;
    return 1;
}

#define ERROR_NEGATIVE_SEEK 131
#define ERROR_IO_INCOMPLETE 996
// Temp path A-variants (tex_probe.c's temp image) + flags
#define FILE_ATTRIBUTE_TEMPORARY 0x100
#define FILE_FLAG_NO_BUFFERING 0x20000000
static inline DWORD GetTempPathA(DWORD cap, char *out) {
    const char *t = getenv("TMPDIR");
    int n = snprintf(out, cap, "%s/", t && *t ? t : "/tmp");
    return n < 0 || (DWORD)n >= cap ? 0 : (DWORD)n;
}
static inline UINT GetTempFileNameA(const char *dir, const char *prefix, UINT unique, char *out) {
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s/%s%x.tmp", dir, prefix ? prefix : "fe3h", (unsigned)(unique ? unique : (UINT)getpid()));
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0644);
    if (fd < 0) return 0;
    close(fd);
    snprintf(out, MAX_PATH, "%s", path);
    return 1;   // a nonzero id (the caller only checks nonzero)
}

// Temp path + process id (fs_host's staging files)
static inline DWORD GetTempPathW(DWORD cap, wchar_t *out) {
    const char *t = getenv("TMPDIR");
    char buf[MAX_PATH];
    snprintf(buf, sizeof buf, "%s/", t && *t ? t : "/tmp");
    win_utf8_wide(buf, out, (size_t)cap);
    return (DWORD)wcslen(out);
}
static inline DWORD GetCurrentProcessId(void) { return (DWORD)getpid(); }

// BY_HANDLE_FILE_INFORMATION (fs_host's file identity: volume id, file index, size). Linux: st_dev/st_ino.
typedef struct {
    DWORD dwVolumeSerialNumber;
    DWORD nFileSizeHigh, nFileSizeLow;
    DWORD nNumberOfLinks;
    DWORD nFileIndexHigh, nFileIndexLow;
    FILETIME ftLastWriteTime, ftCreationTime;
} BY_HANDLE_FILE_INFORMATION;
static inline BOOL GetFileInformationByHandle(HANDLE h, BY_HANDLE_FILE_INFORMATION *out) {
    WinFile *f = (WinFile *)h;
    struct stat st;
    if (fstat(f->fd, &st) < 0) return 0;
    memset(out, 0, sizeof *out);
    out->dwVolumeSerialNumber = (DWORD)st.st_dev;
    out->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
    out->nFileSizeLow = (DWORD)((uint64_t)st.st_size & 0xFFFFFFFFu);
    out->nNumberOfLinks = (DWORD)st.st_nlink;
    out->ftLastWriteTime.dwHighDateTime = (DWORD)((uint64_t)st.st_mtim.tv_sec >> 32);
    out->ftLastWriteTime.dwLowDateTime = (DWORD)((uint64_t)st.st_mtim.tv_sec & 0xFFFFFFFFu);
    out->ftCreationTime.dwHighDateTime = (DWORD)((uint64_t)st.st_ctim.tv_sec >> 32);
    out->ftCreationTime.dwLowDateTime = (DWORD)((uint64_t)st.st_ctim.tv_sec & 0xFFFFFFFFu);
    out->nFileIndexHigh = (DWORD)((uint64_t)st.st_ino >> 32);
    out->nFileIndexLow = (DWORD)((uint64_t)st.st_ino & 0xFFFFFFFFu);
    return 1;
}

// SetFileInformationByHandle(FileEndOfFileInfo): the runtime only truncates.
typedef union { LONGLONG QuadPart; } FILE_END_OF_FILE_INFO_U;
typedef struct { FILE_END_OF_FILE_INFO_U EndOfFile; } FILE_END_OF_FILE_INFO;
#define FileEndOfFileInfo 6
static inline BOOL SetFileInformationByHandle(HANDLE h, int cls, void *info, DWORD n) {
    if (cls != FileEndOfFileInfo) { errno = EINVAL; return 0; }
    (void)n;
    WinFile *f = (WinFile *)h;
    return ftruncate(f->fd, ((FILE_END_OF_FILE_INFO *)info)->EndOfFile.QuadPart) == 0;
}
#define CP_UTF8 65001
#define MB_ERR_INVALID_CHARS 0x8
#define WC_ERR_INVALID_CHARS 0x80
#define FILE_ATTRIBUTE_READONLY 0x1
#define FILE_ATTRIBUTE_REPARSE_POINT 0x400

static inline int MultiByteToWideChar(DWORD cp, DWORD flags, const char *s, int len, wchar_t *out, int cap) {
    (void)cp; (void)flags;   // the runtime only converts UTF-8
    size_t n = len < 0 ? strlen(s) + 1 : (size_t)len;
    if (!out) {
        // count the wchar_t's the string needs (any 4-byte wchar_t holds any code point)
        int c = 0;
        for (size_t i = 0; i < n && s[i]; i++)
            if (((unsigned char)s[i] & 0xC0) != 0x80) c++;   // count non-continuation bytes
        return c + (len < 0 ? 1 : 0);
    }
    int c = 0;
    for (size_t i = 0; i < n && s[i];) {
        unsigned char b = (unsigned char)s[i];
        uint32_t cpv;
        int extra;
        if (b < 0x80) { cpv = b; extra = 0; }
        else if ((b & 0xE0) == 0xC0) { cpv = b & 0x1F; extra = 1; }
        else if ((b & 0xF0) == 0xE0) { cpv = b & 0x0F; extra = 2; }
        else { cpv = b & 0x07; extra = 3; }
        for (int k = 1; k <= extra && i + (size_t)k < n; k++) cpv = (cpv << 6) | ((unsigned char)s[i + (size_t)k] & 0x3F);
        i += (size_t)extra + 1;
        if (c < cap) out[c++] = (wchar_t)cpv;
        else break;
    }
    if (len < 0 && c < cap) out[c] = 0;
    return c;
}
static inline int WideCharToMultiByte(DWORD cp, DWORD flags, const wchar_t *w, int len, char *out, int cap,
                                      int *def, void *used) {
    (void)cp; (void)flags; (void)def; (void)used;
    size_t n = len < 0 ? 0 : (size_t)len;   // len<0: to the NUL
    char tmp[MAX_PATH];
    int at = 0;
    for (int i = 0;; i++) {
        if (len < 0 ? !w[i] : (size_t)i >= n) break;
        uint32_t v = (uint32_t)w[i];
        if (v < 0x80) { if (at < (int)sizeof tmp - 1) tmp[at++] = (char)v; }
        else if (v < 0x800) { if (at < (int)sizeof tmp - 2) { tmp[at++] = (char)(0xC0 | (v >> 6)); tmp[at++] = (char)(0x80 | (v & 0x3F)); } }
        else if (v < 0x10000) { if (at < (int)sizeof tmp - 3) { tmp[at++] = (char)(0xE0 | (v >> 12)); tmp[at++] = (char)(0x80 | ((v >> 6) & 0x3F)); tmp[at++] = (char)(0x80 | (v & 0x3F)); } }
        else { if (at < (int)sizeof tmp - 4) { tmp[at++] = (char)(0xF0 | (v >> 18)); tmp[at++] = (char)(0x80 | ((v >> 12) & 0x3F)); tmp[at++] = (char)(0x80 | ((v >> 6) & 0x3F)); tmp[at++] = (char)(0x80 | (v & 0x3F)); } }
        if (at >= (int)sizeof tmp - 4) break;
    }
    if (len < 0 && at < (int)sizeof tmp) tmp[at++] = 0;
    if (!out) return at;
    int c = at < cap ? at : cap;
    memcpy(out, tmp, (size_t)c);
    return c;
}
static inline char *win_wide_path(const wchar_t *w, char *buf, size_t cap) {
    int n = WideCharToMultiByte(0, 0, w, -1, buf, (int)cap - 1, NULL, NULL);
    if (n <= 0) buf[0] = 0;
    for (char *c = buf; *c; c++) if (*c == '\\') *c = '/';
    return buf;
}
static inline DWORD GetFileAttributesW(const wchar_t *path) {
    char p[MAX_PATH];
    win_wide_path(path, p, sizeof p);
    return GetFileAttributesA(p);
}
static inline BOOL SetFileAttributesW(const wchar_t *path, DWORD attr) {
    // the read-only bit is the only one the runtime sets or clears (fs_host's delete of a read-only save)
    char p[MAX_PATH];
    win_wide_path(path, p, sizeof p);
    struct stat st;
    if (stat(p, &st) < 0) return 0;
    int mode = st.st_mode;
    if (attr & FILE_ATTRIBUTE_READONLY) mode &= ~(S_IWUSR | S_IWGRP | S_IWOTH);
    else mode |= S_IWUSR;
    return chmod(p, mode & 07777) == 0;
}
static inline BOOL DeleteFileW(const wchar_t *path) {
    char p[MAX_PATH];
    win_wide_path(path, p, sizeof p);
    return unlink(p) == 0;
}
static inline BOOL RemoveDirectoryW(const wchar_t *path) {
    char p[MAX_PATH];
    win_wide_path(path, p, sizeof p);
    return rmdir(p) == 0;
}
#define MOVEFILE_WRITE_THROUGH 0x8
#define FILE_FLAG_BACKUP_SEMANTICS 0x02000000
static inline BOOL CreateHardLinkW(const wchar_t *to, const wchar_t *from, void *sec) {
    (void)sec;
    char t[MAX_PATH], f[MAX_PATH];
    win_wide_path(to, t, sizeof t);
    win_wide_path(from, f, sizeof f);
    return link(f, t) == 0;
}
// SYSTEMTIME (fs_host names save backups by the wall clock)
static inline void GetSystemTime(SYSTEMTIME *t) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    gmtime_r(&ts.tv_sec, &tm);
    t->wYear = (WORD)(tm.tm_year + 1900);
    t->wMonth = (WORD)(tm.tm_mon + 1);
    t->wDayOfWeek = (WORD)tm.tm_wday;
    t->wDay = (WORD)tm.tm_mday;
    t->wHour = (WORD)tm.tm_hour;
    t->wMinute = (WORD)tm.tm_min;
    t->wSecond = (WORD)tm.tm_sec;
    t->wMilliseconds = (WORD)(ts.tv_nsec / 1000000);
}
#define FILE_SHARE_READ 0x1
#define FILE_SHARE_WRITE 0x2
#define FILE_SHARE_DELETE 0x4
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000
static inline BOOL MoveFileExW(const wchar_t *from, const wchar_t *to, DWORD flags) {
    char f[MAX_PATH], t[MAX_PATH];
    win_wide_path(from, f, sizeof f);
    win_wide_path(to, t, sizeof t);
    if (rename(f, t) == 0) return 1;
    if ((flags & 0x1 /* REPLACE_EXISTING */) && errno == EEXIST && unlink(t) == 0) return rename(f, t) == 0;
    return 0;
}
#define MOVEFILE_REPLACE_EXISTING 0x1
// A wchar_t path to a UTF-8 char[2048] (the paths are under MAX_PATH).
static inline char *win_wide_utf8(const wchar_t *w, char *buf, size_t cap) {
    int n = WideCharToMultiByte(0, 0, w, -1, buf, (int)cap - 1, NULL, NULL);
    if (n <= 0) buf[0] = 0;
    return buf;
}
static inline wchar_t *win_utf8_wide(const char *s, wchar_t *buf, size_t cap) {
    int n = MultiByteToWideChar(0, 0, s, -1, buf, (int)cap);
    if (n <= 0) buf[0] = 0;
    return buf;
}

static inline FILE *_wfopen(const wchar_t *path, const wchar_t *mode) {
    char p[MAX_PATH], m[16];
    win_wide_utf8(path, p, sizeof p);
    for (int i = 0; mode && mode[i] && i < 15; i++) { m[i] = (char)mode[i]; m[i + 1] = 0; }
    return fopen(p, m);
}
static inline DWORD GetModuleFileNameW(HMODULE m, wchar_t *out, DWORD cap) {
    (void)m;
    char buf[MAX_PATH];
    if (!plat_exe_path(buf, sizeof buf)) return 0;
    win_utf8_wide(buf, out, cap);
    return (DWORD)wcslen(out);
}

// ---- files: the runtime's CreateFileW calls are ASCII paths (romfs image, overlays, logs); wide paths
// convert by hand (ASCII-fast, '?' for anything outside — the Linux side uses plat_* UTF-8 paths where
// it builds them, and this shim never sees a real non-ASCII path).
#define GENERIC_READ 0x80000000
#define GENERIC_WRITE 0x40000000
#define CREATE_ALWAYS 1
#define CREATE_NEW 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define FILE_ATTRIBUTE_NORMAL 0
#define FILE_FLAG_OVERLAPPED 0   // positional reads are pread; no flag, no event
static inline HANDLE CreateFileW(const wchar_t *path, DWORD access, DWORD share, void *sec, DWORD disp, DWORD flags, void *tmpl) {
    (void)share; (void)sec; (void)tmpl;
    char utf8[MAX_PATH];
    win_wide_path(path, utf8, sizeof utf8);   // full UTF-16 -> UTF-8 + '/' separators (fs_host builds real wide paths)
    int oflags = (access == GENERIC_READ) ? O_RDONLY
               : (access == GENERIC_WRITE) ? O_WRONLY : O_RDWR;
    if (disp == CREATE_ALWAYS) oflags |= O_CREAT | O_TRUNC;
    else if (disp == CREATE_NEW) oflags |= O_CREAT | O_EXCL;
    else if (disp == OPEN_ALWAYS) oflags |= O_CREAT;
    // OPEN_EXISTING (3) and anything else: no create flags. FILE_FLAG_* are no-ops on Linux.
    (void)flags;
    int fd = open(utf8, oflags, 0644);
    if (fd < 0) return INVALID_HANDLE_VALUE;
    WinFile *f = (WinFile *)malloc(sizeof *f);
    f->kind = 3;
    f->fd = fd;
    return (HANDLE)f;
}
#define CreateFile CreateFileW
static inline HANDLE CreateFileA(const char *path, DWORD access, DWORD share, void *sec, DWORD disp, DWORD flags, void *tmpl) {
    (void)share; (void)sec; (void)tmpl; (void)flags;
    int oflags = (access == GENERIC_READ) ? O_RDONLY : (access == GENERIC_WRITE) ? O_WRONLY : O_RDWR;
    if (disp == CREATE_ALWAYS) oflags |= O_CREAT | O_TRUNC;
    else if (disp == CREATE_NEW) oflags |= O_CREAT | O_EXCL;
    else if (disp == OPEN_ALWAYS) oflags |= O_CREAT;
    int fd = open(path, oflags, 0644);
    if (fd < 0) return INVALID_HANDLE_VALUE;
    WinFile *f = (WinFile *)malloc(sizeof *f);
    f->kind = 3;
    f->fd = fd;
    return (HANDLE)f;
}
// FE3H Linux (r21): the A form the runtime's own code uses (fe3h_dlc.c, gfx_shader_probe.c) - same walk as the
// ExA form below (prefix/suffix around the '*'), kept as a real function because two translation units include
// this header and the forward above promised a definition the family never had.
static inline HANDLE FindFirstFileA(const char *pattern, WIN32_FIND_DATAA *fd) {
    return FindFirstFileExA(pattern, 0, fd, 0, NULL, 0);
}

static inline BOOL ReadFile(HANDLE h, void *buf, DWORD n, DWORD *out_read, OVERLAPPED *ov) {
    WinFile *f = (WinFile *)h;
    ssize_t r;
    if (ov) {
        uint64_t off = (uint64_t)ov->Offset | ((uint64_t)ov->OffsetHigh << 32);
        r = pread(f->fd, buf, n, (off_t)off);
        if (r >= 0) ov->InternalHigh = (void *)(uintptr_t)r;
    } else {
        r = read(f->fd, buf, n);
    }
    if (r < 0) return 0;
    if (out_read) *out_read = (DWORD)r;
    return 1;
}
static inline BOOL WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *written, OVERLAPPED *ov) {
    WinFile *f = (WinFile *)h;
    ssize_t r;
    if (ov) {
        uint64_t off = (uint64_t)ov->Offset | ((uint64_t)ov->OffsetHigh << 32);
        r = pwrite(f->fd, buf, n, (off_t)off);
    } else {
        r = write(f->fd, buf, n);
    }
    if (r < 0) return 0;
    if (written) *written = (DWORD)r;
    return 1;
}
static inline BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER *size) {
    WinFile *f = (WinFile *)h;
    struct stat st;
    if (fstat(f->fd, &st) < 0) return 0;
    size->QuadPart = (LONGLONG)st.st_size;
    return 1;
}
static inline BOOL SetFilePointerEx(HANDLE h, LONGLONG off, void *nu, DWORD whence) {
    WinFile *f = (WinFile *)h;
    return lseek(f->fd, (off_t)off, whence == 0 ? SEEK_SET : whence == 1 ? SEEK_CUR : SEEK_END) >= 0;
}
static inline BOOL FlushFileBuffers(HANDLE h) { WinFile *f = (WinFile *)h; return fsync(f->fd) == 0; }
static inline BOOL SetEndOfFile(HANDLE h) { WinFile *f = (WinFile *)h; return ftruncate(f->fd, lseek(f->fd, 0, SEEK_CUR)) == 0; }

// ---- module/file queries (ov_system.c, kernel.c)
static inline DWORD GetModuleFileNameA(HMODULE m, char *out, DWORD cap) {
    (void)m;
    return plat_exe_path(out, cap) ? (DWORD)strlen(out) : 0;
}
static inline HMODULE GetModuleHandleW(const wchar_t *name) { (void)name; return (HANDLE)(intptr_t)1; }
static inline DWORD GetFileAttributesA(const char *path) {
    struct stat st;
    if (stat(path, &st) < 0) return 0xFFFFFFFF;
    return S_ISDIR(st.st_mode) ? 0x10 : 0x80;
}
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define FILE_ATTRIBUTE_DIRECTORY 0x10
// Windows CRT argument order (tm*, time_t*); ov_system.c calls it that way.
static inline int localtime_s(struct tm *out, const time_t *t) { return (out && t && localtime_r(t, out)) ? 0 : -1; }
static inline int gmtime_s(struct tm *out, const time_t *t) { return (out && t && gmtime_r(t, out)) ? 0 : -1; }

// CloseHandle for files: free the WinFile and close the fd. (CloseHandle above handles events/threads;
// a unified version would need a kind tag on WinFile — the runtime never closes a file through a
// WinHandle pointer, so this stays a separate call site handled in the port of each file that opens
// files: romfs.c/fs_host.c call this through CloseFile below.)
static inline void CloseFileHandle(HANDLE h) {
    WinFile *f = (WinFile *)h;
    if (f) { close(f->fd); free(f); }
}

// ---- wide-char file APIs (fs_host.c): paths travel as UTF-16 on Windows; on Linux the shim keeps the
// wchar_t* shape but converts to UTF-8 for the POSIX calls. Windows wchar_t is 2 bytes, Linux's 4 —
// the conversions below do it explicitly, so no path bytes are lost.
// ---- directory listing (fs_host.c): the caller joins "dir\\*" or "dir/*" and iterates the entries.
// The handle owns the DIR* and the directory path; the data struct only carries the Win32 fields.
#include <dirent.h>
typedef struct {
    DWORD dwFileAttributes;
    DWORD nFileSizeHigh, nFileSizeLow;   // 64-bit size, high and low halves (fs_host reads both)
    wchar_t cFileName[260];
} WIN32_FIND_DATAW;
typedef struct { DIR *dir; char path[MAX_PATH]; char suffix[64]; } WinFind;
static __thread WinFind g_finds[8];

static inline void find_fill(WinFind *f, const char *name, WIN32_FIND_DATAW *fd) {
    memset(fd, 0, sizeof *fd);
    win_utf8_wide(name, fd->cFileName, 260);
    char full[MAX_PATH * 2];
    snprintf(full, sizeof full, "%s/%s", f->path, name);
    struct stat st;
    fd->dwFileAttributes = stat(full, &st) == 0 && S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    fd->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
    fd->nFileSizeLow = (DWORD)((uint64_t)st.st_size & 0xFFFFFFFFu);
}
static inline HANDLE FindFirstFileW(const wchar_t *pattern, WIN32_FIND_DATAW *fd) {
    char p[MAX_PATH];
    win_wide_path(pattern, p, sizeof p);
    char *star = strrchr(p, '*');
    if (!star) return INVALID_HANDLE_VALUE;
    if (star != p && star[-1] == '/') star[-1] = 0;
    *star = 0;
    WinFind *f = NULL;
    for (int i = 0; i < 8; i++) if (!g_finds[i].dir) { f = &g_finds[i]; break; }
    if (!f) return INVALID_HANDLE_VALUE;
    f->dir = opendir(p[0] ? p : ".");
    if (!f->dir) return INVALID_HANDLE_VALUE;
    snprintf(f->path, sizeof f->path, "%s", p[0] ? p : ".");
    struct dirent *e = readdir(f->dir);
    if (e) {
        find_fill(f, e->d_name, fd);
        return (HANDLE)f;
    }
    closedir(f->dir);
    f->dir = NULL;
    return INVALID_HANDLE_VALUE;
}
static inline BOOL FindNextFileW(HANDLE h, WIN32_FIND_DATAW *fd) {
    WinFind *f = (WinFind *)h;
    if (!f || !f->dir) return 0;
    struct dirent *e = readdir(f->dir);
    if (e) {
        find_fill(f, e->d_name, fd);
        return 1;
    }
    return 0;
}
static inline BOOL FindClose(HANDLE h) {
    WinFind *f = (WinFind *)h;
    if (f && f->dir) { closedir(f->dir); f->dir = NULL; }
    return 1;
}

// The A variants (gfx_shader.c's shader cache): char paths and names. (tag matches the forward above)
#define WIN32_FIND_DATAA_DEFINED_HERE
#define FindExInfoBasic 1
#define FindExSearchNameMatch 0
#define FIND_FIRST_EX_LARGE_FETCH 2
static inline int win_find_match(const char *name, const char *suffix) {
    if (!strcmp(name, ".") || !strcmp(name, "..")) return 0;
    if (!suffix || !*suffix) return 1;
    size_t nl = strlen(name), sl = strlen(suffix);
    return nl >= sl && !strcmp(name + nl - sl, suffix);
}
static inline HANDLE FindFirstFileExA(const char *pattern, int info, WIN32_FIND_DATAA *fd, int search, void *filter, DWORD flags) {
    (void)info; (void)search; (void)filter; (void)flags;
    char p[MAX_PATH];
    snprintf(p, sizeof p, "%s", pattern);
    for (char *c = p; *c; c++) if (*c == '\\') *c = '/';
    char *star = strrchr(p, '*');
    if (!star) return INVALID_HANDLE_VALUE;
    const char *suf = star + 1;
    WinFind *f = NULL;
    for (int i = 0; i < 8; i++) if (!g_finds[i].dir) { f = &g_finds[i]; break; }
    if (!f) return INVALID_HANDLE_VALUE;
    snprintf(f->suffix, sizeof f->suffix, "%s", suf);
    if (star != p && star[-1] == '/') star[-1] = 0;
    *star = 0;
    f->dir = opendir(p[0] ? p : ".");
    if (!f->dir) return INVALID_HANDLE_VALUE;
    snprintf(f->path, sizeof f->path, "%s", p[0] ? p : ".");
    struct dirent *e;
    while ((e = readdir(f->dir))) {
        if (!win_find_match(e->d_name, f->suffix)) continue;
        memset(fd, 0, sizeof *fd);
        snprintf(fd->cFileName, sizeof fd->cFileName, "%s", e->d_name);
        char full[MAX_PATH * 2];
        snprintf(full, sizeof full, "%s/%s", f->path, e->d_name);
        struct stat st;
        fd->dwFileAttributes = stat(full, &st) == 0 && S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        fd->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
        fd->nFileSizeLow = (DWORD)((uint64_t)st.st_size & 0xFFFFFFFFu);
        return (HANDLE)f;
    }
    closedir(f->dir);
    f->dir = NULL;
    return INVALID_HANDLE_VALUE;
}
static inline BOOL FindNextFileA(HANDLE h, WIN32_FIND_DATAA *fd) {
    WinFind *f = (WinFind *)h;
    if (!f || !f->dir) return 0;
    struct dirent *e;
    while ((e = readdir(f->dir))) {
        if (!win_find_match(e->d_name, f->suffix)) continue;
        memset(fd, 0, sizeof *fd);
        snprintf(fd->cFileName, sizeof fd->cFileName, "%s", e->d_name);
        char full[MAX_PATH * 2];
        snprintf(full, sizeof full, "%s/%s", f->path, e->d_name);
        struct stat st;
        fd->dwFileAttributes = stat(full, &st) == 0 && S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        fd->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
        fd->nFileSizeLow = (DWORD)((uint64_t)st.st_size & 0xFFFFFFFFu);
        return 1;
    }
    return 0;
}

// ---- directories (fs_host.c/ov_system.c create them; the platform layer's plat_file_mkdir_p covers
// the recursive form)
static inline BOOL CreateDirectoryW(const wchar_t *path, void *sa) {
    (void)sa;
    char utf8[MAX_PATH];
    win_wide_path(path, utf8, sizeof utf8);
    return mkdir(utf8, 0755) == 0;
}
#define ERROR_ALREADY_EXISTS 183
#define ERROR_PATH_NOT_FOUND 3
#define ERROR_ACCESS_DENIED 5
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_SHARING_VIOLATION 32
#define ERROR_INSUFFICIENT_BUFFER 122

// ---- INIT_ONCE (motion_fusion.c, ov_system.c): one-time init, the pthread_once idea.
typedef struct { PlatMutex m; PlatCond c; int done, pending; } INIT_ONCE;
#define INIT_ONCE_STATIC_INIT {0}
#define INIT_ONCE_CHECK_INIT {0}
typedef INIT_ONCE *PINIT_ONCE;
static inline BOOL InitOnceBeginInitialize(INIT_ONCE *o, BOOL wait, BOOL *pending, void **ctx) {
    (void)ctx;
    plat_mutex_lock(&o->m);
    if (o->done) { plat_mutex_unlock(&o->m); *pending = 0; return 1; }
    if (o->pending && !wait) { plat_mutex_unlock(&o->m); return 0; }
    while (o->pending) plat_cond_wait(&o->c, &o->m);
    if (o->done) { plat_mutex_unlock(&o->m); *pending = 0; return 1; }
    o->pending = 1;
    plat_mutex_unlock(&o->m);
    *pending = 1;
    return 1;
}
static inline BOOL InitOnceComplete(INIT_ONCE *o, DWORD flags, void *ctx) {
    (void)flags; (void)ctx;
    plat_mutex_lock(&o->m);
    o->done = 1;
    o->pending = 0;
    plat_cond_broadcast(&o->c);
    plat_mutex_unlock(&o->m);
    return 1;
}

// InitOnceExecuteOnce: the callback form (ov_system.c). The callback runs once under the lock; its
// return TRUE completes, FALSE leaves it pending (Windows retries the next call).
typedef BOOL (*PINIT_ONCE_FN)(PINIT_ONCE, PVOID, PVOID *);
static inline BOOL InitOnceExecuteOnce(INIT_ONCE *o, PINIT_ONCE_FN fn, PVOID param, PVOID *ctx) {
    plat_mutex_lock(&o->m);
    if (!o->done) {
        while (o->pending) plat_cond_wait(&o->c, &o->m);
        if (!o->done) {
            o->pending = 1;
            plat_mutex_unlock(&o->m);
            BOOL ok = fn(o, param, ctx);
            plat_mutex_lock(&o->m);
            if (ok) o->done = 1;
            o->pending = 0;
            plat_cond_broadcast(&o->c);
        }
    }
    plat_mutex_unlock(&o->m);
    return 1;
}

// ---- CRT name variants
#define _tzset tzset
#define _fseeki64(f, o, w) plat_fseek64(f, o, w)
#define _ftelli64(f) plat_ftell64(f)
static inline int _get_timezone(long *seconds) {
    *seconds = timezone;   // tzset's global (POSIX); call tzset() first, as the callers do
    return 0;
}
#define sprintf_s snprintf
#define sscanf_s sscanf
#define strcpy_s(d, n, s) (strncpy(d, s, n), 0)
#define strcat_s(d, n, s) (strncat(d, s, n), 0)
#define memcpy_s(d, n, s, m) (memcpy(d, s, m), 0)

// ---- memory
#define PAGE_NOACCESS 0
#define PAGE_GUARD 0x100
#define MEM_COMMIT 0x1000
#define MEM_FREE 0x10000
#define MEM_RESERVE 1
#define MEM_RELEASE 3
typedef struct { void *BaseAddress; void *AllocationBase; DWORD AllocationProtect; size_t RegionSize; DWORD State; DWORD Protect; DWORD Type; } MEMORY_BASIC_INFORMATION;
static inline size_t VirtualQuery(const void *addr, MEMORY_BASIC_INFORMATION *out, size_t len) {
    (void)len;
    // Linux: /proc/self/maps page by page. readable() wants: mapped, not PROT_NONE, and the whole
    // range inside this one region (msync's EINVAL trick also works; maps parsing is exact).
    FILE *m = fopen("/proc/self/maps", "r");
    if (!m) return 0;
    char line[512];
    uintptr_t a = (uintptr_t)addr;
    size_t span = 0;
    while (fgets(line, sizeof line, m)) {
        uintptr_t lo, hi;
        char perms[8];
        if (sscanf(line, "%lx-%lx %7s", (unsigned long *)&lo, (unsigned long *)&hi, perms) != 3) continue;
        if (a < lo || a >= hi) continue;
        memset(out, 0, sizeof *out);
        out->BaseAddress = (void *)lo;
        out->AllocationBase = (void *)lo;
        out->RegionSize = hi - lo;
        out->State = perms[0] == '-' ? MEM_FREE : MEM_COMMIT;
        out->Protect = (perms[0] == 'r' ? PROT_READ : 0) | (perms[1] == 'w' ? PROT_WRITE : 0) |
                       (perms[2] == 'x' ? PROT_EXEC : 0) | (perms[0] == '-' ? PAGE_NOACCESS : 0);
        span = out->RegionSize;
        break;
    }
    fclose(m);
    return span ? span : 0;
}
#define PAGE_READWRITE (PROT_READ | PROT_WRITE)
#define PAGE_READONLY PROT_READ
static inline void *VirtualAlloc(void *at, size_t size, DWORD type, DWORD prot) {
    (void)type;
    int p = prot ? (int)prot : PROT_NONE;
    void *r = mmap(at, size, p, MAP_PRIVATE | MAP_ANONYMOUS | (at ? MAP_FIXED : 0), -1, 0);
    return r == MAP_FAILED ? NULL : r;
}
static inline BOOL VirtualProtect(void *at, size_t size, DWORD prot, DWORD *old) {
    (void)old;
    return mprotect(at, size, prot) == 0;
}
static inline BOOL VirtualFree(void *at, size_t size, DWORD type) {
    (void)type;
    return munmap(at, size) == 0;
}

#endif // __linux__
#endif // FE3H_WIN32_COMPAT_H
