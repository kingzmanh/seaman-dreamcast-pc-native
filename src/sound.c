/* sound.c - native replacement of the sound chip's driver (MANATEE.DRV on the ARM7). The recompiled
 * Sega sound library (sg_sd) collects host commands (16 bytes: command number, 14 parameter bytes) in
 * main RAM; sdPrimaryHostCmdFlush would copy them to sound memory for the driver. Here the batch is
 * carried out natively instead, and the driver's status blocks in sound memory are kept up to date. */
#include <SDL3/SDL.h>
#include <math.h>
#include "hle.h"

#define SD_WORK_PTR 0x8C2784C0u     /* the library's work area pointer */
#define W_CMDBUF    0x158           /* main RAM primary command buffer */
#define W_CMDCOUNT  0x15C
#define W_BUSY      0x160

static unsigned long ncmd_logged;
extern uint8_t g_snd_fresh[2u << 20];
extern uint8_t g_snd_ram[2u << 20];
extern int g_hidden;

/* ---- calling the library's own helpers (registers kept, like a call from the driver side) */
static uint32_t guest_call4(sh4_t* c, uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2, uint32_t a3) {
    sh4_t save = *c;
    c->r[4] = a0; c->r[5] = a1; c->r[6] = a2; c->r[7] = a3;
    c->r[15] -= 64; c->pr = 0;
    sh4_dispatch(c, fn);
    uint32_t r = c->r[0];
    *c = save;
    return r;
}
#define SD_GET_BANK_STAT 0x8C2684F0u
#define SCRATCH 0x8C003100u
static int bank_stat(sh4_t* c, uint32_t type, int num, uint32_t* adr, uint32_t* size) {
    uint32_t r = guest_call4(c, SD_GET_BANK_STAT, type, (uint32_t)num, SCRATCH, SCRATCH + 4);
    *adr = RD32(SCRATCH) & 0x1FFFFF; *size = RD32(SCRATCH + 4);
    return r == 0;
}

/* ---- PCM stream ports */
typedef struct {
    int active, type, nch;          /* type: 0 8-bit, 1 16-bit, 2 ADPCM */
    double rate, pos;               /* pos in samples since start */
    uint32_t ring_adr[2], ring_len[2];
    float gain[2];
    int vol_set[2];
    uint32_t total;
    float env;                      /* fade: rises over 1.5 ms after a start, falls over 10 ms after a stop */
    int start_delay;                /* output samples before playback begins (the sound CPU's command latency) */
} pstm_t;
static pstm_t pstm[16];
static void release_stream(int p); static void release_shot(int p);
double snd_stream_pos(int p);
float g_port_peak[16];
double snd_stream_pos(int p) { return pstm[p & 15].active ? pstm[p & 15].pos : -1; }
void snd_report(void) {
    for (int p = 0; p < 16; p++) if (pstm[p].rate > 0)
        LOG("[snd] port %d: active %d rate %.0f peak %.3f gain %.3f/%.3f ring %05X len %u\n", p, pstm[p].active, pstm[p].rate, g_port_peak[p], pstm[p].gain[0], pstm[p].gain[1], pstm[p].ring_adr[0], pstm[p].ring_len[0]);
}

static double pitch_rate(uint32_t code) {        /* AICA OCT (4-bit signed) / FNS (10-bit) */
    int oct = (code >> 11) & 15; if (oct & 8) oct -= 16;
    return 44100.0 * pow(2.0, oct) * (1.0 + (code & 0x3FF) / 1024.0);
}
static uint32_t status_adr(int port, int ch) {
    uint32_t w = RD32(SD_WORK_PTR);
    return (RD32(w + 0x1B8) + 0x400 + port * 0x40 + ch * 0x20) & 0x1FFFFF;
}
static void st_write32(uint32_t a, uint32_t v) { memcpy(g_snd_ram + (a & 0x1FFFFF), &v, 4); }

