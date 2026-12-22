/* gd.c - the disc: sectors of the original GD-ROM image (.gdi + tracks), addressed by FAD (= LBA + 150). */
#include <stdlib.h>
#include "hle.h"

void words_patch(uint32_t lba, uint8_t* sec);     /* words.c */

typedef struct { int num; uint32_t lba; int type; int ssize; FILE* f; uint32_t count; } track_t;
static track_t tracks[8];
static int ntracks;

void gd_init(void) {
    FILE* g = fopen(g_gdi_path, "r");
    if (!g) { LOG("[gd] cannot open %s\n", g_gdi_path); return; }
    char dir[512], line[600];
    strncpy(dir, g_gdi_path, sizeof dir - 1);
    char* slash = strrchr(dir, '/');
    if (slash) slash[1] = 0; else dir[0] = 0;
    fgets(line, sizeof line, g);
    while (ntracks < 8 && fgets(line, sizeof line, g)) {
        int num, type, ssize; unsigned lba; char name[400];
        char* q = strchr(line, '"');
        if (sscanf(line, "%d %u %d %d", &num, &lba, &type, &ssize) != 4) continue;
        if (q) { char* e = strchr(q + 1, '"'); if (!e) continue; *e = 0; strcpy(name, q + 1); }
        else sscanf(line, "%*d %*u %*d %*d %399s", name);
        char path[1000];
        snprintf(path, sizeof path, "%s%s", dir, name);
        track_t* t = &tracks[ntracks];
        t->num = num; t->lba = lba; t->type = type; t->ssize = ssize;
        t->f = fopen(path, "rb");
        if (!t->f) { LOG("[gd] cannot open %s\n", path); continue; }
        _fseeki64(t->f, 0, SEEK_END);
        t->count = (uint32_t)(_ftelli64(t->f) / ssize);
        LOG("[gd] track %d lba %u type %d %u sectors\n", num, lba, type, t->count);
        ntracks++;
    }
    fclose(g);
}

int gd_read_sectors(uint32_t fad, uint32_t count, uint8_t* out, int raw2352) {
    uint8_t buf[2352];
    for (uint32_t i = 0; i < count; i++) {
        uint32_t lba = fad + i - 150;
        track_t* t = NULL;
        for (int k = ntracks - 1; k >= 0; k--)
            if (lba >= tracks[k].lba && lba < tracks[k].lba + tracks[k].count) { t = &tracks[k]; break; }
        if (!t) { LOG("[gd] FAD %u outside the disc\n", fad + i); return -1; }
        _fseeki64(t->f, (long long)(lba - t->lba) * t->ssize, SEEK_SET);
        if (fread(buf, 1, t->ssize, t->f) != (size_t)t->ssize) return -1;
        if (raw2352) memcpy(out + i * 2352, buf, 2352);
        else if (t->ssize == 2352) memcpy(out + i * 2048, buf + (buf[15] == 2 ? 24 : 16), 2048);
        else memcpy(out + i * 2048, buf, 2048);
        if (!raw2352) words_patch(lba, out + i * 2048);
    }
    return 0;
}

/* table of contents of the high-density area, in the BIOS GETTOC2 layout:
 * 99 entries (control/adr << 24 | FAD), first track, last track, lead-out */
void gd_toc(uint32_t session, uint32_t* toc) {
    for (int i = 0; i < 102; i++) toc[i] = 0xFFFFFFFFu;
    int first = 99, last = 0;
    uint32_t leadout = 0;
    for (int k = 0; k < ntracks; k++) {
        track_t* t = &tracks[k];
        int hd = t->lba >= 45000;
        if ((session == 1) != hd) continue;
        uint32_t ctl = t->type == 4 ? 0x41 : 0x01;
        toc[t->num - 1] = (ctl << 24) | (t->lba + 150);
        if (t->num < first) first = t->num;
        if (t->num > last) last = t->num;
        leadout = t->lba + 150 + t->count;
        if (t->type == 4) leadout = t->lba + 150 + t->count;
    }
    toc[99] = (0x41u << 24) | ((uint32_t)first << 16);
    toc[100] = (0x41u << 24) | ((uint32_t)last << 16);
    toc[101] = (0x41u << 24) | leadout;
}
