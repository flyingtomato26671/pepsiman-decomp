/* DS 3D engine backend, M2a: walks a PlayStation ordering table and draws its primitives.
 * Libnds side: no game headers; the packets are read as words in Sony's layout
 * (4-byte tag: 24-bit address, 8-bit word count; then the GPU command words).
 * Untextured for now: flat and gouraud polygons, tiles, sprites as plain boxes, lines as thin
 * quads. PS1 320x240 is drawn at 0.8 into the DS 256x192. */
#include <nds.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ds_port.h"

/* The geometry engine keeps the current vertex colour: colW() does not write it again when it is the same, and every other
 * writer goes through glColor, which forgets it. */
static unsigned s_lastCol = ~0u;
static inline void colW(unsigned c) { if (c != s_lastCol) { s_lastCol = c; GFX_COLOR = c; } }
#undef glColor
#define glColor(c) do { s_lastCol = ~0u; GFX_COLOR = (c); } while (0)

volatile unsigned g_dsStage, g_dsStageArg[4]; /* last place reached, shown by the vblank handler */
#define STAGE(n) (g_dsStage = (n))
/* printed from the game's thread only (never from an interrupt: newlib needs a thread) */
#define DBG(...) ((void)0)
#define RAM_BASE 0x02000000u
#define END_TAG 0xFFFFFFu

/* vertex units: 1 unit = 256 DS pixels, so 256 px = 1.0 = 1<<12; v16 reaches +-2048 px */
#define PXU(v) ((int)(v) * 205 >> 4) /* PS1 pixel -> 1/16 DS pixel (x 12.8): +-1024 stays inside s16 */

static int s_ofx = 160, s_ofy = 120; /* PS1 draw offset (the Gs library centres the origin) */
static unsigned s_skyN, s_skyC0, s_skyC3, s_skyY;
static int s_z;                      /* depth of the 2D layer being drawn: far (backdrop) or near (overlay) */
static int s_clr = 0, s_clg = 0, s_clb = 0;
static unsigned s_prims, s_polyId;
extern unsigned g_gsCnt[6]; /* pq_gs.c: groups sorted this second */
static int s_inited;