/* ---- one-shot ports (sdShot*): tones from the 'SOSB' banks the game downloads into sound memory.
 * Bank: 'SOSB', version, size, tone count, tone offsets[]. Tone 'SOSP' block = the sound chip's own
 * channel settings: +4 reg0 (PCMS bits 7-8, loop bit 9, start address bits 16-22 in bits 0-6),
 * +6 start address low (from the bank start), +8 loop start, +A loop end (samples), +10 OCT/FNS,
 * +16 DISDL (bits 8-11), +18 TL (bits 0-7, 0.375 dB per step). */
typedef struct {
    int active, pcms, loop;
    uint32_t adr, lsa, lea;         /* sample data in sound memory; loop points in samples */
    double rate, pos;
    float level, gain, pan;         /* tone level (TL/DISDL), game volume, pan -1..1 */
    int ad_pos, ad_sample, ad_quant;  /* ADPCM decoder: next sample index, last value, step */
    float last, prev;               /* last two decoded ADPCM samples (for interpolation) */
    float env;                      /* fade, as for streams */
} shot_t;
static shot_t shot[16];
static float shot_gain[16] = { 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1 }, shot_pan[16];

static void shot_play(sh4_t* c, int port, int bank, int tone) {
    uint32_t badr = 0, bsize = 0;
    if (!bank_stat(c, 0x42534F53u, bank, &badr, &bsize)) { LOG("[snd] shot: no SOSB bank %d\n", bank); return; }   /* 'SOSB' */
    const uint8_t* b = g_snd_ram + (badr & 0x1FFFFF);
    uint32_t ntone; memcpy(&ntone, b + 12, 4);
    if (memcmp(b, "SOSB", 4) != 0 || (uint32_t)tone >= ntone) { LOG("[snd] shot: bank %d at %05X magic %02X%02X%02X%02X tones %u, tone %d\n", bank, badr, b[0], b[1], b[2], b[3], ntone, tone); return; }
    uint32_t to; memcpy(&to, b + 16 + tone * 4, 4);
    const uint8_t* t = b + to;
    if (memcmp(t, "SOSP", 4) != 0) return;
    uint16_t r0 = t[4] | t[5] << 8, sa = t[6] | t[7] << 8, lsa = t[8] | t[9] << 8, lea = t[10] | t[11] << 8;
    uint16_t pitch = t[16] | t[17] << 8, sendl = t[22] | t[23] << 8, tl = t[24] | t[25] << 8;
    release_shot(port);
    shot_t* s = &shot[port];
    memset(s, 0, sizeof *s);
    s->pcms = (r0 >> 7) & 3; s->loop = (r0 >> 9) & 1;
    s->adr = (badr + ((uint32_t)(r0 & 0x7F) << 16 | sa)) & 0x1FFFFF;
    s->lsa = lsa; s->lea = lea;
    s->rate = pitch_rate(pitch);
    int disdl = (sendl >> 8) & 15;
    s->level = disdl ? powf(10.0f, (-(float)(tl & 255) * 0.375f - (15 - disdl) * 3.0f) / 20.0f) : 0.0f;
    s->gain = shot_gain[port]; s->pan = shot_pan[port];
    s->ad_quant = 0x7F;
    s->active = 1;
    static int nlog;
    extern unsigned long g_frames;
    if (nlog++ < 40) LOG("[snd] f%lu shot %d: bank %d tone %d %s%s %.0f Hz, %u samples (loop %u) @%05X level %.2f gain %.2f\n", g_frames, port, bank, tone,
        s->pcms == 2 ? "ADPCM" : s->pcms == 1 ? "8-bit" : s->pcms == 0 ? "16-bit" : "long-ADPCM", s->loop ? " looped" : "", s->rate, s->lea, s->lsa, s->adr, s->level, s->gain);
}
/* AICA ADPCM (Yamaha 4-bit, low nibble first) */
static int adpcm_next(shot_t* s) {
    static const int scale[8] = { 230, 230, 230, 230, 307, 409, 512, 614 };
    uint8_t byte = g_snd_ram[(s->adr + (s->ad_pos >> 1)) & 0x1FFFFF];
    int n = (s->ad_pos & 1) ? byte >> 4 : byte & 15;
    int x = (s->ad_quant * (2 * (n & 7) + 1)) / 8;     /* magnitude first, then the sign (no rounding drift) */
    if (x > 0x7FFF) x = 0x7FFF;
    if (n & 8) x = -x;
    int v = s->ad_sample + x;
    s->ad_sample = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
    int q = (s->ad_quant * scale[n & 7]) >> 8;
    s->ad_quant = q < 0x7F ? 0x7F : q > 0x6000 ? 0x6000 : q;
    s->ad_pos++;
    return s->ad_sample;
}
static float shot_pcm(shot_t* s, uint32_t i) {
    if (s->pcms == 0) { int16_t v; memcpy(&v, g_snd_ram + ((s->adr + i * 2) & 0x1FFFFF), 2); return v / 32768.0f; }
    return (int8_t)g_snd_ram[(s->adr + i) & 0x1FFFFF] / 128.0f;
}
/* samples i and i+1 (ADPCM decodes forward only, keeping the last two) */
static void shot_pair(shot_t* s, uint32_t i, float* a, float* b) {
    if (s->pcms < 2) { *a = shot_pcm(s, i); *b = shot_pcm(s, i + 1); return; }
    while ((uint32_t)s->ad_pos <= i + 1) { s->prev = s->last; s->last = adpcm_next(s) / 32768.0f; }
    *a = s->prev; *b = s->last;
}
#define FADE_IN  (1.0f / 64.0f)     /* 1.5 ms at 44.1 kHz */
#define FADE_OUT (1.0f / 441.0f)    /* 10 ms: the sound chip's release instead of a hard cut (no click) */
static shot_t rel_shot[16];         /* voices fading out after a stop or a restart on the same port */
static void mix_shot(shot_t* s, float* buf, int frames, int rel) {
    double step = s->rate / 44100.0;
    float g = s->level * s->gain;
    float gl = g * (s->pan > 0 ? 1.0f - s->pan : 1.0f), gr = g * (s->pan < 0 ? 1.0f + s->pan : 1.0f);
    for (int i = 0; i < frames; i++) {
        if (rel) { s->env -= FADE_OUT; if (s->env <= 0) { s->active = 0; break; } }
        else if (s->env < 1) { s->env += FADE_IN; if (s->env > 1) s->env = 1; }
        uint32_t idx = (uint32_t)s->pos;
        if (s->lea && idx >= s->lea) {
            if (!s->loop) { s->active = 0; break; }
            s->pos -= (double)(s->lea - s->lsa); idx = (uint32_t)s->pos;
            if (s->pcms >= 2) { s->ad_pos = 0; s->ad_sample = 0; s->ad_quant = 0x7F; s->prev = s->last = 0; }  /* restart the decoder */
        }
        float a, b; shot_pair(s, idx, &a, &b);
        float fr = (float)(s->pos - idx), v = (a + (b - a) * fr) * s->env;
        buf[i * 2] += v * gl; buf[i * 2 + 1] += v * gr;
        s->pos += step;
    }
}
static void shot_mix(float* buf, int frames) {
    for (int p = 0; p < 16; p++) {
        if (shot[p].active) mix_shot(&shot[p], buf, frames, 0);
        if (rel_shot[p].active) mix_shot(&rel_shot[p], buf, frames, 1);
    }
}
static void release_shot(int p) { if (shot[p].active) { rel_shot[p] = shot[p]; } shot[p].active = 0; }

