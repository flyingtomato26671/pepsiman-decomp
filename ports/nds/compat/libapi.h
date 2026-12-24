/* psyz's libapi.h clashes with the host/newlib libc (open, rename). The game
 * never calls rename and uses Sony's open() with Sony's flags, so: keep the
 * names Sony's, move rename out of the way, and leave psyz's file-I/O
 * renaming switched off. */
#ifndef NDS_COMPAT_LIBAPI_H
#define NDS_COMPAT_LIBAPI_H
#define rename psx_rename
#ifndef __psx__
#define __psx__ 1
#define NDS_UNDEF_PSX
#endif
#include_next <libapi.h>
#ifdef NDS_UNDEF_PSX
#undef __psx__
#undef NDS_UNDEF_PSX
#endif
#undef rename
#endif