void dsGxInit(void)
{
    if (s_inited)
        return;
    s_inited = 1;
    videoSetMode(MODE_0_3D);
    vramSetBankA(VRAM_A_TEXTURE);
    vramSetBankB(VRAM_B_TEXTURE);
    vramSetBankC(VRAM_C_TEXTURE);
    vramSetBankD(VRAM_D_TEXTURE);
    vramSetBankE(VRAM_E_TEX_PALETTE);
    glInit();
    glEnable(GL_BLEND);
    glEnable(GL_TEXTURE_2D);
    glClearDepth(GL_MAX_DEPTH);
    glViewport(0, 0, 255, 191);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrthof32(0, 1 << 12, 3 << 10, 0, -(1 << 12), 1 << 12);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

void dsGxSetClear(int r, int g, int b) { s_clr = r; s_clg = g; s_clb = b; }
void dsGxSetOffset(int x, int y) { s_ofx = x; s_ofy = y; }
unsigned dsGxPrims(void) { return s_prims; }

static inline int sx(int v) { int t = PXU(v + s_ofx); return t < -32000 ? -32000 : t > 32000 ? 32000 : t; }
static inline int sy(int v) { int t = PXU(v + s_ofy); return t < -32000 ? -32000 : t > 32000 ? 32000 : t; }
static inline int sxo(uint32_t w) { return (int16_t)(w & 0xFFFF); }
static inline int syo(uint32_t w) { return (int16_t)(w >> 16); }

static inline void colour(uint32_t w)
{
    glColor(RGB15((w & 0xFF) >> 3, ((w >> 8) & 0xFF) >> 3, ((w >> 16) & 0xFF) >> 3));
}

static inline void vtx(int x, int y)
{
    glVertex3v16(x, y, s_z);
}


/* ---- textures: a shadow of the PlayStation's VRAM, pages converted on first use ------------
 * The game loads TIMs with LoadImage. Pixel data of 4- and 8-bit pages has the DS's own layout
 * (low nibble first), so a 256x256 page is a row copy. Display buffers occupy x < 320, y < 480:
 * textures live at x >= 320, CLUTs at x >= 320 or in the strip y >= 480. */
#define SH_X0 320
#define SH_W (1024 - SH_X0)
static uint16_t s_sh[512 * SH_W];            /* x >= 320, all rows */
static uint16_t s_shStrip[32 * SH_X0];       /* x < 320, y >= 480 */
static void texInvalidate(int x, int y, int w, int h);

static const uint16_t *shAt(int x, int y)
{
    if (x >= SH_X0) return (x < 1024 && y >= 0 && y < 512) ? &s_sh[y * SH_W + (x - SH_X0)] : 0;
    if (y >= 480 && y < 512 && x >= 0) return &s_shStrip[(y - 480) * SH_X0 + x];
    return 0;
}

static unsigned s_badImg;

static void loadImageImpl(int x, int y, int w, int h, const uint16_t *src);
void dsGxLoadImage(int x, int y, int w, int h, const uint16_t *src)
{
    unsigned t0 = dsProfNow();
    loadImageImpl(x, y, w, h, src);
    g_prof[4] += dsProfNow() - t0;
}
static void loadImageImpl(int x, int y, int w, int h, const uint16_t *src)
{
    int r, c;
    STAGE(1);
    if (!src) return;
    if (w <= 0 || w > 1024 || h <= 0 || h > 512 || x < 0 || y < 0 || x + w > 1024 || y + h > 512) {
        /* not an image: the game was handed something that is not a TIM (shown once) */
        if (!s_badImg++)
            printf("\x1b[21;0Hbad img %d %d %d %d\n%p %p\n", x, y, w, h, (const void *)src,
                __builtin_return_address(0));
        STAGE(3);
        return;
    }
    for (r = 0; r < h; r++)
        for (c = 0; c < w; c++) {
            uint16_t *d = (uint16_t *)shAt(x + c, y + r);
            if (d) *d = src[r * w + c];
        }
    if (x + w > SH_X0 || y + h > 480)
        texInvalidate(x, y, w, h);
    STAGE(2);
}

/* Texture memory is managed here, not by libnds. Pages and palettes are cached apart. A "page" here is a rectangle of a
 * PlayStation texture page: the smallest aligned power-of-two rectangle (32 to 256 texels a side) that holds a polygon's
 * texture coordinates (the whole 256 x 256 page for the 2D layer), so a small decoration costs 512 bytes, not 32 KB.
 * Texture VRAM (banks A-D, 512 KB) is 1024 units of 512 bytes. A rectangle is shared by every CLUT that needs no texel remap;
 * only a CLUT that holds black (0x0000, transparent on the PlayStation) anywhere but index 0 needs its own remapped copy.
 * Rectangles are converted when first drawn (BUDGET_UNITS per frame), freed least recently used. */
#define NPG 512
#define NPL 160
#define NSLOT 1024 /* units of 512 bytes */
#define NPAL4 128
#define NPAL8 120
#define BUDGET_UNITS 400 /* conversion work per frame, in units of 512 bytes */
#define VAR_SHARED 0xFFFFu
#define VAR_DIRECT 0xFFFEu
/* rect: x0 / 32 (3 bits), y0 / 32 (3), log2 width - 5 (2), log2 height - 5 (2) */
#define RECT(x0, y0, wl, hl) (((x0) >> 5) | (((y0) >> 5) << 3) | (((wl) - 5) << 6) | (((hl) - 5) << 8))
#define RECT_WHOLE RECT(0, 0, 8, 8)
#define RHALF (1u << 10) /* the native pass keeps a rectangle at half resolution (every other texel and row) */
#define RX0(r) (((r) & 7) << 5)
#define RY0(r) ((((r) >> 3) & 7) << 5)
#define RWL(r) ((((r) >> 6) & 3) + 5)
#define RHL(r) ((((r) >> 8) & 3) + 5)
typedef struct { uint16_t tp, var, rect, units, slot; uint8_t state, depth; unsigned last; } PgEnt; /* state 0 free, 1 resident, 2 did not fit this frame */
typedef struct { uint16_t clut, canon; uint8_t state, depth, ident; int16_t idx; unsigned last, h1, h2; } PlEnt; /* canon: the first CLUT position with these colours; its palette slot is shared */
static PgEnt s_pg[NPG];
static PlEnt s_pl[NPL];
static uint32_t s_pgWord[NPG], s_plWord[NPL];
static uint8_t s_plIdx[32768];      /* CLUT position -> palette entry (0xFF none): no scanning on the hot path */
#define PH_N 2048
#define PH_NONE 0xFFFFu
#define PH_DEAD 0xFFFEu
static uint16_t s_pgHash[PH_N];     /* (page key, variant, rectangle) -> page entry */
static uint8_t s_idxInit;
static uint16_t s_slotOwn[NSLOT];   /* entry + 1 */
static uint8_t s_pal4Own[NPAL4], s_pal8Own[NPAL8];
static int s_curPg = -1, s_curPl = -1, s_curTex = -1; /* s_curTex: -2 = texturing off */
static unsigned s_frameNo, s_budget;
unsigned g_texSt[12]; /* hit, pages converted, no room, over budget, no CLUT, evicted, invalidated, depth>1, page x<320, palettes made, rect binds, whole binds */
static uint16_t s_pageBuf[256 * 256 / 2];
extern unsigned g_bkSt[5];
unsigned g_litSt[2];        /* lit groups and polygons drawn this second */
int g_dsNoLit;
int g_dsFx;   /* 0 all effects, 1 no reflections, 2 no reflections and no lighting (L+R+DOWN) */
int g_dsFine; /* L+R+UP: split the lit path (filter / bind / emit) */
unsigned g_fine[12];
extern unsigned short gGameMode, gSubStep;
/* the environment (reflection) layer is for the menu's can: not while racing (mode 14) nor in the scene with the character (mode 40, step 103) */
static inline int envAllowed(void) { return gGameMode != 14 && !(gGameMode == 40 && gSubStep == 103); }
int g_dsHwLit = 1; /* lighting by the geometry engine (L+R+A) */
int g_dsFar = 6000;         /* groups wholly farther than this (camera z) are not drawn: L+R+left / right; the game's fog is fully closed at 8000 */
static unsigned s_farCut, s_plBuilt, s_plWipes;

static inline unsigned pgHash(unsigned tp, unsigned var, unsigned rect)
{
    return ((tp * 0x9E3779B1u) ^ (var * 0x85EBCA6Bu) ^ (rect * 0xC2B2AE35u)) >> 21; /* 11 bits */
}
static int pgFind(unsigned tp, unsigned var, unsigned rect)
{
    unsigned h = pgHash(tp, var, rect), p;
    for (p = 0; p < 8; p++) {
        unsigned v = s_pgHash[(h + p) & (PH_N - 1)];
        if (v == PH_NONE) return -1;
        if (v != PH_DEAD && s_pg[v].tp == tp && s_pg[v].var == var && s_pg[v].rect == rect && s_pg[v].state) return (int)v;
    }
    return -1;
}
static void pgAdd(int ent)
{
    unsigned h = pgHash(s_pg[ent].tp, s_pg[ent].var, s_pg[ent].rect), p;
    for (p = 0; p < 8; p++) {
        if (s_pgHash[(h + p) & (PH_N - 1)] >= PH_DEAD) { s_pgHash[(h + p) & (PH_N - 1)] = (uint16_t)ent; return; }
    }
    s_pgHash[h & (PH_N - 1)] = (uint16_t)ent; /* crowded: replace the first (that page is found again by being converted again) */
}
static void pgRemove(int ent)
{
    unsigned h = pgHash(s_pg[ent].tp, s_pg[ent].var, s_pg[ent].rect), p;
    for (p = 0; p < 8; p++)
        if (s_pgHash[(h + p) & (PH_N - 1)] == ent) { s_pgHash[(h + p) & (PH_N - 1)] = PH_DEAD; return; }
}

static unsigned s_bcEpoch = 1; /* bumped whenever a page or a palette entry is dropped: the binding cache is then stale */
static void texEvict(int i)
{
    PgEnt *e = &s_pg[i];
    s_bcEpoch++;
    if (e->state == 1) {
        unsigned k;
        for (k = 0; k < e->units; k++) s_slotOwn[e->slot + k] = 0;
        g_texSt[5]++;
    }
    if (e->state) pgRemove(i);
    e->state = 0; e->tp = 0xFFFF;
    if (s_curPg == i) s_curPg = -1;
}

static void palEvict(int i)
{
    PlEnt *p = &s_pl[i];
    int k;
    if (p->state != 1) return;
    s_bcEpoch++;
    if (p->depth) s_pal8Own[p->idx]--; else s_pal4Own[p->idx]--; /* the slot is released with its last user */
    p->state = 0;
    if (s_plIdx[p->clut & 32767] == i) s_plIdx[p->clut & 32767] = 0xFF;
    if (s_curPl == i) s_curPl = -1;
    if (p->canon == p->clut) {
        for (k = 0; k < NPG; k++) /* pages remapped for this CLUT go with it */
            if (s_pg[k].state == 1 && s_pg[k].var == p->clut) texEvict(k);
        for (k = 0; k < NPL; k++) /* and the CLUTs that shared its colours */
            if (k != i && s_pl[k].state == 1 && s_pl[k].canon == p->clut) palEvict(k);
    }
}

static void texInvalidate(int x, int y, int w, int h)
{
    int i;
    for (i = 0; i < NPG; i++) {
        unsigned key, depth;
        int px, py, pw;
        if (s_pg[i].state != 1) continue;
        key = s_pg[i].tp; depth = (key >> 7) & 3;
        px = (key & 15) * 64; py = (key & 16) ? 256 : 0; pw = depth == 1 ? 128 : 64;
        if (px < x + w && x < px + pw && py < y + h && y < py + 256) { texEvict(i); g_texSt[6]++; }
    }
    for (i = 0; i < NPL; i++) {
        int cx, cn, cy;
        if (s_pl[i].state != 1) continue;
        cx = (s_pl[i].clut & 63) * 16; cy = s_pl[i].clut >> 6; cn = s_pl[i].depth ? 256 : 16;
        if (cx < x + w && x < cx + cn && cy >= y && cy < y + h) { palEvict(i); g_texSt[6]++; }
    }
}

static int texEvictOldest(void)
{
    int i, best = -1;
    for (i = 0; i < NPG; i++)
        if (s_pg[i].state == 1 && s_pg[i].last + 1 < s_frameNo && (best < 0 || s_pg[i].last < s_pg[best].last))
            best = i;
    if (best < 0) /* everything was drawn in the last two frames: take the oldest not drawn in this one */
        for (i = 0; i < NPG; i++)
            if (s_pg[i].state == 1 && s_pg[i].last != s_frameNo && (best < 0 || s_pg[i].last < s_pg[best].last))
                best = i;
    if (best < 0) return 0;
    texEvict(best);
    return 1;
}

static int palEvictOldest(void)
{
    int i, best = -1;
    for (i = 0; i < NPL; i++)
        if (s_pl[i].state == 1 && s_pl[i].last + 1 < s_frameNo && (best < 0 || s_pl[i].last < s_pl[best].last))
            best = i;
    if (best < 0) return 0;
    palEvict(best);
    return 1;
}

static int findRun(int ns)
{
    int i, k;
    if (ns < 64) { /* small rectangles from the top, whole pages from the bottom: little fragmentation */
        for (i = NSLOT - ns; i >= 0; i -= ns) {
            for (k = 0; k < ns && !s_slotOwn[i + k]; k++) {}
            if (k == ns) return i;
        }
        return -1;
    }
    for (i = 0; i + ns <= NSLOT; i += ns) {
        for (k = 0; k < ns && !s_slotOwn[i + k]; k++) {}
        if (k == ns) return i;
    }
    return -1;
}

static void vramBanks(int tex, int pal)
{
    if (tex) {
        vramSetBankA(tex > 0 ? VRAM_A_TEXTURE : VRAM_A_LCD);
        vramSetBankB(tex > 0 ? VRAM_B_TEXTURE : VRAM_B_LCD);
        vramSetBankC(tex > 0 ? VRAM_C_TEXTURE : VRAM_C_LCD);
        vramSetBankD(tex > 0 ? VRAM_D_TEXTURE : VRAM_D_LCD);
    }
    if (pal) vramSetBankE(pal > 0 ? VRAM_E_TEX_PALETTE : VRAM_E_LCD);
}

/* Only the bank that is written leaves texturing (128 KB = 256 units): the rasteriser keeps reading the other three. */
static void texBank(int unit, int on)
{
    switch (unit >> 8) {
    case 0: vramSetBankA(on ? VRAM_A_TEXTURE : VRAM_A_LCD); break;
    case 1: vramSetBankB(on ? VRAM_B_TEXTURE : VRAM_B_LCD); break;
    case 2: vramSetBankC(on ? VRAM_C_TEXTURE : VRAM_C_LCD); break;
    default: vramSetBankD(on ? VRAM_D_TEXTURE : VRAM_D_LCD); break;
    }
}

/* A free page entry (or a stale did-not-fit one) */
static int findEnt(void)
{
    int i;
    for (i = 0; i < NPG; i++) if (!s_pg[i].state || (s_pg[i].state == 2 && s_pg[i].last != s_frameNo)) return i;
    return -1;
}

/* No free run of ns units: free the aligned run whose newest page is the oldest (never one drawn in this frame) */
static int stealRun(int ns)
{
    int i, k, best = -1;
    unsigned bestNew = 0;
    for (i = 0; i + ns <= NSLOT; i += ns) {
        unsigned newest = 0;
        int ok = 1;
        for (k = 0; k < ns; k++) {
            int o = s_slotOwn[i + k];
            if (o) {
                const PgEnt *e = &s_pg[o - 1];
                if (e->last == s_frameNo) { ok = 0; break; }
                if (e->last > newest) newest = e->last;
            }
        }
        if (!ok) continue;
        if (best < 0 || newest < bestNew) { best = i; bestNew = newest; if (!newest) break; }
    }
    if (best < 0) return -1;
    for (k = 0; k < ns; k++) {
        int o = s_slotOwn[best + k];
        if (o) texEvict(o - 1);
    }
    return best;
}

static int s_bPg = -1, s_bPl = -1; /* the page and palette entries of the last successful bind */
static int s_texMiss; /* set when the call had to convert a page */
static unsigned s_texT0;
static int bindTexImpl(unsigned tpage, unsigned clut, unsigned rect);
static int bindTex(unsigned tpage, unsigned clut)
{
    int r = bindTexImpl(tpage, clut, RECT_WHOLE);
    if (s_texMiss) { g_prof[2] += dsProfNow() - s_texT0; s_texMiss = 0; }
    return r;
}

static void texUse(int pg, int pl)
{
    if (s_curTex == -2 || s_curPg != pg) { GFX_TEX_FORMAT = s_pgWord[pg]; s_curPg = pg; }
    if (s_curTex == -2 || s_curPl != pl) { GFX_PAL_FORMAT = s_plWord[pl]; s_curPl = pl; }
    s_curTex = 0;
}

/* pc: the CLUT as the DS needs it (black moved to index 0), map: texel index remap; returns 1 when no remap is needed */
static int buildPal(const uint16_t *cp, int n, uint16_t *pc, uint8_t *map)
{
    int k, zero = -1, ident = 1;
    for (k = 0; k < n; k++) { pc[k] = cp[k] & 0x7FFF; map[k] = k; }
    for (k = 0; k < n; k++)
        if (pc[k] == 0) { zero = k; break; }
    if (zero > 0) {
        uint16_t t0 = pc[0];
        pc[0] = 0; pc[zero] = t0;
        map[0] = zero; map[zero] = 0;
        for (k = 1; k < n; k++)
            if (k != zero && pc[k] == 0) map[k] = 0;
        ident = 0;
    } else if (zero == 0) {
        for (k = 1; k < n; k++)
            if (pc[k] == 0) { map[k] = 0; ident = 0; }
    }
    return ident;
}

/* 15-bit pages (64 x 256 texels = 32 KB): no palette; PlayStation 0x0000 is transparent, the DS wants alpha in bit 15 */
static int bindDirect(unsigned key)
{
    int i, ent, slot, r, px = (key & 15) * 64, py = (key & 16) ? 256 : 0;
    uint32_t off;
    uint16_t *dst;
    unsigned w;
    if (px < SH_X0) { g_texSt[8]++; return 0; }
    if (!s_idxInit) { memset(s_plIdx, 0xFF, sizeof s_plIdx); memset(s_pgHash, 0xFF, sizeof s_pgHash); s_idxInit = 1; }
    i = pgFind(key, VAR_DIRECT, RECT_WHOLE);
    if (i >= 0) {
        if (s_pg[i].state == 2) {
            if (s_pg[i].last == s_frameNo) return 0;
            texEvict(i);
        } else {
            s_pg[i].last = s_frameNo;
            g_texSt[0]++;
            if (s_curTex == -2 || s_curPg != i) { GFX_TEX_FORMAT = s_pgWord[i]; s_curPg = i; }
            s_curTex = 0;
            return 1;
        }
    }
    if (s_budget < 64) { g_texSt[3]++; return 0; }
    s_budget -= 64;
    s_texMiss = 1; s_texT0 = dsProfNow();
    slot = findRun(64);
    if (slot < 0) slot = stealRun(64);
    ent = findEnt();
    if (ent < 0 && texEvictOldest()) ent = findEnt();
    if (slot < 0 || ent < 0) {
        if (ent < 0) return 0;
        s_pg[ent].tp = key; s_pg[ent].var = VAR_DIRECT; s_pg[ent].rect = RECT_WHOLE; s_pg[ent].state = 2; s_pg[ent].units = 0; s_pg[ent].last = s_frameNo;
        pgAdd(ent);
        g_texSt[2]++;
        return 0;
    }
    for (r = 0; r < 256; r++) {
        const uint16_t *row = shAt(px, py + r);
        uint16_t *d = s_pageBuf + r * 64;
        for (w = 0; w < 64; w++) { uint16_t v = row[w] & 0x7FFF; d[w] = v ? (uint16_t)(v | 0x8000) : 0; }
    }
    off = (uint32_t)slot * 512;
    texBank(slot, 0);
    dst = (uint16_t *)((uint8_t *)VRAM_A + off);
    for (w = 0; w < 64 * 256; w++) dst[w] = s_pageBuf[w];
    texBank(slot, 1);
    s_pgWord[ent] = (off >> 3) | (3u << 20) | (5u << 23) | (7u << 26); /* 64 x 256, direct colour */
    for (w = 0; w < 64; w++) s_slotOwn[slot + w] = (uint16_t)(ent + 1);
    s_pg[ent].tp = key; s_pg[ent].var = VAR_DIRECT; s_pg[ent].rect = RECT_WHOLE; s_pg[ent].state = 1; s_pg[ent].depth = 2; s_pg[ent].units = 64;
    s_pg[ent].slot = (uint16_t)slot; s_pg[ent].last = s_frameNo;
    pgAdd(ent);
    g_texSt[1]++;
    if (s_curTex == -2 || s_curPg != ent) { GFX_TEX_FORMAT = s_pgWord[ent]; s_curPg = ent; }
    s_curTex = 0;
    return 1;
}

/* returns 1 and binds when the rectangle can be drawn textured */
static int bindTexImpl(unsigned tpage, unsigned clut, unsigned rect)
{
    unsigned depth = (tpage >> 7) & 3, key = tpage & 0x19F;
    int i, pl = -1, pg = -1, n, px, py, var;
    unsigned units, wl = RWL(rect), hl = RHL(rect), half = (rect >> 10) & 1, tw = (1u << wl) >> half, th = (1u << hl) >> half;
    const uint16_t *cp;
    static unsigned lastKey = ~0u, lastClut, lastRect;
    uint16_t pc[256];
    uint8_t map[256];
    if (depth > 2) { g_texSt[7]++; return 0; }
    if (depth == 2) return bindDirect(key);
    if (key == lastKey && clut == lastClut && rect == lastRect && s_pg[s_bPg].state == 1 && s_pl[s_bPl].state == 1 &&
        s_pg[s_bPg].tp == key && s_pg[s_bPg].rect == rect && s_pl[s_bPl].clut == clut &&
        s_pg[s_bPg].var == (s_pl[s_bPl].ident ? VAR_SHARED : s_pl[s_bPl].canon)) {
        s_pg[s_bPg].last = s_pl[s_bPl].last = s_frameNo;
        g_texSt[0]++;
        texUse(s_bPg, s_bPl);
        return 1;
    }
    px = (key & 15) * 64;
    py = (key & 16) ? 256 : 0;
    n = depth ? 256 : 16;
    units = (tw * th >> (depth ? 0 : 1)) >> 9;
    if (px < SH_X0) { g_texSt[8]++; return 0; }

    /* the palette */
    if (!s_idxInit) { memset(s_plIdx, 0xFF, sizeof s_plIdx); memset(s_pgHash, 0xFF, sizeof s_pgHash); s_idxInit = 1; }
    i = s_plIdx[clut & 32767];
    if (i != 0xFF && s_pl[i].state == 1 && s_pl[i].clut == clut) {
        if (s_pl[i].depth == depth) pl = i; else palEvict(i); /* the same CLUT read at the other depth */
    }
    if (pl < 0) {
        int idx = -1;
        unsigned poff, w;
        uint16_t *dst;
        cp = shAt((clut & 63) * 16, clut >> 6);
        if (!cp || (clut & 63) * 16 + n > 1024) { g_texSt[4]++; return 0; }
        {
            unsigned h1 = 0, h2 = 2166136261u, q;
            int m = -1;
            for (q = 0; q < (unsigned)n; q++) { unsigned v = cp[q] & 0x7FFF; h1 = h1 * 31 + v; h2 = (h2 ^ v) * 16777619u; }
            for (i = 0; i < NPL; i++)
                if (s_pl[i].state == 1 && s_pl[i].depth == depth && s_pl[i].h1 == h1 && s_pl[i].h2 == h2) { m = i; break; } /* the same colours elsewhere: share that slot */
            for (;;) {
                uint8_t *own = depth ? s_pal8Own : s_pal4Own;
                int cnt = depth ? NPAL8 : NPAL4;
                if (pl < 0) for (i = 0; i < NPL; i++) if (!s_pl[i].state) { pl = i; break; }
                if (m >= 0 && !(s_pl[m].state == 1 && s_pl[m].h1 == h1 && s_pl[m].h2 == h2)) m = -1; /* evicted meanwhile */
                if (m < 0 && idx < 0) for (i = 0; i < cnt; i++) if (!own[i]) { idx = i; break; }
                if (pl >= 0 && (m >= 0 || idx >= 0)) break;
                if (!palEvictOldest()) return 0;
            }
            if (m >= 0) {
                s_pl[pl].ident = s_pl[m].ident; s_pl[pl].canon = s_pl[m].canon; s_pl[pl].idx = s_pl[m].idx;
                s_plWord[pl] = s_plWord[m];
                if (depth) s_pal8Own[s_pl[m].idx]++; else s_pal4Own[s_pl[m].idx]++;
            } else {
                s_pl[pl].ident = (uint8_t)buildPal(cp, n, pc, map);
                s_pl[pl].canon = (uint16_t)clut;
                poff = depth ? 4096u + idx * 512u : idx * 32u;
                vramBanks(0, -1);
                dst = (uint16_t *)((uint8_t *)VRAM_E + poff);
                for (w = 0; w < (unsigned)n; w++) dst[w] = pc[w];
                vramBanks(0, 1);
                if (depth) s_pal8Own[idx] = 1; else s_pal4Own[idx] = 1;
                s_pl[pl].idx = idx;
                s_plWord[pl] = poff >> 4;
                g_texSt[9]++;
            }
            s_pl[pl].h1 = h1; s_pl[pl].h2 = h2;
        }
        s_pl[pl].clut = clut; s_pl[pl].depth = depth; s_pl[pl].state = 1;
        s_plIdx[clut & 32767] = (uint8_t)pl;
    }
    s_pl[pl].last = s_frameNo;
    var = s_pl[pl].ident ? VAR_SHARED : (int)s_pl[pl].canon;

    /* the rectangle */
    i = pgFind(key, (unsigned)var & 0xFFFF, rect);
    if (i >= 0) {
        if (s_pg[i].state == 2) {
            if (s_pg[i].last == s_frameNo) return 0; /* did not fit this frame: flat colour */
            texEvict(i);                             /* try again */
        } else pg = i;
    }
    if (pg >= 0) {
        s_pg[pg].last = s_frameNo;
        g_texSt[0]++;
        lastKey = key; lastClut = clut; s_bPg = pg; s_bPl = pl; lastRect = rect;
        texUse(pg, pl);
        return 1;
    }
    if (s_budget < units) { g_texSt[3]++; return 0; } /* conversions are spread over frames */
    s_budget -= units;
    s_texMiss = 1; s_texT0 = dsProfNow();
    {
        int ent, slot, r;
        slot = findRun((int)units);
        if (slot < 0) slot = stealRun((int)units);
        ent = findEnt();
        if (ent < 0 && texEvictOldest()) ent = findEnt();
        if (slot < 0 || ent < 0) {
            /* full of pages this frame draws: flat until a later frame */
            if (ent < 0) return 0;
            s_pg[ent].tp = key; s_pg[ent].var = (uint16_t)var; s_pg[ent].rect = (uint16_t)rect; s_pg[ent].state = 2; s_pg[ent].units = 0; s_pg[ent].last = s_frameNo;
            pgAdd(ent);
            g_texSt[2]++;
            return 0;
        }
        {
            unsigned bytes = tw >> (depth ? 0 : 1);                       /* bytes per converted row */
            unsigned rows = th, col = RX0(rect) >> (depth ? 1 : 2);        /* first halfword of the row */
            unsigned row0 = RY0(rect);
            uint8_t tab[256]; /* 4-bit: a byte holds two texels */
            uint8_t *pb = (uint8_t *)s_pageBuf;
            int k, ident = (var == VAR_SHARED);
            if (!ident) {
                cp = shAt((clut & 63) * 16, clut >> 6);
                buildPal(cp, n, pc, map);
                if (!depth)
                    for (k = 0; k < 256; k++) tab[k] = map[k & 15] | map[k >> 4] << 4;
            }
            for (r = 0; r < (int)rows; r++) {
                const uint16_t *row = shAt(px, py + row0 + (r << half)) + col;
                uint8_t *d = pb + r * bytes;
                unsigned q;
                if (half) { /* every other texel of every other row */
                    if (depth) for (q = 0; q < bytes; q++) { unsigned t = row[q] & 0xFF; d[q] = ident ? (uint8_t)t : map[t]; }
                    else for (q = 0; q < bytes; q++) {
                        unsigned v = row[q], n0 = v & 15, n2 = (v >> 8) & 15;
                        d[q] = ident ? (uint8_t)(n0 | n2 << 4) : (uint8_t)(map[n0] | map[n2] << 4);
                    }
                    continue;
                }
                if (ident) { memcpy(d, row, bytes); continue; } /* same layout: low nibble / byte first */
                for (q = 0; q < bytes; q += 2) {
                    uint16_t v = row[q >> 1];
                    if (depth) { d[q] = map[v & 0xFF]; d[q + 1] = map[v >> 8]; }
                    else { d[q] = tab[v & 0xFF]; d[q + 1] = tab[v >> 8]; }
                }
            }
        }
        {
            /* VRAM takes 16-bit writes only, and only while the bank is mapped as plain memory */
            uint32_t off = (uint32_t)slot * 512;
            uint16_t *dst;
            unsigned words = (units * 512) / 2, w;
            texBank(slot, 0);
            dst = (uint16_t *)((uint8_t *)VRAM_A + off);
            for (w = 0; w < words; w++) dst[w] = s_pageBuf[w];
            texBank(slot, 1);
            /* GFX_TEX_FORMAT: offset >> 3, size, 16 / 256 colours, colour 0 transparent, texcoord mode */
            s_pgWord[ent] = (off >> 3) | ((wl - half - 3) << 20) | ((hl - half - 3) << 23) | ((depth ? 4u : 3u) << 26) | (1u << 29);
        }
        for (i = 0; i < (int)units; i++) s_slotOwn[slot + i] = (uint16_t)(ent + 1);
        s_pg[ent].tp = key; s_pg[ent].var = (uint16_t)var; s_pg[ent].rect = (uint16_t)rect; s_pg[ent].state = 1; s_pg[ent].depth = depth;
        s_pg[ent].units = (uint16_t)units; s_pg[ent].slot = (uint16_t)slot; s_pg[ent].last = s_frameNo;
        pgAdd(ent);
        g_texSt[1]++;
        lastKey = key; lastClut = clut; s_bPg = ent; s_bPl = pl; lastRect = rect;
        texUse(ent, pl);
        return 1;
    }
}

static void texOff(void)
{
    if (s_curTex != -2) { GFX_TEX_FORMAT = 0; s_curTex = -2; }
}

/* The native pass binds the smallest rectangle of a page that holds a polygon's texture coordinates (the whole page for 15-bit
 * pages); the coordinates are then taken from the rectangle's corner s_uvOu, s_uvOv. A polygon inside the rectangle already
 * bound (same page and CLUT) does not bind again. */
static unsigned s_uvOu, s_uvOv, s_uvSh = 4; /* corner of the bound rectangle; texture coordinates are << 4 (full) or << 3 (half resolution) */
static inline int rectInside(unsigned r, unsigned o)
{
    unsigned x = RX0(r), y = RY0(r), ox = RX0(o), oy = RY0(o);
    return x >= ox && y >= oy && x + (1u << RWL(r)) <= ox + (1u << RWL(o)) && y + (1u << RHL(r)) <= oy + (1u << RHL(o));
}
static inline unsigned uvRect(unsigned tpage, const uint32_t *uv, unsigned nv)
{
    unsigned j, umin = 255, umax = 0, vmin = 255, vmax = 0, wl, hl;
    if (((tpage >> 7) & 3) > 1) return RECT_WHOLE; /* 15-bit pages: whole, full resolution */
    for (j = 0; j < nv; j++) {
        unsigned u = uv[j] & 0xFF, v = (uv[j] >> 8) & 0xFF;
        if (u < umin) umin = u;
        if (u > umax) umax = u;
        if (v < vmin) vmin = v;
        if (v > vmax) vmax = v;
    }
    for (wl = 6; wl < 8 && (umin >> wl) != (umax >> wl); wl++) {} /* 64 texels at least: fewer, larger rectangles, fewer conversions */
    for (hl = 6; hl < 8 && (vmin >> hl) != (vmax >> hl); hl++) {}
    return RECT((umin >> wl) << wl, (vmin >> hl) << hl, wl, hl) | RHALF;
}
/* One compact entry per (page, CLUT, rectangle) that was bound without a conversion: while nothing was evicted it names the
 * page and palette entries and their register words, so a repeated bind touches a single cache line (the full lookup walks
 * the palette index, the hash and the entry tables, which do not fit the 4 KB data cache). The entries' last-use stamps are
 * refreshed on the first hit of each frame. */
typedef struct { uint32_t t1, pgw, plw, frame; uint16_t rect, pg, pl, epoch; } BindC;
static BindC s_bc[256];
static int bindTexRect(unsigned tpage, unsigned clut, unsigned rect)
{
    int r, miss;
    unsigned t1 = (tpage & 0x19F) | clut << 16, h = ((t1 >> 3) ^ (t1 >> 16) ^ rect * 7u) & 255;
    BindC *e = &s_bc[h];
    if (e->t1 == t1 && e->rect == rect && e->epoch == (uint16_t)s_bcEpoch) {
        if (e->frame != s_frameNo) { s_pg[e->pg].last = s_pl[e->pl].last = s_frameNo; e->frame = s_frameNo; }
        if (s_curTex == -2 || s_curPg != e->pg) { GFX_TEX_FORMAT = e->pgw; s_curPg = e->pg; }
        if (s_curTex == -2 || s_curPl != e->pl) { GFX_PAL_FORMAT = e->plw; s_curPl = e->pl; }
        s_curTex = 0;
        s_bPg = e->pg; s_bPl = e->pl;
        s_uvOu = RX0(rect); s_uvOv = RY0(rect); s_uvSh = (rect & RHALF) ? 3 : 4;
        g_texSt[0]++;
        if (rect == RECT_WHOLE) g_texSt[11]++; else g_texSt[10]++;
        return 1;
    }
    r = bindTexImpl(tpage, clut, rect);
    miss = s_texMiss;
    if (s_texMiss) { g_prof[2] += dsProfNow() - s_texT0; s_texMiss = 0; }
    if (r && !miss && ((tpage >> 7) & 3) < 2) {
        e->t1 = t1; e->rect = (uint16_t)rect; e->pg = (uint16_t)s_bPg; e->pl = (uint16_t)s_bPl;
        e->pgw = s_pgWord[s_bPg]; e->plw = s_plWord[s_bPl]; e->epoch = (uint16_t)s_bcEpoch; e->frame = s_frameNo;
    }
    s_uvOu = RX0(rect); s_uvOv = RY0(rect); s_uvSh = (rect & RHALF) ? 3 : 4;
    if (rect == RECT_WHOLE) g_texSt[11]++; else g_texSt[10]++;
    return r;
}

static inline void colourT(uint32_t w, int tex, unsigned code)
{
    unsigned r = w & 0xFF, g = (w >> 8) & 0xFF, b = (w >> 16) & 0xFF;
    if (!tex) { colW(RGB15(r >> 3, g >> 3, b >> 3)); return; }
    if (code & 1) { colW(RGB15(31, 31, 31)); return; } /* raw texture */
    r >>= 2; g >>= 2; b >>= 2; /* 0x80 is neutral on the PlayStation */
    colW(RGB15(r > 31 ? 31 : r, g > 31 ? 31 : g, b > 31 ? 31 : b));
}

/* 2D primitives are translucent (alpha 30, so they never write depth), each with its own polygon
 * ID so they blend over each other, and keep submission order (GL_TRANS_MANUALSORT). */
static void polyBegin(unsigned code, int quad)
{
    unsigned alpha = (code & 2) ? 16 : s_z < 0 ? 31 : 30; /* the backdrop is opaque: far behind the world, nothing to blend with */
    unsigned id = 1 + (s_polyId++ % 62);
    glPolyFmt(POLY_ALPHA(alpha) | POLY_CULL_NONE | POLY_ID(id));
    glBegin(quad ? GL_QUADS : GL_TRIANGLES);
    s_prims++;
}

/* n = 3 or 4 vertices; cols[i] = colour word, xy[i] = packed coordinates, uv[i] = u | v << 8
 * (uv == 0: untextured) */
static void poly(unsigned code, int n, const uint32_t *cols, const uint32_t *xy, const uint32_t *uv,
                 unsigned tpage, unsigned clut)
{
    static const uint8_t order4[4] = {0, 1, 3, 2}; /* PS1 quads are Z-shaped */
    int i, tex = 0;
    {
        /* the PlayStation GPU drops a polygon whose vertices are more than 1023 apart in x or
         * 511 in y: a vertex near the camera (saturated by the GTE) makes such polygons */
        int mnx = 4096, mxx = -4096, mny = 4096, mxy = -4096;
        for (i = 0; i < n; i++) {
            int x = sxo(xy[i]), y = syo(xy[i]);
            if (x < mnx) mnx = x;
            if (x > mxx) mxx = x;
            if (y < mny) mny = y;
            if (y > mxy) mxy = y;
        }
        if (mxx - mnx > 1023 || mxy - mny > 511) return;
    }
    if (uv) tex = bindTex(tpage, clut);
    if (!tex) texOff();
    polyBegin(code, n == 4);
    for (i = 0; i < n; i++) {
        int k = n == 4 ? order4[i] : i;
        colourT(cols[k], tex, code);
        if (tex) glTexCoord2t16((uv[k] & 0xFF) << 4, ((uv[k] >> 8) & 0xFF) << 4);
        vtx(sx(sxo(xy[k])), sy(syo(xy[k])));
    }
    glEnd();
}

static unsigned s_tp; /* texture page of the last DR_MODE / DR_TPAGE */

static void box(unsigned code, uint32_t col, int x, int y, int w, int h)
{
    if (w > 1023 || h > 511) return;
    texOff();
    polyBegin(code, 1);
    colour(col);
    vtx(sx(x), sy(y));
    vtx(sx(x + w), sy(y));
    vtx(sx(x + w), sy(y + h));
    vtx(sx(x), sy(y + h));
    glEnd();
}

static void sprite(unsigned code, uint32_t col, int x, int y, uint32_t uvclut, int w, int h)
{
    unsigned u = uvclut & 0xFF, v = (uvclut >> 8) & 0xFF;
    if (!bindTex(s_tp, uvclut >> 16)) { texOff(); box(code, col, x, y, w, h); return; }
    polyBegin(code, 1);
    colourT(col, 1, code);
    glTexCoord2t16(u << 4, v << 4);               vtx(sx(x), sy(y));
    glTexCoord2t16((u + w) << 4, v << 4);         vtx(sx(x + w), sy(y));
    glTexCoord2t16((u + w) << 4, (v + h) << 4);   vtx(sx(x + w), sy(y + h));
    glTexCoord2t16(u << 4, (v + h) << 4);         vtx(sx(x), sy(y + h));
    glEnd();
}

static void line(unsigned code, uint32_t c0, uint32_t c1, int x0, int y0, int x1, int y1)
{
    int dx = x1 - x0, dy = y1 - y0, nx, ny;
    if (dx > 1023 || dx < -1023 || dy > 511 || dy < -511) return;
    texOff();
    /* a one-pixel wide quad: the normal's larger component is +-1 pixel / 2 */
    if ((dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy)) { nx = 0; ny = 1; } else { nx = 1; ny = 0; }
    polyBegin(code, 1);
    colour(c0);
    vtx(sx(x0), sy(y0));
    vtx(sx(x0 + nx), sy(y0 + ny));
    colour(c1);
    vtx(sx(x1 + nx), sy(y1 + ny));
    vtx(sx(x1), sy(y1));
    glEnd();
}

void dsGxDrawOtImpl(const uint32_t *org, unsigned n);
void dsGxDrawOt(const uint32_t *org, unsigned n)
{
    unsigned t0 = dsProfNow();
    static unsigned lastP[12], lastT, frames;
    dsGxDrawOtImpl(org, n);
    g_prof[1] += dsProfNow() - t0;
    frames++;
    if (dsProfNow() - lastT > 33513000u) { /* about once a second, from the game's thread */
        unsigned i, tot = (dsProfNow() - lastT) / 33513;
        unsigned sortm = (g_prof[0] - lastP[0]) / 33513, drawm = (g_prof[1] - lastP[1]) / 33513, waitm = (g_prof[3] - lastP[3]) / 33513;
        unsigned loadm = (g_prof[4] - lastP[4]) / 33513, discm = (g_prof[5] - lastP[5]) / 33513, texm = (g_prof[2] - lastP[2]) / 33513;
        unsigned used = sortm + drawm + waitm + loadm + discm;
        char b[48];
#define LINE(row, ...) (snprintf(b, sizeof b, __VA_ARGS__), printf("\x1b[%d;0H%-31.31s", row, b))
        dsPortStatus();
        LINE(9, "FPS %u  (%u ms)", frames * 1000 / (tot ? tot : 1), tot);
        LINE(10, "sort %u draw %u tex %u", sortm, drawm, texm);
        LINE(11, "wait %u load %u disc %u", waitm, loadm, discm);
        LINE(12, "logic %u ms", tot > used ? tot - used : 0);
        LINE(21, "nat %u lit %u ms dry %d", (g_prof[8] - lastP[8]) / 33513, (g_prof[10] - lastP[10]) / 33513, g_dsDry);
        if (g_dsFine) LINE(22, "L f%u b%u e%u U f%u b%u e%u", g_fine[0] / 33513, g_fine[1] / 33513, g_fine[2] / 33513, g_fine[5] / 33513, g_fine[6] / 33513, g_fine[7] / 33513);
        if (g_dsFine) { LINE(21, "grp pl%u su%u nat %u lit %u", g_fine[3] / 33513, g_fine[4] / 33513, (g_prof[8] - lastP[8]) / 33513, (g_prof[10] - lastP[10]) / 33513); }
        else LINE(22, "bld %ums g%u w%u bk%u fx%d", (g_prof[11] - lastP[11]) / 33513, s_plBuilt, s_plWipes, g_bkSt[3], g_dsFx);
        { unsigned q; for (q = 0; q < 12; q++) g_fine[q] = 0; }
        s_plBuilt = s_plWipes = 0; g_bkSt[3] = 0;
        s_skyN = 0;
        LINE(23, "far %d cut %u bake%d %uK", g_dsFar, s_farCut, g_dsBake, g_bkSt[4]);
        s_farCut = 0;
        g_bkSt[0] = g_bkSt[1] = g_bkSt[2] = 0;
        LINE(20, "cnt %u 2D %u nat %u flush %u", (g_prof[6] - lastP[6]) / 33513, (g_prof[7] - lastP[7]) / 33513, (g_prof[8] - lastP[8]) / 33513, (g_prof[9] - lastP[9]) / 33513);
        LINE(13, "nat g%u p%u 2d %u C=%d N=%d", g_dsNatStat[0], g_dsNatStat[1], g_dsNatStat[2], g_dsNatCull, g_dsNatOn);
        LINE(8, "cpu culled %u of %u", g_dsNatStat[4], g_dsNatStat[5]);
        LINE(14, "lit g%u p%u nolit %d hw %d", g_litSt[0], g_litSt[1], g_dsNoLit, g_dsHwLit);
        g_litSt[0] = g_litSt[1] = 0;
        LINE(15, "soft unlit g%u p%u", g_gsCnt[4], g_gsCnt[5]);
        LINE(16, "tex hit %u pg %u pal %u", g_texSt[0], g_texSt[1], g_texSt[9]);
        LINE(17, "full %u budget %u nopal %u", g_texSt[2], g_texSt[3], g_texSt[4]);
        LINE(18, "evict %u inval %u x320 %u", g_texSt[5], g_texSt[6], g_texSt[8]);
        if (g_dsFine) LINE(19, "GE fifo %u (of 256) tail %ums", g_fine[10] ? g_fine[9] / g_fine[10] : 0, g_fine[8] / 33513);
        else LINE(19, "rect %u whole %u d>2 %u", g_texSt[10], g_texSt[11], g_texSt[7]);
#undef LINE
        for (i = 0; i < 12; i++) g_texSt[i] = 0;
        for (i = 0; i < 6; i++) g_gsCnt[i] = 0;
        frames = 0; lastT = dsProfNow();
        for (i = 0; i < 12; i++) lastP[i] = g_prof[i];
    }
}

/* ---- native 3D: unlit TMD groups drawn by the hardware ---------------------------------------
 * GsSortObject4 records a group (matrix, primitive and vertex pointers) and links a marker packet
 * {len 1 | link, 0xFE000000 | index} into the OT at the object's depth. The drawing walks the OT up
 * to the first marker (backdrops, 2D far), then draws every recorded group with the geometry engine
 * (depth buffer, culling, perspective-correct textures), then the rest of the OT (overlays). */
/* The native pass's hot code runs from the ARM9's instruction TCM (single-cycle, no cache misses against the slow main RAM) */
#define SR_ITCM __attribute__((section(".itcm.text"), long_call, noinline))
typedef struct {
    int32_t r[9], t[3];
    const uint32_t *prim;
    const int16_t *vtx;
    uint32_t hdr, n;
    int32_t h;
    /* lit groups (GT3 / GT4 with a normal per corner): kind 1 lit, 2 + environment layer, 3 semi-transparent */
    int32_t kind;
    const int16_t *nrm;
    int32_t llm[9], lcm[9], bk[3], light0[3];
} NatGrp;
static NatGrp *s_nat;   /* from the heap: as many groups as fit (a scene with many lit parts needs several hundred) */
static unsigned s_natMax;
static void natInit(void)
{
    static int tried;
    unsigned n;
    if (tried) return;
    tried = 1;
    for (n = 1024; n >= 320; n -= 192) {
        void *blk = malloc(n * sizeof(NatGrp)), *probe;
        if (!blk) continue;
        probe = malloc(98304); /* the plane cache and the rest of the program take what is left */
        if (!probe) { free(blk); continue; }
        free(probe);
        s_nat = (NatGrp *)blk;
        s_natMax = n;
        return;
    }
}
static unsigned s_natN, s_natPolys, s_natCap;
int g_dsNatOn = 1;
int g_dsNatCull = 0; /* 0 cull front (PS1-visible = GL back), 1 cull back, 2 none */
unsigned g_dsNatStat[6];

int dsGxNatGroup(const int32_t *r9, const int32_t *t3, const uint32_t *prim, const int16_t *vtx, unsigned n, int h)
{
    NatGrp *g;
    int i;
    if (!s_nat) natInit();
    if (!g_dsNatOn || s_natN >= s_natMax) { g_dsNatStat[3]++; return -1; }
    g = &s_nat[s_natN];
    for (i = 0; i < 9; i++) g->r[i] = r9[i];
    for (i = 0; i < 3; i++) g->t[i] = t3[i];
    g->prim = prim; g->vtx = vtx; g->hdr = prim[0]; g->n = n; g->h = h; g->kind = 0;
    return (int)s_natN++;
}

int dsGxNatGroupLit(const int32_t *r9, const int32_t *t3, const uint32_t *prim, const int16_t *vtx, const int16_t *nrm, unsigned n, int h, int kind,
                    const int32_t *llm, const int32_t *lcm, const int32_t *bk, const int32_t *light0)
{
    int i, gi = dsGxNatGroup(r9, t3, prim, vtx, n, h);
    NatGrp *g;
    if (gi < 0) return -1;
    g = &s_nat[gi];
    g->kind = kind; g->nrm = nrm;
    for (i = 0; i < 9; i++) { g->llm[i] = llm[i]; g->lcm[i] = lcm[i]; }
    for (i = 0; i < 3; i++) { g->bk[i] = bk[i]; g->light0[i] = light0[i]; }
    return gi;
}

/* ndc z = A + B / z_world: near 100 -> -0.99, infinity -> 0.90; the 2D layers sit at -1 and +0.977 */
#define NAT_A 3698
#define NAT_B (-3029)

static void natProj(int h, int cx, int cy)
{
    m4x4 p;
    memset(&p, 0, sizeof p);
    p.m[0] = h * 128 / 5;
    p.m[5] = -(h * 512 / 15);
    p.m[8] = (cx - 160) * 128 / 5;
    p.m[9] = -((cy - 120) * 512 / 15);
    p.m[10] = NAT_A;
    p.m[11] = 4096;
    p.m[14] = NAT_B;
    glMatrixMode(GL_PROJECTION);
    glLoadMatrix4x4(&p);
    glMatrixMode(GL_MODELVIEW);
}

static void ortho2d(void)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrthof32(0, 1 << 12, 3 << 10, 0, -(1 << 12), 1 << 12);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}