static void exec_cmd(sh4_t* c, const uint8_t* cmd) {
    const uint8_t* p = cmd + 2;
    if (ncmd_logged < 4000 && cmd[0] != 0x25 && cmd[0] != 0x26) {
        ncmd_logged++;
        LOG("[snd] cmd %02X:", cmd[0]);
        for (int i = 0; i < 14; i++) LOG(" %02X", p[i]);
        LOG("\n");
    }
    switch (cmd[0]) {
    case 0x21: {                    /* PCM stream play: port|type|stereo, ?, prio, pitch hi, pitch lo, ring0, ring1 */
        int port = p[0] & 15;
        release_stream(port);
        pstm_t* s = &pstm[port];
        int t = (p[0] >> 4) & 3;
        s->type = t == 0 ? 1 : t == 1 ? 0 : 2;
        s->nch = (p[0] & 0xC0) ? 2 : 1;
        s->rate = pitch_rate(((uint32_t)p[3] << 8) | p[4]);
        for (int ch = 0; ch < 2; ch++) {
            uint32_t adr = 0, size = 0;
            if (ch < s->nch || ch == 0) bank_stat(c, 0x52535053u, p[5 + ch], &adr, &size);
            int bps = s->type == 1 ? 2 : 1;
            s->ring_adr[ch] = adr;
            s->ring_len[ch] = s->type == 2 ? size * 2 : size / bps;
        }
        for (int ch = 0; ch < 2; ch++) if (!s->vol_set[ch]) s->gain[ch] = 1.0f;
        s->pos = 0; s->total = 0; s->active = 1; s->env = 0;
        /* the real driver picks the command up from its queue a little later; starting at once let the
         * play head get within the library's 784-sample guard, so it skipped ahead and left a hole (click) */
        s->start_delay = 735;       /* 1 vertical blank at 44.1 kHz (measured: longer makes the library rewrite with a seam) */
        /* the library prefills the ring start in the frame before the play; anything older there (its
         * filler pattern at the first use, leftovers later) is stale and must not play (the click) */
        {   extern uint32_t g_snd_wframe[1u << 20]; extern unsigned long g_frames;
            for (int ch = 0; ch < s->nch; ch++) if (s->ring_len[ch]) {
                uint32_t bytes = s->type == 1 ? s->ring_len[ch] * 2 : s->type == 0 ? s->ring_len[ch] : s->ring_len[ch] / 2;
                uint32_t a0 = s->ring_adr[ch] & 0x1FFFFF;
                if (getenv("SEAMAN_RINGAGE")) {   /* debug: age of the ring's contents at play, per 512 samples */
                    LOG("[snd] f%lu play port %d ring ages:", g_frames, port);
                    for (uint32_t k = 0; k < bytes; k += 1024) LOG(" %u:%d", k / 2, (int)((uint32_t)g_frames - g_snd_wframe[(a0 + k) >> 1]));
                    LOG("\n");
                }
                for (uint32_t k = 0; k < bytes && a0 + k < (2u << 20); k += 2)
                    if ((uint32_t)g_frames - g_snd_wframe[(a0 + k) >> 1] > 4) { g_snd_fresh[a0 + k] = 0; g_snd_fresh[a0 + k + 1] = 0; }
            }
        }
        if (getenv("SEAMAN_RINGDUMP") && port == atoi(getenv("SEAMAN_RINGDUMP"))) {   /* debug: ring + fresh flags at play */
            extern unsigned long g_frames; char nm[64]; snprintf(nm, sizeof nm, "ringstart_f%lu.bin", g_frames);
            FILE* rf = fopen(nm, "wb"); if (rf) { fwrite(g_snd_ram + s->ring_adr[0], 2, s->ring_len[0], rf); fwrite(g_snd_fresh + s->ring_adr[0], 2, s->ring_len[0], rf); fclose(rf); }
        }
        { extern unsigned long g_frames; LOG("[snd] f%lu ", g_frames); }
        LOG("[snd] stream %d: %s %s %.0f Hz, rings %u@%05X %u@%05X\n", port, s->nch == 2 ? "stereo" : "mono",
            s->type == 1 ? "16-bit" : s->type == 0 ? "8-bit" : "ADPCM", s->rate, s->ring_len[0], s->ring_adr[0], s->ring_len[1], s->ring_adr[1]);
        break;
    }
    case 0x22:                      /* PCM stream stop */
        { extern unsigned long g_frames; LOG("[snd] f%lu stream %d stop after %u samples\n", g_frames, p[0] & 15, pstm[p[0] & 15].total);
          if (getenv("SEAMAN_RINGDUMP") && (p[0] & 15) == atoi(getenv("SEAMAN_RINGDUMP"))) {   /* debug: ring + read position at stop */
              pstm_t* t = &pstm[p[0] & 15]; char nm[64]; snprintf(nm, sizeof nm, "ring_f%lu_pos%u.bin", g_frames, (uint32_t)t->pos % (t->ring_len[0] ? t->ring_len[0] : 1));
              FILE* rf = fopen(nm, "wb"); if (rf) { fwrite(g_snd_ram + t->ring_adr[0], 2, t->ring_len[0], rf); fclose(rf); } } }
        release_stream(p[0] & 15);
        for (int ch = 0; ch < 2; ch++) memset(g_snd_ram + status_adr(p[0] & 15, ch), 0, 1);
        break;
    case 0x25: {                    /* PCM stream volume: sel|port, ch0 vol, fade(2), -, ch1 vol, fade(2); vol + 128 */
        pstm_t* t = &pstm[p[0] & 15];
        /* sdPstmSetVol: channel 0 -> flag 0x20 + byte p1, channel 1 -> flag 0x10 + byte p5 (both: 0x30).
         * Scale from ADXT_SetOutVol: -8.8 dB -> -12, -28 dB -> -41, i.e. about 0.68 dB per step, 0 and up = full */
        for (int ch = 0; ch < 2; ch++) {
            if (!(p[0] & (0x20 >> ch))) continue;
            int v = (int)p[1 + ch * 4] - 128;
            float g = v >= 0 ? 1.0f : powf(10.0f, v * 0.68f / 20.0f);
            t->gain[ch] = g; t->vol_set[ch] = 1;
        }
        break;
    }
    case 0x11:                      /* one-shot play: port, bank, tone, priority << 3 */
        shot_play(c, p[0] & 15, p[1], p[2]);
        break;
    case 0x12:                      /* one-shot stop: port (fades out) */
        release_shot(p[0] & 15);
        break;
    case 0x15: {                    /* one-shot volume: port, vol + 128 (as the stream volume), fade(2) */
        int v = (int)p[1] - 128;
        shot_gain[p[0] & 15] = v >= 0 ? 1.0f : powf(10.0f, v * 0.68f / 20.0f);
        shot[p[0] & 15].gain = shot_gain[p[0] & 15];
        break;
    }
    case 0x16: {                    /* one-shot pan: port, pan + 128 (0x80 = centre) */
        float pn = ((int)p[1] - 128) / 127.0f;
        shot_pan[p[0] & 15] = pn < -1 ? -1 : pn > 1 ? 1 : pn;
        shot[p[0] & 15].pan = shot_pan[p[0] & 15];
        break;
    }
    case 0x28: {                    /* PCM stream pitch */
        pstm[p[0] & 15].rate = pitch_rate(((uint32_t)p[5] << 8) | p[1]);
        break;
    }
    }
}

