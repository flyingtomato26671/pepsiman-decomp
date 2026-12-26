/* The disc image on the flash card. The owner puts their own copy of the
 * data track (a raw 2352-byte-sector .bin, or a 2048-byte-sector .iso) at
 * fat:/pepsiman/disc.bin; nothing of it is in this repository. */
#include <nds.h>
#include <fat.h>
#include <stdio.h>
#include <string.h>
#include "ds_port.h"

#define DISC_PATH_FAT "fat:/pepsiman/disc.bin"
#define DISC_PATH_SD "sd:/pepsiman/disc.bin"
#define CHUNK 16 /* sectors read at once */

static FILE *s_f;
static int s_stride = 2352, s_skip = 24;
static unsigned s_reads, s_sectors;
static int s_lastLba = -1;
static unsigned char s_raw[CHUNK * 2352];

void dsPortFatal(const char *msg)
{
    printf("\x1b[2J\x1b[1;0H%s\n", msg);
    for (;;)
        swiWaitForVBlank();
}

void dsDiscOpen(void)
{
    if (!fatInitDefault())
        dsPortFatal("No flash card found\n(fatInitDefault failed).");
    s_f = fopen(DISC_PATH_FAT, "rb");
    if (!s_f)
        s_f = fopen(DISC_PATH_SD, "rb");
    if (!s_f)
        dsPortFatal("Disc image not found.\n\nCopy your own data track\n(Track 1 .bin or .iso) to\n  /pepsiman/disc.bin\non the flash card.");
    fseek(s_f, 0, SEEK_END);
    long size = ftell(s_f);
    if (size % 2352 == 0) {
        s_stride = 2352; s_skip = 24; /* sync, header, subheader (mode 2 form 1) */
    } else if (size % 2048 == 0) {
        s_stride = 2048; s_skip = 0;
    } else {
        dsPortFatal("Disc image: size is not a\nwhole number of sectors.");
    }
}

extern unsigned g_dsPlaneGen;
static int dsDiscReadImpl(int lba, int sectors, void *dst);
int dsDiscRead(int lba, int sectors, void *dst)
{
    unsigned t0 = dsProfNow();
    int r;
    g_dsPlaneGen++;
    r = dsDiscReadImpl(lba, sectors, dst);
    g_prof[5] += dsProfNow() - t0;
    return r;
}
static int dsDiscReadImpl(int lba, int sectors, void *dst)
{
    unsigned char *out = dst;
    if (lba < 0)
        return 0;
    s_reads++; s_sectors += sectors; s_lastLba = lba;
    while (sectors > 0) {
        int n = sectors < CHUNK ? sectors : CHUNK;
        if (fseek(s_f, (long)lba * s_stride, SEEK_SET) != 0)
            return 0;
        if (fread(s_raw, s_stride, n, s_f) != (size_t)n)
            return 0;
        for (int i = 0; i < n; i++)
            memcpy(out + i * 2048, s_raw + i * s_stride + s_skip, 2048);
        out += n * 2048; lba += n; sectors -= n;
    }
    return 1;
}

void dsDiscStats(unsigned *reads, unsigned *sectors, int *lastLba)
{
    *reads = s_reads; *sectors = s_sectors; *lastLba = s_lastLba;
}
