// Include wrapper for runtime files that were written for Windows: on Windows the real windows.h, on
// Linux the Win32-compat shim (platform/win32_compat.h). The build adds runtime/ to the include path,
// so a file's `#include <windows.h>` resolves here; keep the angle brackets working by placing this
// file as windows.h on the Linux include path (build_game.py adds -Iruntime/linux_inc before the
// system paths). The wrapped files compile unchanged on both OSes.
#pragma once
#if defined(_WIN32)
#include_next <windows.h>
#else
#include "platform/win32_compat.h"
#endif
