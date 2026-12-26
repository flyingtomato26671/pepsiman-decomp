/* DS 3D engine backend, M2a: walks a PlayStation ordering table and draws its primitives.
 * Libnds side: no game headers; the packets are read as words in Sony's layout
 * (4-byte tag: 24-bit address, 8-bit word count; then the GPU command words).
 * Untextured for now: flat and gouraud polygons, tiles, sprites as plain boxes, lines as thin
 * quads. PS1 320x240 is drawn at 0.8 into the DS 256x192. */
#include <nds.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "ds_port.h"

volatile unsigned g_dsStage, g_dsStageArg[4]; /* last place reached, shown by the vblank handler */
#define STAGE(n) (g_dsStage = (n))
/* printed from the game's thread only (never from an interrupt: newlib needs a thread) */
#define DBG(...) (printf("\x1b[18;0H"), printf(__VA_ARGS__))
#define RAM_BASE 0x02000000u
#define END_TAG 0xFFFFFFu

/* vertex units: 1 unit = 256 DS pixels, so 256 px = 1.0 = 1<<12; v16 reaches +-2048 px */
#define PXU(v) ((int)(v) * 205 >> 4) /* PS1 pixel -> 1/16 DS pixel (x 12.8): +-1024 stays inside s16 */

static int s_ofx = 160, s_ofy = 120; /* PS1 draw offset (the Gs library centres the origin) */
static int s_z;                      /* later primitives are nearer */
static int s_clr = 0, s_clg = 0, s_clb = 0;
static unsigned s_prims, s_polyId;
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
static int s_dirty;

static const uint16_t *shAt(int x, int y)
{
    if (x >= SH_X0) return (x < 1024 && y >= 0 && y < 512) ? &s_sh[y * SH_W + (x - SH_X0)] : 0;
    if (y >= 480 && y < 512 && x >= 0) return &s_shStrip[(y - 480) * SH_X0 + x];
    return 0;
}

static unsigned s_badImg;

void dsGxLoadImage(int x, int y, int w, int h, const uint16_t *src)
{
    int r, c;
    STAGE(1);
    if (!src) return;
    if (w <= 0 || w > 1024 || h <= 0 || h > 512 || x < 0 || y < 0 || x + w > 1024 || y + h > 512) {
        /* not an image: the game was handed something that is not a TIM (shown once) */
        if (!s_badImg++)
            printf("\x1b[20;0Hbad img %d %d %d %d\nsrc %p ra %p\n%04x %04x %04x %04x %04x %04x\n", x, y, w, h, (const void *)src,
                __builtin_return_address(0), src[0], src[1], src[2], src[3], src[4], src[5]);
        STAGE(3);
        return;
    }
    DBG("img %d %d %d %d    \n", x, y, w, h);
    for (r = 0; r < h; r++)
        for (c = 0; c < w; c++) {
            uint16_t *d = (uint16_t *)shAt(x + c, y + r);
            if (d) *d = src[r * w + c];
        }
    if (x + w > SH_X0 || y + h > 480)
        s_dirty = 1;
    STAGE(2);
}

#define TEXCACHE 48
static struct { uint16_t tp, clut; int tex, pal; } s_tc[TEXCACHE];
static int s_tcN, s_curTex = -1;
static uint8_t s_pageBuf[256 * 256];
static uint16_t s_pal[256];

/* returns 1 and binds when the page can be drawn textured */
static int bindTexImpl(unsigned tpage, unsigned clut);
static int s_texMiss; /* set when the call had to convert a page */
static int bindTex(unsigned tpage, unsigned clut)
{
    unsigned t0 = dsProfNow();
    int r = bindTexImpl(tpage, clut);
    if (s_texMiss) { g_prof[2] += dsProfNow() - t0; s_texMiss = 0; }
    return r;
}

