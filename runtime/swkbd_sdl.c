// SDL3 software keyboard for the Linux port: the twin of runtime/swkbd_win.c. FE3H's runtime asks for
// a text through ov_show_keyboard (host.h); the SDL edition shows it through SDL_ShowMessageBox with a
// text entry where the platform offers one, else a terminal prompt on stdin.
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

#include "host.h"

int ov_show_keyboard(const char *title, const char *prompt, char *out, int n) {
    // SDL3's message box has no text entry on all platforms; the reliable cross-desktop path is the
    // terminal the game was started from, which the player has while setting up.
    if (!out || n <= 0) return 0;
    out[0] = 0;
    printf("%s\n%s: ", title ? title : "Text", prompt ? prompt : "input");
    fflush(stdout);
    if (!fgets(out, n, stdin)) return 0;
    out[strcspn(out, "\r\n")] = 0;
    return out[0] != 0;
}
