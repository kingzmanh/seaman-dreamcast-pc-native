/* hle_km.c - native replacements of Kamui (PowerVR2 graphics library) functions. */
#include "hle.h"

#define KMSTATUS_SUCCESS 0

void rt_kmInitDevice(sh4_t* c)         { LOG("[km] kmInitDevice(%u)\n", ARG(0)); RET(KMSTATUS_SUCCESS); }
void rt_kmSetPALEXTCallback(sh4_t* c)  { RET(KMSTATUS_SUCCESS); }
void rt_kmSetDisplayMode(sh4_t* c) {
    LOG("[km] kmSetDisplayMode(mode %u, bpp %u, dither %u, aa %u)\n", ARG(0), ARG(1), ARG(2), ARG(3));
    RET(KMSTATUS_SUCCESS);
}
/* Ninja's waitVsync(): wait for the next vertical blank */
void rt_waitVsync(sh4_t* c) { video_frame(); }

/* 8C258104 (named njSetVideoMode by the matcher): pauses G2 DMA, waits for the G2 FIFO and sets the
 * AICA video output bits (VGA / RGB / composite). Nothing of that exists here. */
void rt_njSetVideoOut(sh4_t* c) { LOG("[km] video output mode %u\n", ARG(0)); }

/* kmiInitializeHardware: resets and programs the PowerVR2 registers (FB, TA, fog, clip, sync).
 * Our renderer keeps its own state; nothing to program. */
void rt_kmiInitializeHardware(sh4_t* c) { LOG("[km] kmiInitializeHardware\n"); RET(0); }

/* ---- vertical blank: the game's vsync callbacks (kmSetVSyncCallback), called once per frame */
static uint32_t vs_func[8], vs_arg[8];
static int vs_n;
void rt_kmSetVSyncCallback(sh4_t* c) {
    LOG("[km] kmSetVSyncCallback(%08X, %08X)\n", ARG(0), ARG(1));
    for (int i = 0; i < vs_n; i++) if (vs_func[i] == ARG(0)) { vs_arg[i] = ARG(1); RET(0); return; }
    if (vs_n < 8 && ARG(0)) { vs_func[vs_n] = ARG(0); vs_arg[vs_n] = ARG(1); vs_n++; }
    RET(0);
}
void vsync_callbacks(sh4_t* c) {
    for (int i = 0; i < vs_n; i++) call_guest(c, vs_func[i], vs_arg[i], 0);
}

/* ---- Kamui's register helpers: kmiWriteRegister(offset, value) / kmiReadRegister(offset).
 * Kept as Kamui's settings table (background, fog, palette, clip ...) that our renderer reads. */
uint32_t g_km_regs[0x2000 / 4];
uint32_t g_km_palette[1024];
uint32_t g_pal_gen;                 /* bumped when a palette entry changes (paletted texture cache) */
void ta_render(void);
static uint32_t eor_func, eor_arg;
int g_eor_pending;
void rt_kmiWriteRegister(sh4_t* c) {
    uint32_t off = ARG(0), v = ARG(1);
    void pvr_reg_write(uint32_t off, uint32_t v);
    pvr_reg_write(off, v);                      /* STARTRENDER (0x14) draws this frame's lists */
    RET(1);
}
void rt_kmiReadRegister(sh4_t* c) {
    uint32_t off = ARG(0);
    uint32_t pvr_reg_read(uint32_t off);
    RET(pvr_reg_read(off));
}

/* ---- kmiCopyToFrameBuffer(vram_offset, src, size): texture / frame data into texture memory */
void vram_copy64(uint32_t off, const uint8_t* src, uint32_t size);
void rt_kmiCopyToFrameBuffer(sh4_t* c) {
    uint32_t dst = ARG(0) & 0x7FFFFF, src = ARG(1), size = ARG(2);
    if (SH4_RAM_HIT(src) && SH4_RAM_HIT(src + size - 1)) vram_copy64(dst, sh4_ram + (src & 0xFFFFFF), size);
    else for (uint32_t i = 0; i < size; i += 4) { uint32_t v = RD32(src + i); vram_copy64(dst + i, (const uint8_t*)&v, 4); }
    RET(0);
}

