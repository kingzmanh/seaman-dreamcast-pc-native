/* hle_mic.c - native microphone for Shinobi's wave sampling library (wssip.h, ws*).
 * The library's buffer objects (WSBUF_OBJ) and streams (wsStm*) stay recompiled; the device side is
 * native: the per-frame server writes PC microphone samples (11025 or 8000 Hz, 16-bit linear or 8-bit
 * u-law) into each recording buffer's ring and moves its write position, as the Maple device would.
 * Source: the microphone chosen in the window's Microphone menu, else the default one (SDL3); test runs: SEAMAN_MIC_WAV=file.wav or silence.
 * The real microphone is never opened when the window is hidden. */
#include <SDL3/SDL.h>
#include "hle.h"

/* WSBUF_OBJ offsets */
#define W_RECSTAT 0
#define W_USE 2
#define W_SFREQ 4
#define W_BPS 8
#define W_BUFNSMPL 20
#define W_GAIN 24
#define W_WPOS_HI 60
#define W_WPOS_LO 64
#define W_ERR 68
#define W_BUFPTR 72
#define WSD_STAT_STOP 1
#define WSD_STAT_REC 2

extern int g_hidden;
static uint32_t bufs[4];
static int nbufs;
static SDL_AudioStream* mic[2];         /* 11025 Hz, 8000 Hz */
static int16_t* wav; static uint32_t wav_len, wav_pos[2];
static int mic_tried;
static float mic_gain = 1.0f;
int g_mic_peak;                          /* loudest sample since last asked (SEAMAN_HEARLOG) */

/* ---- which microphone: the player's choice by name (empty = the Windows default), kept in mic.txt */
static char mic_file[600], mic_want[256];
static int mic_live;                    /* real microphone in use (not a test file, not silent) */

static void mic_streams(void) {         /* (re)open both streams on the chosen microphone */
    for (int k = 0; k < 2; k++) if (mic[k]) { SDL_DestroyAudioStream(mic[k]); mic[k] = NULL; }
    SDL_AudioDeviceID dev = SDL_AUDIO_DEVICE_DEFAULT_RECORDING;
    int found = !mic_want[0];
    if (mic_want[0]) {
        int n = 0; SDL_AudioDeviceID* ids = SDL_GetAudioRecordingDevices(&n);
        for (int i = 0; ids && i < n; i++) { const char* nm = SDL_GetAudioDeviceName(ids[i]); if (nm && !strcmp(nm, mic_want)) { dev = ids[i]; found = 1; break; } }
        SDL_free(ids);
    }
    for (int k = 0; k < 2; k++) {
        SDL_AudioSpec spec = { SDL_AUDIO_S16, 1, k ? 8000 : 11025 };
        mic[k] = SDL_OpenAudioDeviceStream(dev, &spec, NULL, NULL);
        if (mic[k]) SDL_ResumeAudioStreamDevice(mic[k]);
    }
    const char* nm = SDL_GetAudioDeviceName(dev);
    LOG("[mic] PC microphone %s: %s%s\n", mic[0] ? "open" : "FAILED", mic[0] ? (nm ? nm : "Windows default") : SDL_GetError(), found ? "" : " (the chosen one is not connected)");
}
void mic_config(const char* file) {     /* at start: read the saved choice */
    snprintf(mic_file, sizeof mic_file, "%s", file);
    FILE* f = fopen(mic_file, "rb");
    if (f) { size_t n = fread(mic_want, 1, sizeof mic_want - 1, f); fclose(f); mic_want[n] = 0; mic_want[strcspn(mic_want, "\r\n")] = 0; }
}
const char* mic_choice(void) { return mic_want; }
void mic_choose(const char* name) {     /* from the menu; "" = the Windows default */
    snprintf(mic_want, sizeof mic_want, "%s", name);
    FILE* f = mic_file[0] ? fopen(mic_file, "wb") : NULL;
    if (f) { fprintf(f, "%s\n", mic_want); fclose(f); }
    LOG("[mic] chosen: %s\n", mic_want[0] ? mic_want : "Windows default");
    if (mic_live) mic_streams();
}
int mic_list(char names[][256], int max) {
    if (!SDL_WasInit(SDL_INIT_AUDIO)) SDL_InitSubSystem(SDL_INIT_AUDIO);
    int n = 0, out = 0; SDL_AudioDeviceID* ids = SDL_GetAudioRecordingDevices(&n);
    for (int i = 0; ids && i < n && out < max; i++) { const char* nm = SDL_GetAudioDeviceName(ids[i]); if (nm) snprintf(names[out++], 256, "%s", nm); }
    SDL_free(ids);
    return out;
}
void mic_devices_changed(void) { if (mic_live && mic_want[0]) mic_streams(); }   /* plugged in or lost: find the chosen one again */

static void mic_open(void) {
    if (mic_tried) return;
    mic_tried = 1;
    const char* g = getenv("SEAMAN_MIC_GAIN");
    if (g) mic_gain = (float)atof(g);
    const char* w = getenv("SEAMAN_MIC_WAV");
    if (w) {
        SDL_AudioSpec spec; Uint8* data; Uint32 len;
        if (SDL_LoadWAV(w, &spec, &data, &len)) {
            SDL_AudioSpec want = { SDL_AUDIO_S16, 1, 11025 };
            Uint8* out; int outlen;
            if (SDL_ConvertAudioSamples(&spec, data, (int)len, &want, &out, &outlen)) {
                wav = (int16_t*)out; wav_len = (uint32_t)outlen / 2;
                LOG("[mic] test input %s: %u samples\n", w, wav_len);
            }
            SDL_free(data);
        } else LOG("[mic] cannot load %s: %s\n", w, SDL_GetError());
        return;
    }
    const char* on = getenv("SEAMAN_MIC");   /* 0 = off; 1 = also in a hidden test run */
    if (on ? !atoi(on) : g_hidden) { LOG("[mic] silent (no microphone opened)\n"); return; }
    if (!SDL_WasInit(SDL_INIT_AUDIO)) SDL_InitSubSystem(SDL_INIT_AUDIO);
    mic_live = 1;
    mic_streams();
}