/* ---- output */
static SDL_AudioStream* out;
static Uint64 last_ns;
static double frac;
static int out_tried;
static void out_open(void) {
    if (out_tried) return;
    out_tried = 1;
    if (g_hidden || (getenv("SEAMAN_SOUND") && !atoi(getenv("SEAMAN_SOUND")))) return;   /* test runs: muted */
    if (!SDL_WasInit(SDL_INIT_AUDIO)) SDL_InitSubSystem(SDL_INIT_AUDIO);
    SDL_AudioSpec spec = { SDL_AUDIO_F32, 2, 44100 };
    out = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (out) SDL_ResumeAudioStreamDevice(out);
    LOG("[snd] audio output %s\n", out ? "open" : SDL_GetError());
}
/* Stream rings: the ADX library writes ahead of the play position and clears what was played; the
 * game's stop arrives up to a frame after the data ends. Samples not written again since they were
 * played are stale (a ring lap old) and play as silence, else every voice ends in a burst. */
static float sample_at(pstm_t* s, int ch, uint32_t i) {
    uint32_t len = s->ring_len[ch]; if (!len) return 0;
    uint32_t k = i % len, a = s->ring_adr[ch];
    if (s->type == 1) { uint32_t o = (a + k * 2) & 0x1FFFFF; if (!g_snd_fresh[o]) return 0; int16_t v; memcpy(&v, g_snd_ram + o, 2); return v / 32768.0f; }
    if (s->type == 0) { uint32_t o = (a + k) & 0x1FFFFF; if (!g_snd_fresh[o]) return 0; return (int8_t)g_snd_ram[o] / 128.0f; }
    return 0;                       /* ADPCM streams: not yet */
}
static pstm_t rel_pstm[16];         /* streams fading out after a stop or a restart */
static void release_stream(int p) { if (pstm[p].active) rel_pstm[p] = pstm[p]; pstm[p].active = 0; }
static void mix_stream(pstm_t* s, float* buf, int frames, int rel, int port) {
    double step = s->rate / 44100.0;
    if (!rel && s->start_delay > 0) {               /* not started yet: silence, position stays at 0 */
        if (frames <= s->start_delay) { s->start_delay -= frames; return; }
        buf += s->start_delay * 2; frames -= s->start_delay; s->start_delay = 0;
    }

    uint32_t start_idx = (uint32_t)s->pos;
    float gm = s->vol_set[0] ? s->gain[0] : s->vol_set[1] ? s->gain[1] : 1.0f;   /* mono: the channel the game set */
    for (int i = 0; i < frames; i++) {
        if (rel) { s->env -= FADE_OUT; if (s->env <= 0) { s->active = 0; break; } }
        else if (s->env < 1) { s->env += FADE_IN; if (s->env > 1) s->env = 1; }
        uint32_t idx = (uint32_t)s->pos;
        float fr = (float)(s->pos - idx);
        float a0 = sample_at(s, 0, idx), b0 = sample_at(s, 0, idx + 1), v0 = (a0 + (b0 - a0) * fr) * s->env;
        if (!rel) { float pk = fabsf(v0); if (pk > g_port_peak[port]) g_port_peak[port] = pk; }
        if (s->nch == 2) {
            float a1 = sample_at(s, 1, idx), b1 = sample_at(s, 1, idx + 1), v1 = (a1 + (b1 - a1) * fr) * s->env;
            buf[i * 2] += v0 * s->gain[0]; buf[i * 2 + 1] += v1 * s->gain[1];
        } else { buf[i * 2] += v0 * gm; buf[i * 2 + 1] += v0 * gm; }
        s->pos += step;
    }
    if (rel) return;
    {   /* samples fully played are no longer fresh */
        int bps = s->type == 1 ? 2 : 1;
        for (uint32_t i = start_idx; i < (uint32_t)s->pos; i++)
            for (int ch = 0; ch < s->nch; ch++) if (s->ring_len[ch]) memset(g_snd_fresh + ((s->ring_adr[ch] + (i % s->ring_len[ch]) * bps) & 0x1FFFFF), 0, bps);
    }
    s->total = (uint32_t)s->pos;
}
static void mix(int frames) {
    static float buf[2 * 32768];
    if (frames > 32768) frames = 32768;
    memset(buf, 0, frames * 8);
    static int mask = -2;
    if (mask == -2) { const char* m = getenv("SEAMAN_AUDIO_PORTS"); mask = m ? (int)strtol(m, 0, 0) : -1; }
    for (int p = 0; p < 16; p++) {
        pstm_t* s = &pstm[p];
        if (s->active) {
            if (!(mask & (1 << p))) { s->pos += s->rate / 44100.0 * frames; s->total = (uint32_t)s->pos; }
            else mix_stream(s, buf, frames, 0, p);
        }
        if (rel_pstm[p].active && (mask & (1 << p))) mix_stream(&rel_pstm[p], buf, frames, 1, p);
    }
    if (mask & (1 << 16)) shot_mix(buf, frames);        /* SEAMAN_AUDIO_PORTS bit 16 = one-shots */
    {   /* fast-forward: the game advanced `frames` samples; play every g_speed-th (faster, higher) */
        extern volatile int g_speed; int sp = g_speed > 1 ? g_speed : 1;
        if (sp > 1) { int n = frames / sp; for (int i = 0; i < n; i++) { buf[i * 2] = buf[i * sp * 2]; buf[i * 2 + 1] = buf[i * sp * 2 + 1]; } frames = n; }
    }
    if (out) SDL_PutAudioStreamData(out, buf, frames * 8);
    /* SEAMAN_AUDIO_DUMP=file.wav: the mixed output as 16-bit stereo 44.1 kHz (test runs) */
    static FILE* dump; static uint32_t dumped; static int dump_tried;
    if (!dump_tried) { dump_tried = 1; const char* d = getenv("SEAMAN_AUDIO_DUMP"); if (d) { dump = fopen(d, "wb"); if (dump) { uint8_t h[44] = { 0 }; fwrite(h, 1, 44, dump); } } }
    if (dump) {
        for (int i = 0; i < frames * 2; i++) { float v = buf[i] * 32767.0f; int16_t q = v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v; fwrite(&q, 2, 1, dump); }
        dumped += frames * 4;
        uint32_t hdr[11] = { 0x46464952u, 36 + dumped, 0x45564157u, 0x20746D66u, 16, 0x00020001u, 44100, 44100 * 4, 0x00100004u, 0x61746164u, dumped };
        long at = ftell(dump); fseek(dump, 0, SEEK_SET); fwrite(hdr, 4, 11, dump); fseek(dump, at, SEEK_SET);
    }
}
static void status_update(void) {
    for (int p = 0; p < 16; p++) {
        pstm_t* s = &pstm[p];
        if (!s->active) continue;
        for (int ch = 0; ch < s->nch; ch++) {
            uint32_t a = status_adr(p, ch);
            g_snd_ram[a] = 1;
            st_write32(a + 0x14, s->total);
            st_write32(a + 0x18, s->ring_len[ch] ? (uint32_t)s->pos % s->ring_len[ch] : 0);
        }
    }
}

