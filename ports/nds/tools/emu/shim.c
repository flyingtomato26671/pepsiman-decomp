/* Host test only: the DS functions the game side calls, as no-ops. */
#include <stdarg.h>
void dsPortWaitVBlank(int n) { (void)n; }
unsigned dsPortVBlankCount(void) { return 0; }
void dsPortLog(const char *fmt, va_list ap) { (void)fmt; (void)ap; }

/* ARMv5 has no atomics; the test image's libc wants one */
unsigned sync_impl(volatile unsigned *p, unsigned v) __asm__("__sync_lock_test_and_set_4");
unsigned sync_impl(volatile unsigned *p, unsigned v) { unsigned o = *p; *p = v; return o; }
