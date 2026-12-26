/* libgs's 3D half for the DS: coordinates, the view, lights, TMD linking and GsSortObject4.
 * Own integer matrix code (the GTE's rotation matrix is the caller's and must not be touched).
 * The TMD primitive handlers are the game's own (draw.c, draw_tmd.c: gTmdSortFuncs). */
#include "common.h"
#include "libgte.h"
#include "libgpu.h"
#include "libgs.h"
#include "ds_port.h"

typedef PACKET *(*PrimFunc)();
extern PrimFunc gTmdSortFuncs[8][8];

static MATRIX s_ws;          /* world -> screen (the view) */
static MATRIX s_lightDir;    /* rows: unit direction of each flat light (world) */
static MATRIX s_lightCol;    /* columns: colour of each flat light */
static MATRIX s_llm;         /* light matrix as the last GsSetLightMatrix left it (rows: light direction, object space) */
static int s_bk[3];          /* ambient, 4096 = 1.0 */
static int s_light0[3];      /* colour of flat light 0 (the environment layer) */
unsigned g_gsNullSort[8][8];
unsigned g_gsCnt[6]; /* this frame: native groups, native prims, soft lit groups, soft lit prims, soft unlit groups, soft unlit prims */
int g_gsDbg[40];    /* debug: the last object sorted (shown on the bottom screen) */ /* handlers a primitive group wanted that the table does not have */

/* ---- integer matrices: R is s16 4.12, t is s32 ------------------------------------------- */
static void matMul(const MATRIX *a, const MATRIX *b, MATRIX *o)
{
    MATRIX r;
    int i, j;
    for (i = 0; i < 3; i++)
        for (j = 0; j < 3; j++)
            r.m[i][j] = (short)((a->m[i][0] * b->m[0][j] + a->m[i][1] * b->m[1][j] + a->m[i][2] * b->m[2][j]) >> 12);
    for (i = 0; i < 3; i++) r.t[i] = 0;
    *o = r;
}

/* o = a * b, with translation: o.R = a.R b.R, o.t = a.R b.t + a.t */
static void matComp(const MATRIX *a, const MATRIX *b, MATRIX *o)
{
    MATRIX r;
    int i;
    matMul(a, b, &r);
    for (i = 0; i < 3; i++)
        r.t[i] = (int)((a->m[i][0] * (long long)b->t[0] + a->m[i][1] * (long long)b->t[1] + a->m[i][2] * (long long)b->t[2]) >> 12) + a->t[i];
    *o = r;
}

static void matIdent(MATRIX *m)
{
    int i, j;
    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) m->m[i][j] = i == j ? 0x1000 : 0;
        m->t[i] = 0;
    }
}

static unsigned isqrt64(unsigned long long v)
{
    unsigned long long r = 0, bit = 1ull << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return (unsigned)r;
}

/* v scaled to length 4096 (v in any range) */
static void norm3(long long x, long long y, long long z, int *o)
{
    unsigned long long l2 = (unsigned long long)(x * x + y * y + z * z);
    long long l;
    while (l2 >> 62) { x >>= 1; y >>= 1; z >>= 1; l2 = (unsigned long long)(x * x + y * y + z * z); }
    l = isqrt64(l2);
    if (!l) { o[0] = 0; o[1] = 0; o[2] = 0x1000; return; }
    o[0] = (int)(x * 4096 / l);
    o[1] = (int)(y * 4096 / l);
    o[2] = (int)(z * 4096 / l);
}

/* ---- coordinates ------------------------------------------------------------------------- */
void GsInitCoordinate2(GsCOORDINATE2 *super, GsCOORDINATE2 *base)
{
    if (!base) return; /* the game passes NULL sometimes; on the PlayStation that wrote low RAM harmlessly */
    matIdent(&base->coord);
    matIdent(&base->workm);
    /* param is the caller's (InitTodObjTable sets it before and after) */
    base->flg = 0;
    base->super = super;
}

/* The library never reads `param`: the game builds `coord` itself (RotMatrix / ScaleMatrix /
 * TransMatrix in SetTodPacket) and sets flg = 0 to say it changed. */
static void coordMatrix(GsCOORDINATE2 *c) { c->flg = 1; }

