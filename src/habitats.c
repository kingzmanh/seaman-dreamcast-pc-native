/* habitats.c - several Seaman habitats (save files) side by side, chosen from the game window's
 * "Save files" menu: Load (pick one, or start a new one; the game restarts into it) and Delete
 * (to the Recycle Bin, after a confirmation).
 * Layout: save\habitats\NN\ holds one habitat's memory card (vmu\A1);
 * save\current.txt names the habitat in use.
 * The "Microphone" menu picks the recording device (hle_mic.c; saved in save\mic.txt). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <SDL3/SDL.h>
#include <direct.h>
#include <stdio.h>
#include <string.h>
#include "hle.h"

extern char g_save_dir[512];
extern void mic_config(const char* file), mic_choose(const char* name);
extern const char* mic_choice(void);
extern int mic_list(char names[][256], int max);
static char save_root[512];               /* ...\save */
static int cur_id;                        /* habitat in use */
static int ids[100], nids;                /* existing habitats */
static HMENU menubar, m_load, m_del, m_mic;
static HWND hwnd;

enum { CMD_LOAD = 41000, CMD_NEW = 41200, CMD_DEL = 41300, CMD_MIC = 41500 };

static int dir_exists(const char* p) { DWORD a = GetFileAttributesA(p); return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY); }
static int file_exists(const char* p) { DWORD a = GetFileAttributesA(p); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
static void hab_dir(int id, char* out, size_t n) { snprintf(out, n, "%s\\habitats\\%02d", save_root, id); }

static void scan(void) {
    nids = 0;
    for (int id = 1; id < 100 && nids < 100; id++) { char p[600]; hab_dir(id, p, sizeof p); if (dir_exists(p)) ids[nids++] = id; }
}
/* "Habitat 2 - started 13 Dec 2026" (from the date of the habitat's VMU program file, written when it
 * was created), or "- new" before the game made one */
static void hab_name(int id, char* out, size_t n) {
    static const char* mon[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    char p[600]; hab_dir(id, p, sizeof p);
    char m[700]; snprintf(m, sizeof m, "%s\\vmu\\A1\\SM2000US._VM.meta", p);
    FILE* f = fopen(m, "r");
    int t, c, h, y = 0, mo = 0, d = 0;
    if (f) { if (fscanf(f, "%d %d %d %d %d %d", &t, &c, &h, &y, &mo, &d) != 6) y = 0; fclose(f); }
    char u[700]; snprintf(u, sizeof u, "%s\\vmu\\A1\\SM2000US.USR", p);
    if (y > 0 && mo >= 1 && mo <= 12 && file_exists(u)) snprintf(out, n, "Habitat %d - started %d %s %d", id, d, mon[mo - 1], y);
    else snprintf(out, n, "Habitat %d - new", id);
}
static void write_current(int id) {
    char p[600]; snprintf(p, sizeof p, "%s\\current.txt", save_root);
    FILE* f = fopen(p, "w"); if (f) { fprintf(f, "%d\n", id); fclose(f); }
}
static int new_habitat(void) {
    int id = 1; for (int i = 0; i < nids; i++) if (ids[i] >= id) id = ids[i] + 1;
    if (id > 99) return 0;
    char p[600]; hab_dir(id, p, sizeof p);
    char h[600]; snprintf(h, sizeof h, "%s\\habitats", save_root); _mkdir(h); _mkdir(p);
    scan();
    return id;
}

/* called by main() before anything reads the save folder */
void habitats_init(const char* root) {
    snprintf(save_root, sizeof save_root, "%s\\save", root);
    _mkdir(save_root);
    char habs[600]; snprintf(habs, sizeof habs, "%s\\habitats", save_root);
    scan();
    cur_id = 0;
    char cp[600]; snprintf(cp, sizeof cp, "%s\\current.txt", save_root);
    FILE* f = fopen(cp, "r"); if (f) { if (fscanf(f, "%d", &cur_id) != 1) cur_id = 0; fclose(f); }
    int ok = 0; for (int i = 0; i < nids; i++) if (ids[i] == cur_id) ok = 1;
    if (!ok) cur_id = nids ? ids[0] : new_habitat();
    write_current(cur_id);
    hab_dir(cur_id, g_save_dir, sizeof g_save_dir);
    { char mf[600]; snprintf(mf, sizeof mf, "%s\\mic.txt", save_root); mic_config(mf); }
    LOG("[habitats] %d habitat(s), using %02d (%s)\n", nids, cur_id, g_save_dir);
}

/* start this exe again (same arguments) and end this one: the game then boots into the chosen habitat */
static void restart_game(void) {
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(NULL, exe, MAX_PATH);
    STARTUPINFOW si = { sizeof si }; PROCESS_INFORMATION pi;
    if (CreateProcessW(exe, GetCommandLineW(), NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) { CloseHandle(pi.hThread); CloseHandle(pi.hProcess); }
    LOG("[habitats] restarting into habitat %02d\n", cur_id);
    { extern FILE* g_log; if (g_log) fflush(g_log); }
    SDL_Quit();
    ExitProcess(0);
}
static int ask(const char* text) {
    if (getenv("SEAMAN_HAB_YES")) return 1;   /* test runs: no confirmation box */
    return MessageBoxA(hwnd, text, "Seaman - Save files", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
}

static void rebuild_menus(void) {
    scan();
    while (GetMenuItemCount(m_load) > 0) DeleteMenu(m_load, 0, MF_BYPOSITION);
    while (GetMenuItemCount(m_del) > 0) DeleteMenu(m_del, 0, MF_BYPOSITION);
    char name[200], label[260];
    for (int i = 0; i < nids; i++) {
        hab_name(ids[i], name, sizeof name);
        snprintf(label, sizeof label, "%s%s", name, ids[i] == cur_id ? "   (playing)" : "");
        AppendMenuA(m_load, MF_STRING | (ids[i] == cur_id ? MF_CHECKED : 0), CMD_LOAD + ids[i], label);
        AppendMenuA(m_del, MF_STRING, CMD_DEL + ids[i], label);
    }
    AppendMenuA(m_load, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m_load, MF_STRING, CMD_NEW, "New habitat");
    snprintf(label, sizeof label, "&Load  (%d save file%s)", nids, nids == 1 ? "" : "s");
    MENUITEMINFOA mi = { sizeof mi }; mi.fMask = MIIM_STRING; mi.dwTypeData = label;
    SetMenuItemInfoA(GetSubMenu(menubar, 0), 0, TRUE, &mi);
}

/* "Microphone": the Windows default, then every recording device, the one in use ticked */
static char mics[32][256]; static int nmics;

static void add_mic(UINT flags, UINT id, const char* text) {      /* UTF-8, and & shown as itself */
    wchar_t w[300], e[600]; int k = 0;
    MultiByteToWideChar(CP_UTF8, 0, text, -1, w, 300); w[299] = 0;
    for (int i = 0; w[i]; i++) { if (w[i] == '&') e[k++] = '&'; e[k++] = w[i]; }
    e[k] = 0;
    AppendMenuW(m_mic, MF_STRING | flags, id, e);
}
static void rebuild_mic_menu(void) {
    while (GetMenuItemCount(m_mic) > 0) DeleteMenu(m_mic, 0, MF_BYPOSITION);
    nmics = mic_list(mics, 32);
    const char *want = mic_choice(), *def = SDL_GetAudioDeviceName(SDL_AUDIO_DEVICE_DEFAULT_RECORDING);
    char t[300]; int seen = !want[0];
    if (def) snprintf(t, sizeof t, "Windows default (%s)", def); else snprintf(t, sizeof t, "Windows default");
    add_mic(want[0] ? 0 : MF_CHECKED, CMD_MIC, t);
    AppendMenuA(m_mic, MF_SEPARATOR, 0, NULL);
    for (int i = 0; i < nmics; i++) {
        int me = !seen && !strcmp(mics[i], want); if (me) seen = 1;
        add_mic(me ? MF_CHECKED : 0, CMD_MIC + 1 + i, mics[i]);
    }
    if (!seen) { snprintf(t, sizeof t, "%s   (not connected)", want); add_mic(MF_CHECKED | MF_GRAYED, CMD_MIC + 99, t); }
}

static void command(int id) {
    char msg[400], name[200];
    if (id >= CMD_MIC) {
        int i = id - CMD_MIC - 1;
        if (i < 0) mic_choose(""); else if (i < nmics) mic_choose(mics[i]);
        rebuild_mic_menu();
        return;
    }
    if (id == CMD_NEW) {
        if (!ask("Start a new habitat? The game restarts; the current habitat stays in the list.")) return;
        int nid = new_habitat(); if (!nid) return;
        cur_id = nid; write_current(cur_id); restart_game();
    } else if (id >= CMD_LOAD && id < CMD_LOAD + 100) {
        int h = id - CMD_LOAD; if (h == cur_id) return;
        hab_name(h, name, sizeof name);
        snprintf(msg, sizeof msg, "Load \"%s\"? The game restarts.", name);
        if (!ask(msg)) return;
        cur_id = h; write_current(cur_id); restart_game();
    } else if (id >= CMD_DEL && id < CMD_DEL + 100) {
        int h = id - CMD_DEL;
        hab_name(h, name, sizeof name);
        snprintf(msg, sizeof msg, "Delete \"%s\"?\n\nIt goes to the Recycle Bin.%s", name, h == cur_id ? "\nIt is the habitat you are playing: the game restarts with a new habitat." : "");
        if (!ask(msg)) return;
        char p[600]; hab_dir(h, p, sizeof p);
        char from[610]; memset(from, 0, sizeof from); snprintf(from, sizeof from - 2, "%s", p);   /* double-0 ended */
        SHFILEOPSTRUCTA op = { 0 };
        op.hwnd = hwnd; op.wFunc = FO_DELETE; op.pFrom = from; op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT;
        if (SHFileOperationA(&op) != 0 || dir_exists(p)) { MessageBoxA(hwnd, "Could not delete that habitat.", "Seaman - Save files", MB_ICONERROR); return; }
        LOG("[habitats] habitat %02d moved to the Recycle Bin\n", h);
        scan();
        if (h == cur_id) { int nid = new_habitat(); if (!nid) return; cur_id = nid; write_current(cur_id); restart_game(); }
    }
}

/* chained with Windows' subclass mechanism (SDL uses it too), so both handlers see every message */
static LRESULT CALLBACK subproc(HWND w, UINT m, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    if (m == WM_INITMENUPOPUP && (HMENU)wp == GetSubMenu(menubar, 0)) rebuild_menus();
    if (m == WM_INITMENUPOPUP && (HMENU)wp == m_mic) rebuild_mic_menu();
    if (m == WM_COMMAND && HIWORD(wp) == 0 && LOWORD(wp) >= CMD_LOAD && LOWORD(wp) < CMD_MIC + 100) { command(LOWORD(wp)); return 0; }
    return DefSubclassProc(w, m, wp, lp);
}

/* the menu bar on the game window (hidden in fullscreen) */
void habitats_attach(SDL_Window* win) {
    if (getenv("SEAMAN_SAVE")) return;       /* test runs on a fixed folder: no menu */
    hwnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(win), SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL);
    if (!hwnd) return;
    menubar = CreateMenu();
    HMENU files = CreatePopupMenu();
    m_load = CreatePopupMenu(); m_del = CreatePopupMenu();
    AppendMenuA(files, MF_POPUP, (UINT_PTR)m_load, "&Load");
    AppendMenuA(files, MF_POPUP, (UINT_PTR)m_del, "&Delete");
    AppendMenuA(menubar, MF_POPUP, (UINT_PTR)files, "&Save files");
    m_mic = CreatePopupMenu();
    AppendMenuA(menubar, MF_POPUP, (UINT_PTR)m_mic, "&Microphone");
    rebuild_menus();
    rebuild_mic_menu();
    SetMenu(hwnd, menubar);

}
/* hooked once the game runs: SDL finishes setting up its window procedure after creating the window */
void habitats_tick(void) {
    static int frames, hooked;
    if (!hwnd || hooked || ++frames < 30) return;
    hooked = 1;
    BOOL ok = SetWindowSubclass(hwnd, subproc, 0x5EA, 0);
    LOG("[habitats] menu handler on window %p: %s\n", (void*)hwnd, ok ? "ok" : "FAILED"); { extern FILE* g_log; if (g_log) fflush(g_log); }
}
void habitats_fullscreen(int full) { if (hwnd && menubar) SetMenu(hwnd, full ? NULL : menubar); }
