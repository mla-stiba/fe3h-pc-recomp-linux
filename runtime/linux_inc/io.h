// Linux port: MSVC's io.h — the runtime's uses are _chsize/_commit/_unlink style CRT calls that map
// to POSIX. Only what vk_pipeline.c and friends include it for; add mappings as needed.
#ifndef FE3H_IO_H_LINUX
#define FE3H_IO_H_LINUX
#include <unistd.h>
#define _unlink unlink
#define _chsize ftruncate
#endif
