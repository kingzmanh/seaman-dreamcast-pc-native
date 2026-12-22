/* temporary: log the sound library's PCM stream calls (wrappers call the library's own code) */
#include "hle.h"
#define WRAP(name, addr) void f_##addr(sh4_t* c); \
    void rt_log_##name(sh4_t* c) { static int n; uint32_t a0 = ARG(0), a1 = ARG(1), a2 = ARG(2), a3 = ARG(3), s0 = STKARG(0), s1 = STKARG(1); \
        f_##addr(c); if (n++ < 400) { extern unsigned long g_frames; LOG("[pstm] f%lu %s(%08X %08X %08X %08X | %08X %08X) -> %08X\n", g_frames, #name, a0, a1, a2, a3, s0, s1, c->r[0]); } }
WRAP(sdPstmOpenPortMw, 8C2675D8)
WRAP(sdPstmOpenPort, 8C267470)
WRAP(sdPstmPlayMw, 8C26784C)
WRAP(sdPstmPlay, 8C267740)
WRAP(sdPstmGetCurAdrMw, 8C266E20)
WRAP(sdPstmStopMw, 8C267FDC)
WRAP(sdPstmSetVolMw, 8C267F20)
WRAP(sdPstmSetPanMw, 8C267CC0)
WRAP(sdPstmSetBasePrmMw, 8C27359C)
WRAP(sdPstmResetPrmMw, 8C267908)
WRAP(sdPstmSetUseChMw, 8C267E48)
WRAP(sdMemBlkTransfer, 8C265FF4)
WRAP(sdMemBlkSetPrm, 8C265EA0)
