/* DS 3D engine backend, M2a: walks a PlayStation ordering table and draws its primitives.
 * Libnds side: no game headers; the packets are read as words in Sony's layout
 * (4-byte tag: 24-bit address, 8-bit word count; then the GPU command words).
 * Untextured for now: flat and gouraud polygons, tiles, sprites as plain boxes, lines as thin
 * quads. PS1 320x240 is drawn at 0.8 into the DS 256x192. */
#include <nds.h>
#include <stdint.h>
#include "ds_port.h"

#define RAM_BASE 0x02000000u
#define END_TAG 0xFFFFFFu

/* vertex units: 1 unit = 64 DS pixels, so 256 px = 4.0 = 4<<12 */
#define PXU(v) ((int)(v) * 205 >> 2) /* PS1 pixel -> 1/64 DS pixel (x 51.25) */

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
    glInit();
    glEnable(GL_BLEND);
    glDisable(GL_TEXTURE_2D);
    glClearDepth(GL_MAX_DEPTH);
    glViewport(0, 0, 255, 191);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrthof32(0, 4 << 12, 3 << 12, 0, -(1 << 12), 1 << 12);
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

/* n = 3 or 4 vertices; cols[i] = colour word, xy[i] = packed coordinates */
static void poly(unsigned code, int n, const uint32_t *cols, const uint32_t *xy)
{
    static const uint8_t order4[4] = {0, 1, 3, 2}; /* PS1 quads are Z-shaped */
    int i;
    polyBegin(code, n == 4);
    for (i = 0; i < n; i++) {
        int k = n == 4 ? order4[i] : i;
        colour(cols[k]);
        vtx(sx(sxo(xy[k])), sy(syo(xy[k])));
    }
    glEnd();
}

static void box(unsigned code, uint32_t col, int x, int y, int w, int h)
{
    polyBegin(code, 1);
    colour(col);
    vtx(sx(x), sy(y));
    vtx(sx(x + w), sy(y));
    vtx(sx(x + w), sy(y + h));
    vtx(sx(x), sy(y + h));
    glEnd();
}

static void line(unsigned code, uint32_t c0, uint32_t c1, int x0, int y0, int x1, int y1)
{
    int dx = x1 - x0, dy = y1 - y0, nx, ny;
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

void dsGxDrawOt(const uint32_t *org, unsigned n)
{
    const uint32_t *p = org + (n - 1);
    unsigned guard = 0;

    dsGxInit();
    glClearColor(s_clr >> 3, s_clg >> 3, s_clb >> 3, 31);
    glClearPolyID(63);
    s_z = -4000;
    s_prims = 0;
    s_polyId = 0;
    s_ofx = 160;
    s_ofy = 120;
    glLoadIdentity();

    for (;;) {
        uint32_t tag = p[0];
        unsigned len = tag >> 24;
        if (len) {
            uint32_t w1 = p[1];
            unsigned code = w1 >> 24;
            uint32_t c[4], xy[4];
            if (s_z > 4000 || s_prims >= 1800)
                goto next; /* the 3D engine's per-frame limits */
            switch (code & 0xFC) {
            case 0x20: /* F3 */
                c[0] = c[1] = c[2] = w1;
                xy[0] = p[2]; xy[1] = p[3]; xy[2] = p[4];
                poly(code, 3, c, xy);
                break;
            case 0x28: /* F4 */
                c[0] = c[1] = c[2] = c[3] = w1;
                xy[0] = p[2]; xy[1] = p[3]; xy[2] = p[4]; xy[3] = p[5];
                poly(code, 4, c, xy);
                break;
            case 0x24: /* FT3 (untextured for now: modulation colour) */
                c[0] = c[1] = c[2] = w1;
                xy[0] = p[2]; xy[1] = p[4]; xy[2] = p[6];
                poly(code, 3, c, xy);
                break;
            case 0x2C: /* FT4 */
                c[0] = c[1] = c[2] = c[3] = w1;
                xy[0] = p[2]; xy[1] = p[4]; xy[2] = p[6]; xy[3] = p[8];
                poly(code, 4, c, xy);
                break;
            case 0x30: /* G3 */
                c[0] = w1; c[1] = p[3]; c[2] = p[5];
                xy[0] = p[2]; xy[1] = p[4]; xy[2] = p[6];
                poly(code, 3, c, xy);
                break;
            case 0x38: /* G4 */
                c[0] = w1; c[1] = p[3]; c[2] = p[5]; c[3] = p[7];
                xy[0] = p[2]; xy[1] = p[4]; xy[2] = p[6]; xy[3] = p[8];
                poly(code, 4, c, xy);
                break;
            case 0x34: /* GT3 */
                c[0] = w1; c[1] = p[4]; c[2] = p[7];
                xy[0] = p[2]; xy[1] = p[5]; xy[2] = p[8];
                poly(code, 3, c, xy);
                break;
            case 0x3C: /* GT4 */
                c[0] = w1; c[1] = p[4]; c[2] = p[7]; c[3] = p[10];
                xy[0] = p[2]; xy[1] = p[5]; xy[2] = p[8]; xy[3] = p[11];
                poly(code, 4, c, xy);
                break;
            case 0x60: /* TILE */
                box(code, w1, sxo(p[2]), syo(p[2]), sxo(p[3]), syo(p[3]));
                break;
            case 0x68: box(code, w1, sxo(p[2]), syo(p[2]), 1, 1); break;
            case 0x70: box(code, w1, sxo(p[2]), syo(p[2]), 8, 8); break;
            case 0x78: box(code, w1, sxo(p[2]), syo(p[2]), 16, 16); break;
            case 0x64: /* SPRT: a box of its colour until textures exist */
                box(code, w1, sxo(p[2]), syo(p[2]), (int)(p[4] & 0xFFFF), (int)(p[4] >> 16));
                break;
            case 0x74: box(code, w1, sxo(p[2]), syo(p[2]), 8, 8); break;
            case 0x7C: box(code, w1, sxo(p[2]), syo(p[2]), 16, 16); break;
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
    glFlush(GL_TRANS_MANUALSORT);
}
