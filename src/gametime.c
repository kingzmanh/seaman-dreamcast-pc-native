/* gametime.c - the game's clock. Normally real time; while the fast-forward key is held (Space, or
 * the right stick click on a gamepad) it runs g_ff_factor times faster (default 3, SEAMAN_FF=n).
 * Everything the game times itself by follows it: the vertical blank interrupt, the frame pacing, the
 * Dreamcast real-time clock (growth, hunger and day counts), the CPU timer and the sound driver. */
#include <SDL3/SDL.h>
#include "hle.h"

volatile int g_speed = 1;
static int g_ff_factor = 3;
static SDL_SpinLock lock;
static uint64_t last_real, virt, start_real;

/* game time in nanoseconds since the start (advances g_speed times faster than real time) */
uint64_t game_time_ns(void) {
    SDL_LockSpinlock(&lock);
    uint64_t now = SDL_GetTicksNS();
    if (!last_real) { last_real = start_real = now; virt = now; }
    virt += (now - last_real) * (uint64_t)g_speed;
    last_real = now;
    uint64_t v = virt;
    SDL_UnlockSpinlock(&lock);
    return v;
}
/* how far game time is ahead of real time (seconds), for the real-time clock */
int64_t game_time_ahead_s(void) {
    uint64_t v = game_time_ns();
    return (int64_t)((v - start_real) - (SDL_GetTicksNS() - start_real)) / 1000000000;
}

/* called once per frame with the fast-forward key state */
void game_speed_key(int held) {
    static int init;
    if (!init) { init = 1; const char* e = getenv("SEAMAN_FF"); if (e && atoi(e) >= 2 && atoi(e) <= 10) g_ff_factor = atoi(e); }
    int want = held ? g_ff_factor : 1;
    if (want == g_speed) return;
    game_time_ns();                      /* settle the time up to now at the old speed */
    g_speed = want;
    extern SDL_Window* video_window(void);
    SDL_Window* w = video_window();
    if (w) {
        char title[64];
        if (want > 1) SDL_snprintf(title, sizeof title, "Seaman   >> x%d", want);
        else SDL_snprintf(title, sizeof title, "Seaman");
        SDL_SetWindowTitle(w, title);
    }
}