/* ---- CPU pre-filter: a polygon the geometry engine would reject costs it as much as one it draws, so the
 * obvious ones are dropped before they are sent: all corners behind the near plane or beyond one side of the
 * view, or facing away (no divisions: the sign of dot(normal, corner) in camera space). ---- */
static unsigned s_natCulled, s_natSeen;
/* Camera-space corners are worked out once per vertex (direct-mapped cache, tagged with the group and the
 * frame), not once per polygon: most vertices belong to four to six faces. */
typedef struct { uint32_t tag, gen; int x, y, z; uint32_t code; } VCache;
static VCache s_vc[256];
#define VC_NEAR 1u   /* z <= 64 */
#define VC_BEHIND 2u /* z <= 0 */
#define VC_SIDES 0x3Cu /* left, right, top, bottom of a view a little wider than 320 x 240 */

static inline const VCache *vcGet(const NatGrp *g, unsigned gi, unsigned idx)
{
    VCache *e = &s_vc[(idx + gi * 131u) & 255];
    uint32_t tag = (gi << 16) | idx;
    if (e->tag != tag || e->gen != s_frameNo) {
        const int16_t *v = g->vtx + idx * 4;
        int x = v[0], y = v[1], z = v[2], H = g->h, cx, cy, cz;
        uint32_t code = 0;
        cx = ((g->r[0] * x + g->r[1] * y + g->r[2] * z) >> 12) + g->t[0];
        cy = ((g->r[3] * x + g->r[4] * y + g->r[5] * z) >> 12) + g->t[1];
        cz = ((g->r[6] * x + g->r[7] * y + g->r[8] * z) >> 12) + g->t[2];
        if (cz <= 64) code |= VC_NEAR;
        if (cz <= 0) code |= VC_BEHIND;
        else {
            long long zx = 200LL * cz, zy = 150LL * cz, px = (long long)cx * H, py = (long long)cy * H;
            if (px < -zx) code |= 4u;
            if (px > zx) code |= 8u;
            if (py < -zy) code |= 16u;
            if (py > zy) code |= 32u;
        }
        e->tag = tag; e->gen = s_frameNo; e->x = cx; e->y = cy; e->z = cz; e->code = code;
    }
    return e;
}

