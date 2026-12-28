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
unsigned g_prof[12];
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
            if (d & KEY_X) g_dsDry = (g_dsDry + 1) & 3;                     /* L+R+X: send nothing to the geometry engine (timing) */
            if (d & KEY_SELECT) g_dsNatOn = !g_dsNatOn;           /* L+R+SELECT: hardware 3D on/off */
            if (d & KEY_DOWN) g_dsFx = (g_dsFx + 1) % 3;          /* L+R+down: effects: all / no reflections / no lighting */
            if (d & KEY_UP) g_dsFine = !g_dsFine;                 /* L+R+up: fine timing of the lit path */
            if (d & KEY_A) g_dsHwLit = !g_dsHwLit;                /* L+R+A: lighting by the geometry engine / by the CPU */
            if (d & KEY_B) g_dsNoLit = !g_dsNoLit;                /* L+R+B: skip the lit groups (the racer): timing */
            if ((d & KEY_LEFT) && g_dsFar > 1000) g_dsFar -= 1000;  /* L+R+left / right: draw distance */
            if ((d & KEY_RIGHT) && g_dsFar < 40000) g_dsFar += 1000;
            if (d & KEY_Y) g_dsBake = !g_dsBake;                  /* L+R+Y: baked display lists on/off */
            if (d & KEY_START) g_dsNatCull = ((unsigned)g_dsNatCull + 1) % 3; /* L+R+START: cull front/back/none */
            if (d & (KEY_SELECT | KEY_START)) k &= ~(KEY_SELECT | KEY_START);
            if (d & KEY_X) k &= ~KEY_X;
            if (d & KEY_Y) k &= ~KEY_Y;
            if (d & KEY_B) k &= ~KEY_B;
            if (d & KEY_A) k &= ~KEY_A;
            if (d & (KEY_LEFT | KEY_RIGHT | KEY_UP | KEY_DOWN)) k &= ~(KEY_LEFT | KEY_RIGHT | KEY_UP | KEY_DOWN);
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

void dsPadPollNow(void) { dsPadPoll(); }

void dsPortWaitVBlank(int n)
{
    while (n-- > 0) {
        unsigned w0 = dsProfNow();
        swiWaitForVBlank();
        g_prof[3] += dsProfNow() - w0;
        s_vbl++;
        dsPadPoll();
    }
}

/* the header rows of the bottom screen, from the game's thread, about once a second (lines of at most 31 characters) */
void dsPortStatus(void)
{
    unsigned r, sc; int l;
    printf("\x1b[3;0H%-31.31s", "Pepsiman DS");
    printf("\x1b[4;0Hmode %-3u sub %-3u fr %-8u ", (unsigned)gGameMode, (unsigned)gSubStep, gFrameCount);
    dsDiscStats(&r, &sc, &l);
    printf("\x1b[5;0Hdisc %u rd %u sec lba %-7d ", r, sc, l);
    printf("\x1b[6;0Hstage %-3u pad A=o B=x X=tri Y=sq", g_dsStage);
    {
        int t, c, shown = 0;
        char b[40]; int n = 0;
        b[0] = 0;
        for (t = 0; t < 8 && shown < 3; t++)
            for (c = 0; c < 8 && shown < 3; c++)
                if (g_gsNullSort[t][c]) { n += snprintf(b + n, sizeof b - n, " %d/%d:%u", t, c, g_gsNullSort[t][c]); shown++; }
        printf("\x1b[7;0Hno handler:%-19.19s", b);
    }
    if (s_log[0])
        printf("\x1b[23;0H%-31.31s", s_log);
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
