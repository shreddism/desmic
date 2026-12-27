// Loaded into the app with LD_PRELOAD by driver.py, for input that a test X server can't
// provide. Reads commands from the pipe $DESMIC_TEST_INPUT:
//   down ID X Y, move ID X Y, up ID    a finger on a touchscreen, in window coordinates
//   clipboard TEXT                     with \t and \n written like that
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static SDL_WindowID window;

static void SDLCALL findWindow(void *unused) {
    (void)unused;
    SDL_Window **windows = SDL_GetWindows(NULL);
    if (windows && windows[0]) window = SDL_GetWindowID(windows[0]);
    SDL_free(windows);
}

static void SDLCALL setClipboard(void *text) { SDL_SetClipboardText(text); }

// SDL reports the first finger as a mouse, too.
static void pushMouse(Uint32 type, float x, float y) {
    SDL_Event e;
    SDL_zero(e);
    e.type = type;
    if (type == SDL_EVENT_MOUSE_MOTION) {
        e.motion.windowID = window;
        e.motion.which = SDL_TOUCH_MOUSEID;
        e.motion.x = x;
        e.motion.y = y;
    } else {
        e.button.windowID = window;
        e.button.which = SDL_TOUCH_MOUSEID;
        e.button.button = SDL_BUTTON_LEFT;
        e.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
        e.button.x = x;
        e.button.y = y;
    }
    SDL_PushEvent(&e);
}

static void finger(const char *action, int id, float x, float y) {
    static int first = -1;
    const bool down = !strcmp(action, "down"), up = !strcmp(action, "up");
    if (down && first < 0) {
        first = id;
        pushMouse(SDL_EVENT_MOUSE_MOTION, x, y);
        pushMouse(SDL_EVENT_MOUSE_BUTTON_DOWN, x, y);
    } else if (id == first) {
        pushMouse(up ? SDL_EVENT_MOUSE_BUTTON_UP : SDL_EVENT_MOUSE_MOTION, x, y);
        if (up) first = -1;
    }
    int width = 1, height = 1;
    SDL_GetWindowSize(SDL_GetWindowFromID(window), &width, &height);
    SDL_Event e;
    SDL_zero(e);
    e.type = down ? SDL_EVENT_FINGER_DOWN : up ? SDL_EVENT_FINGER_UP : SDL_EVENT_FINGER_MOTION;
    e.tfinger.touchID = 77;
    e.tfinger.fingerID = (SDL_FingerID)id;
    e.tfinger.windowID = window;
    e.tfinger.x = x / (float)width;
    e.tfinger.y = y / (float)height;
    SDL_PushEvent(&e);
}

static int SDLCALL readCommands(void *path) {
    FILE *in = fopen(path, "r");
    char line[1000], action[20];
    while (in && fgets(line, sizeof line, in)) {
        SDL_RunOnMainThread(findWindow, NULL, true);
        if (!strncmp(line, "clipboard ", 10)) {
            char *out = line;
            for (const char *c = line + 10; *c && *c != '\n'; ++c) {
                if (*c == '\\' && c[1]) *out++ = *++c == 't' ? '\t' : '\n';
                else *out++ = *c;
            }
            *out = 0;
            SDL_RunOnMainThread(setClipboard, line, true);
            continue;
        }
        int id = 0;
        float x = 0, y = 0;
        if (sscanf(line, "%19s %d %f %f", action, &id, &x, &y) >= 2) finger(action, id, x, y);
    }
    return 0;
}

__attribute__((constructor)) static void start(void) {
    const char *path = getenv("DESMIC_TEST_INPUT");
    if (path) SDL_DetachThread(SDL_CreateThread(readCommands, "test input", (void *)path));
}
