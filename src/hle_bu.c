/* hle_bu.c - native replacement of the Shinobi memory card library (bu*): every card is a folder
 * save/vmu/<A1..D2>/ holding the card's files as plain files (+ a .meta sidecar with type, copy flag,
 * header offset and time stamp). A standard Visual Memory: 200 user blocks of 512 bytes.
 * Operations of "type B" (load/save/delete...) finish at once; their completion callback is delivered
 * at the next interrupt point, like the library's own server would. */
#include <sys/stat.h>
#include <dirent.h>
#include <direct.h>
#include <time.h>
#include "hle.h"

#define BUD_ERR_OK              0x00000000u
#define BUD_ERR_BUSY            0xffffffffu
#define BUD_ERR_INVALID_PARAM   0xffffff00u
#define BUD_ERR_NO_DISK         0xffffff01u
#define BUD_ERR_DISK_FULL       0xffffff04u
#define BUD_ERR_FILE_NOT_FOUND  0xffffff05u
#define BUD_ERR_EXECFILE_EXIST  0xffffff09u
#define BUD_ERR_CANNOT_CREATE   0xffffff08u
#define BUD_OP_FORMATDISK       0x03
#define BUD_OP_DELETEFILE       0x07
#define BUD_OP_DEFRAGDISK       0x09
#define BUD_OP_LOADFILE         0x0b
#define BUD_OP_SAVEFILE         0x0c
#define BUD_OP_SAVEEXECFILE     0x0d
#define BUD_OP_LOADFILEEX       0x0e
#define BUD_OP_REWRITEEXECFILE  0x14
#define USER_BLOCKS 200
#define BLOCK 512

static const char* drive_name[8] = { "A1", "A2", "B1", "B2", "C1", "C2", "D1", "D2" };
static uint32_t cb_complete, cb_progress, cb_param, cb_init;
static uint32_t last_err[8];
static int pending_drive = -1, pending_op, init_pending;
static uint32_t pending_status;
int g_bu_pending;

static int card_present(int d) {
    if (d < 0 || d > 7) return 0;
    char p[600]; snprintf(p, sizeof p, "%s/vmu/%s", g_save_dir, drive_name[d]);
    struct stat st;
    return stat(p, &st) == 0;
}
static void card_dir(int d, char* out, size_t n) { snprintf(out, n, "%s/vmu/%s", g_save_dir, drive_name[d]); }
static void file_path(int d, const char* name, char* out, size_t n, const char* ext) {
    char dir[560]; card_dir(d, dir, sizeof dir);
    snprintf(out, n, "%s/%s%s", dir, name, ext);
}
static void guest_name(uint32_t a, char* out) {
    int i = 0;
    for (; i < 12; i++) { char ch = (char)RD8(a + i); if (!ch) break; out[i] = (ch == '/' || ch == '\\' || ch == ':') ? '_' : ch; }
    out[i] = 0;
}

typedef struct { int type, copyflag, hdrofs; uint8_t t[8]; } meta_t;
static void meta_read(int d, const char* name, meta_t* m) {
    char p[600]; file_path(d, name, p, sizeof p, ".meta");
    memset(m, 0, sizeof *m);
    FILE* f = fopen(p, "r");
    if (!f) return;
    unsigned y = 0, mo = 0, da = 0, h = 0, mi = 0, s = 0, w = 0;
    if (fscanf(f, "%d %d %d %u %u %u %u %u %u %u", &m->type, &m->copyflag, &m->hdrofs, &y, &mo, &da, &h, &mi, &s, &w) >= 3) {
        m->t[0] = y & 0xFF; m->t[1] = y >> 8; m->t[2] = mo; m->t[3] = da; m->t[4] = h; m->t[5] = mi; m->t[6] = s; m->t[7] = w;
    }
    fclose(f);
}
static void meta_write(int d, const char* name, const meta_t* m) {
    char p[600]; file_path(d, name, p, sizeof p, ".meta");
    FILE* f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "%d %d %d %u %u %u %u %u %u %u\n", m->type, m->copyflag, m->hdrofs, m->t[0] | (m->t[1] << 8),
            m->t[2], m->t[3], m->t[4], m->t[5], m->t[6], m->t[7]);
    fclose(f);
}
static void now_time(uint8_t* t) {
    time_t tt = time(NULL); struct tm lt; localtime_s(&lt, &tt);
    unsigned y = lt.tm_year + 1900;
    t[0] = y & 0xFF; t[1] = y >> 8; t[2] = lt.tm_mon + 1; t[3] = lt.tm_mday; t[4] = lt.tm_hour; t[5] = lt.tm_min; t[6] = lt.tm_sec; t[7] = lt.tm_wday;
}
static long file_size(int d, const char* name) {
    char p[600]; file_path(d, name, p, sizeof p, "");
    struct stat st;
    return stat(p, &st) == 0 ? (long)st.st_size : -1;
}
static int is_data_file(const char* n) {
    size_t l = strlen(n);
    return n[0] != '.' && !(l > 5 && !strcmp(n + l - 5, ".meta"));
}
/* blocks used on the card, the executable file's name (if any) */
static int used_blocks(int d, char* exec_name) {
    char dir[560]; card_dir(d, dir, sizeof dir);
    DIR* dp = opendir(dir);
    int used = 0;
    if (exec_name) exec_name[0] = 0;
    if (!dp) return 0;
    struct dirent* e;
    while ((e = readdir(dp))) {
        if (!is_data_file(e->d_name)) continue;
        long sz = file_size(d, e->d_name);
        if (sz < 0) continue;
        used += (int)((sz + BLOCK - 1) / BLOCK);
        meta_t m; meta_read(d, e->d_name, &m);
        if (m.type == 1 && exec_name) strcpy(exec_name, e->d_name);
    }
    closedir(dp);
    return used;
}