SR_ITCM static int natKeep(const NatGrp *g, unsigned gi, const unsigned *vn, unsigned nv, int dbl)
{
    const VCache *c[4];
    uint32_t andc = ~0u, orc = 0;
    unsigned i;
    s_natSeen++;
    for (i = 0; i < nv; i++) {
        c[i] = vcGet(g, gi, vn[i]);
        andc &= c[i]->code;
        orc |= c[i]->code;
    }
    if (andc & (VC_NEAR | VC_SIDES)) { s_natCulled++; return 0; } /* all behind the near plane, or all beyond one side */
    if (!dbl && g_dsNatCull != 2 && !(orc & VC_BEHIND)) {
        int ax = c[1]->x - c[0]->x, ay = c[1]->y - c[0]->y, az = c[1]->z - c[0]->z;
        int bx = c[2]->x - c[0]->x, by = c[2]->y - c[0]->y, bz = c[2]->z - c[0]->z;
        long long d;
        if (ax > -16384 && ax < 16384 && ay > -16384 && ay < 16384 && az > -16384 && az < 16384 &&
            bx > -16384 && bx < 16384 && by > -16384 && by < 16384 && bz > -16384 && bz < 16384) {
            /* edges small: normal in 32 bits; only its direction matters, so scale it to 13 bits (the corner is big) */
            int nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
            unsigned m = (unsigned)((nx < 0 ? -nx : nx) | (ny < 0 ? -ny : ny) | (nz < 0 ? -nz : nz));
            int k = m ? 19 - __builtin_clz(m) : 0;
            if (k < 0) k = 0;
            d = (nx >> k) * (c[0]->x >> 3) + (ny >> k) * (c[0]->y >> 3) + (nz >> k) * (c[0]->z >> 3);
        } else {
            long long nx = (long long)ay * bz - (long long)az * by, ny = (long long)az * bx - (long long)ax * bz, nz = (long long)ax * by - (long long)ay * bx;
            d = nx * c[0]->x + ny * c[0]->y + nz * c[0]->z;
        }
        if (d != 0 && (g_dsNatCull == 0 ? d < 0 : d > 0)) { s_natCulled++; return 0; } /* edge-on polygons go to the engine */
    }
    return 1;
}

/* ---- Plane cache: the facing of a polygon is a fixed plane of the model (normal . corner = d); with the eye in
 * object space the test is one dot product and the corners are not read for a culled face. Built once per group
 * (keyed by the primitive array, validated by a checksum, dropped when the disc is read again). ---- */
