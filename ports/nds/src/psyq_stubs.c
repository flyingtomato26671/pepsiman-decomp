/* Psy-Q on the DS, stage M1: the calls the game makes that have no DS
 * implementation yet. Each is either a working minimum or a stub that says
 * "nothing there"; the real ones replace them one by one (libgs/libgpu in M2,
 * CD from the SD card in M3, sound in M5). Written against psyz's headers. */
#include <stdarg.h>
#include <string.h>
#include "common.h"
#include "libapi.h"
#include "libcd.h"
#include "libetc.h"
#include "libgpu.h"
#include "libgs.h"
#include "libmcrd.h"
#include "libpress.h"
#include "libsnd.h"
#include "ds_port.h"

s32 ClipF; /* a word of libgte's clipf object, used as a variable */

/* ---- frame and time ---------------------------------------------------- */
/* Real vertical blanks, counted from the profile timer (dsPortVBlankCount only counts the waits,
 * so a long frame looked like it had taken no time at all). 33513982 Hz / 59.8261 Hz per blank. */
static unsigned realVbl(void)
{
    static unsigned lastT;
    static unsigned long long acc;
    unsigned now = dsProfNow();
    acc += (unsigned)(now - lastT);
    lastT = now;
    return (unsigned)(acc / 560190ull);
}

/* PlayStation semantics: 0 waits for the next vertical blank, n > 1 waits until n blanks have passed
 * since the previous call (a frame that already took longer does not wait again), 1 and < 0 only count. */
int VSync(int mode)
{
    static unsigned last;
    unsigned now = realVbl();
    dsPadPollNow(); /* the pad is read here too: a slow frame never waits, so the vblank wait alone would not poll it */
    if (mode == 0) {
        dsPortWaitVBlank(1);
        last = realVbl();
    } else if (mode > 1) {
        while (now - last < (unsigned)mode) {
            dsPortWaitVBlank(1);
            now = realVbl();
        }
        last = now;
    }
    return (int)now;
}
int DrawSync(int mode) { return 0; }
void SetDispMask(int mask) {}
int ResetCallback(void) { return 0; }

/* ---- libgpu bits the game calls directly ------------------------------- */
u_short GetTPage(int tp, int abr, int x, int y)
{
    return (u_short)(((tp & 3) << 7) | ((abr & 3) << 5) | ((y & 0x100) >> 4) | ((x & 0x3ff) >> 6) | ((y & 0x200) << 2));
}
void AddPrim(void *ot, void *p) { addPrim(ot, p); }
void SetPolyF4(POLY_F4 *p) { setPolyF4(p); }
void SetSemiTrans(void *p, int abe) { setSemiTrans(p, abe); }
void SetDrawStp(DR_STP *p, int stp)
{
    p->code[0] = 0xe6000000u | (stp ? 1 : 0) | 2;
    setlen(p, 1);
}
int ClearImage(RECT *rect, u_char r, u_char g, u_char b) { return 0; }
int LoadImage(RECT *rect, u_long *p)
{
    dsGxLoadImage(rect->x, rect->y, rect->w, rect->h, (const uint16_t *)p);
    return 0;
}
int MoveImage(RECT *rect, int x, int y) { return 0; }
DISPENV *PutDispEnv(DISPENV *env) { return env; }
DRAWENV *PutDrawEnv(DRAWENV *env) { return env; }
DRAWENV *GetDrawEnv(DRAWENV *env) { return env; }
DISPENV *SetDefDispEnv(DISPENV *env, int x, int y, int w, int h)
{
    memset(env, 0, sizeof *env);
    env->disp.x = x; env->disp.y = y; env->disp.w = w; env->disp.h = h;
    return env;
}
DRAWENV *SetDefDrawEnv(DRAWENV *env, int x, int y, int w, int h)
{
    memset(env, 0, sizeof *env);
    env->clip.x = x; env->clip.y = y; env->clip.w = w; env->clip.h = h;
    return env;
}
void SetDrawEnv(DR_ENV *dr_env, DRAWENV *env) {}

/* ---- debug font: collected, shown on the sub screen -------------------- */
int FntOpen(int x, int y, int w, int h, int isbg, int n) { return 0; }
void FntLoad(int tx, int ty) {}
int FntPrint(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    dsPortLog(fmt, ap);
    va_end(ap);
    return 0;
}
u_long *FntFlush(int id) { return 0; }

