/* The DS side of the port: what the Psy-Q stand-ins call. Implemented in ds_main.c. */
#ifndef DS_PORT_H
#define DS_PORT_H
#include <stdint.h>
#include <stdarg.h>
void dsPortWaitVBlank(int n);
void dsPadPollNow(void);
void dsPortStatus(void);
unsigned dsPortVBlankCount(void);
void dsPortLog(const char *fmt, va_list ap);
void dsPortFatal(const char *msg);
/* the disc image on the flash card (ds_disc.c) */
void dsDiscOpen(void);
int dsDiscRead(int lba, int sectors, void *dst);
void dsDiscStats(unsigned *reads, unsigned *sectors, int *lastLba);
void dsGxInit(void);
unsigned dsProfNow(void);
extern unsigned g_prof[12]; /* 0 sort, 1 draw OT, 2 texture conversion, 3 vblank wait, 4 LoadImage, 5 disc reads: bus-clock ticks */
void dsPadSetBuffer(uint8_t *buf);
void dsGxLoadImage(int x, int y, int w, int h, const uint16_t *src);
void dsGxSetClear(int r, int g, int b);
void dsGxSetOffset(int x, int y);
unsigned dsGxPrims(void);
void dsGxDrawOt(const uint32_t *org, unsigned n);
int dsGxNatGroup(const int32_t *r9, const int32_t *t3, const uint32_t *prim, const int16_t *vtx, unsigned n, int h);
int dsGxNatGroupLit(const int32_t *r9, const int32_t *t3, const uint32_t *prim, const int16_t *vtx, const int16_t *nrm, unsigned n, int h, int kind,
                    const int32_t *llm, const int32_t *lcm, const int32_t *bk, const int32_t *light0);
extern int g_dsNatOn, g_dsNatCull, g_dsDry, g_dsBake, g_dsNoLit, g_dsFar, g_dsHwLit, g_dsFx, g_dsFine;
extern unsigned g_dsNatStat[6]; /* groups, polygons, 2D prims, groups refused */
#endif