typedef struct { int16_t n[3]; int16_t pad; int32_t d; } Plane;
typedef struct { const uint32_t *prim; const int16_t *vtx; uint32_t hdr, n, chk, vf, uf; int32_t off, cx, cy, cz, rad; uint32_t bkRun; uint16_t bkNRuns; uint8_t bkState; } PSet; /* bkState: 0 not baked, 1 baked, 2 not bakeable */
#define PS_N 1024
/* both pools come from the heap (what the program leaves), the planes as many as fit */
static Plane *s_planes;
static unsigned s_plCap;
static PSet *s_ps;
static void psInit(void)
{
    static int tried;
    unsigned n;
    if (tried) return;
    tried = 1;
    s_ps = (PSet *)calloc(PS_N, sizeof(PSet));
    if (!s_ps) return;
    for (n = 16384; n >= 3072; n -= 3072) {
        void *blk = malloc(n * sizeof(Plane)), *probe;
        if (!blk) continue;
        probe = malloc(65536); /* the rest of the program keeps a little heap */
        if (!probe) { free(blk); continue; }
        free(probe);
        s_planes = (Plane *)blk;
        s_plCap = n;
        return;
    }
    free(s_ps);
    s_ps = 0;
}
static unsigned s_plUsed, s_psGen;
static unsigned s_bkWn, s_bkUn, s_bkRn; /* baked-list pool use (below) */
unsigned g_dsPlaneGen;
static const Plane *s_fpl;       /* planes of the group being drawn, or 0: the per-corner filter */
static int s_pe[3], s_psgn, s_pmode; /* eye in object space, sign of the rotation's determinant, 0 cull front / 1 cull back / 2 none */
static long long s_pmarg;

static inline void primVn(const NatGrp *g, const uint32_t *w, unsigned nv, unsigned *vn)
{
    unsigned mode = g->hdr >> 24, q;
    if (g->kind) {
        for (q = 0; q < nv; q++) vn[q] = w[1 + nv + q] >> 16;
    } else {
        unsigned idx = 1 + ((mode & 4) ? nv : 0) + ((mode & 0x10) ? nv : 1);
        for (q = 0; q < nv; q++) vn[q] = (w[idx + (q >> 1)] >> ((q & 1) * 16)) & 0xFFFF;
    }
}

static uint32_t psChk(const NatGrp *g)
{
    unsigned stride = ((g->hdr >> 8) & 0xFF) + 1, k, j, lim = stride < 6 ? stride : 6;
    uint32_t c = g->n * 31u + g->hdr;
    unsigned at[3];
    at[0] = 0; at[1] = g->n / 2; at[2] = g->n ? g->n - 1 : 0;
    for (k = 0; k < 3; k++)
        for (j = 0; j < lim; j++) c = (c * 16777619u) ^ g->prim[at[k] * stride + j];
    c = (c * 16777619u) ^ ((const uint32_t *)g->vtx)[0];
    c = (c * 16777619u) ^ ((const uint32_t *)g->vtx)[1];
    return c;
}

static void psWipe(void)
{
    unsigned i;
    s_plWipes++;
    for (i = 0; i < PS_N; i++) s_ps[i].prim = 0;
    s_plUsed = 0;
    s_bkWn = s_bkUn = s_bkRn = 0; /* the lists belonged to those groups */
}

static void psBuild(const NatGrp *g, PSet *e)
{
    unsigned mode = g->hdr >> 24, nv = (mode & 8) ? 4 : 3, stride = ((g->hdr >> 8) & 0xFF) + 1, i, q;
    int mn[3] = {32767, 32767, 32767}, mx[3] = {-32768, -32768, -32768};
    Plane *pl = &s_planes[e->off];
    for (i = 0; i < g->n; i++) {
        unsigned vn[4];
        const int16_t *v[4];
        long long ax, ay, az, bx, by, bz, nx, ny, nz, m;
        int sh;
        primVn(g, g->prim + i * stride, nv, vn);
        for (q = 0; q < nv; q++) {
            int t;
            v[q] = g->vtx + vn[q] * 4;
            for (t = 0; t < 3; t++) {
                if (v[q][t] < mn[t]) mn[t] = v[q][t];
                if (v[q][t] > mx[t]) mx[t] = v[q][t];
            }
        }
        ax = v[1][0] - v[0][0]; ay = v[1][1] - v[0][1]; az = v[1][2] - v[0][2];
        bx = v[2][0] - v[0][0]; by = v[2][1] - v[0][1]; bz = v[2][2] - v[0][2];
        nx = ay * bz - az * by; ny = az * bx - ax * bz; nz = ax * by - ay * bx;
        m = (nx < 0 ? -nx : nx) | (ny < 0 ? -ny : ny) | (nz < 0 ? -nz : nz);
        if (m == 0) { pl[i].n[0] = pl[i].n[1] = pl[i].n[2] = 0; pl[i].d = 0; continue; }
        sh = (64 - __builtin_clzll((unsigned long long)m)) - 14; /* the largest component gets 14 bits */
        if (sh >= 0) { nx >>= sh; ny >>= sh; nz >>= sh; }
        else { nx <<= -sh; ny <<= -sh; nz <<= -sh; }
        pl[i].n[0] = (int16_t)nx; pl[i].n[1] = (int16_t)ny; pl[i].n[2] = (int16_t)nz;
        pl[i].d = (int32_t)(nx * v[0][0] + ny * v[0][1] + nz * v[0][2]);
    }
    e->cx = (mn[0] + mx[0]) / 2; e->cy = (mn[1] + mx[1]) / 2; e->cz = (mn[2] + mx[2]) / 2;
    e->rad = ((mx[0] - mn[0]) + (mx[1] - mn[1]) + (mx[2] - mn[2])) / 2 + 2;
}

SR_ITCM static PSet *psGet(const NatGrp *g)
{
    uint32_t chk;
    unsigned h = (((uintptr_t)g->prim >> 3) * 2654435761u) >> 22, p;
    PSet *slot = 0, *old = 0;
    if (s_psGen != g_dsPlaneGen) { s_psGen = g_dsPlaneGen; psWipe(); }
    for (p = 0; p < 8; p++) {
        PSet *e = &s_ps[(h + p) & (PS_N - 1)];
        if (e->prim == g->prim) {
            if (e->vtx == g->vtx && e->hdr == g->hdr && e->n == g->n) {
                e->uf = s_frameNo;
                /* the checksum reads the model's memory: once a second is enough (the disc read bumps the generation) */
                if (s_frameNo - e->vf < 30u) return e;
                chk = psChk(g);
                if (e->chk == chk) { e->vf = s_frameNo; return e; }
            }
            slot = e;
            break;
        }
        if (!e->prim) { if (!slot) slot = e; }
        else if (!old || e->uf < old->uf) old = e; /* the one not drawn for longest */
    }
    chk = psChk(g);
    if (!slot) slot = old;
    slot->uf = s_frameNo;
    if (g->n > s_plCap) { slot->prim = g->prim; slot->vtx = g->vtx; slot->hdr = g->hdr; slot->n = g->n; slot->chk = chk; slot->vf = s_frameNo; slot->off = -1; slot->bkState = 2; return slot; }
    if (s_plUsed + g->n > s_plCap) { psWipe(); slot = &s_ps[h & (PS_N - 1)]; slot->uf = s_frameNo; }
    slot->prim = g->prim; slot->vtx = g->vtx; slot->hdr = g->hdr; slot->n = g->n; slot->chk = chk; slot->vf = s_frameNo; slot->bkState = 0;
    slot->off = (int32_t)s_plUsed;
    s_plUsed += g->n;
    {
        unsigned t0 = dsProfNow();
        psBuild(g, slot);
        g_prof[11] += dsProfNow() - t0;
        s_plBuilt++;
    }
    return slot;
}

/* 0: planes not usable (per-corner filter), 1: planes set up, 2: the whole group is out of view */
static PSet *s_curPs;
static int32_t s_xk[12]; /* the placement the next three were computed for */
static int s_xv, s_xrot, s_xdet;
static long long s_xLb;
SR_ITCM static int planeGroup(const NatGrp *g)
{
    PSet *ps;
    int i, H = g->h, ccx, ccy, ccz, rad, tx = g->t[0], ty = g->t[1], tz = g->t[2];
    long long det, L;
    s_fpl = 0;
    if (!g->n) return 0;
    if (!s_ps) { psInit(); if (!s_ps) return 0; } /* no heap: the per-corner filter */
    if (!s_xv || memcmp(g->r, s_xk, 48)) { /* a new placement: the rotation check, the determinant and the eye position follow it */
        s_xrot = 1;
        for (i = 0; i < 9; i += 3) {
            int q = g->r[i] * g->r[i] + g->r[i + 1] * g->r[i + 1] + g->r[i + 2] * g->r[i + 2];
            if (q < 16450000 || q > 17100000) s_xrot = 0; /* not a rotation (4096^2 = 16777216 +- 2 %) */
        }
        memcpy(s_xk, g->r, 48); s_xv = 1; s_xdet = 0;
    }
    if (!s_xrot) return 0;
    ps = psGet(g);
    if (ps->off < 0) return 0;
    rad = ps->rad;
    ccx = ((g->r[0] * ps->cx + g->r[1] * ps->cy + g->r[2] * ps->cz) >> 12) + tx;
    ccy = ((g->r[3] * ps->cx + g->r[4] * ps->cy + g->r[5] * ps->cz) >> 12) + ty;
    ccz = ((g->r[6] * ps->cx + g->r[7] * ps->cy + g->r[8] * ps->cz) >> 12) + tz;
    if (ccz + rad <= 64 ||
        (long long)ccx * H + 200LL * ccz < -(long long)rad * (H + 200) ||
        -(long long)ccx * H + 200LL * ccz < -(long long)rad * (H + 200) ||
        (long long)ccy * H + 150LL * ccz < -(long long)rad * (H + 150) ||
        -(long long)ccy * H + 150LL * ccz < -(long long)rad * (H + 150)) {
        s_natSeen += g->n; s_natCulled += g->n;
        return 2;
    }
    if (ccz - rad > g_dsFar || (long long)rad * H < (long long)ccz * 1) { /* beyond the draw distance, or under a pixel across */
        s_natSeen += g->n; s_natCulled += g->n; s_farCut++;
        return 2;
    }
    if (!s_xdet) {
        det = (long long)g->r[0] * ((long long)g->r[4] * g->r[8] - (long long)g->r[5] * g->r[7])
            - (long long)g->r[1] * ((long long)g->r[3] * g->r[8] - (long long)g->r[5] * g->r[6])
            + (long long)g->r[2] * ((long long)g->r[3] * g->r[7] - (long long)g->r[4] * g->r[6]);
        s_psgn = det < 0 ? -1 : 1;
        s_pe[0] = -((g->r[0] * tx + g->r[3] * ty + g->r[6] * tz) >> 12);
        s_pe[1] = -((g->r[1] * tx + g->r[4] * ty + g->r[7] * tz) >> 12);
        s_pe[2] = -((g->r[2] * tx + g->r[5] * ty + g->r[8] * tz) >> 12);
        s_xLb = (long long)(tx < 0 ? -tx : tx) + (ty < 0 ? -ty : ty) + (tz < 0 ? -tz : tz);
        s_xdet = 1;
    }
    L = s_xLb + rad;
    s_pmarg = 128 * L + 4096;
    s_pmode = ((g->hdr >> 16) & 2) ? 2 : g_dsNatCull == 0 ? 0 : g_dsNatCull == 1 ? 1 : 2;
    s_fpl = &s_planes[ps->off];
    s_curPs = ps;
    return 1;
}

static inline int planeCull(const Plane *p)
{
    long long s;
    if (s_pmode == 2) return 0;
    s = (long long)p->d - ((long long)p->n[0] * s_pe[0] + (long long)p->n[1] * s_pe[1] + (long long)p->n[2] * s_pe[2]);
    if (s_psgn < 0) s = -s;
    return s_pmode == 0 ? s < -s_pmarg : s > s_pmarg;
}

/* The PlayStation's GTE lighting of one normal (NCCT with colour 0x80): ambient + colours x max(0, light . n), 0x80 = neutral. Returns r | g << 8 | b << 16. */

/* L+R+X cycles g_dsDry (timing only): 1 nothing is sent to the geometry engine, 2 also no texture / vertex work after the filter,
 * 3 also no filter (only the loops and the matrices); the picture disappears */
int g_dsDry;
static inline void xBegin(int m) { if (!g_dsDry) glBegin(m); }
static inline void xEnd(void) { if (!g_dsDry) glEnd(); }
static inline void xColor(unsigned c) { if (!g_dsDry) glColor(c); }
static inline void xTex(int u, int v) { if (!g_dsDry) glTexCoord2t16(u, v); }
static inline void xVtx(int x, int y, int z) { if (!g_dsDry) glVertex3v16(x, y, z); }
static inline uint32_t litWord(const NatGrp *g, const int16_t *n)
{
    int nx = n[0], ny = n[1], nz = n[2], d0, d1, d2, c[3], k;
    d0 = (g->llm[0] * nx + g->llm[1] * ny + g->llm[2] * nz) >> 12; if (d0 < 0) d0 = 0;
    d1 = (g->llm[3] * nx + g->llm[4] * ny + g->llm[5] * nz) >> 12; if (d1 < 0) d1 = 0;
    d2 = (g->llm[6] * nx + g->llm[7] * ny + g->llm[8] * nz) >> 12; if (d2 < 0) d2 = 0;
    for (k = 0; k < 3; k++) {
        int l = g->bk[k] + ((g->lcm[k * 3] * d0 + g->lcm[k * 3 + 1] * d1 + g->lcm[k * 3 + 2] * d2) >> 12);
        l >>= 5; /* 4096 = 1.0 -> 0x80 */
        c[k] = l < 0 ? 0 : l > 255 ? 255 : l;
    }
    return (uint32_t)c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16;
}