/* ---- libgs: M2 -------------------------------------------------------- */
static int s_buff;
void GsInitGraph(unsigned short x, unsigned short y, unsigned short intmode, unsigned short dith, unsigned short varmmode) {}
void GsDefDispBuff(unsigned short x0, unsigned short y0, unsigned short x1, unsigned short y1) {}
int GsGetActiveBuff(void) { return s_buff; }
void GsSetWorkBase(PACKET *p) { GsOUT_PACKET_P = p; }
void GsSwapDispBuff(void) { s_buff ^= 1; PSDIDX = s_buff; }
/* Sony's ordering table: 1 << length 4-byte tags, org[0] ends the chain, org[i] -> org[i-1];
 * the drawing starts at org[n-1] (the farthest). Addresses are the low 24 bits (main RAM). */
void GsClearOt(unsigned short offset, unsigned short point, GsOT *otp)
{
    u_long *t = (u_long *)otp->org;
    unsigned n = 1u << otp->length, i;
    otp->offset = offset;
    otp->point = point;
    t[0] = 0xFFFFFF;
    for (i = 1; i < n; i++)
        t[i] = (u_long)&t[i - 1] & 0xFFFFFF;
    otp->tag = (GsOT_TAG *)&t[n - 1];
}
void GsSortClear(unsigned char r, unsigned char g, unsigned char b, GsOT *otp) { dsGxSetClear(r, g, b); }
void GsDrawOt(GsOT *ot) { dsGxDrawOt((const uint32_t *)ot->org, 1u << ot->length); }
/* the sub table's whole chain is drawn at depth `point` of the main one */
void GsSortOt(GsOT *ot, GsOT *newot)
{
    u_long *s = (u_long *)ot->org, *m = (u_long *)newot->org;
    unsigned n = 1u << ot->length;
    s[0] = (s[0] & 0xFF000000) | (m[newot->point] & 0xFFFFFF);
    m[newot->point] = (m[newot->point] & 0xFF000000) | ((u_long)&s[n - 1] & 0xFFFFFF);
    newot->tag = (GsOT_TAG *)&m[newot->length ? (1u << newot->length) - 1 : 0];
}
void GsInit3D(void) {}
void GsSetProjection(long h) { gte_SetGeomScreen(h); }
void GsSortLine(GsLINE *line, GsOT *otp, u_short pri) {}
/* tim points just after the 0x10 id word: flag, [clut block: length, x|y, w|h, data], image block */
int GsGetTimInfo(u_long *tim, GsIMAGE *im)
{
    u_long flag = tim[0];
    u_long *blk = tim + 1;
    im->pmode = flag;
    if (flag & 8) {
        im->cx = (short)(blk[1] & 0xFFFF);
        im->cy = (short)(blk[1] >> 16);
        im->cw = (u_short)(blk[2] & 0xFFFF);
        im->ch = (u_short)(blk[2] >> 16);
        im->clut = blk + 3;
        blk += blk[0] >> 2;
    } else {
        im->cx = im->cy = 0;
        im->cw = im->ch = 0;
        im->clut = 0;
    }
    im->px = (short)(blk[1] & 0xFFFF);
    im->py = (short)(blk[1] >> 16);
    im->pw = (u_short)(blk[2] & 0xFFFF);
    im->ph = (u_short)(blk[2] >> 16);
    im->pixel = blk + 3;
    return 0;
}
void GsSortPoly(void) {}

/* ---- CD: the disc image is read in pq_cd.c; the rest has nothing yet */
int CdGetToc(CdlLOC *loc) { return 0; }
int CdMix(CdlATV *vol) { return 1; }
int CdRead2(long mode) { return 0; }
CdlCB CdReadyCallback(CdlCB func) { return 0; }
CdlFILE *CdSearchFile(CdlFILE *fp, char *name) { return 0; }
void StSetRing(u_long *ring_addr, u_long ring_size1) {}
void StUnSetRing(void) {}
void StSetStream(u_long mode, u_long start_frame, u_long end_frame, void (*func1)(), void (*func2)()) {}
u_long StFreeRing(u_long *base) { return 0; }
u_long StGetNext(u_long **addr, u_long **header) { return 1; }
void StCdInterrupt(void) {}
void DecDCTReset(int mode) {}
void DecDCTin(u_long *runlevel, int mode) {}
void DecDCTout(u_long *cell, int size) {}
DecDCCb DecDCToutCallback(DecDCCb func) { return 0; }
int DecDCTvlc(u_long *bs, u_long *buf) { return 0; }

