/* vram.c - the 8 MB of texture / frame memory Kamui manages, kept in its linear (32-bit path) layout.
 * The 64-bit path (0x04xxxxxx, textures, TA texture writes 0x11xxxxxx) interleaves two 4 MB banks every
 * 4 bytes; addresses from that path are translated. */
#include "hle.h"

uint8_t g_vram[8u << 20];
volatile uint32_t g_vram_writes;    /* bumped on every write: the texture cache re-checks after a change */
uint32_t g_vram_page_gen[2048];     /* per 4 KB page of the 64-bit (texture) path: bumped when written */
static inline void mark64(uint32_t a64) { g_vram_page_gen[(a64 & 0x7FFFFF) >> 12]++; }
static inline uint32_t lin_to_64(uint32_t o) {   /* linear offset -> 64-bit path offset */
    o &= 0x7FFFFF;
    return ((o & 0x3FFFFC) << 1) | (((o >> 22) & 1) << 2) | (o & 3);
}

static inline uint32_t v64(uint32_t a) {          /* 64-bit path offset -> linear offset */
    a &= 0x7FFFFF;
    return ((a >> 1) & 0x3FFFFC) | ((a & 4) << 20) | (a & 3);
}

void vram_write(uint32_t addr, uint32_t v, int size) {
    uint32_t o = (addr & 0x01000000u) ? (addr & 0x7FFFFF) : v64(addr);   /* 0x05.. linear, 0x04.. 64-bit */
    memcpy(g_vram + o, &v, size);
    mark64((addr & 0x01000000u) ? lin_to_64(addr & 0x7FFFFF) : (addr & 0x7FFFFF));
    g_vram_writes++;
}
uint32_t vram_read(uint32_t addr, int size) {
    uint32_t o = (addr & 0x01000000u) ? (addr & 0x7FFFFF) : v64(addr), v = 0;
    memcpy(&v, g_vram + o, size);
    return v;
}
/* bulk copy into the 64-bit path (texture uploads) */
void vram_copy64(uint32_t off, const uint8_t* src, uint32_t size) {
    for (uint32_t i = 0; i + 4 <= size; i += 4) {
        uint32_t o = v64(off + i);
        memcpy(g_vram + o, src + i, 4);
    }
    if (size) for (uint32_t p = (off & 0x7FFFFF) >> 12; p <= ((off + size - 1) & 0x7FFFFF) >> 12 && p < 2048; p++) g_vram_page_gen[p]++;
    g_vram_writes++;
}
/* texture fetch helpers (64-bit path offsets, as in texture control words) */
uint8_t vram_tex8(uint32_t off) { return g_vram[v64(off & ~3u) | (off & 3)]; }
uint16_t vram_tex16(uint32_t off) { uint16_t v; memcpy(&v, g_vram + (v64(off & ~3u) | (off & 2)), 2); return v; }
uint32_t vram_tex32(uint32_t off) { uint32_t v; memcpy(&v, g_vram + v64(off & ~3u), 4); return v; }
