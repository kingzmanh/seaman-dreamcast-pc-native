/* hle_snd.c - sound side. Sound memory (2 MB at 0x00800000 on the G2 bus) is plain storage here; the
 * sound chip's ARM7 driver (MANATEE.DRV) is not run. A native driver that performs the sound library's
 * commands (MIDI, one-shots, ADX streams) comes next; until then the game runs silent. */
#include "hle.h"

uint8_t g_snd_ram[2u << 20];
uint8_t g_snd_fresh[2u << 20];      /* 1 = written since the stream player last played it (sound.c) */
uint32_t g_snd_wframe[1u << 20];    /* frame of the last write, per 16-bit unit of sound memory */
static inline void snd_mark(uint32_t o, int w) { extern unsigned long g_frames; memset(g_snd_fresh + o, 1, w); for (int k = 0; k < w; k += 2) g_snd_wframe[((o + k) & 0x1FFFFF) >> 1] = (uint32_t)g_frames; }
#define SNDRAM_HIT(a) (((a) & 0x1FE00000u) == 0x00800000u)

void snd_mark_ext(uint32_t o, int w) {
    o &= 0x1FFFFF; snd_mark(o, w);
    static int on = -1; if (on < 0) on = getenv("SEAMAN_G2LOG") != 0;
    if (on && o >= 0x1E3E40 + 3456 && o < 0x1E3E40 + 3776) { extern unsigned long g_frames; static int n; if (n++ < 20) LOG("[g2] f%lu CPU write %d bytes at ring sample %d\n", g_frames, w, (int)(o - 0x1E3E40) / 2); }
}
static uint32_t g2_read(uint32_t a, int w) {
    uint32_t v = 0;
    if (SNDRAM_HIT(a)) memcpy(&v, g_snd_ram + (a & 0x1FFFFF), w);
    return v;
}
static void g2_write(uint32_t a, uint32_t v, int w) {
    {   static int on = -1; if (on < 0) on = getenv("SEAMAN_G2LOG") != 0;
        uint32_t o = a & 0x1FFFFF;
        if (on && SNDRAM_HIT(a) && o >= 0x1E3E40 + 3456 && o < 0x1E3E40 + 3776) { extern unsigned long g_frames; static int n; if (n++ < 20) LOG("[g2] f%lu G2 write %d bytes at ring sample %d\n", g_frames, w, (int)(o - 0x1E3E40) / 2); }
    }
    if (SNDRAM_HIT(a)) { memcpy(g_snd_ram + (a & 0x1FFFFF), &v, w); snd_mark(a & 0x1FFFFF, w); }
}

/* syG2Read(g2_adr, buf, width, count, src_mode, dst_mode) - mode 0 fixed, 1 add, 2 sub */
void rt_syG2Read(sh4_t* c) {
    uint32_t g2 = ARG(0), buf = ARG(1), w = ARG(2), n = ARG(3), sm = STKARG(0), dm = STKARG(1);
    if (!SNDRAM_HIT(g2)) LOG("[snd] syG2Read %08X x%u (not sound memory)\n", g2, n);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = g2_read(g2, w);
        if (w == 1) WR8(buf, v); else if (w == 2) WR16(buf, v); else WR32(buf, v);
        g2 += sm == 1 ? w : sm == 2 ? -w : 0;
        buf += dm == 1 ? w : dm == 2 ? -w : 0;
    }
    RET(0);
}
/* syG2Write(buf, g2_adr, width, count, src_mode, dst_mode) */
void rt_syG2Write(sh4_t* c) {
    uint32_t buf = ARG(0), g2 = ARG(1), w = ARG(2), n = ARG(3), sm = STKARG(0), dm = STKARG(1);
    if (!SNDRAM_HIT(g2)) LOG("[snd] syG2Write %08X x%u (not sound memory)\n", g2, n);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t v = w == 1 ? RD8(buf) : w == 2 ? RD16(buf) : RD32(buf);
        g2_write(g2, v, w);
        buf += sm == 1 ? w : sm == 2 ? -w : 0;
        g2 += dm == 1 ? w : dm == 2 ? -w : 0;
    }
    RET(0);
}

