/* video.c - window, OpenGL context, frame pacing. SEAMAN_HIDDEN=1: window never shown (test runs). */
#include <stdlib.h>
#include <SDL3/SDL.h>
#include "hle.h"

static SDL_Window* win;
static SDL_GLContext glc;
static Uint64 next_frame_ns;
int g_hidden;
unsigned long g_frames;
void (*g_frame_hook)(void);

void video_init(void) {
    g_hidden = getenv("SEAMAN_HIDDEN") && atoi(getenv("SEAMAN_HIDDEN"));
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) { LOG("SDL_Init: %s\n", SDL_GetError()); exit(2); }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);           /* 4.3 for the per-pixel sort; 3.3 is enough otherwise */
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON, "1");          /* window/taskbar icon = the exe icon (seaman.rc) */
    SDL_SetHint(SDL_HINT_WINDOWS_INTRESOURCE_ICON_SMALL, "1");
    win = SDL_CreateWindow("Seaman", 1280, 960, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | (g_hidden ? SDL_WINDOW_HIDDEN : 0));
    if (!win) { LOG("SDL_CreateWindow: %s\n", SDL_GetError()); exit(2); }
    { void habitats_attach(SDL_Window*); habitats_attach(win); }       /* Save files menu */
    glc = SDL_GL_CreateContext(win);
    if (!glc) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        glc = SDL_GL_CreateContext(win);
    }
    if (!glc) { LOG("GL context: %s\n", SDL_GetError()); exit(2); }
    SDL_GL_SetSwapInterval(0);
    extern void render_init(void);
    render_init();
    next_frame_ns = SDL_GetTicksNS();
}

SDL_Window* video_window(void) { return win; }

/* window events: close, and Alt+Enter toggles fullscreen (borderless, desktop resolution) */
static void handle_event(const SDL_Event* e) {
    if (e->type == SDL_EVENT_QUIT) g_quit = 1;
    if ((e->type == SDL_EVENT_AUDIO_DEVICE_ADDED || e->type == SDL_EVENT_AUDIO_DEVICE_REMOVED) && e->adevice.recording) { void mic_devices_changed(void); mic_devices_changed(); }
    if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat && (e->key.key == SDLK_RETURN || e->key.key == SDLK_KP_ENTER) && (e->key.mod & SDL_KMOD_ALT)) {
        int full = (SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN) != 0;
        void habitats_fullscreen(int); habitats_fullscreen(!full);
        SDL_SetWindowFullscreen(win, !full);
    }
}

/* show the picture without waiting (the game paces itself on the vertical blank interrupt) */
/* SEAMAN_TRACEFRAME=n: log every function entered during frame n, with counts */
static void trace_frame(void) {
    extern volatile int sh4_trace_on; extern uint32_t sh4_trace_addr[16384], sh4_trace_count[16384];
    const char* t = getenv("SEAMAN_TRACEFRAME");
    if (!t) return;
    unsigned long n = (unsigned long)atol(t);
    if (g_frames + 1 == n) { memset(sh4_trace_addr, 0, sizeof sh4_trace_addr); sh4_trace_on = 1; }
    if (g_frames == n + 59 && sh4_trace_on) {
        sh4_trace_on = 0;
        FILE* f = fopen("trace_frame.txt", "w");
        for (int i = 0; i < 16384; i++) if (sh4_trace_addr[i]) fprintf(f, "%08X %u\n", sh4_trace_addr[i], sh4_trace_count[i]);
        fclose(f);
        LOG("[trace] frame %lu written to trace_frame.txt\n", n);
    }
}

