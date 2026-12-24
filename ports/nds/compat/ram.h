/* The game keeps its buffers in the PlayStation's free RAM, 0x80100000 to
 * 0x80200000, at fixed addresses (include/ram.h). On the DS that range does
 * not exist: the same layout lives in one block, psx_ram_free, which the DS
 * layer defines (ports/nds/src/psyq_stubs.c). */
#ifndef NDS_COMPAT_RAM_H
#define NDS_COMPAT_RAM_H
#include_next <ram.h>
extern unsigned char psx_ram_free[0x100000];
#define PSX_FREE(addr) ((unsigned int)psx_ram_free + ((addr) - 0x80100000u))
#undef RAM_BUFFERS
#undef RAM_COMMON_ANIMS
#undef RAM_COMMON_MODELS
#undef RAM_OBJECT_MODELS
#undef RAM_WORK_A
#undef RAM_WORK_B
#undef RAM_WORK_C
#undef RAM_STAGE_LOAD
#undef RAM_CUR_BLOCK
#undef RAM_MOVIE_VLC0
#undef RAM_MOVIE_VLC1
#undef RAM_MOVIE_RING
#undef RAM_MOVIE_IMAGE
#define RAM_BUFFERS PSX_FREE(0x80101000u)
#define RAM_COMMON_ANIMS PSX_FREE(0x80123000u)
#define RAM_COMMON_MODELS PSX_FREE(0x8014D000u)
#define RAM_OBJECT_MODELS PSX_FREE(0x80155000u)
#define RAM_WORK_A PSX_FREE(0x8016D000u)
#define RAM_WORK_B PSX_FREE(0x8017D000u)
#define RAM_WORK_C PSX_FREE(0x8018D000u)
#define RAM_STAGE_LOAD PSX_FREE(0x8019D000u)
#define RAM_CUR_BLOCK PSX_FREE(0x801FD000u)
#define RAM_MOVIE_VLC0 PSX_FREE(0x8015D000u)
#define RAM_MOVIE_VLC1 PSX_FREE(0x80171000u)
#define RAM_MOVIE_RING PSX_FREE(0x80185000u)
#define RAM_MOVIE_IMAGE PSX_FREE(0x80195000u)
#endif