/* the sound chip's ARM7 is not started: its driver's work is done natively */
void rt_sdARM7ResetKeep(sh4_t* c) { RET(0); }
void rt_sdARM7ResetRel(sh4_t* c) { LOG("[snd] ARM7 driver start (not run)\n"); RET(0); }

/* ---- G2 DMA API (syG2Dma*): transfers between main RAM and sound memory. A trigger copies at once;
 * the completion callback is delivered at the next interrupt point, like the DMA-end interrupt. */
typedef struct { int open; uint32_t g2, root, size, dir, cb, cb_arg; int busy, done_pending; } g2dma_t;
static g2dma_t g2dma[4];
int g_g2dma_pending;
void rt_syG2SysInit(sh4_t* c) { RET(0); }
void rt_syG2DmaOpen(sh4_t* c) {          /* (SYG2DMA* handle, type) */
    uint32_t t = ARG(1) & 3;
    g2dma[t].open = 1;
    WR32(ARG(0), t + 1);
    RET(0);
}
void rt_syG2DmaClose(sh4_t* c) { uint32_t h = (ARG(0) - 1) & 3; g2dma[h].open = 0; RET(0); }
void rt_syG2DmaSetPrm(sh4_t* c) {        /* (h, g2, root, size, dir, ctl, suspend, cb, cb_arg) */
    g2dma_t* d = &g2dma[(ARG(0) - 1) & 3];
    d->g2 = ARG(1); d->root = ARG(2); d->size = ARG(3);
    d->dir = STKARG(0); d->cb = STKARG(3); d->cb_arg = STKARG(4);
    RET(0);
}
unsigned long g_g2_bytes_by_region[64];
void rt_syG2DmaTrigger(sh4_t* c) {
    g2dma_t* d = &g2dma[(ARG(0) - 1) & 3];
    if (d->dir == 0) g_g2_bytes_by_region[(d->g2 & 0x1FFFFF) >> 15] += d->size;
    {   /* debug: SEAMAN_G2LOG=1 logs DMA writes into the narrator ring (0x1E3E40, 16 KB) */
        static int on = -1; if (on < 0) on = getenv("SEAMAN_G2LOG") != 0;
        uint32_t o = d->g2 & 0x1FFFFF;
        if (on && d->dir == 0 && o + d->size > 0x1E3E40 && o < 0x1E7E40) { extern unsigned long g_frames; double snd_stream_pos(int); LOG("[g2] f%lu DMA %u bytes -> ring sample %d..%d, player at %.0f\n", g_frames, d->size, ((int)o - 0x1E3E40) / 2, ((int)o - 0x1E3E40 + (int)d->size) / 2 - 1, snd_stream_pos(3)); }
    }
    for (uint32_t i = 0; i < d->size; i += 4) {
        if (d->dir == 0) g2_write(d->g2 + i, RD32(d->root + i), 4);
        else WR32(d->root + i, g2_read(d->g2 + i, 4));
    }
    d->busy = 1; d->done_pending = 1; g_g2dma_pending = 1;
    sh4_irq_pending = 1;
    RET(0);
}
void rt_syG2DmaIsBusy(sh4_t* c) { WR32(ARG(1), g2dma[(ARG(0) - 1) & 3].busy); RET(0); }
void rt_syG2DmaGetStat(sh4_t* c) { WR32(ARG(1), g2dma[(ARG(0) - 1) & 3].busy ? 1 : 4); RET(0); }
void rt_syG2DmaStop(sh4_t* c) { g2dma[(ARG(0) - 1) & 3].busy = 0; RET(0); }
void rt_syG2DmaNop(sh4_t* c) { RET(0); }
/* called from the interrupt service */
void g2dma_complete(sh4_t* c) {
    g_g2dma_pending = 0;
    for (int i = 0; i < 4; i++) {
        g2dma_t* d = &g2dma[i];
        if (!d->done_pending) continue;
        d->done_pending = 0; d->busy = 0;
        if (d->cb) call_guest(c, d->cb, d->cb_arg, 0);
    }
}