void video_present(void) {
    trace_frame();
    SDL_Event e;
    while (SDL_PollEvent(&e)) handle_event(&e);
    { extern void render_present(int, int); int w, h; SDL_GetWindowSizeInPixels(win, &w, &h); render_present(w, h); }
    SDL_GL_SwapWindow(win);
    g_frames++;
    pad_poll();
    { extern void rt_wsBufExecServer(sh4_t*); rt_wsBufExecServer(NULL); }   /* microphone samples to the game */
    if (g_frame_hook) g_frame_hook();
    { void habitats_tick(void); habitats_tick(); }   /* Save files menu */
    {   /* SEAMAN_PROFILE=1: every 2 s, frames per second and where the time went */
        static int on = -1; if (on < 0) on = getenv("SEAMAN_PROFILE") != 0;
        static uint64_t t_last; static unsigned long f_last;
        extern uint64_t g_prof_render_ns, g_prof_tex_ns, g_prof_tris, g_prof_texups, g_prof_snd_ns;
        uint64_t now = SDL_GetTicksNS();
        if (on && !t_last) { t_last = now; f_last = g_frames; }
        if (on && now - t_last >= 2000000000ull) {
            double s = (now - t_last) / 1e9; unsigned long fr = g_frames - f_last;
            LOG("[prof] frame %lu: %.1f fps | per frame: render %.2f ms (textures %.2f ms, %.1f uploads), sound %.2f ms, %.0f tris\n", g_frames, fr / s,
                g_prof_render_ns / 1e6 / fr, g_prof_tex_ns / 1e6 / fr, (double)g_prof_texups / fr, g_prof_snd_ns / 1e6 / fr, (double)g_prof_tris / fr);
            g_prof_render_ns = g_prof_tex_ns = g_prof_tris = g_prof_texups = g_prof_snd_ns = 0; t_last = now; f_last = g_frames;
        }
    }
    if (g_quit) { LOG("quit after %lu frames\n", g_frames); SDL_Quit(); exit(0); }
    {   /* SEAMAN_RAMDUMP=frame: main RAM to ram.bin */
        const char* rd = getenv("SEAMAN_RAMDUMP");
        if (rd && g_frames == (unsigned long)atol(rd)) { extern uint8_t* sh4_ram; FILE* f = fopen("ram.bin", "wb"); if (f) { fwrite(sh4_ram, 1, 16u << 20, f); fclose(f); } }
    }
    {   /* SEAMAN_HEARLOG=1: the speech recogniser's state, word list, last recognised word and mic level */
        static int hl = -1; if (hl < 0) hl = getenv("SEAMAN_HEARLOG") != NULL;
        if (hl) {
            extern int g_mic_peak;
            static uint32_t old[6]; static int secpk;
            uint32_t v[6] = { RD32(0x8C2791B8), RD32(0x8C279248), RD32(0x8C279284), RD32(0x8C279250), RD32(0x8C27924C), RD32(0x8C2791BC) };
            if (g_mic_peak > secpk) secpk = g_mic_peak;
            g_mic_peak = 0;
            if (g_frames % 300 == 0) { LOG("[hear] f%lu t%llu mic level %d\n", g_frames, (unsigned long long)SDL_GetTicks() / 1000, secpk); secpk = 0; }
            if (memcmp(v, old, sizeof v)) {
                char w[64]; for (int i = 0; i < 63; i++) { w[i] = (char)RD8(0x8C2791C8 + i); if (!w[i]) break; } w[63] = 0;
                LOG("[hear] f%lu engine %u listen %u busy %u result? %u id %08X '%s'\n", g_frames, v[0], v[1], v[2], v[4], v[5], w);
                if (v[3] != old[3] && v[3]) {
                    uint32_t n = RD32(0x8C279254); LOG("[hear] f%lu word list (%u):", g_frames, n);
                    for (uint32_t k = 0; k < n && k < 60; k++) { uint32_t q = RD32(v[3] + k * 4); LOG(" "); for (int i = 0; i < 40; i++) { char ch = (char)RD8(q + i); if (!ch) break; LOG("%c", ch); } LOG(","); }
                    LOG("\n");
                }
                memcpy(old, v, sizeof v);
            }
        }
    }
    const char* lim = getenv("SEAMAN_FRAMES");
    if (lim && g_frames >= (unsigned long)atol(lim)) {
        extern unsigned long g_g2_bytes_by_region[64]; void snd_report(void); snd_report();
        for (int i = 0; i < 64; i++) if (g_g2_bytes_by_region[i]) LOG("[g2] sound RAM %05X..: %lu bytes\n", i << 15, g_g2_bytes_by_region[i]);
        LOG("frame limit %lu reached\n", g_frames); SDL_Quit(); exit(0);
    }
}

void video_frame(void) {
    extern sh4_t* sh4_cur;
    SDL_Event e;
    while (SDL_PollEvent(&e)) handle_event(&e);
    { extern void render_present(int, int); int w, h; SDL_GetWindowSizeInPixels(win, &w, &h); render_present(w, h); }
    SDL_GL_SwapWindow(win);
    g_frames++;
    pad_poll();
    /* 59.94 Hz */
    { extern volatile int g_speed; next_frame_ns += 16683350 / (g_speed > 0 ? g_speed : 1); }
    Uint64 now = SDL_GetTicksNS();
    if (next_frame_ns > now) SDL_DelayPrecise(next_frame_ns - now);
    else if (now - next_frame_ns > 100000000) next_frame_ns = now;
    if (g_quit) { LOG("quit after %lu frames\n", g_frames); SDL_Quit(); exit(0); }
    const char* lim = getenv("SEAMAN_FRAMES");
    if (lim && g_frames >= (unsigned long)atol(lim)) { LOG("frame limit %lu reached\n", g_frames); SDL_Quit(); exit(0); }
}
