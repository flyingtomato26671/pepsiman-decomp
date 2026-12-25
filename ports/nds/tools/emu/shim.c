/* Host test only: the DS functions the game side calls, as no-ops. */
#include <stdarg.h>
void dsPortWaitVBlank(int n) { (void)n; }
void dsDiscOpen(void) {}
int dsDiscRead(int lba, int n, void *d) { (void)lba; (void)n; (void)d; return 1; }
void dsDiscStats(unsigned *r, unsigned *s, int *l) { *r = *s = 0; *l = 0; }
void dsPortFatal(const char *m) { (void)m; for (;;) ; }
unsigned dsPortVBlankCount(void) { return 0; }
void dsPortLog(const char *fmt, va_list ap) { (void)fmt; (void)ap; }

/* ARMv5 has no atomics; the test image's libc wants one */
unsigned sync_impl(volatile unsigned *p, unsigned v) __asm__("__sync_lock_test_and_set_4");
unsigned sync_impl(volatile unsigned *p, unsigned v) { unsigned o = *p; *p = v; return o; }

/* M2a: the libnds side's drawing, counted only */
unsigned g_shimDrawOt, g_shimClear;
void dsGxSetClear(int r, int g, int b) { g_shimClear = (r << 16) | (g << 8) | b; }
void dsGxDrawOt(const unsigned *org, unsigned n) { (void)org; (void)n; g_shimDrawOt++; }
