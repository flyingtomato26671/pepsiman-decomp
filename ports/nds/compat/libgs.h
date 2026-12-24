/* libgs for the DS port: Sony's layout and signatures, which is what the
 * game's code is written against (it pokes packets and reads fields
 * directly). Shadows psyz's libgs.h: this directory comes first on the
 * include path. libgpu and libgte come from psyz (MIT). Written from the
 * documented Psy-Q API, not copied from Sony's header. */
#ifndef LIBGS_H
#define LIBGS_H
#include <libgpu.h>
#include <libgte.h>

#define GsOFSGTE 0
#define GsOFSGPU 4
#define GsINTER 1
#define GsNONINTER 0
#define GsRESET0 0
#define GsRESET3 (3 << 4)
#define GsLMODE_NORMAL 0
#define GsLMODE_FOG 1
#define GsLMODE_LOFF 2
#define GsLMODE_NORMAL_FOG 3
#define GsDOFF (1 << 31)
#define GsAON (1 << 30)
#define GsLLMOD (1 << 5)
#define GsLOFF (1 << 6)

/* Raw GPU command bytes the game writes into packets by hand. */
#define GPU_COM_TF4 0x2c
/* ASSUMPTION: textured flat quad with raw texture (bit 0 set); check against
 * the retail code in draw.c when the first textured menu is drawn. */
#define GPU_COM_NTF4 0x2d
#define GPU_COM_TG3 0x34
#define GPU_COM_TG4 0x3c

typedef unsigned char PACKET;

typedef struct {
    O_TAG;
} GsOT_TAG;

typedef struct {
    unsigned int length;
    GsOT_TAG *org;
    unsigned int offset;
    unsigned int point;
    GsOT_TAG *tag;
} GsOT;

typedef struct {
    VECTOR scale;
    SVECTOR rotate;
    VECTOR trans;
} GsCOORD2PARAM;

typedef struct _GsCOORDINATE2 {
    u_long flg;
    MATRIX coord;
    MATRIX workm;
    GsCOORD2PARAM *param;
    struct _GsCOORDINATE2 *super;
    struct _GsCOORDINATE2 *sub;
} GsCOORDINATE2;

typedef struct {
    u_long attribute;
    GsCOORDINATE2 *coord2;
    u_long *tmd;
    u_long id;
} GsDOBJ2;

typedef struct {
    u_long attribute;
    GsCOORDINATE2 *coord2;
    u_long *pmd;
    u_long *base;
    u_long *sv;
    u_long id;
} GsDOBJ3;

typedef struct {
    u_long attribute;
    GsCOORDINATE2 *coord2;
    u_long *tmd;
    u_long *packet;
    u_long id;
} GsDOBJ5;

typedef struct {
    u_long attribute;
    short x0, y0;
    short x1, y1;
    u_char r, g, b;
} GsLINE;

typedef struct {
    u_long attribute;
    short x0, y0;
    short x1, y1;
    u_char r0, g0, b0;
    u_char r1, g1, b1;
} GsGLINE;

typedef struct {
    u_long attribute;
    short x, y;
    u_short w, h;
    u_char r, g, b;
} GsBOXF;

typedef struct {
    u_long attribute;
    short x, y;
    short w, h;
    u_short tpage;
    u_char u, v;
    short cx, cy;
    u_char r, g, b;
    short mx, my;
    short scalex, scaley;
    int rotate;
} GsSPRITE;

/* TIM header as GsGetTimInfo fills it. */
typedef struct {
    u_long pmode;
    short px, py;
    u_short pw, ph;
    u_long *pixel;
    short cx, cy;
    u_short cw, ch;
    u_long *clut;
} GsIMAGE;

typedef struct {
    int dqa;
    int dqb;
    u_char rfc, gfc, bfc;
} GsFOGPARAM;

/* Sony's flat light: direction as three shorts, then the colour. */
typedef struct {
    short vx, vy, vz;
    u_char r, g, b;
} GsF_LIGHT;

typedef struct {
    int vpx, vpy, vpz;
    int vrx, vry, vrz;
    int rz;
    GsCOORDINATE2 *super;
} GsRVIEW2;

typedef struct {
    MATRIX view;
    GsCOORDINATE2 *super;
} GsVIEW2;

/* The parent that means "the world". */
#define WORLD ((GsCOORDINATE2 *)0)

/* Work-packet cursor the game appends its own primitives at. */
extern PACKET *GsOUT_PACKET_P;
extern MATRIX GsIDMATRIX;
/* Which of the two display buffers is being drawn (0 or 1). */
extern int PSDIDX;

void GsClearVcount(void);
long GsGetVcount(void);
void GsInitVcount(void);
void GsClearOt(unsigned short offset, unsigned short point, GsOT *otp);
void GsInitGraph(unsigned short x, unsigned short y, unsigned short intmode,
                 unsigned short dith, unsigned short varmmode);
void GsDefDispBuff(unsigned short x0, unsigned short y0, unsigned short x1, unsigned short y1);
int GsGetActiveBuff(void);
void GsSetWorkBase(PACKET *outpacketp);
PACKET *GsGetWorkBase(void);
void GsSwapDispBuff(void);
void GsSortClear(unsigned char r, unsigned char g, unsigned char b, GsOT *otp);
void GsDrawOt(GsOT *ot);
void GsSortOt(GsOT *ot, GsOT *newot);
void GsSetDrawBuffClip(void);
void GsSetDrawBuffOffset(void);
void GsInit3D(void);
void GsInitCoordinate2(GsCOORDINATE2 *super, GsCOORDINATE2 *base);
void GsGetLs(GsCOORDINATE2 *coord, MATRIX *m);
void GsGetLw(GsCOORDINATE2 *coord, MATRIX *m);
void GsGetLws(GsCOORDINATE2 *coord, MATRIX *lw, MATRIX *ls);
void GsSetRefView2(GsRVIEW2 *pv);
void GsSetRefView2L(GsRVIEW2 *pv);
void GsSetView2(GsVIEW2 *pv);
void GsSetLsMatrix(MATRIX *mp);
void GsSetLightMatrix(MATRIX *mp);
void GsSetAmbient(long r, long g, long b);
void GsSetFlatLight(int id, GsF_LIGHT *light);
void GsSetFogParam(GsFOGPARAM *fogp);
void GsSetProjection(long h);
void GsSetOffset(long x, long y);
void GsSetOrign(long x, long y);
void GsSetClip(RECT *clip);
void GsSetLightMode(int mode);
void GsMapModelingData(u_long *base);
void GsLinkObject4(u_long objnum, GsDOBJ2 *objp, int n);
void GsLinkObject3(u_long objnum, GsDOBJ3 *objp, int n);
void GsLinkObject5(u_long objnum, GsDOBJ5 *objp, int n);
void GsSortObject4(GsDOBJ2 *objp, GsOT *otp, int shift, u_long *scratch);
void GsSortObject4J(GsDOBJ2 *objp, GsOT *otp, int shift, u_long *scratch);
void GsSortObject3(GsDOBJ3 *objp, GsOT *otp, int shift, u_long *scratch);
void GsSortObject5(GsDOBJ5 *objp, GsOT *otp, int shift, u_long *scratch);
void GsSortBoxFill(GsBOXF *boxf, GsOT *otp, u_short pri);
void GsSortLine(GsLINE *line, GsOT *otp, u_short pri);
void GsSortGLine(GsGLINE *gline, GsOT *otp, u_short pri);
void GsSortSprite(GsSPRITE *sprite, GsOT *otp, u_short pri);
int GsGetTimInfo(u_long *tim, GsIMAGE *im);
#endif