/* ---- events ----------------------------------------------------------- */
long OpenEvent(unsigned long desc, long spec, long mode, long (*func)()) { return 1; }
long CloseEvent(long event) { return 1; }
long EnableEvent(long event) { return 1; }
long DisableEvent(long event) { return 1; }
long TestEvent(long event) { return 0; }

/* ---- pad: M1 has none (libnds keys arrive in M2) ----------------------- */
void ChangeClearPAD(long val) {}
void PadInitDirect(unsigned char *pad1, unsigned char *pad2) { dsPadSetBuffer(pad1); }
void PadStartCom(void) {}
int PadGetState(int port) { return port == 0 ? 6 : 0; } /* stable */
int PadInfoMode(int port, int term, int offs) { return 0; }
void PadSetAct(int port, unsigned char *data, int len) {}
int PadSetActAlign(int port, char *data) { return 1; }
int PadSetMainMode(int port, int offs, int lock) { return 0; }

/* ---- memory card: no card ---------------------------------------------- */
void InitCARD(long val) {}
long StartCARD(void) { return 1; }
void _bu_init(void) {}
long _card_clear(long chan) { return 0; }
long _card_info(long chan) { return 0; }
long _card_load(long chan) { return 0; }
void MemCardInit(long val) {}
void MemCardStart(void) {}
long MemCardSync(long mode, long *cmds, long *result) { if (result) *result = 0; return 1; }
long MemCardAccept(long chan) { return 0; }
long MemCardExist(long chan) { return 0; }
long MemCardFormat(long chan) { return 0; }
long MemCardCreateFile(long chan, char *file, long blocks) { return 0; }
long MemCardReadFile(long chan, char *file, unsigned long *adrs, long offset, long bytes) { return 0; }
long MemCardWriteFile(long chan, char *file, unsigned long *adrs, long offset, long bytes) { return 0; }
struct DIRENTRY *firstfile(char *name, struct DIRENTRY *dir) { return 0; }
struct DIRENTRY *nextfile(struct DIRENTRY *dir) { return 0; }
long erase(char *name) { return 0; }
long format(char *fs) { return 0; }

/* ---- sound: silent ------------------------------------------------------ */
void SsInit(void) {}
void SsStart(void) {}
void SsSetTableSize(char *table, short s_max, short t_max) {}
void SsSetTickMode(long tick_mode) {}
void SsSetMVol(short voll, short volr) {}
void SsSetRVol(short voll, short volr) {}
void SsSetStereo(void) {}
void SsSetMono(void) {}
void SsSetSerialAttr(char s_num, char attr, char mode) {}
void SsSetSerialVol(char s_num, short voll, short volr) {}
void SsUtReverbOn(void) {}
void SsUtSetReverbDepth(short ldepth, short rdepth) {}
short SsUtSetReverbType(short type) { return 0; }
short SsVabOpenHead(u_char *addr, short vabid) { return 0; }
short SsVabTransBody(u_char *addr, short vabid) { return 0; }
short SsVabTransCompleted(short immediateFlag) { return 1; }
void SsVabClose(short vab_id) {}
short SsSeqOpen(u_long *addr, short vab_id) { return 0; }
void SsSeqPlay(short a, char play_mode, short l_count) {}
void SsSeqStop(short a) {}
void SsSeqClose(short a) {}
void SsSeqSetVol(short a, short voll, short volr) {}
short SsIsEos(short access_num, short seq_num) { return 1; }

/* ---- C library bits Sony's libc had ------------------------------------ */
/* memcpy, memset, strcpy, open/read/write... come from newlib */

/* ---- what psyz's libgte expects from its platform ---------------------- */
unsigned char Psyz_Scratchpad[256 * sizeof(u_long)];
void PS1_EnterCriticalSection(void) {}
void PS1_ExitCriticalSection(void) {}
void psyz_log(unsigned int level, const char *file, unsigned int line, const char *func, const char *fmt, ...) {}
unsigned char psx_ram_free[0x100000] __attribute__((aligned(4096)));
