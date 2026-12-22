/* bios.c - native replacements of the Dreamcast boot ROM's system calls. The SDK reaches them through
 * the vectors at 0x8C0000B0 (sysinfo), B4 (font), B8 (flash ROM), BC (GD-ROM / misc), E0 (system).
 * Each vector points at an address that the recompiled code's dispatcher maps to a function here. */
#include <stdlib.h>
#include <SDL3/SDL.h>
#include "hle.h"

void gd_toc(uint32_t session, uint32_t* toc);

enum { V_SYSINFO = 0x8C001000u, V_FONT = 0x8C001004u, V_FLASH = 0x8C001008u, V_GD = 0x8C00100Cu, V_SYSTEM = 0x8C001010u };

void bios_install(void) {
    WR32(0x8C0000B0u, V_SYSINFO);
    WR32(0x8C0000B4u, V_FONT);
    WR32(0x8C0000B8u, V_FLASH);
    WR32(0x8C0000BCu, V_GD);
    WR32(0x8C0000E0u, V_SYSTEM);
}

/* ---- sysinfo: r7 = 0 init, 2 icon, 3 id */
void rt_bios_sysinfo(sh4_t* c) {
    LOG("[bios] sysinfo r7=%u r4=%08X\n", c->r[7], c->r[4]);
    switch (c->r[7]) {
    case 0: RET(0); break;
    case 3: RET(0x8C000068u); WR32(0x8C000068u, 0x12345678u); WR32(0x8C00006Cu, 0x9ABCDEF0u); break;  /* unit id */
    default: RET(-1); break;
    }
}

/* ---- font ROM: not used by the game itself; give a zeroed area */
void rt_bios_font(sh4_t* c) {
    LOG("[bios] font r1=%u\n", c->r[1]);
    RET(c->r[1] == 0 ? 0x8C00A000u : 0);
}

/* ---- flash ROM: r7 = 0 info(part, out[2]), 1 read(offset, buf, size), 2 write, 3 delete.
 * The console's settings partition: language, sound mode, etc. We keep a small file. */
static uint8_t flash[0x20000];
static int flash_loaded;
static void flash_load(void) {
    if (flash_loaded) return;
    flash_loaded = 1;
    memset(flash, 0xFF, sizeof flash);
    char p[600]; snprintf(p, sizeof p, "%s/flash.bin", g_save_dir);
    FILE* f = fopen(p, "rb");
    if (f) { fread(flash, 1, sizeof flash, f); fclose(f); }
}
void rt_bios_flash(sh4_t* c) {
    static const uint32_t part_off[5] = { 0x1A000, 0x18000, 0x1C000, 0x10000, 0x00000 };
    static const uint32_t part_len[5] = { 0x02000, 0x02000, 0x04000, 0x08000, 0x10000 };
    flash_load();
    uint32_t fn = c->r[7];
    if (fn == 0) {          /* FLASHROM_INFO(part, int out[2]) */
        uint32_t part = c->r[4];
        LOG("[bios] flash info part %u\n", part);
        if (part > 4) { RET(-1); return; }
        WR32(c->r[5], part_off[part]); WR32(c->r[5] + 4, part_len[part]); RET(0);
    } else if (fn == 1) {   /* FLASHROM_READ(offset, buf, size) */
        uint32_t off = c->r[4], buf = c->r[5], size = c->r[6];
        LOG("[bios] flash read %05X %u -> %08X\n", off, size, buf);
        for (uint32_t i = 0; i < size; i++) WR8(buf + i, off + i < sizeof flash ? flash[off + i] : 0xFF);
        RET(size);
    } else {
        LOG("[bios] flash fn %u (ignored)\n", fn);
        RET(0);
    }
}

/* ---- GD-ROM: r6 = 0 -> GD functions in r7; r6 = -1 -> misc (r7 = 0 init, 1 setvector). */
typedef struct { uint32_t cmd, params[4], state, status[4]; } gdreq_t;
static gdreq_t req[16];
static uint32_t next_req = 1;