void GsGetLw(GsCOORDINATE2 *coord, MATRIX *m)
{
    MATRIX lw;
    GsCOORDINATE2 *c;
    int depth = 0;
    if (!coord) { matIdent(m); return; }
    coordMatrix(coord);
    lw = coord->coord;
    for (c = coord->super; c && depth < 32; c = c->super, depth++) {
        coordMatrix(c);
        matComp(&c->coord, &lw, &lw);
    }
    *m = lw;
}

void GsGetLs(GsCOORDINATE2 *coord, MATRIX *m)
{
    MATRIX lw;
    GsGetLw(coord, &lw);
    matComp(&s_ws, &lw, m);
}

void GsGetLws(GsCOORDINATE2 *coord, MATRIX *lw, MATRIX *ls)
{
    GsGetLw(coord, lw);
    matComp(&s_ws, lw, ls);
}

void GsSetLsMatrix(MATRIX *mp)
{
    gte_SetRotMatrix(mp);
    gte_SetTransMatrix(mp);
}

/* ---- the view ---------------------------------------------------------------------------- */
static void applyPoint(const MATRIX *m, int x, int y, int z, int *o)
{
    int i;
    for (i = 0; i < 3; i++)
        o[i] = (int)((m->m[i][0] * (long long)x + m->m[i][1] * (long long)y + m->m[i][2] * (long long)z) >> 12) + m->t[i];
}

void GsSetRefView2(GsRVIEW2 *pv)
{
    int vp[3] = {pv->vpx, pv->vpy, pv->vpz};
    int vr[3] = {pv->vrx, pv->vry, pv->vrz};
    int f[3], x[3], y[3], i;
    long long px, py, pz;
    if (pv->super) {
        MATRIX lw;
        int a[3], b[3];
        GsGetLw(pv->super, &lw);
        applyPoint(&lw, vp[0], vp[1], vp[2], a);
        applyPoint(&lw, vr[0], vr[1], vr[2], b);
        for (i = 0; i < 3; i++) { vp[i] = a[i]; vr[i] = b[i]; }
    }
    norm3((long long)vr[0] - vp[0], (long long)vr[1] - vp[1], (long long)vr[2] - vp[2], f);
    /* y points down on the PlayStation: "up" is -y. x = f x up, y = f x x */
    if (f[0] == 0 && f[2] == 0) {
        x[0] = 0x1000; x[1] = 0; x[2] = 0;
    } else {
        norm3(f[2], 0, -f[0], x);
    }
    y[0] = (f[1] * x[2] - f[2] * x[1]) >> 12;
    y[1] = (f[2] * x[0] - f[0] * x[2]) >> 12;
    y[2] = (f[0] * x[1] - f[1] * x[0]) >> 12;
    if (pv->rz) {
        int c = rcos(pv->rz), s = rsin(pv->rz), k;
        for (k = 0; k < 3; k++) {
            int nx = (x[k] * c + y[k] * s) >> 12, ny = (y[k] * c - x[k] * s) >> 12;
            x[k] = nx;
            y[k] = ny;
        }
    }
    for (i = 0; i < 3; i++) {
        s_ws.m[0][i] = (short)x[i];
        s_ws.m[1][i] = (short)y[i];
        s_ws.m[2][i] = (short)f[i];
    }
    px = vp[0]; py = vp[1]; pz = vp[2];
    for (i = 0; i < 3; i++)
        s_ws.t[i] = -(int)((s_ws.m[i][0] * px + s_ws.m[i][1] * py + s_ws.m[i][2] * pz) >> 12);
}

void GsSetRefView2L(GsRVIEW2 *pv) { GsSetRefView2(pv); }

void GsSetView2(GsVIEW2 *pv)
{
    if (!pv->super) {
        s_ws = pv->view;
    } else {
        MATRIX lw, inv;
        int i, j;
        GsGetLw(pv->super, &lw);
        for (i = 0; i < 3; i++)
            for (j = 0; j < 3; j++) inv.m[i][j] = lw.m[j][i];
        for (i = 0; i < 3; i++)
            inv.t[i] = -(int)((inv.m[i][0] * (long long)lw.t[0] + inv.m[i][1] * (long long)lw.t[1] + inv.m[i][2] * (long long)lw.t[2]) >> 12);
        matComp(&pv->view, &inv, &s_ws);
    }
}

