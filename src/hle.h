/* hle.h - shared helpers for Seaman's native replacements of SDK / BIOS functions.
 * A replacement is a C function void rt_name(sh4_t* c): arguments in r4..r7 (then the stack at r15),
 * float arguments in fr4.., result in r0 (or fr0). It returns like the SH-4 function would (rts). */
#pragma once
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "sh4rt.h"

#define ARG(n)   (c->r[4 + (n)])
#define STKARG(n) RD32(c->r[15] + 4 * (n))          /* 5th argument = STKARG(0) */
#define RET(v)   (c->r[0] = (uint32_t)(v))

static inline void* host_ptr(uint32_t a) { return sh4_ram + (a & 0xFFFFFF); }
static inline int is_ram(uint32_t a) { return SH4_RAM_HIT(a); }
static inline void read_cstr(uint32_t a, char* out, size_t n) {
    size_t i = 0;
    for (; i + 1 < n; i++) { char ch = (char)RD8(a + i); if (!ch) break; out[i] = ch; }
    out[i] = 0;
}

extern FILE* g_log;
void logf_(const char* fmt, ...);
#define LOG(...) logf_(__VA_ARGS__)

/* game paths */
extern char g_disc_dir[512];        /* extracted disc files (disc/) */
extern char g_gdi_path[512];        /* original .gdi */
extern char g_save_dir[512];

/* subsystems */
void bios_install(void);            /* BIOS syscall vectors at 0x8C0000B0.. */
void gd_init(void);                 /* opens the GDI tracks */
int  gd_read_sectors(uint32_t fad, uint32_t count, uint8_t* out, int raw2352);
void video_init(void);
void video_frame(void);             /* present + pump events + pace to 60 Hz */
extern volatile int g_quit;
void call_guest(sh4_t* c, uint32_t addr, uint32_t a0, uint32_t a1);
void pad_poll(void);
void vsync_callbacks(sh4_t* c);
/* guest-memory area for native-side structures (boot ROM work area, unused by the game) */
#define GUEST_PAD_BASE   0x8C002000u
void irq_init(void);
extern volatile unsigned long g_vblanks;
void video_present(void);
/* optional extras kept outside this folder can hook in here */
extern void (*g_frame_hook)(void);              /* once per frame */
extern int64_t (*g_clock_offset_hook)(void);    /* seconds added to the game's clock */