/* lighting and environment coordinates of a normal, once per normal */
typedef struct { uint32_t tag, gen, litw; } NCache;
typedef struct { uint32_t tag, gen; int16_t mx, my; } NEnv;
static NCache s_nc[512];
static NEnv s_ne[512];
static inline const NCache *ncGet(const NatGrp *g, unsigned gi, unsigned idx)
{
    NCache *e = &s_nc[(idx + gi * 131u) & 511];
    uint32_t tag = (gi << 16) | idx;
    if (e->tag != tag || e->gen != s_frameNo) {
        const int16_t *nr = g->nrm + idx * 4;
        e->litw = litWord(g, nr);
        e->tag = tag; e->gen = s_frameNo;
    }
    return e;
}
/* the environment layer's coordinates of a normal, only for groups that have the layer */
static inline const NEnv *neGet(const NatGrp *g, unsigned gi, unsigned idx)
{
    NEnv *e = &s_ne[(idx + gi * 131u) & 511];
    uint32_t tag = (gi << 16) | idx;
    if (e->tag != tag || e->gen != s_frameNo) {
        const int16_t *nr = g->nrm + idx * 4;
        e->mx = (int16_t)((g->r[0] * nr[0] + g->r[1] * nr[1] + g->r[2] * nr[2]) >> 12);
        e->my = (int16_t)((g->r[3] * nr[0] + g->r[4] * nr[1] + g->r[5] * nr[2]) >> 12);
        e->tag = tag; e->gen = s_frameNo;
    }
    return e;
}


/* ---- Baked display lists. An unlit, opaque group is turned once into packed GX command lists: its polygons are sorted by
 * texture (a run per page / CLUT and the smallest rectangle holding the run's coordinates), neighbouring quads that share an
 * edge (and the same colours and coordinates along it) become one quad strip, and every polygon or strip is a ready list of
 * colour / texture / vertex commands. Drawing a frame is then the plane test of each unit and a copy of its words to the FIFO:
 * no corner is read, no colour or coordinate worked out. The lists live in a pool taken from the heap at start; when it is full
 * they are all dropped and made again as the groups are drawn. ---- */
#define BK_MAXN 640
typedef struct { uint16_t tp, clut, rect, nu, pg, pl; uint32_t u0; } BRun;                      /* rect 0xFFFF: untextured */
typedef struct { uint32_t off; uint16_t pl[4]; uint8_t nw, nq, pad[2]; } BUnit;          /* the polygons' plane numbers, for the culling test */
typedef struct { uint32_t key; uint16_t idx; uint8_t umin, umax, vmin, vmax; } BInfo;
typedef struct { const int16_t *p; uint32_t uv, col; } BV;
static uint32_t *s_bkW;
static BUnit *s_bkU;
static BRun *s_bkR;
static unsigned s_bkWcap, s_bkUcap, s_bkRcap, s_bakeBudget;
int g_dsBake = 0; /* L+R+Y: the lists were not faster than the per-polygon path on a first test */
unsigned g_bkSt[5]; /* groups drawn from lists, units, strips, groups baked, pool KB */
static BInfo s_bi[BK_MAXN];
static uint8_t s_bkUsed[BK_MAXN];
#define BAKE_PER_FRAME 700

static void bkInit(void)
{
    static int tried;
    unsigned kb;
    if (tried) return;
    tried = 1;
    for (kb = 192; kb >= 64; kb -= 64) {
        unsigned bytes = kb * 1024, W = bytes / 17 * 3; /* words 4 B, units W / 12 x 16 B, runs W / 48 x 16 B */
        uint8_t *blk = (uint8_t *)malloc(bytes), *probe;
        if (!blk) continue;
        probe = (uint8_t *)malloc(65536); /* the rest of the program keeps a little heap */
        if (!probe) { free(blk); continue; }
        free(probe);
        s_bkWcap = W; s_bkUcap = W / 12; s_bkRcap = W / 48;
        s_bkW = (uint32_t *)blk;
        s_bkU = (BUnit *)(blk + 4 * W);
        s_bkR = (BRun *)(blk + 4 * W + 16 * s_bkUcap);
        g_bkSt[4] = kb;
        return;
    }
}

static void bkWipe(void)
{
    unsigned i;
    s_bkWn = s_bkUn = s_bkRn = 0;
    for (i = 0; i < PS_N; i++) if (s_ps[i].bkState == 1) s_ps[i].bkState = 0;
}

static inline uint32_t bakeCol(uint32_t w, int tex, unsigned code)
{
    unsigned r = w & 0xFF, g = (w >> 8) & 0xFF, b = (w >> 16) & 0xFF;
    if (!tex) return RGB15(r >> 3, g >> 3, b >> 3);
    if (code & 1) return RGB15(31, 31, 31);
    r >>= 2; g >>= 2; b >>= 2;
    return RGB15(r > 31 ? 31 : r, g > 31 ? 31 : g, b > 31 ? 31 : b);
}

static int bkCmp(const void *a, const void *b)
{
    const BInfo *x = (const BInfo *)a, *y = (const BInfo *)b;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return (int)x->idx - (int)y->idx;
}

static inline int bkWl(unsigned lo, unsigned hi)
{
    int l = 6;
    while (l < 8 && (lo >> l) != (hi >> l)) l++;
    return l;
}

static void bkVert(BV *o, const NatGrp *g, const uint32_t *w, unsigned nv, unsigned j, int texd, int gour, unsigned ou, unsigned ov, unsigned sh)
{
    unsigned mode = g->hdr >> 24, idx = 1 + (texd ? nv : 0);
    const uint32_t *col = w + idx, *vi;
    unsigned vn;
    idx += gour ? nv : 1;
    vi = w + idx;
    vn = (vi[j >> 1] >> ((j & 1) * 16)) & 0xFFFF;
    o->p = g->vtx + vn * 4;
    o->col = bakeCol(gour ? col[j] : col[0], texd, mode);
    o->uv = 0;
    if (texd) {
        unsigned u = w[1 + j] & 0xFF, v = (w[1 + j] >> 8) & 0xFF;
        o->uv = ((((v - ov) << sh) & 0xFFFF) << 16) | (((u - ou) << sh) & 0xFFFF);
    }
}

static inline int bvEq(const BV *a, const BV *b, int tex)
{
    return a->p[0] == b->p[0] && a->p[1] == b->p[1] && a->p[2] == b->p[2] && a->col == b->col && (!tex || a->uv == b->uv);
}

/* packs the commands of one unit as a display list: command words (four a word) each followed by its parameters */
__attribute__((noinline)) static unsigned bkEmit(uint32_t *out, unsigned type, const BV *v, unsigned nvert, int tex)
{
    uint8_t cmd[40], np[40];
    uint32_t par[80];
    unsigned nc = 0, pc = 0, k, o = 0, c = 0, q = 0;
    cmd[nc] = 0x40; np[nc++] = 1; par[pc++] = type;
    for (k = 0; k < nvert; k++) {
        cmd[nc] = 0x20; np[nc++] = 1; par[pc++] = v[k].col;
        if (tex) { cmd[nc] = 0x22; np[nc++] = 1; par[pc++] = v[k].uv; }
        cmd[nc] = 0x23; np[nc++] = 2;
        par[pc++] = ((uint32_t)(uint16_t)v[k].p[1] << 16) | (uint16_t)v[k].p[0];
        par[pc++] = (uint16_t)v[k].p[2];
    }
    cmd[nc] = 0x41; np[nc++] = 0;
    while (c < nc) {
        unsigned m = nc - c < 4 ? nc - c : 4, j, x;
        uint32_t cw = 0;
        for (j = 0; j < m; j++) cw |= (uint32_t)cmd[c + j] << (8 * j);
        out[o++] = cw;
        for (j = 0; j < m; j++) for (x = 0; x < np[c + j]; x++) out[o++] = par[q++];
        c += m;
    }
    return o;
}

__attribute__((noinline)) static int bakeBuild(const NatGrp *g, PSet *ps)
{
    static const uint8_t cyc[4] = {0, 1, 3, 2};
    unsigned mode = g->hdr >> 24, nv = (mode & 8) ? 4 : 3, stride = ((g->hdr >> 8) & 0xFF) + 1, n = g->n, i, j, r0, i0;
    int texd = (mode & 4) != 0, gour = (mode & 0x10) != 0;
    if (n > BK_MAXN) { ps->bkState = 2; return 0; }
    if (s_bkWn + n * 24 > s_bkWcap || s_bkUn + n > s_bkUcap || s_bkRn + n > s_bkRcap) {
        bkWipe();
        if (n * 24 > s_bkWcap || n > s_bkUcap || n > s_bkRcap) { ps->bkState = 2; return 0; }
    }
    for (i = 0; i < n; i++) {
        const uint32_t *w = g->prim + i * stride;
        BInfo *b = &s_bi[i];
        b->idx = (uint16_t)i;
        b->key = texd ? ((w[2] >> 16) << 16) | (w[1] >> 16) : 0;
        b->umin = b->vmin = 255; b->umax = b->vmax = 0;
        if (texd)
            for (j = 0; j < nv; j++) {
                unsigned u = w[1 + j] & 0xFF, v = (w[1 + j] >> 8) & 0xFF;
                if (u < b->umin) b->umin = (uint8_t)u;
                if (u > b->umax) b->umax = (uint8_t)u;
                if (v < b->vmin) b->vmin = (uint8_t)v;
                if (v > b->vmax) b->vmax = (uint8_t)v;
            }
    }
    qsort(s_bi, n, sizeof(BInfo), bkCmp);
    memset(s_bkUsed, 0, n);
    r0 = s_bkRn;
    i0 = 0;
    while (i0 < n) {
        unsigned key = s_bi[i0].key, i1 = i0 + 1, p, tpg = key >> 16, depth = (tpg >> 7) & 3;
        unsigned umin = s_bi[i0].umin, umax = s_bi[i0].umax, vmin = s_bi[i0].vmin, vmax = s_bi[i0].vmax, rect, ou = 0, ov = 0, sh = 4;
        BRun *run = &s_bkR[s_bkRn++];
        if (texd && depth < 2) {
            while (i1 < n && s_bi[i1].key == key) {
                unsigned a = umin < s_bi[i1].umin ? umin : s_bi[i1].umin, b = umax > s_bi[i1].umax ? umax : s_bi[i1].umax;
                unsigned c = vmin < s_bi[i1].vmin ? vmin : s_bi[i1].vmin, d = vmax > s_bi[i1].vmax ? vmax : s_bi[i1].vmax;
                if (bkWl(a, b) > 7 || bkWl(c, d) > 7) break; /* a run's rectangle stays within 128 x 128 texels */
                umin = a; umax = b; vmin = c; vmax = d;
                i1++;
            }
            {
                int wl = bkWl(umin, umax), hl = bkWl(vmin, vmax);
                rect = RECT((umin >> wl) << wl, (vmin >> hl) << hl, wl, hl) | RHALF;
                ou = RX0(rect); ov = RY0(rect); sh = 3;
            }
        } else {
            while (i1 < n && s_bi[i1].key == key) i1++;
            rect = texd ? RECT_WHOLE : 0xFFFFu;
        }
        run->pg = 0xFFFF; run->pl = 0xFFFF; run->tp = (uint16_t)tpg; run->clut = (uint16_t)(key & 0xFFFF); run->rect = (uint16_t)rect; run->nu = 0; run->u0 = s_bkUn;
        for (p = i0; p < i1; p++) {
            const uint32_t *w;
            BV pv[4], sv[10];
            unsigned nq = 1, ns = 0, nw;
            uint16_t pl[4] = {0, 0, 0, 0};
            BUnit *u;
            if (s_bkUsed[p]) continue;
            s_bkUsed[p] = 1;
            w = g->prim + s_bi[p].idx * stride;
            for (j = 0; j < nv; j++) bkVert(&pv[j], g, w, nv, j, texd, gour, ou, ov, sh);
            pl[0] = s_bi[p].idx;
            u = &s_bkU[s_bkUn];
            u->off = s_bkWn;
            if (nv == 4) {
                for (j = 0; j < 4; j++) sv[j] = pv[j];
                ns = 4;
                while (nq < 4) { /* the next quad of the run (within 16) that continues the strip along its last edge */
                    unsigned q, found = 0;
                    for (q = p + 1; q < i1 && q <= p + 16 && !found; q++) {
                        BV qv[4];
                        unsigned r;
                        if (s_bkUsed[q]) continue;
                        {
                            const uint32_t *w2 = g->prim + s_bi[q].idx * stride;
                            for (j = 0; j < 4; j++) bkVert(&qv[j], g, w2, nv, j, texd, gour, ou, ov, sh);
                        }
                        for (r = 0; r < 4; r++)
                            if (bvEq(&qv[cyc[r]], &sv[ns - 2], texd) && bvEq(&qv[cyc[(r + 1) & 3]], &sv[ns - 1], texd)) {
                                sv[ns] = qv[cyc[(r + 3) & 3]]; sv[ns + 1] = qv[cyc[(r + 2) & 3]];
                                ns += 2;
                                pl[nq++] = s_bi[q].idx;
                                s_bkUsed[q] = 1;
                                found = 1;
                                break;
                            }
                    }
                    if (!found) break;
                }
                if (nq > 1) nw = bkEmit(s_bkW + s_bkWn, 3, sv, ns, texd);
                else {
                    BV qd[4];
                    qd[0] = pv[0]; qd[1] = pv[1]; qd[2] = pv[3]; qd[3] = pv[2];
                    nw = bkEmit(s_bkW + s_bkWn, 1, qd, 4, texd);
                }
            } else nw = bkEmit(s_bkW + s_bkWn, 0, pv, 3, texd);
            u->nw = (uint8_t)nw; u->nq = (uint8_t)nq;
            for (j = 0; j < 4; j++) u->pl[j] = pl[j];
            s_bkWn += nw; s_bkUn++; run->nu++;
        }
        i0 = i1;
    }
    ps->bkRun = r0; ps->bkNRuns = (uint16_t)(s_bkRn - r0); ps->bkState = 1;
    g_bkSt[3]++;
    return 1;
}

static int bakeEnsure(const NatGrp *g, PSet *ps)
{
    if (ps->bkState == 1) return 1;
    if (ps->bkState == 2 || !s_bkW) return 0;
    if (s_bakeBudget < g->n && s_bakeBudget != BAKE_PER_FRAME) return 0; /* later: a few groups a frame */
    s_bakeBudget = s_bakeBudget > g->n ? s_bakeBudget - g->n : 0;
    {
        unsigned t0 = dsProfNow();
        int r = bakeBuild(g, ps);
        g_prof[11] += dsProfNow() - t0;
        return r;
    }
}

