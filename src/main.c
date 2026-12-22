#include <math.h>
/* main.c - Seaman (Dreamcast) native PC port: loads the game program into RAM and runs the recompiled
 * code from the SDK start-up routine. SDK and BIOS services are native replacements (hle_*.c, bios.c). */
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <unistd.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "hle.h"

typedef struct {
    uint32_t (*read)(sh4_t* c, uint32_t a, int size);
    void (*write)(sh4_t* c, uint32_t a, uint32_t v, int size);
    void (*missing)(sh4_t* c, uint32_t addr);
    void (*trapa)(sh4_t* c, int imm, uint32_t next_pc);
    void (*sleep)(sh4_t* c);
} sh4_hooks_t;
extern sh4_hooks_t sh4_hooks;
void sh4_reset(sh4_t* c);
void f_8C1EF400(sh4_t* c);                 /* SDK start-up: INITSCT, main, exit */

FILE* g_log;
char g_disc_dir[512], g_gdi_path[512], g_save_dir[512];
volatile int g_quit;

void logf_(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log ? g_log : stderr, fmt, ap);
    va_end(ap);
    fflush(g_log ? g_log : stderr);
}

/* anything outside main RAM that the replacements did not cover: report where it came from */
static unsigned io_reports, io_limit = 60;
static void io_report(sh4_t* c, const char* what, uint32_t a, uint32_t v, int size) {
    if (io_reports++ < io_limit) {
        LOG("[io] %s%d %08X = %08X  pr %08X\n", what, size * 8, a, v, c->pr);
        sh4_backtrace(g_log);
    }
    if (io_reports == 4000) { LOG("[io] too many unhandled accesses, stopping\n"); exit(6); }
}
void vram_write(uint32_t addr, uint32_t v, int size);
uint32_t vram_read(uint32_t addr, int size);
void ta_input(const uint8_t* data, uint32_t size);
#define VRAM_HIT(a) (((a) & 0x1E000000u) == 0x04000000u)
extern uint8_t g_snd_ram[2u << 20];
#define SNDRAM_HIT(a) (((a) & 0x1FE00000u) == 0x00800000u)
uint32_t pvr_reg_read(uint32_t off);
void pvr_reg_write(uint32_t off, uint32_t v);
#define PVR_REG_HIT(a) (((a) & 0x1FFFE000u) == 0x005F8000u)
static uint32_t io_read(sh4_t* c, uint32_t a, int size) {
    if (PVR_REG_HIT(a)) return pvr_reg_read(a & 0x1FFC);
    if (SNDRAM_HIT(a)) { uint32_t v = 0; memcpy(&v, g_snd_ram + (a & 0x1FFFFF), size); return v; }
    if (VRAM_HIT(a)) return vram_read(a, size);
    io_report(c, "R", a, 0, size);
    return 0;
}
static void io_write(sh4_t* c, uint32_t a, uint32_t v, int size) {
    if (PVR_REG_HIT(a)) { pvr_reg_write(a & 0x1FFC, v); return; }
    if (VRAM_HIT(a)) { vram_write(a, v, size); return; }
    if ((a & 0x1F800000u) == 0x10000000u) { ta_input((const uint8_t*)&v, (uint32_t)size); return; }   /* TA polygon path */
    if ((a & 0x1E000000u) == 0x12000000u || (a & 0x1F000000u) == 0x11000000u) { vram_write(0x04000000u | (a & 0x7FFFFF), v, size); return; }
    if (SNDRAM_HIT(a)) { extern uint8_t g_snd_fresh[2u << 20]; memcpy(g_snd_ram + (a & 0x1FFFFF), &v, size); void snd_mark_ext(uint32_t, int); snd_mark_ext(a, size); return; }
    io_report(c, "W", a, v, size);
}
static void missing(sh4_t* c, uint32_t a) {
    LOG("[sh4] MISSING code %08X  pr %08X\n", a, c->pr);
    sh4_backtrace(g_log);
    exit(3);
}