static int bindTexImpl(unsigned tpage, unsigned clut)
{
    unsigned depth = (tpage >> 7) & 3, key = tpage & 0x19F;
    int i, tex, pal, n, px, py, r;
    const uint16_t *cp;
    if (depth > 1) return 0;
    for (i = 0; i < s_tcN; i++)
        if (s_tc[i].tp == key && s_tc[i].clut == clut) {
            if (s_curTex != i) {
                glBindTexture(0, s_tc[i].tex);
                glAssignColorTable(0, s_tc[i].pal);
                s_curTex = i;
            }
            return 1;
        }
    s_texMiss = 1;
    px = (key & 15) * 64;
    py = (key & 16) ? 256 : 0;
    if (px < SH_X0 || s_tcN >= TEXCACHE) return 0;
    n = depth ? 256 : 16;
    cp = shAt((clut & 63) * 16, clut >> 6);
    if (!cp || (clut & 63) * 16 + n > 1024) return 0;
    /* PlayStation: a texel of colour 0x0000 is transparent wherever it sits in the CLUT; the DS
     * only knows index 0. Move a black entry to index 0 and point every black texel at it. */
    {
        uint8_t map[256];
        uint16_t pc[256];
        int k, zero = -1;
        for (k = 0; k < n; k++) { pc[k] = cp[k] & 0x7FFF; map[k] = k; }
        for (k = 0; k < n; k++)
            if (pc[k] == 0) { zero = k; break; }
        if (zero > 0) {
            uint16_t t0 = pc[0];
            pc[0] = 0; pc[zero] = t0;
            map[0] = zero; map[zero] = 0;
            for (k = 1; k < n; k++)
                if (k != zero && pc[k] == 0) map[k] = 0;
        }
        for (r = 0; r < 256; r++) {
            const uint16_t *row = shAt(px, py + r);
            unsigned bytes = depth ? 256 : 128;
            uint8_t *d = s_pageBuf + r * bytes;
            unsigned q;
            for (q = 0; q < bytes; q += 2) {
                uint16_t v = row[q >> 1];
                if (depth) {
                    d[q] = map[v & 0xFF];
                    d[q + 1] = map[v >> 8];
                } else {
                    d[q] = map[v & 15] | map[(v >> 4) & 15] << 4;
                    d[q + 1] = map[(v >> 8) & 15] | map[v >> 12] << 4;
                }
            }
        }
        memcpy(s_pal, pc, n * 2);
    }
    STAGE(20); DBG("tex %03x clut %04x    \n", key, clut);
    glGenTextures(1, &tex);
    glBindTexture(0, tex);
    if (!glTexImage2D(0, 0, depth ? GL_RGB256 : GL_RGB16, TEXTURE_SIZE_256, TEXTURE_SIZE_256, 0,
                      TEXGEN_TEXCOORD | GL_TEXTURE_COLOR0_TRANSPARENT, s_pageBuf)) {
        s_dirty = 1; /* texture memory is full: start over next frame */
        return 0;
    }
    STAGE(21);
    glGenTextures(1, &pal);
    glBindTexture(0, pal);
    glColorTableEXT(0, 0, n, 0, 0, s_pal);
    STAGE(22);
    glBindTexture(0, tex);
    glAssignColorTable(0, pal);
    s_tc[s_tcN].tp = key; s_tc[s_tcN].clut = clut; s_tc[s_tcN].tex = tex; s_tc[s_tcN].pal = pal;
    s_curTex = s_tcN++;
    return 1;
}

static void texOff(void)
{
    if (s_curTex != -2) { glBindTexture(0, 0); s_curTex = -2; }
}

static inline void colourT(uint32_t w, int tex, unsigned code)
{
    unsigned r = w & 0xFF, g = (w >> 8) & 0xFF, b = (w >> 16) & 0xFF;
    if (!tex) { glColor(RGB15(r >> 3, g >> 3, b >> 3)); return; }
    if (code & 1) { glColor(RGB15(31, 31, 31)); return; } /* raw texture */
    r >>= 2; g >>= 2; b >>= 2; /* 0x80 is neutral on the PlayStation */
    glColor(RGB15(r > 31 ? 31 : r, g > 31 ? 31 : g, b > 31 ? 31 : b));
}

static void polyBegin(unsigned code, int quad)
{
    unsigned alpha = (code & 2) ? 16 : 31;
    unsigned id = 0;
    if (alpha < 31) {
        id = 1 + (s_polyId++ % 62);
    }
    glPolyFmt(POLY_ALPHA(alpha) | POLY_CULL_NONE | POLY_ID(id));
    glBegin(quad ? GL_QUADS : GL_TRIANGLES);
    s_z += 2;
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
    dsGxDrawOtImpl(org, n);
    g_prof[1] += dsProfNow() - t0;
}

void dsGxDrawOtImpl(const uint32_t *org, unsigned n)
{
    const uint32_t *p = org + (n - 1);
    unsigned guard = 0;

    STAGE(10);
    dsGxInit();
    glClearColor(s_clr >> 3, s_clg >> 3, s_clb >> 3, 31);
    glClearPolyID(63);
    s_z = -4000;
    s_prims = 0;
    s_polyId = 0;
    s_ofx = 160;
    s_ofy = 120;
    glLoadIdentity();
    STAGE(11);
    if (s_dirty) { glResetTextures(); s_tcN = 0; s_dirty = 0; }
    s_curTex = -1;
    s_tp = 0;

    for (;;) {
        uint32_t tag = p[0];
        unsigned len = tag >> 24;
        if (len) {
            uint32_t w1 = p[1];
            unsigned code = w1 >> 24;
            uint32_t c[4], xy[4], uv[4];
            if (s_z > 4000 || s_prims >= 1800)
                goto next; /* the 3D engine's per-frame limits */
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
    STAGE(12);
    glFlush(GL_TRANS_MANUALSORT);
    STAGE(13);
}