/* a polygon whose texture could not be bound: flat colour, drawn the ordinary way */
static void emitFlat(const NatGrp *g, unsigned i)
{
    static const uint8_t order4[4] = {0, 1, 3, 2};
    unsigned mode = g->hdr >> 24, nv = (mode & 8) ? 4 : 3, stride = ((g->hdr >> 8) & 0xFF) + 1, k, idx = 1;
    int texd = (mode & 4) != 0, gour = (mode & 0x10) != 0;
    const uint32_t *w = g->prim + i * stride, *col, *vi;
    if (texd) idx += nv;
    col = w + idx;
    idx += gour ? nv : 1;
    vi = w + idx;
    xBegin(nv == 4 ? GL_QUADS : GL_TRIANGLES);
    for (k = 0; k < nv; k++) {
        unsigned j = nv == 4 ? order4[k] : k, vn = (vi[j >> 1] >> ((j & 1) * 16)) & 0xFFFF;
        const int16_t *v = g->vtx + vn * 4;
        colourT(gour ? col[j] : col[0], 0, mode);
        xVtx(v[0], v[1], v[2]);
    }
    xEnd();
    s_natPolys++;
}

/* a run binds through the page and palette entries it found last time, checked, before the full lookup */
static inline int bindRun(BRun *rn)
{
    unsigned pg = rn->pg, pl = rn->pl;
    if (pg < NPG) {
        const PgEnt *e = &s_pg[pg];
        const PlEnt *l = &s_pl[pl];
        if (e->state == 1 && e->tp == (rn->tp & 0x19Fu) && e->rect == rn->rect && l->state == 1 && l->clut == rn->clut &&
            e->var == (l->ident ? VAR_SHARED : l->canon)) {
            s_pg[pg].last = s_pl[pl].last = s_frameNo;
            g_texSt[0]++;
            texUse((int)pg, (int)pl);
            return 1;
        }
    }
    {
        int ok = bindTexRect(rn->tp, rn->clut, rn->rect);
        if (ok && ((rn->tp >> 7) & 3) < 2 && s_bPg >= 0 && s_bPl >= 0) { rn->pg = (uint16_t)s_bPg; rn->pl = (uint16_t)s_bPl; }
        else rn->pg = 0xFFFF;
        return ok;
    }
}

SR_ITCM static void drawBaked(const NatGrp *g, const PSet *ps)
{
    unsigned r, nr = ps->bkNRuns;
    g_bkSt[0]++;
    for (r = 0; r < nr; r++) {
        BRun *rn = &s_bkR[ps->bkRun + r];
        const BUnit *u = &s_bkU[rn->u0], *ue = u + rn->nu;
        int ok = 1;
        if (rn->rect != 0xFFFFu) {
            if (g_dsDry < 2) ok = bindRun(rn);
        } else if (g_dsDry < 2) texOff();
        if (!ok) texOff();
        for (; u < ue; u++) {
            unsigned nq = u->nq, k;
            s_natSeen += nq;
            if (s_pmode != 2) {
                for (k = 0; k < nq; k++) if (!planeCull(&s_fpl[u->pl[k]])) break;
                if (k == nq) { s_natCulled += nq; continue; }
            }
            if (s_natPolys >= s_natCap) return;
            if (g_dsDry == 0) {
                if (ok) {
                    const uint32_t *src = s_bkW + u->off;
                    unsigned nw = u->nw;
                    volatile uint32_t *f = &GFX_FIFO;
                    while (nw >= 4) { f[0] = src[0]; f[1] = src[1]; f[2] = src[2]; f[3] = src[3]; src += 4; nw -= 4; }
                    while (nw--) *f = *src++;
                    s_natPolys += nq;
                    g_bkSt[1]++;
                    if (nq > 1) g_bkSt[2]++;
                } else
                    for (k = 0; k < nq; k++) emitFlat(g, u->pl[k]);
            } else s_natPolys += nq;
        }
    }
}

/* Lighting by the geometry engine. The PlayStation's light matrix rows are the (object space) directions towards the lights and
 * the colour matrix columns their colours: the engine gets the same three lights (direction = minus the row, colour = the
 * column scaled by the row's length), the background colour as the emission, and the normals untransformed (the vector matrix
 * is the identity while the position matrix carries the object's placement). Per vertex the CPU sends one packed normal. */
static void hwLightSetup(const NatGrp *g, const m4x3 *mv)
{
    unsigned j, k;
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    for (j = 0; j < 3; j++) {
        const int32_t *row = &g->llm[j * 3];
        int len = sqrt32(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]), c[3], sc;
        uint32_t col = 0;
        if (len < 64) { GFX_LIGHT_COLOR = (j << 30); continue; }
        sc = div32(511 << 12, len);
        for (k = 0; k < 3; k++) {
            int d = -((row[k] * sc) >> 12);
            c[k] = d > 511 ? 511 : d < -512 ? -512 : d;
        }
        for (k = 0; k < 3; k++) {
            int v = (g->lcm[k * 3 + j] * len) >> 19;
            col |= (uint32_t)(v < 0 ? 0 : v > 31 ? 31 : v) << (k * 5);
        }
        GFX_LIGHT_VECTOR = (j << 30) | ((uint32_t)c[0] & 0x3FF) | ((uint32_t)c[1] & 0x3FF) << 10 | ((uint32_t)c[2] & 0x3FF) << 20;
        GFX_LIGHT_COLOR = (j << 30) | col;
    }
    {
        uint32_t em = 0;
        for (k = 0; k < 3; k++) {
            int v = g->bk[k] >> 7;
            em |= (uint32_t)(v < 0 ? 0 : v > 31 ? 31 : v) << (k * 5);
        }
        GFX_DIFFUSE_AMBIENT = 0x7FFF;
        GFX_SPECULAR_EMISSION = em << 16;
    }
    glMatrixMode(GL_POSITION);
    glLoadMatrix4x3(mv);
    glMatrixMode(GL_MODELVIEW);
}
static inline uint32_t nrmWord(const int16_t *n)
{
    int x = n[0] >> 3, y = n[1] >> 3, z = n[2] >> 3;
    x = x > 511 ? 511 : x < -512 ? -512 : x;
    y = y > 511 ? 511 : y < -512 ? -512 : y;
    z = z > 511 ? 511 : z < -512 ? -512 : z;
    return ((uint32_t)x & 0x3FF) | ((uint32_t)y & 0x3FF) << 10 | ((uint32_t)z & 0x3FF) << 20;
}

SR_ITCM static void natLit(const NatGrp *g, unsigned gi, unsigned cull, int hw)
{
    unsigned fa = 0, fb = 0, fc = 0, fd = 0;
    int fine = g_dsFine, fx = g_dsFx;
    static const uint8_t order4[4] = {0, 1, 3, 2};
    unsigned mode = g->hdr >> 24, nv = (mode & 8) ? 4 : 3, stride = ((g->hdr >> 8) & 0xFF) + 1, i, k, inBegin = 0, pass;
    int trans = (g->kind == 3) || (mode & 2);
    unsigned lastKey = ~0u, lbits = hw ? (POLY_FORMAT_LIGHT0 | POLY_FORMAT_LIGHT1 | POLY_FORMAT_LIGHT2) : 0;
    int lastCell = -2;
    for (pass = 0; pass < (g->kind == 2 && fx < 1 && envAllowed() ? 2u : 1u); pass++) {
        if (pass == 0 && !trans) glPolyFmt(POLY_ALPHA(31) | cull | POLY_ID(0) | lbits);
        for (i = 0; i < g->n && s_natPolys < s_natCap; i++) {
            const uint32_t *w = g->prim + i * stride, *uv = w + 1, *nn = w + 1 + nv;
            int ok;
            if (g_dsDry >= 3) continue;
            if (fine) fa = dsProfNow();
            if (s_fpl) {
                s_natSeen++;
                if (planeCull(&s_fpl[i])) { s_natCulled++; if (fine) g_fine[0] += dsProfNow() - fa; continue; }
            } else {
                unsigned vn[4], q;
                for (q = 0; q < nv; q++) vn[q] = nn[q] >> 16;
                if (!natKeep(g, gi, vn, nv, (g->hdr >> 16) & 2)) { if (fine) g_fine[0] += dsProfNow() - fa; continue; }
            }
            if (fine) { fb = dsProfNow(); g_fine[0] += fb - fa; }
            if (g_dsDry == 2) continue;
            if (pass == 0) {
                unsigned key = (uv[1] >> 16) | ((uv[0] >> 16) << 16);
                unsigned rect = uvRect(uv[1] >> 16, uv, nv);
                if (key != lastKey || (rect != (unsigned)lastCell && !rectInside(rect, (unsigned)lastCell))) {
                    if (inBegin) { xEnd(); inBegin = 0; }
                    ok = bindTexRect(uv[1] >> 16, uv[0] >> 16, rect);
                    if (!ok) texOff();
                    lastKey = ok ? key : ~0u;
                    lastCell = (int)rect;
                } else ok = 1;
                if (fine) { fc = dsProfNow(); g_fine[1] += fc - fb; }
                if (trans) {
                    if (inBegin) { xEnd(); inBegin = 0; }
                    glPolyFmt(POLY_ALPHA(16) | cull | POLY_ID(1 + (s_polyId++ % 62)) | lbits);
                }
                if (!inBegin) { xBegin(nv == 4 ? GL_QUADS : GL_TRIANGLES); inBegin = 1; }
                for (k = 0; k < nv; k++) {
                    unsigned j = nv == 4 ? order4[k] : k;
                    const int16_t *v = g->vtx + (nn[j] >> 16) * 4;
                    if (fx >= 2) colourT(0x808080u, ok, mode);
                    else if (hw && !(mode & 1)) { if (!g_dsDry) { GFX_NORMAL = nrmWord(g->nrm + (nn[j] & 0xFFFF) * 4); s_lastCol = ~0u; } }
                    else colourT(ncGet(g, gi, nn[j] & 0xFFFF)->litw, ok, mode);
                    if (ok) xTex(((uv[j] & 0xFF) - s_uvOu) << s_uvSh, (((uv[j] >> 8) & 0xFF) - s_uvOv) << s_uvSh);
                    xVtx(v[0], v[1], v[2]);
                }
                s_natPolys++;
                if (trans) { xEnd(); inBegin = 0; }
                if (fine) { fd = dsProfNow(); g_fine[2] += fd - fc; }
            } else {
                /* environment layer: the normals turned by the object's rotation give the texture coordinates;
                 * added over the lit polygon where the depth is equal */
                if (lastKey != 0x7Bu) { /* the layer's texture, bound once for the group */
                    if (inBegin) { xEnd(); inBegin = 0; }
                    if (!bindTex(0x7B, 0x722D)) { texOff(); break; }
                    lastKey = 0x7Bu;
                }
                glPolyFmt(POLY_ALPHA(16) | cull | POLY_DEPTH_TEST_EQUAL | POLY_ID(1 + (s_polyId++ % 62)));
                xBegin(nv == 4 ? GL_QUADS : GL_TRIANGLES);
                for (k = 0; k < nv; k++) {
                    unsigned j = nv == 4 ? order4[k] : k;
                    const int16_t *v = g->vtx + (nn[j] >> 16) * 4;
                    const NEnv *nc = neGet(g, gi, nn[j] & 0xFFFF);
                    int mx = nc->mx, my = nc->my;
                    colourT((uint32_t)g->light0[0] | (uint32_t)g->light0[1] << 8 | (uint32_t)g->light0[2] << 16, 1, 0x26);
                    xTex(((mx >> 7) + 0x20) << 4, (((my >> 7) - 0x20) & 0xFF) << 4);
                    xVtx(v[0], v[1], v[2]);
                }
                xEnd();
                s_natPolys++;
            }
        }
        if (inBegin) { xEnd(); inBegin = 0; }
    }
}