extern sh4_t* sh4_cur;
/* watchdog: when no frame finishes for 5 s, log where the game is and stop (test runs) */
extern unsigned long g_frames;
static int watchdog(void* unused) {
    unsigned long last = (unsigned long)-1; int still = 0;
    for (;;) {
        SDL_Delay(1000);
        if (g_frames == last) {
            if (++still == 5) {
                LOG("[watchdog] no frame for 5 s (frame %lu), pr %08X\n", g_frames, sh4_cur ? sh4_cur->pr : 0);
                sh4_backtrace(g_log);
                if (sh4_cur) {
                    for (int i = 0; i < 16; i++) LOG("  r%-2d %08X%s", i, sh4_cur->r[i], (i & 3) == 3 ? "\n" : "");
                    if (getenv("SEAMAN_WD_LIST")) {          /* follow a list: SEAMAN_WD_LIST=reg,offset */
                        int reg = atoi(getenv("SEAMAN_WD_LIST")); const char* comma = strchr(getenv("SEAMAN_WD_LIST"), ',');
                        uint32_t off = comma ? (uint32_t)strtoul(comma + 1, 0, 0) : 4, p = sh4_cur->r[reg];
                        for (int i = 0; i < 12 && SH4_RAM_HIT(p); i++) {
                            LOG("  node %08X:", p);
                            for (int k = 0; k < 8; k++) LOG(" %08X", RD32(p + k * 4));
                            LOG("\n");
                            p = RD32(p + off);
                        }
                    }
                }
                fflush(g_log);
                _exit(7);
            }
        } else { still = 0; last = g_frames; }
    }
    return 0;
}

static int load_file(const char* path, uint32_t addr) {
    FILE* f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(sh4_ram + (addr & 0xFFFFFF), 1, (16u << 20) - (addr & 0xFFFFFF), f);
    fclose(f);
    return (int)n;
}

int disc_import(const char* image, const char* root);          /* import.c */
int disc_ask_and_import(const char* root);
static int file_there(const char* p) { FILE* f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }
/* a complete game folder: the boot program (written last by the import) and a disc to read from */
static int have_game(const char* root) {
    char p[700];
    snprintf(p, sizeof p, "%s/disc/1ST_READ.BIN", root); if (!file_there(p)) return 0;
    snprintf(p, sizeof p, "%s/disc/seaman.gdi", root); if (file_there(p)) return 1;
    snprintf(p, sizeof p, "%s/original/Seaman (USA)/Seaman (USA).gdi", root); return file_there(p);
}