/* ---- lights ------------------------------------------------------------------------------ */
void GsSetFlatLight(int id, GsF_LIGHT *l)
{
    int d[3];
    if (id < 0 || id > 2) return;
    norm3(l->vx, l->vy, l->vz, d);
    s_lightDir.m[id][0] = (short)d[0];
    s_lightDir.m[id][1] = (short)d[1];
    s_lightDir.m[id][2] = (short)d[2];
    s_lightCol.m[0][id] = (short)(l->r * 16);
    s_lightCol.m[1][id] = (short)(l->g * 16);
    s_lightCol.m[2][id] = (short)(l->b * 16);
    if (id == 0) { s_light0[0] = l->r; s_light0[1] = l->g; s_light0[2] = l->b; }
    gte_SetColorMatrix(&s_lightCol);
}

void GsSetLightMatrix(MATRIX *mp)
{
    MATRIX o;
    matMul(&s_lightDir, mp, &o);
    s_llm = o;
    gte_SetLightMatrix(&o);
}

void GsSetAmbient(long r, long g, long b)
{
    gte_SetBackColor(r >> 4, g >> 4, b >> 4);
    s_bk[0] = (int)(r >> 4) * 16; s_bk[1] = (int)(g >> 4) * 16; s_bk[2] = (int)(b >> 4) * 16;
}
void GsSetLightMode(int mode) { (void)mode; }

void GsSetFogParam(GsFOGPARAM *f)
{
    gte_SetFarColor(f->rfc, f->gfc, f->bfc);
}

/* ---- TMD --------------------------------------------------------------------------------- */
/* p is just after the TMD's id word: flags, object count, then 7-word object entries whose
 * offsets are counted from the first entry. */
void GsMapModelingData(u_long *p)
{
    u_long n = p[1], i;
    u_long *obj = p + 2;
    if (p[0] & 1) return; /* already absolute */
    for (i = 0; i < n; i++, obj += 7) {
        obj[0] += (u_long)(p + 2);
        obj[2] += (u_long)(p + 2);
        obj[4] += (u_long)(p + 2);
    }
    p[0] |= 1;
}

void GsLinkObject4(u_long tmd, GsDOBJ2 *objp, int n)
{
    objp->tmd = (u_long *)(tmd + n * 28); /* tmd = the first object entry (id, flags, count skipped) */
}

/* Each run of equal primitive headers goes to the game's handler for its type: the columns of
 * gTmdSortFuncs are 0 lit, 6 unlit, 7 unlit and subdivided (attribute GsDIV, 0x200). */
static void sortObject(GsDOBJ2 *objp, GsOT *otp, int shift, u_long *scratch);

extern PACKET *SortTmdLitGT3(), *SortTmdLitGT4(), *SortTmdLitEnvMapGT3(), *SortTmdLitEnvMapGT4(), *SortTmdLitSemiGT3(), *SortTmdLitSemiGT4();

/* Records a group for the hardware path and links its marker into the OT at the object's depth (one
 * slot short of the farthest, so a backdrop stays behind). kind: 0 unlit, 1 lit, 2 lit + environment
 * layer, 3 lit semi-transparent. */
