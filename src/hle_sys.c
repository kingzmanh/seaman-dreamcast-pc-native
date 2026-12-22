/* hle_sys.c - native replacements of Shinobi system functions (hardware set-up, cable, timers ...). */
#include "hle.h"

/* syHwInit / syHwInit2 / syHwFinish: cache, interrupt controller, Holly system block set-up.
 * There is no such hardware here; nothing to do. */
void rt_syHwInit(sh4_t* c)   { LOG("[sys] syHwInit\n"); RET(0); }
/* syHwInit2 ends the system set-up by unmasking interrupts (vertical blank from now on) */
void rt_syHwInit2(sh4_t* c)  { LOG("[sys] syHwInit2\n"); sh4_set_sr(c, sh4_get_sr(c) & ~0x100000F0u); RET(0); }
void rt_syHwFinish(sh4_t* c) { LOG("[sys] syHwFinish\n"); RET(0); }

/* syCblCheckCable: which video cable is plugged in. VGA = 0 (progressive 640x480). */
void rt_syCblCheckCable(sh4_t* c) { RET(0); }

/* ---- real-time clock: the AICA's seconds counter (seconds since 1950-01-01 00:00) */
#include <time.h>
#include <SDL3/SDL.h>
static int64_t rtc_offset;                  /* seconds the game moved the clock (not kept yet) */
int64_t (*g_clock_offset_hook)(void);
static uint32_t rtc_now(void) {
    /* 1950-01-01 -> 1970-01-01 = 631152000 s; the Dreamcast clock runs on local time */
    time_t t = time(NULL);
    struct tm lt;
    localtime_s(&lt, &t);
    int64_t game_time_ahead_s(void);
    return (uint32_t)((int64_t)_mkgmtime(&lt) + 631152000 + rtc_offset + game_time_ahead_s() + (g_clock_offset_hook ? g_clock_offset_hook() : 0));
}
void rt_syRtcAicaGetCount(sh4_t* c) { WR32(ARG(0), rtc_now()); RET(0); }
void rt_syRtcAicaSetWriteFlag(sh4_t* c) { RET(0); }
void rt_syRtcAicaSetDateLo(sh4_t* c) { RET(0); }
void rt_syRtcAicaSetDateHi(sh4_t* c) { RET(0); }

/* ---- calling game code from native code (callbacks, like an interrupt: all registers kept) */
void call_guest(sh4_t* c, uint32_t addr, uint32_t a0, uint32_t a1) {
    sh4_t save = *c;
    c->r[4] = a0; c->r[5] = a1;
    c->r[15] -= 64;
    c->pr = 0;
    sh4_dispatch(c, addr);
    *c = save;
}

/* ---- Shinobi timer (TMU0, Pphi/64 = 781250 counts per second, counting up) */
#include <SDL3/SDL.h>
void rt_syTmrInit(sh4_t* c) { RET(0); }
void rt_syTmrGetCount(sh4_t* c) {
    uint64_t game_time_ns(void); uint64_t ns = game_time_ns();
    RET((uint32_t)(ns * 781250ull / 1000000000ull));
}

/* ---- Shinobi general timer (TMU1): only its count is used for timing here */
static uint32_t gen_div = 64;
static uint64_t gen_start_ns;
void rt_syTmrGenSetClock(sh4_t* c) {
    static const uint32_t div[8] = { 4, 16, 64, 256, 1024, 1024, 1024, 1024 };
    gen_div = div[ARG(0) & 7];
    RET(0);
}
void rt_syTmrGenStart(sh4_t* c) { uint64_t game_time_ns(void); gen_start_ns = game_time_ns(); RET(0); }
void rt_syTmrGenStop(sh4_t* c) { RET(0); }
void rt_syTmrGenGetCount(sh4_t* c) {
    uint64_t game_time_ns(void); uint64_t ns = game_time_ns() - gen_start_ns;
    RET((uint32_t)(ns * (50000000ull / gen_div) / 1000000000ull));
}
void rt_syTmrGenSetCount(sh4_t* c) { RET(0); }