static void complete(int d, int op, uint32_t status) {
    last_err[d & 7] = status;
    pending_drive = d; pending_op = op; pending_status = status;
    g_bu_pending = 1; sh4_irq_pending = 1;
}
/* from the interrupt service */
void bu_deliver(sh4_t* c) {
    g_bu_pending = 0;
    if (init_pending) { init_pending = 0; if (cb_init) call_guest(c, cb_init, 0, 0); }
    if (pending_drive >= 0) {
        int d = pending_drive; pending_drive = -1;
        if (cb_complete) {
            sh4_t save = *c;
            c->r[4] = d; c->r[5] = pending_op; c->r[6] = pending_status; c->r[7] = cb_param;
            c->r[15] -= 64; c->pr = 0;
            sh4_dispatch(c, cb_complete);
            *c = save;
        }
    }
}

void rt_buInit(sh4_t* c) {
    LOG("[bu] buInit(capacity %u, drives %02X, callback %08X)\n", ARG(0), ARG(1), ARG(3));
    char p[600]; snprintf(p, sizeof p, "%s", g_save_dir); _mkdir(p);
    snprintf(p, sizeof p, "%s/vmu", g_save_dir); _mkdir(p);
    snprintf(p, sizeof p, "%s/vmu/A1", g_save_dir); _mkdir(p);     /* one card in port A, socket 1 */
    cb_init = ARG(3);
    if (cb_init) { init_pending = 1; g_bu_pending = 1; sh4_irq_pending = 1; }
    RET(BUD_ERR_OK);
}
void rt_buExit(sh4_t* c) { RET(BUD_ERR_OK); }
void rt_buNop(sh4_t* c) { RET(BUD_ERR_OK); }
void rt_buSetCompleteCallback(sh4_t* c) { cb_complete = ARG(0); }
void rt_buSetProgressCallback(sh4_t* c) { cb_progress = ARG(0); }
void rt_buSetCallbackParam(sh4_t* c) { cb_param = ARG(0); }
void rt_buIsReady(sh4_t* c) { RET(card_present(ARG(0)) ? 1 : 0); }
void rt_buIsFormat(sh4_t* c) { RET(card_present(ARG(0)) ? BUD_ERR_OK : BUD_ERR_NO_DISK); }
void rt_buStat(sh4_t* c) { RET((g_bu_pending && pending_drive == (int)ARG(0)) ? BUD_ERR_BUSY : 0); }
void rt_buGetLastError(sh4_t* c) { RET(last_err[ARG(0) & 7]); }
void rt_buGetDiskFree(sh4_t* c) {
    int d = ARG(0);
    if (!card_present(d)) { RET(BUD_ERR_NO_DISK); return; }
    RET(USER_BLOCKS - used_blocks(d, NULL));
}
void rt_buGetDiskInfo(sh4_t* c) {
    int d = ARG(0); uint32_t info = ARG(1);
    if (!card_present(d)) { RET(BUD_ERR_NO_DISK); return; }
    char ex[64]; int used = used_blocks(d, ex), fr = USER_BLOCKS - used;
    for (int i = 0; i < 32; i++) WR8(info + i, 0);
    WR16(info + 32, 256); WR16(info + 34, USER_BLOCKS); WR16(info + 36, fr); WR16(info + 38, fr);
    WR16(info + 40, USER_BLOCKS); WR16(info + 42, ex[0] ? 0 : fr); WR16(info + 44, BLOCK); WR16(info + 46, 0);
    uint8_t t[8]; now_time(t);
    for (int i = 0; i < 8; i++) WR8(info + 48 + i, t[i]);
    RET(BUD_ERR_OK);
}
void rt_buIsExistFile(sh4_t* c) {
    char n[16]; guest_name(ARG(1), n);
    if (!card_present(ARG(0))) { RET(BUD_ERR_NO_DISK); return; }
    RET(file_size(ARG(0), n) >= 0 ? BUD_ERR_OK : BUD_ERR_FILE_NOT_FOUND);
}
void rt_buGetFileSize(sh4_t* c) {
    char n[16]; guest_name(ARG(1), n);
    if (!card_present(ARG(0))) { RET(BUD_ERR_NO_DISK); return; }
    long sz = file_size(ARG(0), n);
    RET(sz < 0 ? BUD_ERR_FILE_NOT_FOUND : (uint32_t)((sz + BLOCK - 1) / BLOCK));
}
static void fill_info(int d, const char* n, uint32_t fi) {
    long sz = file_size(d, n); meta_t m; meta_read(d, n, &m);
    WR32(fi, (uint32_t)sz); WR16(fi + 4, (uint32_t)((sz + BLOCK - 1) / BLOCK));
    WR8(fi + 6, m.type); WR8(fi + 7, m.copyflag); WR16(fi + 8, m.hdrofs);
    for (int i = 0; i < 8; i++) WR8(fi + 10 + i, m.t[i]);
}
void rt_buGetFileInfo(sh4_t* c) {
    char n[16]; guest_name(ARG(1), n);
    if (!card_present(ARG(0))) { RET(BUD_ERR_NO_DISK); return; }
    if (file_size(ARG(0), n) < 0) { RET(BUD_ERR_FILE_NOT_FOUND); return; }
    fill_info(ARG(0), n, ARG(2));
    RET(BUD_ERR_OK);
}
void rt_buFindExecFile(sh4_t* c) {
    int d = ARG(0);
    if (!card_present(d)) { RET(BUD_ERR_NO_DISK); return; }
    char ex[64]; used_blocks(d, ex);
    if (!ex[0]) { RET(BUD_ERR_FILE_NOT_FOUND); return; }
    for (int i = 0; i <= (int)strlen(ex) && i < 13; i++) WR8(ARG(1) + i, (uint8_t)ex[i]);
    RET(BUD_ERR_OK);
}
/* listing: buFindFirstFile(Ex) / buFindNextFile(Ex) */
static char list_names[200][16]; static int list_n, list_i;
static void list_files(int d) {
    char dir[560]; card_dir(d, dir, sizeof dir);
    list_n = list_i = 0;
    DIR* dp = opendir(dir);
    if (!dp) return;
    struct dirent* e;
    while ((e = readdir(dp)) && list_n < 200) if (is_data_file(e->d_name)) { strncpy(list_names[list_n], e->d_name, 15); list_n++; }
    closedir(dp);
}
static void find_next(sh4_t* c, int ex) {
    int d = ARG(0);
    if (list_i >= list_n) { RET(BUD_ERR_FILE_NOT_FOUND); return; }
    const char* n = list_names[list_i++];
    for (int i = 0; i <= (int)strlen(n); i++) WR8(ARG(1) + i, (uint8_t)n[i]);
    if (ex) fill_info(d, n, ARG(2));
    RET(BUD_ERR_OK);
}
void rt_buFindFirstFile(sh4_t* c) { if (!card_present(ARG(0))) { RET(BUD_ERR_NO_DISK); return; } list_files(ARG(0)); find_next(c, 0); }
void rt_buFindNextFile(sh4_t* c) { find_next(c, 0); }
void rt_buFindFirstFileEx(sh4_t* c) { if (!card_present(ARG(0))) { RET(BUD_ERR_NO_DISK); return; } list_files(ARG(0)); find_next(c, 1); }
void rt_buFindNextFileEx(sh4_t* c) { find_next(c, 1); }

