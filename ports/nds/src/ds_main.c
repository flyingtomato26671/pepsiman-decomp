/* DS boot layer. M1: runs the game's main() on stubs and shows its state. */
#include <nds.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include "ds_port.h"

extern int pepsi_main(void); /* the game's main(), renamed at compile time */
extern unsigned short gGameMode, gSubStep;
extern unsigned int gFrameCount;
extern int gTimInfo; /* the game reads a TimInfo through this word; it is 0 on the PlayStation,
                      * which makes the struct live at address 0 (kernel scratch) */
static unsigned char s_timInfo[64] __attribute__((aligned(4)));

extern volatile unsigned g_dsStage;
extern unsigned g_gsNullSort[8][8];
extern int g_gsDbg[40];
unsigned g_prof[4];
/* a free-running 32-bit tick counter on timers 2+3 (33.5 MHz) */
unsigned dsProfNow(void) { return ((unsigned)TIMER3_DATA << 16) | TIMER2_DATA; }
static void profInit(void)
{
    TIMER2_DATA = 0; TIMER3_DATA = 0;
    TIMER2_CR = TIMER_ENABLE | TIMER_DIV_1;
    TIMER3_CR = TIMER_ENABLE | TIMER_CASCADE;
}
static unsigned s_vbl;
static uint8_t *s_pad; /* the game's pad buffer: two ports of 0x22 bytes (PadInitDirect) */

void dsPadSetBuffer(uint8_t *buf) { s_pad = buf; }

/* DS keys -> a PlayStation digital pad: byte 2/3 are the buttons, active low */
static void dsPadPoll(void)
{
    unsigned k, b2 = 0xFF, b3 = 0xFF;
    uint8_t *p = s_pad;
    if (!p)
        return;
    scanKeys();
    k = keysHeld();
    {
        unsigned d = keysDown();
        if ((k & KEY_L) && (k & KEY_R)) {
            if (d & KEY_SELECT) g_dsNatOn = !g_dsNatOn;           /* L+R+SELECT: hardware 3D on/off */
            if (d & KEY_START) g_dsNatCull = (g_dsNatCull + 1) % 3; /* L+R+START: cull front/back/none */
            if (d & (KEY_SELECT | KEY_START)) k &= ~(KEY_SELECT | KEY_START);
        }
    }
    if (k & KEY_SELECT) b2 &= ~0x01;
    if (k & KEY_START)  b2 &= ~0x08;
    if (k & KEY_UP)     b2 &= ~0x10;
    if (k & KEY_RIGHT)  b2 &= ~0x20;
    if (k & KEY_DOWN)   b2 &= ~0x40;
    if (k & KEY_LEFT)   b2 &= ~0x80;
    if (k & KEY_L)      b3 &= ~0x04; /* L1 */
    if (k & KEY_R)      b3 &= ~0x08; /* R1 */
    if (k & KEY_X)      b3 &= ~0x10; /* triangle */
    if (k & KEY_A)      b3 &= ~0x20; /* circle */
    if (k & KEY_B)      b3 &= ~0x40; /* cross */
    if (k & KEY_Y)      b3 &= ~0x80; /* square */
    p[0] = 0;
    p[1] = 0x41; /* digital pad, 2 words */
    p[2] = b2;
    p[3] = b3;
    p[4] = p[5] = p[6] = p[7] = 0x80;
    memset(p + 0x22, 0xFF, 0x22); /* port 2: nothing connected */
}

static char s_log[96];

void dsPortWaitVBlank(int n)
{
    while (n-- > 0) {
        unsigned w0 = dsProfNow();
        swiWaitForVBlank();
        g_prof[3] += dsProfNow() - w0;
        s_vbl++;
        dsPadPoll();
    }
    if ((s_vbl & 15) == 0) {
        printf("\x1b[4;0Hmode %-3u sub %-3u frame %-6u   \n", (unsigned)gGameMode, (unsigned)gSubStep, gFrameCount);
        printf("vbl %u\n", s_vbl);
        unsigned r, sc; int l;
        dsDiscStats(&r, &sc, &l);
        printf("disc reads %u sectors %u last %d\n", r, sc, l);
        printf("gx stage %u\n", g_dsStage);
        {
            int t, c, shown = 0;
            printf("no handler:");
            for (t = 0; t < 8 && shown < 4; t++)
                for (c = 0; c < 8 && shown < 4; c++)
                    if (g_gsNullSort[t][c]) { printf(" %d/%d:%u", t, c, g_gsNullSort[t][c]); shown++; }
            printf("          \n");
            printf("T %d %d %d  R %d %d %d %d %d  \n", g_gsDbg[0], g_gsDbg[1], g_gsDbg[2], g_gsDbg[3], g_gsDbg[4], g_gsDbg[5], g_gsDbg[6], g_gsDbg[7]);
            printf("v0 %d %d %d -> %d %d z%d  \n", g_gsDbg[8], g_gsDbg[9], g_gsDbg[10], g_gsDbg[11], g_gsDbg[12], g_gsDbg[13]);
            printf("v1 %d %d %d -> %d %d z%d  \n", g_gsDbg[14], g_gsDbg[15], g_gsDbg[16], g_gsDbg[17], g_gsDbg[18], g_gsDbg[19]);
            {
                static unsigned lastF, lastP[4];
                printf("ms: sort %u draw %u tex %u  fr %u    \n", (g_prof[0] - lastP[0]) / 33513, (g_prof[1] - lastP[1]) / 33513,
                       (g_prof[2] - lastP[2]) / 33513, (unsigned)gFrameCount - lastF);
                lastF = gFrameCount; lastP[0] = g_prof[0]; lastP[1] = g_prof[1]; lastP[2] = g_prof[2];
            }
            printf("nat %d cull %d: grp %u poly %u 2d %u refused %u   \n", g_dsNatOn, g_dsNatCull, g_dsNatStat[0], g_dsNatStat[1], g_dsNatStat[2], g_dsNatStat[3]);
        }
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

int main(void)
{
    defaultExceptionHandler(); /* a crash prints pc, lr, the address and the registers */
    /* bottom screen console on bank H: banks A-E belong to the 3D engine */
    videoSetModeSub(MODE_0_2D);
    vramSetBankH(VRAM_H_SUB_BG);
    consoleInit(NULL, 0, BgType_Text4bpp, BgSize_T_256x256, 8, 0, false, true);
    dsGxInit(); /* top screen: the 3D engine */
    gTimInfo = (int)s_timInfo;
    profInit();
    printf("Pepsiman DS port\nM1: game main() on stubs\n");
    pepsi_main();
    printf("main() returned\n");
    for (;;)
        swiWaitForVBlank();
    return 0;
}
