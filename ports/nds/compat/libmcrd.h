/* psyz's libmcrd.h redeclares struct DIRENTRY when libapi.h already did. */
#ifndef NDS_COMPAT_LIBMCRD_H
#define NDS_COMPAT_LIBMCRD_H
#include <libapi.h>
#define DIRENTRY DIRENTRY
#include_next <libmcrd.h>
#undef DIRENTRY
#endif