static int dsNatTry(MATRIX *rm, int h, unsigned char *prim, SVECTOR *vtx, SVECTOR *nrm, int kind, unsigned n, int shift, GsOT *otp, PACKET **pktp)
{
    int32_t r9[9], t3[3], i, j, gi, zi, maxi;
    u_long *mk, *slot;
    for (i = 0; i < 3; i++) {
        for (j = 0; j < 3; j++) r9[i * 3 + j] = rm->m[i][j];
        t3[i] = rm->t[i];
    }
    if (kind == 0) {
        gi = dsGxNatGroup(r9, t3, (const uint32_t *)prim, (const int16_t *)vtx, n, h);
    } else {
        int32_t llm[9], lcm[9];
        for (i = 0; i < 3; i++)
            for (j = 0; j < 3; j++) { llm[i * 3 + j] = s_llm.m[i][j]; lcm[i * 3 + j] = s_lightCol.m[i][j]; }
        gi = dsGxNatGroupLit(r9, t3, (const uint32_t *)prim, (const int16_t *)vtx, (const int16_t *)nrm, n, h, kind, llm, lcm, s_bk, s_light0);
    }
    if (gi < 0) return 0;
    maxi = (1 << otp->length) - 1;
    zi = rm->t[2] >> shift;
    if (zi > maxi - 1) zi = maxi - 1;
    if (zi < 0) zi = 0;
    slot = (u_long *)otp->org + zi;
    mk = (u_long *)*pktp;
    mk[0] = (1u << 24) | (slot[0] & 0xFFFFFF);
    mk[1] = 0xFE000000u | (u_long)gi;
    slot[0] = (slot[0] & 0xFF000000u) | ((u_long)mk & 0xFFFFFF);
    *pktp = (PACKET *)(mk + 2);
    return 1;
}

void GsSortObject4(GsDOBJ2 *objp, GsOT *otp, int shift, u_long *scratch)
{
    unsigned t0 = dsProfNow();
    sortObject(objp, otp, shift, scratch);
    g_prof[0] += dsProfNow() - t0;
}

static void sortObject(GsDOBJ2 *objp, GsOT *otp, int shift, u_long *scratch)
{
    u_long *o = objp->tmd;
    SVECTOR *vtx;
    SVECTOR *nrm;
    unsigned char *prim;
    long left;
    PACKET *pkt = GsOUT_PACKET_P;
    MATRIX rm;
    int geomH;
    (void)scratch;
    if (!o || (objp->attribute & GsDOFF))
        return;
    vtx = (SVECTOR *)o[0];
    nrm = (SVECTOR *)o[2];
    gte_ReadRotMatrix(&rm);
    gte_ReadGeomScreen(&geomH);
    prim = (unsigned char *)o[4];
    left = (long)o[5];
    while (left > 0) {
        u_long hdr = *(u_long *)prim;
        unsigned ilen = (hdr >> 8) & 0xFF, flag = (hdr >> 16) & 0xFF, mode = hdr >> 24;
        unsigned stride = (ilen + 1) * 4, n = 1, type, col;
        PrimFunc fn;
        int kind;
        if (!stride) break;
        while (n < (unsigned)left && *(u_long *)(prim + n * stride) == hdr) n++;
        if ((mode & 0xE0) == 0x20) {
            type = ((mode & 4) ? 2 : 0) | ((mode & 0x10) ? 1 : 0) | ((mode & 8) ? 4 : 0);
            col = (flag & 1) ? ((objp->attribute & 0xE00) ? 7 : 6) : 0;
            fn = gTmdSortFuncs[type][col];
            kind = -1;
            if (col != 0) kind = 0;
            else if (fn == (PrimFunc)SortTmdLitGT3 || fn == (PrimFunc)SortTmdLitGT4) kind = 1;
            else if (fn == (PrimFunc)SortTmdLitEnvMapGT3 || fn == (PrimFunc)SortTmdLitEnvMapGT4) kind = 2;
            else if (fn == (PrimFunc)SortTmdLitSemiGT3 || fn == (PrimFunc)SortTmdLitSemiGT4) kind = 3;
            if (kind >= 0 && fn && dsNatTry(&rm, geomH, prim, vtx, nrm, kind, n, shift, otp, &pkt)) {
                g_gsCnt[0]++; g_gsCnt[1] += n;
            } else if (fn) {
                g_gsCnt[col ? 4 : 2]++; g_gsCnt[col ? 5 : 3] += n;
                if (col == 0)
                    pkt = (PACKET *)fn(prim, vtx, nrm, pkt, n, shift, otp);
                else
                    pkt = (PACKET *)fn(prim, vtx, pkt, n, shift, otp);
            } else {
                g_gsNullSort[type][col]++;
            }
        }
        prim += n * stride;
        left -= n;
    }
    GsOUT_PACKET_P = pkt;
}

void GsSortObject4J(GsDOBJ2 *objp, GsOT *otp, int shift, u_long *scratch)
{
    GsSortObject4(objp, otp, shift, scratch);
}
