/* hle_irq.c - vertical blank as an interrupt: a timer thread raises it at 59.94 Hz, the recompiled
 * code services it at loop back-edges (SH4_POLL) when the game has interrupts unmasked. */
#include <SDL3/SDL.h>
#include "hle.h"

extern void (*sh4_irq_hook)(sh4_t* c);
volatile unsigned long g_vblanks;
static int in_irq;
static volatile int vblank_due;

static void irq_service(sh4_t* c) {
    sh4_irq_pending = 0;
    if (in_irq) return;
    uint32_t imask = (c->sr >> 4) & 15;
    if ((c->sr & 0x10000000u) || imask >= 6) { sh4_irq_pending = 1; return; }  /* masked: keep pending */
    in_irq = 1;
    {   /* SEAMAN_SAMPLE=frame: log where the game is when interrupts arrive (a few samples) */
        static int samples; extern unsigned long g_frames;
        const char* sm = getenv("SEAMAN_SAMPLE");
        if (sm && samples < 12 && g_frames >= (unsigned long)atol(sm)) {
            samples++; LOG("[sample] frame %lu pr %08X", g_frames, c->pr); sh4_backtrace(g_log);
            uint32_t w = RD32(0x8C2784C0u);
            if (w) { uint32_t fa = RD32(w + 0x1BC);
                LOG("  sd: exist %u busy %u count %u pending %u flag@%08X=%u\n", RD32(0x8C2784C4u), RD32(w + 0x160), RD32(w + 0x15C), RD32(w + 0x16C), fa, RD8(fa | 0xA0800000u)); }
        }
    }
    extern int g_g2dma_pending; void g2dma_complete(sh4_t* c);
    if (g_g2dma_pending) g2dma_complete(c);
    { extern int g_bu_pending; void bu_deliver(sh4_t* c); if (g_bu_pending) bu_deliver(c); }
    if (vblank_due) { void snd_tick(sh4_t* c); snd_tick(c); }
    if (vblank_due) { vblank_due = 0; g_vblanks++; void km_raise(uint32_t); km_raise(0x8); }
    {   /* Kamui's PowerVR interrupt handler with the pending events (registers kept, like an interrupt) */
        extern volatile uint32_t g_km_events; void rt_kmiInterruptHandlerSH(sh4_t* c);
        if (g_km_events) { sh4_t save = *c; c->r[15] -= 64; rt_kmiInterruptHandlerSH(c); *c = save; }
    }
    in_irq = 0;
}

static int vblank_thread(void* unused) {
    Uint64 next = SDL_GetTicksNS();
    for (;;) {
        extern volatile int g_speed;
        next += 16683350 / (g_speed > 0 ? g_speed : 1);   /* 59.94 Hz of game time */
        Uint64 now = SDL_GetTicksNS();
        if (next > now) SDL_DelayPrecise(next - now);
        else if (now - next > 100000000) next = now;
        vblank_due = 1;
        sh4_irq_pending = 1;
    }
    return 0;
}

void irq_init(void) {
    sh4_irq_hook = irq_service;
    SDL_CreateThread(vblank_thread, "vblank", NULL);
}
