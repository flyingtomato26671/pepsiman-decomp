/* The DS side of the port: what the Psy-Q stand-ins call. Implemented in ds_main.c. */
#ifndef DS_PORT_H
#define DS_PORT_H
#include <stdarg.h>
void dsPortWaitVBlank(int n);
unsigned dsPortVBlankCount(void);
void dsPortLog(const char *fmt, va_list ap);
void dsPortFatal(const char *msg);
/* the disc image on the flash card (ds_disc.c) */
void dsDiscOpen(void);
int dsDiscRead(int lba, int sectors, void *dst);
void dsDiscStats(unsigned *reads, unsigned *sectors, int *lastLba);
#endif