void rt_sdPrimaryHostCmdFlush(sh4_t* c) {
    uint32_t w = RD32(SD_WORK_PTR);
    if (!w) { RET(0); return; }
    uint32_t n = RD32(w + W_CMDCOUNT), buf = RD32(w + W_CMDBUF);
    for (uint32_t i = 0; i < n && i < 32; i++) {
        uint8_t cmd[16];
        for (int k = 0; k < 16; k++) cmd[k] = (uint8_t)RD8(buf + i * 16 + k);
        if (cmd[0]) exec_cmd(c, cmd);
        WR8(buf + i * 16, 0);
    }
    WR32(w + W_CMDCOUNT, 0);
    WR32(w + W_BUSY, 0);
    RET(0);
}

/* the driver's main loop, once per vertical blank: acknowledge the host command flag in sound memory
 * (the library waits for it to read 0 before sending the next batch) and advance playing streams */
uint64_t g_prof_snd_ns;
static void snd_tick_body(sh4_t* c);
void snd_tick(sh4_t* c) { uint64_t t0 = SDL_GetTicksNS(); snd_tick_body(c); g_prof_snd_ns += SDL_GetTicksNS() - t0; }
static void snd_tick_body(sh4_t* c) {
    uint32_t w = RD32(SD_WORK_PTR);
    if (!w || RD32(0x8C2784C4u) != 1) return;
    uint32_t fa = RD32(w + 0x1BC);
    if (fa && RD8(fa | 0xA0800000u)) WR8(fa | 0xA0800000u, 0);
    out_open();
    Uint64 now = SDL_GetTicksNS();
    if (!last_ns) last_ns = now;
    double dt = (now - last_ns) / 1e9; last_ns = now;
    if (dt > 0.05) { extern unsigned long g_frames; LOG("[snd] f%lu gap %.0f ms between sound updates\n", g_frames, dt * 1000); }
    if (dt > 0.1) dt = 0.1;
    { extern volatile int g_speed; frac += dt * 44100.0 * (g_speed > 1 ? g_speed : 1); }   /* game-time samples */
    int frames = (int)frac; frac -= frames;
    if (out && SDL_GetAudioStreamQueued(out) > 44100 * 8 / 5) frames = frames / 2;   /* keep about 0.2 s queued */
    mix(frames);
    status_update();
}