int main(int argc, char** argv) {
    /* the game folder (holding disc\ and save\): the exe's own folder, else the one above it when the
     * disc files are there; "Seaman.exe FOLDER" names another one.
     * "Seaman.exe --import FILE [FOLDER]" builds the disc folder from a disc image and ends (setup uses it) */
    static char base[512], rootbuf[520];
    { const char* b = SDL_GetBasePath(); snprintf(base, sizeof base, "%s", b ? b : "./"); }     /* ends with a slash */
    const char* import_file = argc > 2 && !strcmp(argv[1], "--import") ? argv[2] : NULL;
    const char* given = import_file ? (argc > 3 ? argv[3] : NULL) : argc > 1 ? argv[1] : NULL;
    const char* root = given;
    int installed = 0;                       /* the game folder is the exe's folder */
    if (!root) {
        snprintf(rootbuf, sizeof rootbuf, "%s..", base);
        if (import_file || !have_game(rootbuf)) { snprintf(rootbuf, sizeof rootbuf, "%s.", base); installed = 1; }
        else { char here[520]; snprintf(here, sizeof here, "%s.", base); if (have_game(here)) { strcpy(rootbuf, here); installed = 1; } }
        root = rootbuf;
    }
    int hidden = getenv("SEAMAN_HIDDEN") && atoi(getenv("SEAMAN_HIDDEN"));
    const char* lp = getenv("SEAMAN_LOG");
    char logname[600]; snprintf(logname, sizeof logname, "%s%s", installed ? base : "", "seaman.log");
    g_log = fopen(lp ? lp : logname, "w");
    if (import_file) return disc_import(import_file, root);
    if (!have_game(root)) {
        LOG("no game files in %s/disc\n", root);
        if (hidden || !disc_ask_and_import(root)) return 2;
    }
    snprintf(g_disc_dir, sizeof g_disc_dir, "%s/disc", root);
    snprintf(g_gdi_path, sizeof g_gdi_path, "%s/disc/seaman.gdi", root);
    if (!file_there(g_gdi_path)) snprintf(g_gdi_path, sizeof g_gdi_path, "%s/original/Seaman (USA)/Seaman (USA).gdi", root);
    snprintf(g_save_dir, sizeof g_save_dir, "%s/save", root);
    if (getenv("SEAMAN_SAVE")) snprintf(g_save_dir, sizeof g_save_dir, "%s", getenv("SEAMAN_SAVE"));   /* test runs: another card folder */
    else { void habitats_init(const char*); habitats_init(root); }          /* save\habitats\NN (Save files menu) */
    if (getenv("SEAMAN_IO_LIMIT")) io_limit = (unsigned)atoi(getenv("SEAMAN_IO_LIMIT"));

    sh4_ram = calloc(1, 16u << 20);
    char path[600];
    snprintf(path, sizeof path, "%s/1ST_READ.BIN", g_disc_dir);
    int n = load_file(path, 0x8C010000u);
    if (n <= 0) { LOG("cannot read %s\n", path); return 2; }
    snprintf(path, sizeof path, "%s/IP.BIN", g_disc_dir);
    load_file(path, 0x8C008000u);            /* the boot ROM leaves IP.BIN at 0x8C008000 */
    LOG("1ST_READ.BIN: %d bytes\n", n);

    { extern uint64_t (*sh4_time_ns)(void); uint64_t game_time_ns(void); sh4_time_ns = game_time_ns; }
    sh4_hooks.read = io_read;
    sh4_hooks.write = io_write;
    sh4_hooks.missing = missing;
    video_init();
    gd_init();
    bios_install();
    irq_init();

    if (getenv("SEAMAN_WATCHDOG")) SDL_CreateThread(watchdog, "watchdog", NULL);
    static sh4_t cpu;
    sh4_reset(&cpu);
    cpu.r[15] = 0x8C00F400u;                 /* stack the boot ROM hands over (start-up fills 8C00C000..) */
    cpu.vbr = 0x8C00F400u;
    cpu.pr = 0;
#ifdef SH4_WATCH
    { extern uint32_t sh4_watch_val, sh4_watch_adr; const char* w = getenv("SEAMAN_WATCH_ADR"); if (w) sh4_watch_adr = (uint32_t)strtoul(w, 0, 16) & 0x1FFFFFFCu; }
    {   /* SEAMAN_WATCH_RANGE=lo,hi,stride,off1,off2,... (hex): writes to those fields of every record */
        extern uint32_t sh4_watch_lo, sh4_watch_hi, sh4_watch_stride, sh4_watch_offs[8]; extern int sh4_watch_noffs, sh4_watch_max;
        const char* r = getenv("SEAMAN_WATCH_RANGE");
        if (r) { char* e; sh4_watch_lo = strtoul(r, &e, 16) & 0x1FFFFFFCu; sh4_watch_hi = strtoul(e + 1, &e, 16) & 0x1FFFFFFCu; sh4_watch_stride = strtoul(e + 1, &e, 16);
                 while (*e == ',' && sh4_watch_noffs < 8) sh4_watch_offs[sh4_watch_noffs++] = strtoul(e + 1, &e, 16); }
        if (getenv("SEAMAN_WATCH_MAX")) sh4_watch_max = atoi(getenv("SEAMAN_WATCH_MAX"));
    }
#endif
    f_8C1EF400(&cpu);
    LOG("game returned from main\n");
    SDL_Quit();
    return 0;
}