static uint8_t ulaw(int16_t s) {        /* G.711 u-law */
    int sign = (s >> 8) & 0x80, v = s < 0 ? -s : s;
    if (v > 32635) v = 32635;
    v += 0x84;
    int exp = 7;
    for (int m = 0x4000; !(v & m) && exp > 0; m >>= 1) exp--;
    int man = (v >> (exp + 3)) & 0x0F;
    return (uint8_t)~(sign | (exp << 4) | man);
}

/* samples that arrived since the last frame, for one rate */
static int take(int k, int16_t* out, int max) {
    if (wav) {
        int n = k ? max * 8000 / 11025 : max;           /* a frame's worth */
        int want = (k ? 8000 : 11025) / 60 + 1;
        if (n > want) n = want;
        for (int i = 0; i < n; i++) { out[i] = wav[wav_pos[k] % wav_len]; wav_pos[k]++; }
        return n;
    }
    if (!mic[k]) {                                     /* silence at the right pace */
        int want = (k ? 8000 : 11025) / 60;
        if (want > max) want = max;
        memset(out, 0, want * 2);
        return want;
    }
    int got = SDL_GetAudioStreamData(mic[k], out, max * 2);
    return got > 0 ? got / 2 : 0;
}

static void store(uint32_t wb, const int16_t* s, int n) {
    uint32_t bufptr = RD32(wb + W_BUFPTR), nsmpl = RD32(wb + W_BUFNSMPL), bps = RD32(wb + W_BPS);
    uint64_t wpos = ((uint64_t)RD32(wb + W_WPOS_HI) << 32) | RD32(wb + W_WPOS_LO);
    if (!nsmpl || !SH4_RAM_HIT(bufptr)) return;
    for (int i = 0; i < n; i++) {
        float f = s[i] * mic_gain;
        int16_t v = f > 32767 ? 32767 : f < -32768 ? -32768 : (int16_t)f;
        if (v > g_mic_peak) g_mic_peak = v;
        uint32_t at = (uint32_t)(wpos % nsmpl);
        if (bps == 0) WR16(bufptr + at * 2, (uint16_t)v);
        else WR8(bufptr + at, ulaw(v));
        wpos++;
    }
    WR32(wb + W_WPOS_HI, (uint32_t)(wpos >> 32));
    WR32(wb + W_WPOS_LO, (uint32_t)wpos);
}

/* ---- replacements */
void rt_wsInit(sh4_t* c) { RET(0); }
void rt_wsFinish(sh4_t* c) { for (int k = 0; k < 2; k++) if (mic[k]) { SDL_DestroyAudioStream(mic[k]); mic[k] = NULL; } mic_tried = 0; mic_live = 0; nbufs = 0; }
void f_8C201A1A(sh4_t* c);                       /* the library's own wsBufCreate */
void rt_wsBufCreate(sh4_t* c) {
    f_8C201A1A(c);
    uint32_t wb = c->r[0];
    if (wb && nbufs < 4) {
        int dup = 0;
        for (int i = 0; i < nbufs; i++) if (bufs[i] == wb) dup = 1;
        if (!dup) bufs[nbufs++] = wb;
        WR8(wb + W_RECSTAT, WSD_STAT_STOP);       /* the device answers: connected, stopped */
        LOG("[mic] buffer %08X: %u samples, %s Hz, %s\n", wb, RD32(wb + W_BUFNSMPL), RD32(wb + W_SFREQ) ? "8000" : "11025", RD32(wb + W_BPS) ? "u-law" : "16-bit");
    }
}
void rt_wsBufDestroy(sh4_t* c) {
    for (int i = 0; i < nbufs; i++) if (bufs[i] == ARG(0)) { bufs[i] = bufs[--nbufs]; break; }
    WR8(ARG(0) + W_USE, 0);
}
void rt_wsBufStart(sh4_t* c) { mic_open(); WR8(ARG(0) + W_RECSTAT, WSD_STAT_REC); RET(0); }
void rt_wsBufStop(sh4_t* c) { WR8(ARG(0) + W_RECSTAT, WSD_STAT_STOP); RET(0); }
void rt_wsBufSetAmpGain(sh4_t* c) { WR32(ARG(0) + W_GAIN, ARG(1)); RET(0); }
/* The library hooks this to the Maple DMA interrupt (syChainAddHandler), which never fires here: the
 * port calls it once per frame (video.c). */
void rt_wsBufExecServer(sh4_t* c) {
    extern unsigned long g_frames; static unsigned long last = ~0ul;
    if (g_frames == last) return;
    last = g_frames;
    static int16_t tmp[2][4096];
    int n[2] = { -1, -1 };
    for (int i = 0; i < nbufs; i++) {
        uint32_t wb = bufs[i];
        if (RD8(wb + W_RECSTAT) != WSD_STAT_REC) continue;
        int k = RD32(wb + W_SFREQ) ? 1 : 0;
        if (n[k] < 0) n[k] = take(k, tmp[k], 4096);
        store(wb, tmp[k], n[k]);
    }
    for (int k = 0; k < 2; k++) if (n[k] < 0 && mic[k]) SDL_ClearAudioStream(mic[k]);   /* not recording: drop */
}