SR_ITCM static void natDraw(int cx, int cy)
{
    static const uint8_t order4[4] = {0, 1, 3, 2};
    unsigned gi;
    int lastH = -1, lastCell = -2, mxKind = 0;
    const NatGrp *mxG = 0;
    unsigned lastKey = ~0u;
    for (gi = 0; gi < s_natN; gi++) {
        const NatGrp *g = &s_nat[gi];
        unsigned ilen = (g->hdr >> 8) & 0xFF, flag = (g->hdr >> 16) & 0xFF, mode = g->hdr >> 24;
        unsigned stride = ilen + 1, nv = (mode & 8) ? 4 : 3, i, k, inBegin = 0, cull;
        int texd = (mode & 4) != 0, gour = (mode & 0x10) != 0, trans = (mode & 2) != 0;
        m4x3 mv;
        int hw;
        unsigned ts = 0, fa = 0, fb = 0, fc = 0;
        if (s_natPolys >= s_natCap) break;
        if (g_dsFine) { g_fine[9] += (GFX_STATUS >> 16) & 0x1FF; g_fine[10]++; } /* commands waiting in the geometry FIFO */
        s_fpl = 0;
        if (g_dsFine) {
            unsigned ta = dsProfNow(), pr = g_dsDry < 3 ? (unsigned)planeGroup(g) : 0;
            g_fine[3] += dsProfNow() - ta; ts = dsProfNow();
            if (pr == 2) continue;
        } else if (g_dsDry < 3 && planeGroup(g) == 2) continue;
        if (g->h != lastH) { natProj(g->h, cx, cy); lastH = g->h; }
        hw = g->kind && g_dsHwLit && !g_dsNoLit && !g_dsDry && g_dsFx < 2;
        /* consecutive groups of one object share the placement (and the lights): the matrices stay loaded */
        if (mxKind == 1 + hw && mxG->h == g->h && !memcmp(g->r, mxG->r, 48) && (!hw || !memcmp(g->llm, mxG->llm, 96))) {
            /* nothing to load */
        } else {
            mv.m[0] = g->r[0] * 16; mv.m[1] = g->r[3] * 16; mv.m[2] = g->r[6] * 16;
            mv.m[3] = g->r[1] * 16; mv.m[4] = g->r[4] * 16; mv.m[5] = g->r[7] * 16;
            mv.m[6] = g->r[2] * 16; mv.m[7] = g->r[5] * 16; mv.m[8] = g->r[8] * 16;
            mv.m[9] = g->t[0] * 16; mv.m[10] = g->t[1] * 16; mv.m[11] = g->t[2] * 16;
            if (hw) hwLightSetup(g, &mv); else glLoadMatrix4x3(&mv);
            mxKind = 1 + hw; mxG = g;
        }
        cull = (flag & 2) ? POLY_CULL_NONE : g_dsNatCull == 0 ? POLY_CULL_FRONT : g_dsNatCull == 1 ? POLY_CULL_BACK : POLY_CULL_NONE;
        if (g_dsFine) g_fine[4] += dsProfNow() - ts;
        if (g->kind) {
            unsigned t0, p0 = s_natPolys;
            if (g_dsNoLit) continue;
            t0 = dsProfNow();
            natLit(g, gi, cull, hw);
            g_prof[10] += dsProfNow() - t0;
            g_litSt[0]++; g_litSt[1] += s_natPolys - p0;
            lastKey = ~0u;
            continue;
        }
        if (!texd) { texOff(); lastKey = ~0u; }
        if (!trans) glPolyFmt(POLY_ALPHA(31) | cull | POLY_ID(0));
        if (!trans && g_dsBake && s_fpl && bakeEnsure(g, s_curPs)) { drawBaked(g, s_curPs); lastKey = ~0u; lastCell = -2; continue; }
        for (i = 0; i < g->n && s_natPolys < s_natCap; i++) {
            const uint32_t *w = g->prim + i * stride;
            const uint32_t *uv = w + 1, *col, *vi;
            int ok = 0;
            unsigned idx = 1;
            if (texd) idx += nv;
            col = w + idx;
            idx += gour ? nv : 1;
            vi = w + idx;
            if (g_dsDry >= 3) continue;
            if (g_dsFine) fa = dsProfNow();
            if (s_fpl) {
                s_natSeen++;
                if (planeCull(&s_fpl[i])) { s_natCulled++; if (g_dsFine) g_fine[5] += dsProfNow() - fa; continue; }
            } else {
                unsigned vn[4], q;
                for (q = 0; q < nv; q++) vn[q] = (vi[q >> 1] >> ((q & 1) * 16)) & 0xFFFF;
                if (!natKeep(g, gi, vn, nv, flag & 2)) { if (g_dsFine) g_fine[5] += dsProfNow() - fa; continue; }
            }
            if (g_dsFine) { fb = dsProfNow(); g_fine[5] += fb - fa; }
            if (g_dsDry == 2) continue;
            if (texd) {
                unsigned key = (w[2] >> 16) | ((w[1] >> 16) << 16);
                unsigned rect = uvRect(w[2] >> 16, uv, nv);
                if (key != lastKey || (rect != (unsigned)lastCell && !rectInside(rect, (unsigned)lastCell))) {
                    if (inBegin) { xEnd(); inBegin = 0; }
                    ok = bindTexRect(w[2] >> 16, w[1] >> 16, rect);
                    if (!ok) texOff();
                    lastKey = ok ? key : ~0u;
                    lastCell = (int)rect;
                } else ok = 1;
            }
            if (g_dsFine) { fc = dsProfNow(); g_fine[6] += fc - fb; }
            if (trans) {
                if (inBegin) { xEnd(); inBegin = 0; }
                glPolyFmt(POLY_ALPHA(16) | cull | POLY_ID(1 + (s_polyId++ % 62)));
            }
            if (!inBegin) { xBegin(nv == 4 ? GL_QUADS : GL_TRIANGLES); inBegin = 1; }
            for (k = 0; k < nv; k++) {
                unsigned j = nv == 4 ? order4[k] : k;
                unsigned vn = (vi[j >> 1] >> ((j & 1) * 16)) & 0xFFFF;
                const int16_t *v = g->vtx + vn * 4;
                colourT(gour ? col[j] : col[0], ok, mode);
                if (ok) xTex(((uv[j] & 0xFF) - s_uvOu) << s_uvSh, (((uv[j] >> 8) & 0xFF) - s_uvOv) << s_uvSh);
                xVtx(v[0], v[1], v[2]);
            }
            s_natPolys++;
            if (trans) { xEnd(); inBegin = 0; }
            if (g_dsFine) g_fine[7] += dsProfNow() - fc;
        }
        if (inBegin) xEnd();
    }
}

static unsigned s_prev2d = ~0u;
static unsigned count2d(const uint32_t *org, unsigned n)
{
    const uint32_t *p = org + (n - 1);
    unsigned c = 0, guard = 0;
    for (;;) {
        uint32_t tag = p[0];
        if (tag >> 24) {
            unsigned code = p[1] >> 24;
            if (code >= 0x20 && code < 0xE0) c++;
        }
        if ((tag & 0xFFFFFF) == END_TAG || ++guard > 200000) break;
        p = (const uint32_t *)(RAM_BASE | (tag & 0xFFFFFF));
    }
    return c;
}

/* Draws the 2D primitives from node p on. With stop set, returns the first marker node (not drawn). */
static const uint32_t *walk(const uint32_t *p, int stop)
{
    unsigned guard = 0;
    for (;;) {
        uint32_t tag = p[0];
        unsigned len = tag >> 24;
        if (len) {
            uint32_t w1 = p[1];
            unsigned code = w1 >> 24;
            uint32_t c[4], xy[4], uv[4];
            if (code == 0xFE) {
                if (stop) return p;
                goto next;
            }
            if (s_prims + s_natPolys >= 2040)
                goto next; /* the 3D engine's per-frame limit */
            switch (code & 0xFC) {
            case 0x20: /* F3 */
                c[0] = c[1] = c[2] = w1;
                xy[0] = p[2]; xy[1] = p[3]; xy[2] = p[4];
                poly(code, 3, c, xy, 0, 0, 0);
                break;
            case 0x28: /* F4 */
                c[0] = c[1] = c[2] = c[3] = w1;
                xy[0] = p[2]; xy[1] = p[3]; xy[2] = p[4]; xy[3] = p[5];
                poly(code, 4, c, xy, 0, 0, 0);
                break;
            case 0x24: /* FT3 (untextured for now: modulation colour) */
                c[0] = c[1] = c[2] = w1;
                xy[0] = p[2]; xy[1] = p[4]; xy[2] = p[6];
                uv[0] = p[3]; uv[1] = p[5]; uv[2] = p[7];
                poly(code, 3, c, xy, uv, p[5] >> 16, p[3] >> 16);
                break;
            case 0x2C: /* FT4 */
                c[0] = c[1] = c[2] = c[3] = w1;
                xy[0] = p[2]; xy[1] = p[4]; xy[2] = p[6]; xy[3] = p[8];
                uv[0] = p[3]; uv[1] = p[5]; uv[2] = p[7]; uv[3] = p[9];
                poly(code, 4, c, xy, uv, p[5] >> 16, p[3] >> 16);
                break;
            case 0x30: /* G3 */
                c[0] = w1; c[1] = p[3]; c[2] = p[5];
                xy[0] = p[2]; xy[1] = p[4]; xy[2] = p[6];
                poly(code, 3, c, xy, 0, 0, 0);
                break;
            case 0x38: /* G4 */
                if ((p[2] & 0xFFFF) == 0xFF60 && (p[4] & 0xFFFF) == 159) { s_skyN++; s_skyC0 = w1 & 0xFFFFFF; s_skyC3 = p[7] & 0xFFFFFF; s_skyY = p[6] >> 16; } /* DrawSky's bands (diagnostic) */
                c[0] = w1; c[1] = p[3]; c[2] = p[5]; c[3] = p[7];
                xy[0] = p[2]; xy[1] = p[4]; xy[2] = p[6]; xy[3] = p[8];
                poly(code, 4, c, xy, 0, 0, 0);
                break;
            case 0x34: /* GT3 */
                c[0] = w1; c[1] = p[4]; c[2] = p[7];
                xy[0] = p[2]; xy[1] = p[5]; xy[2] = p[8];
                uv[0] = p[3]; uv[1] = p[6]; uv[2] = p[9];
                poly(code, 3, c, xy, uv, p[6] >> 16, p[3] >> 16);
                break;
            case 0x3C: /* GT4 */
                c[0] = w1; c[1] = p[4]; c[2] = p[7]; c[3] = p[10];
                xy[0] = p[2]; xy[1] = p[5]; xy[2] = p[8]; xy[3] = p[11];
                uv[0] = p[3]; uv[1] = p[6]; uv[2] = p[9]; uv[3] = p[12];
                poly(code, 4, c, xy, uv, p[6] >> 16, p[3] >> 16);
                break;
            case 0x60: /* TILE */
                box(code, w1, sxo(p[2]), syo(p[2]), sxo(p[3]), syo(p[3]));
                break;
            case 0x68: box(code, w1, sxo(p[2]), syo(p[2]), 1, 1); break;
            case 0x70: box(code, w1, sxo(p[2]), syo(p[2]), 8, 8); break;
            case 0x78: box(code, w1, sxo(p[2]), syo(p[2]), 16, 16); break;
            case 0x64: /* SPRT */
                sprite(code, w1, sxo(p[2]), syo(p[2]), p[3], (int)(p[4] & 0xFFFF), (int)(p[4] >> 16));
                break;
            case 0x74: sprite(code, w1, sxo(p[2]), syo(p[2]), p[3], 8, 8); break;
            case 0x7C: sprite(code, w1, sxo(p[2]), syo(p[2]), p[3], 16, 16); break;
            case 0x40: /* LINE_F2 */
                line(code, w1, w1, sxo(p[2]), syo(p[2]), sxo(p[3]), syo(p[3]));
                break;
            case 0x48: /* LINE_F3 / F4: polyline ending at 0x55555555 */
            case 0x4C: {
                unsigned i;
                for (i = 2; i + 1 < len + 1 && p[i + 1] != 0x55555555u && p[i] != 0x55555555u; i++)
                    line(code, w1, w1, sxo(p[i]), syo(p[i]), sxo(p[i + 1]), syo(p[i + 1]));
                break;
            }
            case 0x50: /* LINE_G2 */
                line(code, w1, p[3], sxo(p[2]), syo(p[2]), sxo(p[4]), syo(p[4]));
                break;
            case 0x58: /* LINE_G3 / G4 */
            case 0x5C: {
                unsigned i;
                for (i = 2; i + 2 < len + 1 && p[i + 2] != 0x55555555u; i += 2)
                    line(code, i == 2 ? w1 : p[i - 1], p[i + 1], sxo(p[i]), syo(p[i]), sxo(p[i + 2]), syo(p[i + 2]));
                break;
            }
            case 0xE0: /* E1 = draw mode / texture page */
                if (code == 0xE1) s_tp = w1 & 0x1FF;
                break;
            case 0xE4: /* E5 = draw offset */
                if (code == 0xE5) {
                    int ox = (int)(w1 & 0x7FF), oy = (int)((w1 >> 11) & 0x7FF);
                    if (ox & 0x400) ox -= 0x800;
                    if (oy & 0x400) oy -= 0x800;
                    s_ofx = ox;
                    s_ofy = oy;
                }
                break;
            default:
                break;
            }
        }
    next:
        if ((tag & 0xFFFFFF) == END_TAG || ++guard > 200000)
            break;
        p = (const uint32_t *)(RAM_BASE | (tag & 0xFFFFFF));
    }
    return 0;
}

void dsGxDrawOtImpl(const uint32_t *org, unsigned n)
{
    const uint32_t *mk;
    unsigned n2d, t;

    STAGE(10);
    dsGxInit();
    glClearColor(s_clr >> 3, s_clg >> 3, s_clb >> 3, 31);
    glClearPolyID(63);
    s_prims = 0;
    s_polyId = 0;
    s_natPolys = 0;
    s_natCulled = s_natSeen = 0;
    s_ofx = 160;
    s_ofy = 120;
    ortho2d();
    STAGE(11);
    s_frameNo++;
    s_budget = BUDGET_UNITS;
    s_bakeBudget = BAKE_PER_FRAME;
    if (g_dsBake) bkInit();
    s_curTex = -2; s_curPg = s_curPl = -1;
    s_tp = 0;
    t = dsProfNow();
    if (s_prev2d == ~0u || (s_frameNo & 63) == 0) n2d = count2d(org, n); /* the exact count now and then */
    else n2d = s_prev2d + 48;                                            /* otherwise last frame's drawn count and a margin */
    g_prof[6] += dsProfNow() - t;
    s_natCap = n2d >= 2040 ? 0 : 2040 - n2d;

    s_z = -4000; /* backdrop: behind the world (ndc +0.977) */
    t = dsProfNow();
    mk = walk(org + (n - 1), 1);
    g_prof[7] += dsProfNow() - t;
    if (mk) {
        STAGE(14);
        t = dsProfNow();
        natDraw(s_ofx, s_ofy);
        g_prof[8] += dsProfNow() - t;
        if (g_dsFine) { /* how long the geometry engine keeps working after the CPU is done sending */
            unsigned tw = dsProfNow();
            while (GFX_STATUS & (1u << 27)) {}
            g_fine[8] += dsProfNow() - tw;
        }
        ortho2d();
        s_curTex = -2; s_curPg = s_curPl = -1;
        s_z = 4095; /* overlay: in front of the world */
        t = dsProfNow();
        walk(mk, 0);
        g_prof[7] += dsProfNow() - t;
    }
    g_dsNatStat[0] = s_natN; g_dsNatStat[1] = s_natPolys; g_dsNatStat[2] = s_prims; g_dsNatStat[4] = s_natCulled; g_dsNatStat[5] = s_natSeen;
    s_prev2d = s_prims;
    s_natN = 0;
    STAGE(12);
    t = dsProfNow();
    glFlush(GL_TRANS_MANUALSORT);
    g_prof[9] += dsProfNow() - t;
    STAGE(13);
}
