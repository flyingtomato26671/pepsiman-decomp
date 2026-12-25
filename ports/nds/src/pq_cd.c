/* libcd on the DS: the disc is an image file on the flash card. The game
 * addresses the disc by sector (CdlSetloc + CdRead), so reading the owner's
 * own image gives it exactly the data it asks for. Psy-Q side: uses the
 * game's headers; the file access is in ds_disc.c. */
#include "common.h"
#include "libcd.h"
#include "ds_port.h"

static int s_lba;      /* where the next CdRead starts */
static int s_ready;

static int bcd(int v) { return ((v / 10) << 4) | (v % 10); }
static int unbcd(int v) { return (v >> 4) * 10 + (v & 15); }

CdlLOC *CdIntToPos(int i, CdlLOC *p)
{
    i += 150;
    p->minute = bcd(i / 75 / 60);
    p->second = bcd((i / 75) % 60);
    p->sector = bcd(i % 75);
    p->track = 0;
    return p;
}

int CdPosToInt(CdlLOC *p)
{
    return (unbcd(p->minute) * 60 + unbcd(p->second)) * 75 + unbcd(p->sector) - 150;
}

int CdInit(void)
{
    if (!s_ready) {
        dsDiscOpen(); /* stops with a message when the image is missing */
        s_ready = 1;
    }
    return 1;
}

static int command(u_char com, u_char *param)
{
    if (com == CdlSetloc && param)
        s_lba = CdPosToInt((CdlLOC *)param);
    return 1; /* every command "was sent" */
}
int CdControl(u_char com, u_char *param, u_char *result) { return command(com, param); }
int CdControlB(u_char com, u_char *param, u_char *result) { return command(com, param); }
int CdControlF(u_char com, u_char *param) { return command(com, param); }
int CdSync(int mode, u_char *result) { return CdlComplete; }

/* LoadOverlay reads to 0x800F0000, the PlayStation's overlay area. The overlay's
 * code is already in the program; this keeps the read from faulting (its data
 * part is handled with the overlay work). */
unsigned char psx_overlay_buf[0x40000] __attribute__((aligned(16)));

int CdRead(int sectors, u_long *buf, int mode)
{
    if ((unsigned)buf >= 0x80000000u)
        buf = (u_long *)(psx_overlay_buf + ((unsigned)buf - 0x800F0000u));
    if (!dsDiscRead(s_lba, sectors, buf))
        return 0;
    s_lba += sectors;
    return 1;
}
int CdReadSync(int mode, u_char *result) { return 0; } /* the read above already finished */
