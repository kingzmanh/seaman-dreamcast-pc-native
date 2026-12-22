/* hle_pad.c - native replacement of the Shinobi peripheral library (pd*): controllers from SDL3
 * gamepads and the keyboard. The game reads PDS_PERIPHERAL structures we keep in guest memory. */
#include <SDL3/SDL.h>
#include "hle.h"

/* PDS_PERIPHERAL (48 bytes): id, support, on, off, press, release, u16 r, l, s16 x1, y1, x2, y2,
 * name, extend, old, info (+48) */
#define PDD_DGT_TA (1 << 2)
#define PDD_DGT_TB (1 << 1)
#define PDD_DGT_TX (1 << 10)
#define PDD_DGT_TY (1 << 9)
#define PDD_DGT_ST (1 << 3)
#define PDD_DGT_KU (1 << 4)
#define PDD_DGT_KD (1 << 5)
#define PDD_DGT_KL (1 << 6)
#define PDD_DGT_KR (1 << 7)
#define PDD_DGT_TL (1 << 17)
#define PDD_DGT_TR (1 << 16)
#define SUPPORT    0x003F070Eu   /* A B X Y Start, D-pad, analog L R X1 Y1 */

static SDL_Gamepad* pad;
static uint32_t last_on;

static uint32_t periph(int port) { return GUEST_PAD_BASE + port * 64; }

void pad_poll(void) {
    if (pad && !SDL_GamepadConnected(pad)) {   /* unplugged / Bluetooth drop: forget it so a reconnect is picked up */
        SDL_CloseGamepad(pad);
        pad = NULL;
    }
    static unsigned look;
    if (!pad && (look++ % 30) == 0) {           /* look for a (re)connected pad twice a second */
        int n = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&n);
        if (ids && n > 0) pad = SDL_OpenGamepad(ids[0]);
        SDL_free(ids);
    }
    const bool* k = SDL_GetKeyboardState(NULL);
    uint32_t on = 0;
    int ax = 0, ay = 0, lt = 0, rt = 0;
    if (k[SDL_SCANCODE_RETURN] && !k[SDL_SCANCODE_LALT] && !k[SDL_SCANCODE_RALT]) on |= PDD_DGT_ST;   /* Alt+Enter = fullscreen, not Start */
    if (k[SDL_SCANCODE_Z]) on |= PDD_DGT_TA;
    int ff = k[SDL_SCANCODE_SPACE];          /* fast-forward (gametime.c) */
    if (k[SDL_SCANCODE_X] || k[SDL_SCANCODE_BACKSPACE]) on |= PDD_DGT_TB;
    if (k[SDL_SCANCODE_A]) on |= PDD_DGT_TX;
    if (k[SDL_SCANCODE_S]) on |= PDD_DGT_TY;
    if (k[SDL_SCANCODE_UP]) on |= PDD_DGT_KU;
    if (k[SDL_SCANCODE_DOWN]) on |= PDD_DGT_KD;
    if (k[SDL_SCANCODE_LEFT]) on |= PDD_DGT_KL;
    if (k[SDL_SCANCODE_RIGHT]) on |= PDD_DGT_KR;
    if (k[SDL_SCANCODE_Q]) lt = 255;
    if (k[SDL_SCANCODE_W]) rt = 255;
    if (pad) {
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH)) on |= PDD_DGT_TA;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST)) on |= PDD_DGT_TB;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_WEST)) on |= PDD_DGT_TX;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_NORTH)) on |= PDD_DGT_TY;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START)) on |= PDD_DGT_ST;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_STICK)) ff = 1;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP)) on |= PDD_DGT_KU;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN)) on |= PDD_DGT_KD;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT)) on |= PDD_DGT_KL;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) on |= PDD_DGT_KR;
        ax = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX) / 256;
        ay = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY) / 256;
        lt = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 128;
        rt = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 128;
    }
    /* scripted input for test runs: SEAMAN_INPUT=frame:buttons,... (buttons: A B X Y S U D L R, - = none) */
    {
        extern unsigned long g_frames;
        static uint32_t script_on; static int script_ax, script_ay, script_lt, script_rt, script_ff;
        const char* sc = getenv("SEAMAN_INPUT");
        if (sc) {
            const char* p = sc;
            while (*p) {
                unsigned long f = strtoul(p, (char**)&p, 10);
                if (*p != ':') break;
                p++;
                uint32_t b = 0; int sax = 0, say = 0, slt = 0, srt = 0, sff = 0;
                while (*p && *p != ',') {
                    switch (*p) {
                    case 'A': b |= PDD_DGT_TA; break; case 'B': b |= PDD_DGT_TB; break;
                    case 'X': b |= PDD_DGT_TX; break; case 'Y': b |= PDD_DGT_TY; break;
                    case 'S': b |= PDD_DGT_ST; break; case 'U': b |= PDD_DGT_KU; break;
                    case 'D': b |= PDD_DGT_KD; break; case 'L': b |= PDD_DGT_KL; break;
                    case 'R': b |= PDD_DGT_KR; break;
                    case '<': sax = -127; break; case '>': sax = 127; break;     /* analog stick */
                    case '^': say = -127; break; case 'v': say = 127; break;
                    case 'l': slt = 255; break; case 'r': srt = 255; break;      /* triggers */
                    case 'F': sff = 1; break;                                       /* fast-forward */
                    }
                    p++;
                }
                if (*p == ',') p++;
                if (f == g_frames) { script_on = b; script_ax = sax; script_ay = say; script_lt = slt; script_rt = srt; script_ff = sff; }
            }
            on |= script_on;
            if (script_ax) ax = script_ax; if (script_ay) ay = script_ay;
            if (script_lt) lt = script_lt; if (script_rt) rt = script_rt;
            if (script_ff) ff = 1;
        }
    }
    { void game_speed_key(int); game_speed_key(ff); }
    if (lt > 200) on |= PDD_DGT_TL;
    if (rt > 200) on |= PDD_DGT_TR;
    uint32_t p = periph(0);
    WR32(p + 0, 1);                       /* id: controller present */
    WR32(p + 4, SUPPORT);
    WR32(p + 8, on);
    WR32(p + 12, ~on);
    WR32(p + 16, on & ~last_on);
    WR32(p + 20, last_on & ~on);
    WR16(p + 24, (uint32_t)rt); WR16(p + 26, (uint32_t)lt);
    WR16(p + 28, (uint32_t)(int16_t)ax); WR16(p + 30, (uint32_t)(int16_t)ay);
    WR16(p + 32, 0); WR16(p + 34, 0);
    last_on = on;
}

