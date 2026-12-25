/* DS boot layer. M1: runs the game's main() on stubs and shows its state. */
#include <nds.h>
#include <stdio.h>
#include <stdarg.h>
#include "ds_port.h"

extern int pepsi_main(void); /* the game's main(), renamed at compile time */
extern unsigned short gGameMode, gSubStep;
extern unsigned int gFrameCount;
extern int gTimInfo; /* the game reads a TimInfo through this word; it is 0 on the PlayStation,
                      * which makes the struct live at address 0 (kernel scratch) */
static unsigned char s_timInfo[64] __attribute__((aligned(4)));

static unsigned s_vbl;
static char s_log[96];

void dsPortWaitVBlank(int n)
{
    while (n-- > 0) {
        swiWaitForVBlank();
        s_vbl++;
    }
    if ((s_vbl & 15) == 0) {
        printf("\x1b[4;0Hmode %-3u sub %-3u frame %-6u   \n", (unsigned)gGameMode, (unsigned)gSubStep, gFrameCount);
        printf("vbl %u\n", s_vbl);
        unsigned r, sc; int l;
        dsDiscStats(&r, &sc, &l);
        printf("disc reads %u sectors %u last %d\n", r, sc, l);
        if (s_log[0])
            printf("text: %-24.24s\n", s_log);
    }
}
unsigned dsPortVBlankCount(void) { return s_vbl; }

void dsPortLog(const char *fmt, va_list ap)
{
    char t[96];
    vsnprintf(t, sizeof t, fmt, ap);
    if (t[0] && t[0] != '\n')
        snprintf(s_log, sizeof s_log, "%s", t);
}

extern volatile unsigned g_dsStage, g_dsStageArg[4];
static void vblHandler(void)
{
    printf("\x1b[12;0Hgx stage %u  img %u %u %u %u   \n", g_dsStage, g_dsStageArg[0], g_dsStageArg[1],
           g_dsStageArg[2], g_dsStageArg[3]);
}

int main(void)
{
    defaultExceptionHandler(); /* a crash prints pc, lr, the address and the registers */
    /* bottom screen console on bank H: banks A-E belong to the 3D engine */
    videoSetModeSub(MODE_0_2D);
    vramSetBankH(VRAM_H_SUB_BG);
    consoleInit(NULL, 0, BgType_Text4bpp, BgSize_T_256x256, 8, 0, false, true);
    dsGxInit(); /* top screen: the 3D engine */
    gTimInfo = (int)s_timInfo;
    irqSet(IRQ_VBLANK, vblHandler);
    irqEnable(IRQ_VBLANK);
    printf("Pepsiman DS port\nM1: game main() on stubs\n");
    pepsi_main();
    printf("main() returned\n");
    for (;;)
        swiWaitForVBlank();
    return 0;
}
