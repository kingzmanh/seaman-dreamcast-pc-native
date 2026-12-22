/* words.c - three conversations whose listening step the disc's scripts never reach: the replies and the
 * words are on the disc, but 66 words are never heard. Script and word list are corrected as they are read;
 * the disc image is not changed.
 *   music, rap:          his remark now goes on to listen (as country, punk and rockabilly do)
 *   TV, sitcoms:         his remark goes on to the question about Friends, then listens
 *   states, N. Dakota:   "pretty far" and "other side of the state" join the list he listens with
 * Script step: 32-byte name, type, size of the rest, the rest. */
#include <stdlib.h>
#include "hle.h"

#define DIR_ND 45061u    /* SPEECH directory: the sector with ND_CTX.CWP */
#define CH09   89877u    /* first sectors: SPEECH/CHAPTER09.SDP, CHAPTER10.SDP, ND_CTX.CWP, ND_CTX2.CWP */
#define CH10   90310u
#define ND1    93877u
#define ND2    93879u
#define ND1_SIZE 2112u
#define ND2_SIZE 4544u
#define ND_SCENE 0x0DC000u

static uint32_t rd(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }
static void wr(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
static void name(uint8_t* p, const char* s) { memset(p, 0, 32); strcpy((char*)p, s); }
static int odd(uint32_t lba) { LOG("[words] sector %u is not the one expected\n", lba); return 0; }

/* ---- word list (.CWP), all offsets in bytes:
 *   +4, +8  offset of the text part - 32, of the text part;  +24h size of the sound part (from 20h)
 *   A8h     N words, 0, M ways to say them, 0, 2(N-2), 1, 1, S sound codes, 0, -1, 0, 0  (words 0, 1 = none)
 *           S-2 codes (16 bit); N+1 word -> way; M+1 way -> first code; 1, 0; N flags (16 bit);
 *           a graph: start -> every word -> end
 *   text    32 bytes, size, N, the words */
typedef struct { uint32_t n, m, s; const uint8_t *codes, *way, *first, *text; uint32_t text_len; } list_t;
static int list_open(list_t* l, const uint8_t* b, uint32_t size) {
    l->n = rd(b + 0xA8); l->m = rd(b + 0xB0); l->s = rd(b + 0xC4);
    if (l->n < 3 || l->n > 400 || l->m < l->n || l->m > 800 || l->s > 4000) return 0;
    l->codes = b + 0xD8; l->way = l->codes + ((l->s - 2) * 2 + 3 & ~3u); l->first = l->way + 4 * (l->n + 1);
    uint32_t t = rd(b + 8); if (t + 40 > size) return 0;
    l->text_len = rd(b + t + 0x20) - 8; l->text = b + t + 0x28;
    return t + 0x28 + l->text_len <= size;
}
static uint32_t list_join(uint8_t* out, uint32_t cap, const uint8_t* a, const uint8_t* b, const char* const* add, int nadd) {
    list_t A, B; if (!list_open(&A, a, ND1_SIZE) || !list_open(&B, b, ND2_SIZE)) return 0;
    uint32_t idx[8], n = A.n + nadd, m = A.m, s = A.s, text = A.text_len;
    for (int k = 0; k < nadd; k++) {
        const char* t = (const char*)B.text; uint32_t i = 0;
        while (i < B.n && strcmp(t, add[k])) { t += strlen(t) + 1; i++; }
        if (i == B.n) return 0;
        idx[k] = i; text += (uint32_t)strlen(add[k]) + 1;
        uint32_t w0 = rd(B.way + 4 * i) - B.n - 1, w1 = rd(B.way + 4 * i + 4) - B.n - 1;
        m += w1 - w0; s += rd(B.first + 4 * w1) - rd(B.first + 4 * w0);
    }
    if (0x200 + 2 * s + 4 * (4 * n + m) + text > cap) return 0;
    memset(out, 0, cap); memcpy(out, a, 0xD8);
    uint32_t h[8] = { n, 0, m, 0, 2 * (n - 2), 1, 1, s }; memcpy(out + 0xA8, h, sizeof h);
    uint8_t* p = out + 0xD8; memcpy(p, A.codes, (A.s - 2) * 2); p += (A.s - 2) * 2;
    for (int k = 0; k < nadd; k++) {
        uint32_t c0 = rd(B.first + 4 * (rd(B.way + 4 * idx[k]) - B.n - 1)), c1 = rd(B.first + 4 * (rd(B.way + 4 * idx[k] + 4) - B.n - 1));
        memcpy(p, B.codes + 2 * (c0 - 2), 2 * (c1 - c0)); p += 2 * (c1 - c0);
    }
    if ((p - out) & 2) { p[0] = p[1] = 0xAA; p += 2; }
    #define W(v) (wr(p, (v)), p += 4)
    uint32_t e = 0;
    for (uint32_t i = 0; i <= A.n; i++) W(e = rd(A.way + 4 * i) + nadd);
    for (int k = 0; k < nadd; k++) W(e += rd(B.way + 4 * idx[k] + 4) - rd(B.way + 4 * idx[k]));
    for (uint32_t i = 0; i <= A.m; i++) W(e = rd(A.first + 4 * i));
    for (int k = 0; k < nadd; k++)
        for (uint32_t w = rd(B.way + 4 * idx[k]) - B.n - 1; w < rd(B.way + 4 * idx[k] + 4) - B.n - 1; w++) W(e += rd(B.first + 4 * w + 4) - rd(B.first + 4 * w));
    W(1); W(0);
    for (uint32_t i = 0; i < n; i++, p += 2) { p[0] = i == 0 ? 1 : i == 1 ? 2 : 0x80; p[1] = 0xFF; }
    if (n & 1) { p[0] = p[1] = 0xAA; p += 2; }
    W(n + 1); W(n + 1 + n - 2); for (uint32_t i = 0; i + 1 < n; i++) W(n + 1 + n - 2 + i);
    for (uint32_t i = 2; i < n; i++) W(i);
    for (uint32_t i = 2; i < n; i++) W(1);
    wr(out + 0x24, (uint32_t)(p - out) - 0x20);
    uint32_t t = (uint32_t)(p - out) + 31 & ~31u; wr(out + 4, t - 32); wr(out + 8, t);
    p = out + t; W(8); p += 28; W(text + 8); W(n);
    memcpy(p, A.text, A.text_len); p += A.text_len;
    for (int k = 0; k < nadd; k++) { strcpy((char*)p, add[k]); p += strlen(add[k]) + 1; }
    return (uint32_t)(p - out) + 31 & ~31u;
}

static const char* const far_words[2] = { "other side of the state", "pretty far" };
static uint8_t joined[4096]; static uint32_t joined_size; static int joining;
static int join(void) {                      /* once: ND_CTX + the two words of ND_CTX2, fits the same 2 sectors */
    static int done; static uint8_t a[4096], b[6144];
    if (done) return joined_size != 0;
    done = joining = 1;
    if (gd_read_sectors(ND1 + 150, 2, a, 0) >= 0 && gd_read_sectors(ND2 + 150, 3, b, 0) >= 0) joined_size = list_join(joined, sizeof joined, a, b, far_words, 2);
    joining = 0;
    return joined_size ? 1 : odd(ND1);
}

/* ---- a sector (2048 bytes) that was just read */
static void next_step(uint32_t lba, uint8_t* sec, uint32_t start, uint32_t off, const char* was, const char* now) {
    if (lba != start + off / 2048) return;
    if (strcmp((char*)sec + (off & 2047), was)) odd(lba); else name(sec + (off & 2047), now);
}
void words_patch(uint32_t lba, uint8_t* sec) {
    if (joining || lba < DIR_ND || lba > ND1 + 1) return;
    next_step(lba, sec, CH09, 0x0B5000 + 40, "EXIT_HANDLER", "CTX");            /* RS_RAP / RS_RAP */
    next_step(lba, sec, CH09, 0x051800 + 0x2BFC + 40, "EXIT_HANDLER", "QN");    /* 0905A / RS */

    if (lba == DIR_ND && join()) {                                              /* size of ND_CTX.CWP */
        for (uint32_t o = 0; o < 2048 && sec[o]; o += sec[o])
            if (sec[o + 32] == 12 && !memcmp(sec + o + 33, "ND_CTX.CWP;1", 12) && rd(sec + o + 10) == ND1_SIZE) {
                wr(sec + o + 10, joined_size);
                for (int i = 0; i < 4; i++) sec[o + 14 + i] = (uint8_t)(joined_size >> (24 - 8 * i));
                return;
            }
        odd(lba);
    }
    if ((lba == ND1 || lba == ND1 + 1) && join()) memcpy(sec, joined + (lba - ND1) * 2048, 2048);

    /* scene ND, step CTX (at 1A18h): two more answers. They take the place of the two short steps behind it
     * (GENERIC, NOWHERE: 224 bytes = 2 answers of 104 + 16 unused), which move to the end of the scene */
    uint32_t at = ND_SCENE + 0x1A18, end = ND_SCENE + 0x511C;
    if (lba == CH10 + at / 2048 && join()) {
        uint8_t* p = sec + (at & 2047);
        if (strcmp((char*)p, "CTX") || rd(p + 36) != 4128 || rd(p + 108) != 39) odd(lba);
        else { wr(p + 36, 4128 + 224); wr(p + 108, 41); }
    }
    at = ND_SCENE + 0x2A60;
    if (lba == CH10 + at / 2048 && join()) {
        uint8_t* p = sec + (at & 2047);
        if (strcmp((char*)p, "GENERIC") || strcmp((char*)p + 116, "NOWHERE")) odd(lba);
        else { memset(p, 0, 224); for (int k = 0; k < 2; k++) { name(p + 104 * k, far_words[k]); name(p + 104 * k + 68, "RS_ND_NO"); } }
    }
    if (lba == CH10 + end / 2048 && join()) {
        uint8_t* p = sec + (end & 2047);
        if (rd(p) != 0xFFFFFFFFu || rd(p + 32)) { odd(lba); return; }
        memset(p, 0, 224 + 40);
        name(p, "GENERIC"); wr(p + 32, 3); wr(p + 36, 76); name(p + 40, "EXIT_HANDLER"); wr(p + 72, 35); wr(p + 76, 1); name(p + 84, "CH1001_RS_UT_YES");
        p += 116; name(p, "NOWHERE"); wr(p + 32, 2); wr(p + 36, 68); name(p + 40, "CHAPTER1001"); name(p + 72, "NOWHERE_CHECK");
        memset(p + 108, 0xFF, 32);
    }
}