static uint32_t gd_exec(uint32_t cmd, uint32_t pp, uint32_t* status) {
    uint32_t p0 = pp ? RD32(pp) : 0, p1 = pp ? RD32(pp + 4) : 0, p2 = pp ? RD32(pp + 8) : 0;
    status[0] = status[1] = status[2] = status[3] = 0;
    switch (cmd) {
    case 16: case 17: {     /* PIOREAD / DMAREAD: fad, count, buffer */
        uint32_t fad = p0, count = p1, buf = p2;
        static uint8_t* tmp; static uint32_t cap;
        if (count > cap) { cap = count; tmp = realloc(tmp, (size_t)cap * 2048); }
        if (gd_read_sectors(fad, count, tmp, 0) < 0) {
            LOG("[bios] gd read FAD %u x%u failed\n", fad, count);
            status[0] = 1; return 3;
        }
        if (SH4_RAM_HIT(buf) && SH4_RAM_HIT(buf + count * 2048 - 1))
            memcpy(sh4_ram + (buf & 0xFFFFFF), tmp, (size_t)count * 2048);
        else for (uint32_t i = 0; i < count * 2048; i++) WR8(buf + i, tmp[i]);
        status[2] = count * 2048;
        return 2;
    }
    case 19: {              /* GETTOC2: session, buffer */
        uint32_t toc[102];
        gd_toc(p0, toc);
        for (int i = 0; i < 102; i++) WR32(p1 + i * 4, toc[i]);
        return 2;
    }
    case 24: return 2;      /* INIT */
    case 40: {              /* GET_VERS: buffer */
        const char* v = "GDC Version 1.10 1999-03-31";
        for (int i = 0; v[i]; i++) WR8(p0 + i, (uint8_t)v[i]);
        WR8(p0 + (uint32_t)strlen(v), 0);
        return 2;
    }
    case 35: {              /* GETSES: session, buffer */
        return 2;
    }
    default:
        LOG("[bios] gd command %u not done (params %08X %08X %08X)\n", cmd, p0, p1, p2);
        return 2;
    }
}

void rt_bios_gd(sh4_t* c) {
    uint32_t fn = c->r[7];
    if (c->r[6] == 0xFFFFFFFFu) {           /* misc */
        LOG("[bios] gd misc %u\n", fn);
        RET(0);
        return;
    }
    if (fn != 1 && fn != 2 && fn != 4) LOG("[bios] gd fn %u (%08X %08X)\n", fn, c->r[4], c->r[5]);
    switch (fn) {
    case 0: {               /* SEND_COMMAND(cmd, params) -> request id */
        gdreq_t* r = &req[next_req & 15];
        r->cmd = c->r[4];
        r->state = gd_exec(c->r[4], c->r[5], r->status);
        LOG("[bios] gd cmd %u params %08X -> req %u state %u\n", c->r[4], c->r[5], next_req, r->state);
        RET(next_req++);
        break;
    }
    case 1: {               /* CHECK_COMMAND(req, status[4]) -> 0 none, 1 busy, 2 done, 3 error */
        gdreq_t* r = &req[c->r[4] & 15];
        for (int i = 0; i < 4; i++) WR32(c->r[5] + i * 4, r->status[i]);
        RET(r->state);
        break;
    }
    case 2: RET(0); break;  /* MAINLOOP */
    case 3: RET(0); break;  /* INIT */
    case 4:                 /* CHECK_DRIVE(status[2]): standby, GD-ROM */
        WR32(c->r[4], 2); WR32(c->r[4] + 4, 0x80); RET(0); break;
    case 8: RET(0); break;  /* ABORT_COMMAND */
    case 9: RET(0); break;  /* RESET */
    case 10: RET(0); break; /* SECTOR_MODE */
    default:
        LOG("[bios] gd fn %u\n", fn);
        RET(0);
        break;
    }
}

/* ---- system: exit to the console menu etc. */
void rt_bios_system(sh4_t* c) {
    LOG("[bios] system r4=%u r7=%u -> exit\n", c->r[4], c->r[7]);
    SDL_Quit();
    exit(0);
}
