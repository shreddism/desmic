// Loaded into the app with LD_PRELOAD by bench.py. Writes a line to $DESMIC_MEASURE for each frame:
// when it was done, and how long the interface's thread and the graphics card worked on it, all in
// milliseconds. It also stands in for a display with $DESMIC_RATE Hz, which shows a frame at fixed
// times, and holds up the app until then.
#define _GNU_SOURCE
#include <SDL3/SDL.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

enum { TIME_ELAPSED = 0x88BF, QUERY_RESULT = 0x8866, RENDERER = 0x1F01 };
enum { QUERIES = 8 }; // the card is a few frames behind

static double milliseconds(clockid_t clock) {
    struct timespec t;
    clock_gettime(clock, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec * 1e-6;
}

static void waitForDisplay(void) {
    const double period = 1e3 / atof(getenv("DESMIC_RATE")), now = milliseconds(CLOCK_MONOTONIC);
    const double next = ((double)(long long)(now / period) + 1) * period;
    const struct timespec until = {(time_t)(next / 1e3), (long)((next - (double)(time_t)(next / 1e3) * 1e3) * 1e6)};
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &until, NULL);
}

bool SDL_GL_SwapWindow(SDL_Window *window) {
    static bool (*swap)(SDL_Window *);
    static void (*beginQuery)(unsigned, unsigned), (*endQuery)(unsigned);
    static void (*result)(unsigned, unsigned, Uint64 *);
    static unsigned queries[QUERIES];
    static double done[QUERIES], worked[QUERIES], began;
    static long frame;
    static FILE *out;
    if (!swap) {
        swap = (bool (*)(SDL_Window *))dlsym(RTLD_NEXT, "SDL_GL_SwapWindow");
        out = fopen(getenv("DESMIC_MEASURE"), "w");
        if (!out) abort();
        beginQuery = (void (*)(unsigned, unsigned))SDL_GL_GetProcAddress("glBeginQuery");
        endQuery = (void (*)(unsigned))SDL_GL_GetProcAddress("glEndQuery");
        result = (void (*)(unsigned, unsigned, Uint64 *))SDL_GL_GetProcAddress("glGetQueryObjectui64v");
        ((void (*)(int, unsigned *))SDL_GL_GetProcAddress("glGenQueries"))(QUERIES, queries);
        fprintf(out, "%s\n", ((const char *(*)(unsigned))SDL_GL_GetProcAddress("glGetString"))(RENDERER));
    } else {
        endQuery(TIME_ELAPSED);
        worked[frame % QUERIES] = milliseconds(CLOCK_THREAD_CPUTIME_ID) - began;
        done[frame % QUERIES] = milliseconds(CLOCK_MONOTONIC);
        ++frame;
    }
    const bool ok = swap(window);
    waitForDisplay();
    if (frame >= QUERIES) { // the oldest one, whose query is next
        Uint64 nanoseconds = 0;
        const long i = frame % QUERIES;
        result(queries[i], QUERY_RESULT, &nanoseconds);
        fprintf(out, "%.3f %.4f %.4f\n", done[i], worked[i], (double)nanoseconds * 1e-6);
    }
    beginQuery(TIME_ELAPSED, queries[frame % QUERIES]);
    began = milliseconds(CLOCK_THREAD_CPUTIME_ID);
    return ok;
}

const SDL_DisplayMode *SDL_GetCurrentDisplayMode(SDL_DisplayID display) {
    static const SDL_DisplayMode *(*real)(SDL_DisplayID);
    static SDL_DisplayMode mode;
    if (!real) real = (const SDL_DisplayMode *(*)(SDL_DisplayID))dlsym(RTLD_NEXT, "SDL_GetCurrentDisplayMode");
    const SDL_DisplayMode *found = real(display);
    if (!found) return NULL;
    mode = *found;
    mode.refresh_rate = (float)atof(getenv("DESMIC_RATE"));
    return &mode;
}