/* type B operations */
static uint32_t do_load(int d, const char* n, uint32_t buf, uint32_t start, uint32_t nblock) {
    char p[600]; file_path(d, n, p, sizeof p, "");
    FILE* f = fopen(p, "rb");
    if (!f) return BUD_ERR_FILE_NOT_FOUND;
    fseek(f, (long)start * BLOCK, SEEK_SET);
    uint8_t blk[BLOCK];
    for (uint32_t b = 0; b < nblock; b++) {
        size_t got = fread(blk, 1, BLOCK, f);
        if (got < BLOCK) memset(blk + got, 0, BLOCK - got);
        for (int i = 0; i < BLOCK; i++) WR8(buf + b * BLOCK + i, blk[i]);
        if (got < BLOCK) break;
    }
    fclose(f);
    return BUD_ERR_OK;
}
static uint32_t do_save(int d, const char* n, uint32_t buf, uint32_t start, uint32_t nblock, int exec, uint32_t timep, uint32_t flag, int rewrite) {
    char ex[64]; int used = used_blocks(d, ex);
    long old = file_size(d, n);
    int old_blocks = old < 0 ? 0 : (int)((old + BLOCK - 1) / BLOCK);
    if (exec && ex[0] && strcmp(ex, n)) return BUD_ERR_EXECFILE_EXIST;
    if (!rewrite && used - old_blocks + (int)nblock > USER_BLOCKS) return BUD_ERR_DISK_FULL;
    char p[600]; file_path(d, n, p, sizeof p, "");
    FILE* f = fopen(p, rewrite ? "r+b" : "wb");
    if (!f) return rewrite ? BUD_ERR_FILE_NOT_FOUND : BUD_ERR_CANNOT_CREATE;
    if (rewrite) fseek(f, (long)start * BLOCK, SEEK_SET);
    uint8_t blk[BLOCK];
    for (uint32_t b = 0; b < nblock; b++) {
        for (int i = 0; i < BLOCK; i++) blk[i] = (uint8_t)RD8(buf + b * BLOCK + i);
        fwrite(blk, 1, BLOCK, f);
    }
    fclose(f);
    if (!rewrite) {
        meta_t m; memset(&m, 0, sizeof m);
        m.type = exec; m.copyflag = flag & 0xFF; m.hdrofs = exec ? 1 : 0;
        if (timep && SH4_RAM_HIT(timep)) for (int i = 0; i < 8; i++) m.t[i] = (uint8_t)RD8(timep + i);
        else now_time(m.t);
        meta_write(d, n, &m);
    }
    LOG("[bu] %s %s on %s: %u blocks\n", rewrite ? "rewrote" : "saved", n, drive_name[d], nblock);
    return BUD_ERR_OK;
}
void rt_buLoadFile(sh4_t* c) {
    char n[16]; guest_name(ARG(1), n); int d = ARG(0);
    LOG("[bu] load %s from %s (%u blocks)\n", n, drive_name[d & 7], ARG(3));
    complete(d, BUD_OP_LOADFILE, card_present(d) ? do_load(d, n, ARG(2), 0, ARG(3)) : BUD_ERR_NO_DISK);
    RET(BUD_ERR_OK);
}
void rt_buLoadFileEx(sh4_t* c) {
    char n[16]; guest_name(ARG(1), n); int d = ARG(0);
    complete(d, BUD_OP_LOADFILEEX, card_present(d) ? do_load(d, n, ARG(2), ARG(3), STKARG(0)) : BUD_ERR_NO_DISK);
    RET(BUD_ERR_OK);
}
void rt_buSaveFile(sh4_t* c) {
    char n[16]; guest_name(ARG(1), n); int d = ARG(0);
    complete(d, BUD_OP_SAVEFILE, card_present(d) ? do_save(d, n, ARG(2), 0, ARG(3), 0, STKARG(0), STKARG(1), 0) : BUD_ERR_NO_DISK);
    RET(BUD_ERR_OK);
}
void rt_buSaveExecFile(sh4_t* c) {
    char n[16]; guest_name(ARG(1), n); int d = ARG(0);
    complete(d, BUD_OP_SAVEEXECFILE, card_present(d) ? do_save(d, n, ARG(2), 0, ARG(3), 1, STKARG(0), STKARG(1), 0) : BUD_ERR_NO_DISK);
    RET(BUD_ERR_OK);
}
void rt_buRewriteExecFile(sh4_t* c) {
    char n[16]; guest_name(ARG(1), n); int d = ARG(0);
    complete(d, BUD_OP_REWRITEEXECFILE, card_present(d) ? do_save(d, n, ARG(2), ARG(3), STKARG(0), 1, 0, 0, 1) : BUD_ERR_NO_DISK);
    RET(BUD_ERR_OK);
}
void rt_buDeleteFile(sh4_t* c) {
    char n[16]; guest_name(ARG(1), n); int d = ARG(0);
    char p[600]; file_path(d, n, p, sizeof p, "");
    uint32_t st = remove(p) == 0 ? BUD_ERR_OK : BUD_ERR_FILE_NOT_FOUND;
    file_path(d, n, p, sizeof p, ".meta"); remove(p);
    LOG("[bu] delete %s on %s\n", n, drive_name[d & 7]);
    complete(d, BUD_OP_DELETEFILE, st);
    RET(BUD_ERR_OK);
}
void rt_buDefragDisk(sh4_t* c) { complete(ARG(0), BUD_OP_DEFRAGDISK, BUD_ERR_OK); RET(BUD_ERR_OK); }
void rt_buFormatDisk(sh4_t* c) { complete(ARG(0), BUD_OP_FORMATDISK, BUD_ERR_OK); RET(BUD_ERR_OK); }
