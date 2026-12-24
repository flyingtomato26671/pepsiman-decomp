/* The DS side of the port: what the Psy-Q stand-ins call. Implemented in ds_main.c. */
#ifndef DS_PORT_H
#define DS_PORT_H
#include <stdarg.h>
void dsPortWaitVBlank(int n);
unsigned dsPortVBlankCount(void);
void dsPortLog(const char *fmt, va_list ap);
#endif
