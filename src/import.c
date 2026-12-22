/* import.c - builds the game folder from the player's own disc image (Seaman.exe --import FILE; also
 * asked for at the first start when there is no game folder yet).
 * Reads a GD-ROM image: .gdi, or .cue with one file per track. Checks that it is Seaman (USA) and writes
 *   disc\1ST_READ.BIN, disc\IP.BIN   the disc's program and boot sectors
 *   disc\seaman.gdi + trackNN.*      the disc itself (data tracks without their error-correction bytes)
 * 1ST_READ.BIN is written last: when it is there, the folder is complete. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#include <direct.h>
#include "hle.h"

enum { IMP_OK = 0, IMP_UNREADABLE = 2, IMP_WRONG_GAME = 3, IMP_WRITE = 4, IMP_TRACK_MISSING = 5, IMP_CANCELLED = 6 };

typedef struct { int num, type, ssize; uint32_t lba, count; char path[1100]; FILE* f; } itrack_t;
static itrack_t tr[99];
static int ntr;

#define BOOT_SIZE 2525088u                 /* 1ST_READ.BIN of MK-51048 V1.001, 9 June 2000 */
#define BOOT_CRC  0xDFD3F2D0u

static uint32_t crc32_of(const uint8_t* p, size_t n) {
    static uint32_t t[256];
    if (!t[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; }
    uint32_t c = 0xFFFFFFFFu;
    while (n--) c = t[(c ^ *p++) & 255] ^ (c >> 8);
    return ~c;
}

static void folder_of(const char* file, char* out, size_t n) {
    snprintf(out, n, "%s", file);
    char *a = strrchr(out, '/'), *b = strrchr(out, '\\'), *s = a > b ? a : b;
    if (s) s[1] = 0; else out[0] = 0;
}

/* opens a track file; its length gives the sector count */
static int open_track(itrack_t* t) {
    t->f = fopen(t->path, "rb");
    if (!t->f) { LOG("[import] missing track file %s\n", t->path); return 0; }
    _fseeki64(t->f, 0, SEEK_END);
    t->count = (uint32_t)(_ftelli64(t->f) / t->ssize);
    return 1;
}

static int quoted_or_word(const char* s, char* out, size_t n) {      /* "a name" or a_name */
    while (*s == ' ' || *s == '\t') s++;
    char end = ' ';
    if (*s == '"') { end = '"'; s++; }
    size_t i = 0;
    while (*s && *s != end && *s != '\r' && *s != '\n' && i + 1 < n) out[i++] = *s++;
    out[i] = 0;
    return i > 0;
}

static int read_gdi(FILE* g, const char* dir) {
    char line[1200], name[600];
    if (!fgets(line, sizeof line, g)) return IMP_UNREADABLE;
    while (ntr < 99 && fgets(line, sizeof line, g)) {
        itrack_t* t = &tr[ntr];
        int used = 0;
        if (sscanf(line, "%d %u %d %d %n", &t->num, &t->lba, &t->type, &t->ssize, &used) != 4) continue;
        if ((t->ssize != 2352 && t->ssize != 2048) || !quoted_or_word(line + used, name, sizeof name)) return IMP_UNREADABLE;
        snprintf(t->path, sizeof t->path, "%s%s", dir, name);
        if (!open_track(t)) return IMP_TRACK_MISSING;
        ntr++;
    }
    return ntr ? IMP_OK : IMP_UNREADABLE;
}

/* .cue: one FILE per track; the high-density area starts at sector 45000 */
static int read_cue(FILE* g, const char* dir) {
    char line[1200], name[600] = "", mode[32];
    uint32_t next = 0; int hd = 0;
    while (ntr < 99 && fgets(line, sizeof line, g)) {
        char* s = line; while (*s == ' ' || *s == '\t') s++;
        int num;
        if (!strncmp(s, "REM", 3) && strstr(s, "HIGH-DENSITY")) { hd = 1; next = 45000; }
        else if (!strncmp(s, "FILE", 4)) quoted_or_word(s + 4, name, sizeof name);
        else if (sscanf(s, "TRACK %d %31s", &num, mode) == 2) {
            itrack_t* t = &tr[ntr];
            if (!name[0]) return IMP_UNREADABLE;                /* several tracks in one file: not a GD-ROM image */
            t->num = num; t->type = strcmp(mode, "AUDIO") ? 4 : 0;
            t->ssize = strstr(mode, "2048") ? 2048 : 2352;
            if (num == 3 && !hd) next = 45000;
            t->lba = next;
            snprintf(t->path, sizeof t->path, "%s%s", dir, name);
            name[0] = 0;
            if (!open_track(t)) return IMP_TRACK_MISSING;
            next += t->count;
            ntr++;
        }
    }
    return ntr ? IMP_OK : IMP_UNREADABLE;
}

/* user data (2048 bytes) of one sector */
static int sector(uint32_t lba, uint8_t* out) {
    for (int i = 0; i < ntr; i++) {
        itrack_t* t = &tr[i];
        if (lba < t->lba || lba >= t->lba + t->count) continue;
        uint8_t b[2352];
        _fseeki64(t->f, (long long)(lba - t->lba) * t->ssize, SEEK_SET);
        if (fread(b, 1, t->ssize, t->f) != (size_t)t->ssize) return 0;
        memcpy(out, t->ssize == 2352 ? b + (b[15] == 2 ? 24 : 16) : b, 2048);
        return 1;
    }
    return 0;
}

/* the boot program from the disc's root folder (ISO 9660) */
static uint8_t* read_boot(uint32_t hd) {
    uint8_t s[2048];
    if (!sector(hd + 16, s) || memcmp(s + 1, "CD001", 5)) return NULL;
    uint32_t lba, size; memcpy(&lba, s + 156 + 2, 4); memcpy(&size, s + 156 + 10, 4);
    for (uint32_t k = 0; k < (size + 2047) / 2048 && k < 64; k++) {
        if (!sector(lba + k, s)) return NULL;
        for (int p = 0; p < 2048 - 33 && s[p]; p += s[p]) {
            if (p + 33 + s[p + 32] > 2048 || s[p + 32] < 12 || memcmp(s + p + 33, "1ST_READ.BIN", 12)) continue;
            uint32_t flba, fsize; memcpy(&flba, s + p + 2, 4); memcpy(&fsize, s + p + 10, 4);
            if (fsize != BOOT_SIZE) { LOG("[import] 1ST_READ.BIN has %u bytes\n", fsize); return NULL; }
            uint8_t* d = malloc(fsize + 2048);
            for (uint32_t o = 0; d && o < fsize; o += 2048) if (!sector(flba + o / 2048, d + o)) { free(d); return NULL; }
            return d;
        }
    }
    return NULL;
}

/* Windows' own progress box; its C declaration in the MinGW headers misses the first three entries */
typedef struct progress progress_t;
struct progress { const struct {
    HRESULT (WINAPI *QueryInterface)(progress_t*, const void*, void**);
    ULONG (WINAPI *AddRef)(progress_t*);
    ULONG (WINAPI *Release)(progress_t*);
    HRESULT (WINAPI *StartProgressDialog)(progress_t*, HWND, void*, DWORD, const void*);
    HRESULT (WINAPI *StopProgressDialog)(progress_t*);
    HRESULT (WINAPI *SetTitle)(progress_t*, const wchar_t*);
    HRESULT (WINAPI *SetAnimation)(progress_t*, HINSTANCE, UINT);
    BOOL (WINAPI *HasUserCancelled)(progress_t*);
    HRESULT (WINAPI *SetProgress)(progress_t*, DWORD, DWORD);
    HRESULT (WINAPI *SetProgress64)(progress_t*, ULONGLONG, ULONGLONG);
    HRESULT (WINAPI *SetLine)(progress_t*, DWORD, const wchar_t*, BOOL, const void*);
} *lpVtbl; };
static progress_t* dlg;               /* only when a person is watching (first start) */

static int write_file(const char* path, const void* data, size_t n) {
    FILE* f = fopen(path, "wb");
    if (!f) { LOG("[import] cannot write %s\n", path); return 0; }
    size_t w = fwrite(data, 1, n, f);
    return (fclose(f) == 0) & (w == n);
}

/* copy one track; data tracks keep only their 2048 user bytes per sector */
static int copy_track(itrack_t* t, const char* path, uint64_t* done, uint64_t total) {
    enum { N = 1024 };
    static uint8_t in[N * 2352], out[N * 2048];
    FILE* o = fopen(path, "wb");
    if (!o) { LOG("[import] cannot write %s\n", path); return IMP_WRITE; }
    int rc = IMP_OK, cook = t->type == 4 && t->ssize == 2352;
    _fseeki64(t->f, 0, SEEK_SET);
    for (uint32_t left = t->count; left && rc == IMP_OK;) {
        uint32_t n = left < N ? left : N;
        if (fread(in, t->ssize, n, t->f) != n) { rc = IMP_UNREADABLE; break; }
        if (cook) {
            for (uint32_t i = 0; i < n; i++) { const uint8_t* b = in + i * 2352; memcpy(out + i * 2048, b + (b[15] == 2 ? 24 : 16), 2048); }
            if (fwrite(out, 2048, n, o) != n) rc = IMP_WRITE;
        } else if (fwrite(in, t->ssize, n, o) != n) rc = IMP_WRITE;
        left -= n; *done += n;
        if (dlg) {
            dlg->lpVtbl->SetProgress64(dlg, *done, total);
            if (dlg->lpVtbl->HasUserCancelled(dlg)) rc = IMP_CANCELLED;
        }
    }
    if (fclose(o) != 0 && rc == IMP_OK) rc = IMP_WRITE;
    return rc;
}

static int import_run(const char* image, const char* root) {
    char dir[1024];
    folder_of(image, dir, sizeof dir);
    ntr = 0;
    FILE* g = fopen(image, "r");
    if (!g) { LOG("[import] cannot open %s\n", image); return IMP_UNREADABLE; }
    const char* ext = strrchr(image, '.');
    int rc = ext && !_stricmp(ext, ".cue") ? read_cue(g, dir) : ext && !_stricmp(ext, ".gdi") ? read_gdi(g, dir) : IMP_UNREADABLE;
    fclose(g);
    if (rc) return rc;

    uint32_t hd = 0; uint64_t total = 0, done = 0;
    for (int i = 0; i < ntr; i++) {
        LOG("[import] track %d lba %u type %d, %u sectors of %d\n", tr[i].num, tr[i].lba, tr[i].type, tr[i].count, tr[i].ssize);
        if (!hd && tr[i].type == 4 && tr[i].lba >= 45000) hd = tr[i].lba;
        total += tr[i].count;
    }
    static uint8_t ip[16 * 2048];
    if (!hd) return IMP_UNREADABLE;
    for (int i = 0; i < 16; i++) if (!sector(hd + i, ip + i * 2048)) return IMP_UNREADABLE;
    if (memcmp(ip, "SEGA SEGAKATANA", 15)) return IMP_UNREADABLE;
    LOG("[import] product %.10s version %.6s\n", ip + 0x40, ip + 0x4A);
    if (memcmp(ip + 0x40, "MK-51048", 8)) return IMP_WRONG_GAME;
    uint8_t* boot = read_boot(hd);
    if (!boot) return IMP_WRONG_GAME;
    uint32_t crc = crc32_of(boot, BOOT_SIZE);
    if (crc != BOOT_CRC) { LOG("[import] 1ST_READ.BIN CRC %08X is not the expected one\n", crc); free(boot); return IMP_WRONG_GAME; }

    char d[700], p[1000], names[99][16];
    snprintf(d, sizeof d, "%s/disc", root);
    _mkdir(d);
    snprintf(p, sizeof p, "%s/1ST_READ.BIN", d); remove(p);
    for (int i = 0; i < ntr && rc == IMP_OK; i++) {
        snprintf(names[i], 16, "track%02d.%s", tr[i].num, tr[i].type == 4 ? "iso" : "raw");
        snprintf(p, sizeof p, "%s/%s", d, names[i]);
        rc = copy_track(&tr[i], p, &done, total);
    }
    if (rc == IMP_OK) {
        snprintf(p, sizeof p, "%s/seaman.gdi", d);
        FILE* o = fopen(p, "w");
        if (o) {
            fprintf(o, "%d\n", ntr);
            for (int i = 0; i < ntr; i++) fprintf(o, "%d %u %d %d \"%s\" 0\n", tr[i].num, tr[i].lba, tr[i].type, tr[i].type == 4 ? 2048 : tr[i].ssize, names[i]);
        }
        if (!o || fclose(o) != 0) rc = IMP_WRITE;
    }
    if (rc == IMP_OK) { snprintf(p, sizeof p, "%s/IP.BIN", d); if (!write_file(p, ip, sizeof ip)) rc = IMP_WRITE; }
    if (rc == IMP_OK) { snprintf(p, sizeof p, "%s/1ST_READ.BIN", d); if (!write_file(p, boot, BOOT_SIZE)) { remove(p); rc = IMP_WRITE; } }
    if (rc != IMP_OK) for (int i = 0; i < ntr; i++) { snprintf(p, sizeof p, "%s/track%02d.%s", d, tr[i].num, tr[i].type == 4 ? "iso" : "raw"); remove(p); }
    free(boot);
    return rc;
}

/* 0 = done, else one of the IMP_ codes (the installer turns them into a message) */
int disc_import(const char* image, const char* root) {
    LOG("[import] %s -> %s\n", image, root);
    int rc = import_run(image, root);
    for (int i = 0; i < ntr; i++) if (tr[i].f) { fclose(tr[i].f); tr[i].f = NULL; }
    LOG("[import] result %d\n", rc);
    return rc;
}

/* first start without a game folder: ask for the disc image and build it. 1 = the game can start */
int disc_ask_and_import(const char* root) {
    static const char* why[] = { "", "",
        "That file could not be read as a Dreamcast disc image.",
        "That is not the Dreamcast disc of Seaman (USA).",
        "The game folder could not be written (is the disk full?).",
        "One of the image's track files is missing. Keep the .gdi or .cue together with its track files.", "" };
    for (;;) {
        char file[1024] = "";
        OPENFILENAMEA of = { sizeof of };
        of.lpstrTitle = "Pick your Seaman (USA) Dreamcast disc image";
        of.lpstrFilter = "Dreamcast disc image (*.gdi;*.cue)\0*.gdi;*.cue\0All files\0*.*\0";
        of.lpstrFile = file; of.nMaxFile = sizeof file;
        of.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR | OFN_EXPLORER;
        if (!GetOpenFileNameA(&of)) return 0;
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(CoCreateInstance(&CLSID_ProgressDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IProgressDialog, (void**)&dlg))) {
            dlg->lpVtbl->SetTitle(dlg, L"Seaman");
            dlg->lpVtbl->SetLine(dlg, 1, L"Building the game folder from your disc...", FALSE, NULL);
            dlg->lpVtbl->StartProgressDialog(dlg, NULL, NULL, PROGDLG_AUTOTIME | PROGDLG_NOMINIMIZE, NULL);
        } else dlg = NULL;
        int rc = disc_import(file, root);
        if (dlg) { dlg->lpVtbl->StopProgressDialog(dlg); dlg->lpVtbl->Release(dlg); dlg = NULL; }
        if (rc == IMP_OK) return 1;
        if (rc == IMP_CANCELLED) return 0;
        if (MessageBoxA(NULL, why[rc], "Seaman", MB_RETRYCANCEL | MB_ICONERROR) != IDRETRY) return 0;
    }
}
