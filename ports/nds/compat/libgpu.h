/* Sony's packet layout for the DS: a 4-byte tag (24-bit address, 8-bit word count), as the
 * game's own code writes it (include/prim.h linkPrim, DrawSprite). psyz's header keeps an
 * 8-byte tag with native pointers under __psyz; the game's hand-built packets would not fit it.
 * Main RAM of the DS is 0x02000000.., so a 24-bit address is the pointer's low bits. */
#ifndef DS_COMPAT_LIBGPU_H
#define DS_COMPAT_LIBGPU_H
#include <psyz/types.h>
#undef __psyz
#include_next <libgpu.h>
#define __psyz 1
#undef nextPrim
#define nextPrim(p) ((void *)(0x02000000u | ((P_TAG *)(p))->addr))
#endif