/* PDS_PERIPHERALINFO for the pad (type, reserved[3], is_root, area, dir[2], name[32], license[64], power) */
#define PAD_INFO (GUEST_PAD_BASE + 24 * 64)
void rt_pdInitPeripheral(sh4_t* c) {
    LOG("[pd] pdInitPeripheral(logic %u)\n", ARG(0));
    for (int i = 0; i < 24; i++) for (int k = 0; k < 64; k += 4) WR32(periph(i) + k, 0);
    for (int k = 0; k < 120; k += 4) WR32(PAD_INFO + k, 0);
    WR32(PAD_INFO, 1);                          /* PDD_DEVTYPE_CONTROLLER */
    WR8(PAD_INFO + 16, 1); WR8(PAD_INFO + 17, 0xFF);
    const char* nm = "Dreamcast Controller";
    for (int i = 0; nm[i]; i++) WR8(PAD_INFO + 20 + i, (uint8_t)nm[i]);
    for (int i = 0; i < 24; i++) { WR32(periph(i) + 36, PAD_INFO + 20); WR32(periph(i) + 48, PAD_INFO); }
    pad_poll();
}
void rt_pdExitPeripheral(sh4_t* c) { }
void rt_pdExecPeripheralServer(sh4_t* c) { }
void rt_pdGetPeripheral(sh4_t* c) {
    static uint32_t seen;
    if (ARG(0) < 32 && !(seen & (1u << ARG(0)))) { seen |= 1u << ARG(0); LOG("[pd] pdGetPeripheral(port %u) pr %08X\n", ARG(0), c->pr); }
    RET(periph(ARG(0) < 24 ? ARG(0) : 0));
}
/* per port: A0 controller, A1 memory card (storage + LCD + clock), A2 microphone; others empty */
#define INFO_CARD (PAD_INFO + 120)
#define INFO_MIC  (PAD_INFO + 240)
#define INFO_NONE (PAD_INFO + 360)
static void make_info(uint32_t a, uint32_t type, const char* nm) {
    for (int k = 0; k < 120; k += 4) WR32(a + k, 0);
    WR32(a, type); WR8(a + 16, a == INFO_NONE ? 0 : 1); WR8(a + 17, 0xFF);
    for (int i = 0; nm[i]; i++) WR8(a + 20 + i, (uint8_t)nm[i]);
}
void rt_pdGetPeripheralInfo(sh4_t* c) {
    static int made;
    if (!made) { made = 1; make_info(INFO_CARD, 0x0E, "Visual Memory"); make_info(INFO_MIC, 0x10, "Microphone"); make_info(INFO_NONE, 0, ""); }
    uint32_t port = ARG(0);
    RET(port == 0 ? PAD_INFO : port == 1 ? INFO_CARD : port == 2 ? INFO_MIC : INFO_NONE);
}
void rt_pdGetPeripheralError(sh4_t* c) { RET(0); }

/* ---- the Visual Memory's screen (48 x 32, 1 bit per pixel): kept for an on-screen copy */
uint8_t g_vmu_lcd[192];
int g_vmu_lcd_new;
void rt_pdLcdGetDirection(sh4_t* c) { RET(0); }
void rt_pdVmsLcdIsReady(sh4_t* c) { RET(1); }
void rt_pdVmsLcdWrite(sh4_t* c) {           /* (port, data, flag) */
    uint32_t data = ARG(1);
    if (SH4_RAM_HIT(data)) for (int i = 0; i < 192; i++) g_vmu_lcd[i] = (uint8_t)RD8(data + i);
    g_vmu_lcd_new = 1;
    RET(0);
}