/* ---- kmiDMAtoTARequest(dst, src, size, flags, &entry): Kamui's DMA to the tile accelerator.
 * Display lists (0x10000000) go to our renderer, texture-path writes (0x11000000) to texture memory. */
void ta_input(const uint8_t* data, uint32_t size);
#define DMA_ENTRY_DONE 0x8C003000u
unsigned long g_dma_calls, g_dma_bytes;
void rt_kmiDMAtoTARequest(sh4_t* c) {
    uint32_t dst = ARG(0), src = ARG(1), size = ARG(2), out = STKARG(0);
    g_dma_calls++; g_dma_bytes += size;
    if ((dst & 0x1F800000u) == 0x10000000u) {
        if (SH4_RAM_HIT(src)) ta_input(sh4_ram + (src & 0xFFFFFF), size);
    } else if ((dst & 0x1E000000u) == 0x10000000u || (dst & 0x1E000000u) == 0x12000000u) {
        if (SH4_RAM_HIT(src)) vram_copy64(dst & 0x7FFFFF, sh4_ram + (src & 0xFFFFFF), size);
    } else LOG("[km] DMA to %08X (%u bytes) ignored\n", dst, size);
    for (int i = 0; i < 8; i++) WR32(DMA_ENTRY_DONE + i * 4, 0);       /* an entry with no pending flags */
    if (out && SH4_RAM_HIT(out)) WR32(out, DMA_ENTRY_DONE);
    { void km_raise(uint32_t bits); extern uint32_t g_ta_eol_bits; km_raise(0x80000u | g_ta_eol_bits); g_ta_eol_bits = 0; }
    RET(0);
}

/* ---- end of render: the callback the game registered (kmSetEORCallback(func, arg)) */
void rt_kmSetEORCallback(sh4_t* c) { eor_func = ARG(0); eor_arg = ARG(1); LOG("[km] kmSetEORCallback(%08X, %08X)\n", eor_func, eor_arg); RET(0); }
void eor_deliver(sh4_t* c) { g_eor_pending = 0; if (eor_func) call_guest(c, eor_func, eor_arg, 0); }

/* ---- kmFlipFrameBuffer: show the finished picture */
extern unsigned long g_frames;
void rt_kmFlipFrameBuffer(sh4_t* c) {
    if (g_frames % 60 == 0) LOG("[km] flip %lu: %lu DMA calls, %lu bytes so far\n", g_frames, g_dma_calls, g_dma_bytes);
    video_frame(); RET(0);
}

/* ---- Kamui's interrupt status, from native events (see patches.py, kmiInterruptHandlerSH) */
volatile uint32_t g_km_events;
uint32_t km_take_events(void) { return __atomic_exchange_n(&g_km_events, 0, __ATOMIC_SEQ_CST); }
void km_raise(uint32_t bits) { __atomic_fetch_or(&g_km_events, bits, __ATOMIC_SEQ_CST); sh4_irq_pending = 1; }

/* the PowerVR register window: the same settings table kmiWriteRegister fills (storage only) */
uint32_t pvr_reg_read(uint32_t off) {
    if (off >= 0x1000 && off < 0x2000) return g_km_palette[(off - 0x1000) / 4];
    return off < 0x1000 ? g_km_regs[off / 4] : 0;
}
void pvr_reg_write(uint32_t off, uint32_t v) {
    if (off == 0x14) { ta_render(); video_present(); km_raise(0x7); }
    if (off >= 0x1000 && off < 0x2000) { uint32_t* pe = &g_km_palette[(off - 0x1000) / 4]; if (*pe != v) { *pe = v; extern uint32_t g_pal_gen; g_pal_gen++; } }
    else if (off < 0x1000) g_km_regs[off / 4] = v;
}
