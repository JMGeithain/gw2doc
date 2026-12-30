/* gwshape.c - Zeichnungen, Bilder und Textrahmen von GeoWrite 2.x und
 * neuer lesen. Lizenz: Apache 2.0. Wird von gwfile.c eingebunden.
 *
 * Leseanleitung:
 * Solche Objekte gehoeren der Grafik-Bibliothek (GrObj, dieselbe wie
 * in GeoDraw). Jede Seite hat keinen eigenen Bereich: Ein "Koerper"
 * (GrObjBody) fuer das ganze Dokument enthaelt alle Objekte, Seite n
 * beginnt darin bei n mal Seitenhoehe. Die Master Page hat einen
 * eigenen Koerper.
 * - Die Objekte sind verkettet (GOI_drawLink), das unterste ist das
 *   erste. Gruppen haben eigene Ketten.
 * - Ein Objekt der Breite w und Hoehe h liegt um den Nullpunkt; seine
 *   ObjectTransform dreht, streckt und schiebt es an seinen Platz.
 *   Bei Gruppen folgt die Transformation der Gruppe.
 * - Text, Bitmaps und Kurven stecken in einem zweiten Objekt, dem
 *   Schuetzling (ward) eines Waechters (guardian).
 * Hier wird alles in Seitenkoordinaten umgerechnet. Umrisse werden
 * dabei zu Pfaden, Bitmaps und GStrings zu Bildern.
 * Lagen aus CInclude/grobj.goh, grobj.def und spline.def.
 */
#include <math.h>
#include "gwshape.h"

#define PI 3.14159265358979

/* Klassen: Nummer der Bibliothek bzw. des Programms (Wort 0) und der
 * Klasse darin (Wort 1) */
#define LIB_GROBJ 0x3003
#define LIB_WRITE 0x6000
enum { G_RECT = 7, G_RRECT, G_ELLIPSE, G_LINE, G_ARC, G_GSTRING, G_GROUP,
       G_BITMAP = 16, G_SPLINE = 18, G_TEXT = 20, G_TEXTLAST = 22,
       W_WRAPFRAME = 7 };

typedef struct {
    Doc *d;
    Mem area, line;             /* Tabellen der Flaechen- und Linienattribute */
    int part;                   /* GW_HEADER oder GW_BODY */
    int group, groups;          /* laufende Gruppe, Zaehler */
    int page;                   /* Seite der Gruppe */
    unsigned long guard;        /* gegen Ringe in beschaedigten Dateien */
} ShCtx;

/* r = a gefolgt von b (Zeilenvektoren wie in GEOS) */
static void MatMul(double *r, const double *a, const double *b)
{
    double t[6];
    t[0] = a[0] * b[0] + a[1] * b[2];
    t[1] = a[0] * b[1] + a[1] * b[3];
    t[2] = a[2] * b[0] + a[3] * b[2];
    t[3] = a[2] * b[1] + a[3] * b[3];
    t[4] = a[4] * b[0] + a[5] * b[2] + b[4];
    t[5] = a[4] * b[1] + a[5] * b[3] + b[5];
    memcpy(r, t, sizeof t);
}
static void MatPt(const double *m, double *x, double *y)
{
    double a = *x * m[0] + *y * m[2] + m[4];
    *y = *x * m[1] + *y * m[3] + m[5];
    *x = a;
}

static GwShape *NewShape(ShCtx *c, int kind)
{
    ShapeList *l = &c->d->shape[c->part == GW_BODY];
    GwShape *s;
    l->s = Grow(l->s, &l->cap, l->n + 1, sizeof *s);
    s = &l->s[l->n++];
    memset(s, 0, sizeof *s);
    s->kind = kind;
    s->group = c->group;
    s->alpha = 100;
    s->gr = GW_NONE;
    return s;
}

/* ---- Umrisse ---- */

static void Step(GwShape *s, char cmd, double a, double b, double c,
                 double d, double e, double f)
{
    size_t cap = (size_t)s->steps;
    GwStep *p;
    if (!(s->steps & (s->steps - 1)) || !s->steps) {    /* 1, 2, 4, 8 ... */
        cap = s->steps ? (size_t)s->steps * 2 : 1;
        p = realloc(s->step, cap * sizeof *p);
        if (!p) { fputs("Zu wenig Speicher.\n", stderr); exit(3); }
        s->step = p;
    }
    p = &s->step[s->steps++];
    p->cmd = cmd;
    p->x[0] = a; p->x[1] = b; p->x[2] = c; p->x[3] = d; p->x[4] = e; p->x[5] = f;
}
#define MOVE(x, y) Step(s, 'M', x, y, 0, 0, 0, 0)
#define LINE(x, y) Step(s, 'L', x, y, 0, 0, 0, 0)
#define SHUT()     Step(s, 'Z', 0, 0, 0, 0, 0, 0)

/* Ellipsenbogen um (cx,cy) von Winkel a bis b (Bogenmass), in Stuecken
 * von hoechstens 90 Grad als Bezierkurven */
static void ArcTo(GwShape *s, double cx, double cy, double rx, double ry, double a, double b)
{
    int n = (int)ceil(fabs(b - a) / (PI / 2) - 1e-6), i;
    double k, d;
    if (n < 1) return;
    d = (b - a) / n;
    k = 4.0 / 3 * tan(d / 4);
    for (i = 0; i < n; i++, a += d)
        Step(s, 'C', cx + rx * (cos(a) - k * sin(a)), cy + ry * (sin(a) + k * cos(a)),
             cx + rx * (cos(a + d) + k * sin(a + d)), cy + ry * (sin(a + d) - k * cos(a + d)),
             cx + rx * cos(a + d), cy + ry * sin(a + d));
}
static void RectPath(GwShape *s, double w, double h, double r)
{
    w = fabs(w) / 2; h = fabs(h) / 2;
    if (r > w) r = w;
    if (r > h) r = h;
    if (r < 0.01) {
        MOVE(-w, -h); LINE(w, -h); LINE(w, h); LINE(-w, h);
    } else {
        MOVE(r - w, -h);
        LINE(w - r, -h); ArcTo(s, w - r, r - h, r, r, -PI / 2, 0);
        LINE(w, h - r);  ArcTo(s, w - r, h - r, r, r, 0, PI / 2);
        LINE(r - w, h);  ArcTo(s, r - w, h - r, r, r, PI / 2, PI);
        LINE(-w, r - h); ArcTo(s, r - w, r - h, r, r, PI, PI * 1.5);
    }
    SHUT();
}
/* Bogen; das Objekt fuellt genau das Rechteck, das der Bogen (beim
 * Tortenstueck samt Mitte) braucht. type: 0 offen, 1 Sehne, 2 Torte */
static void ArcPath(GwShape *s, double w, double h, int type, double a, double b)
{
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9, e, sx, sy;
    int i, n;
    a = fmod(a, 360); b = fmod(b, 360);
    if (b <= a) b += 360;
    n = (int)ceil(b - a);
    for (i = 0; i <= n + 1; i++) {      /* Grenzen aus Punkten je Grad */
        double x, y;
        e = i > n ? 0 : a + (b - a) * i / n;
        x = i > n ? 0 : cos(e * PI / 180); y = i > n ? 0 : -sin(e * PI / 180);
        if (i > n && type != 2) break;
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    sx = x1 - x0 > 1e-6 ? w / (x1 - x0) : 0;
    sy = y1 - y0 > 1e-6 ? h / (y1 - y0) : 0;
#define AX (-(x0 + x1) / 2 * sx)
#define AY (-(y0 + y1) / 2 * sy)
    MOVE(AX + sx * cos(a * PI / 180), AY - sy * sin(a * PI / 180));
    ArcTo(s, AX, AY, sx, sy, -a * PI / 180, -b * PI / 180);
    if (type == 2) LINE(AX, AY);
    if (type) SHUT();
#undef AX
#undef AY
}

/* Kurve aus der Spline-Bibliothek: Folge aus Ankerpunkten, dazwischen
 * wahlweise "naechster" und "voriger" Stuetzpunkt. Fehlt einer, gilt
 * der Ankerpunkt selbst. Lage ab der linken oberen Ecke. */
static void SplinePath(ShCtx *c, GwShape *s, Mem block, Mem o, double w, double h)
{
    unsigned v = W(o, 4), state = B(o, v + 0x11), i, n;
    double bw = SW(o, v + 4) - SW(o, v), bh = SW(o, v + 6) - SW(o, v + 2);
    double sx, sy, ax = 0, ay = 0, nx = 0, ny = 0, px = 0, py = 0;
    double fx = 0, fy = 0, qx = 0, qy = 0;
    int have = 0, hasPrev = 0, firstPrev = 0;
    Mem a = block;
    i = W(o, v + 0x13);                 /* VSI_lmemBlock */
    if (i) a = VMBlock(&c->d->f, i & 0xf000 ? (i & 0xfff) * 12 + 0x20 : i);
    a = Chunk(a, W(o, v + 0x15));
    n = ArrayCount(a);
    if (bw <= 0) bw = 1;
    if (bh <= 0) bh = 1;
    sx = w / bw; sy = h / bh;
    for (i = 0; i < n; i++) {
        Mem p = ArrayElem(a, i);
        double x, y;
        unsigned info = B(p, 6);
        if (p.n < 7) break;
        x = (SW(p, 1) + B(p, 0) / 256.0 - bw / 2) * sx;
        y = (SW(p, 4) + B(p, 3) / 256.0 - bh / 2) * sy;
        if (info & 0x80) {
            if (info & 0x10) { px = x; py = y; hasPrev = 1; } else { nx = x; ny = y; }
            continue;
        }
        if (!hasPrev) { px = x; py = y; }
        if (!have) { MOVE(x, y); fx = x; fy = y; qx = px; qy = py; firstPrev = hasPrev; }
        else if (nx == ax && ny == ay && !hasPrev) LINE(x, y);
        else Step(s, 'C', nx, ny, px, py, x, y);
        have = 1; hasPrev = 0;
        ax = nx = x; ay = ny = y;
    }
    if (have && (state & 0x40)) {       /* SS_CLOSED */
        if (hasPrev) { qx = px; qy = py; firstPrev = 1; }
        if (nx != ax || ny != ay || firstPrev) Step(s, 'C', nx, ny, qx, qy, fx, fy);
        SHUT();
    }
}

/* Umriss auf die Seite bringen und seine Grenzen bestimmen */
static double Bez(double a, double b, double c, double d, double t)
{
    double u = 1 - t;
    return u * u * u * a + 3 * u * u * t * b + 3 * u * t * t * c + t * t * t * d;
}
static int Place(GwShape *s, const double *m)
{
    double lo[2] = {1e9, 1e9}, hi[2] = {-1e9, -1e9}, at[2] = {0, 0};
    int i, k, j;
    for (i = 0; i < s->steps; i++) {
        GwStep *p = &s->step[i];
        int n = p->cmd == 'Z' ? 0 : p->cmd == 'C' ? 3 : 1;
        for (k = 0; k < n; k++) MatPt(m, &p->x[2 * k], &p->x[2 * k + 1]);
        for (k = 0; k < 2 && n; k++) {
            double e = p->x[2 * (n - 1) + k];
            if (e < lo[k]) lo[k] = e;
            if (e > hi[k]) hi[k] = e;
            for (j = 1; n == 3 && j < 16; j++) {
                double b = Bez(at[k], p->x[k], p->x[2 + k], e, j / 16.0);
                if (b < lo[k]) lo[k] = b;
                if (b > hi[k]) hi[k] = b;
            }
            at[k] = e;
        }
    }
    s->x = lo[0]; s->y = lo[1];
    s->w = hi[0] - lo[0]; s->h = hi[1] - lo[1];
    return hi[0] >= lo[0] && fabs(lo[0]) < 20000 && fabs(hi[0]) < 20000 && s->h < 20000;
}

/* ---- Attribute ---- */

/* back = Hintergrund eines Textrahmens: nur die zweite Farbe zaehlt */
static void AreaAttr(ShCtx *c, GwShape *s, unsigned tok, int back)
{
    Mem a = ArrayElem(c->area, tok);
    int see;
    if (a.n < 0x11) return;
    see = B(a, 0x10) & 1;               /* GOAAIR_TRANSPARENT */
    s->fc.r = (gwByte)B(a, 5); s->fc.g = (gwByte)B(a, 6); s->fc.b = (gwByte)B(a, 7);
    s->fc2.r = (gwByte)B(a, 0x0c); s->fc2.g = (gwByte)B(a, 0x0d); s->fc2.b = (gwByte)B(a, 0x0e);
    if (back) {
        if (!see) { s->fill = 1; s->fc = s->fc2; }
        return;
    }
    s->alpha = GwMaskPercent((gwByte)B(a, 8));
    /* Schraffuren und Muster: als halb gedeckte Flaeche */
    if (B(a, 0x0a) && s->alpha) s->alpha = 50;
    if (B(a, 0x0f) == 1 && s->alpha) {  /* GOAAET_GRADIENT */
        s->grad = (int)B(a, 0x14);
        s->fc2.r = (gwByte)B(a, 0x15); s->fc2.g = (gwByte)B(a, 0x16); s->fc2.b = (gwByte)B(a, 0x17);
        s->fill = s->grad >= 1 && s->grad <= 4 ? 2 : 1;
        return;
    }
    if (!see && s->alpha < 100) {       /* deckender Hintergrund: mischen */
        int p = s->alpha;
        s->fc.r = (gwByte)((s->fc.r * p + s->fc2.r * (100 - p)) / 100);
        s->fc.g = (gwByte)((s->fc.g * p + s->fc2.g * (100 - p)) / 100);
        s->fc.b = (gwByte)((s->fc.b * p + s->fc2.b * (100 - p)) / 100);
        s->alpha = 100;
    }
    s->fill = s->alpha > 0;
}
static void LineAttr(ShCtx *c, GwShape *s, unsigned tok, double scale)
{
    Mem a = ArrayElem(c->line, tok);
    if (a.n < 0x18 || !GwMaskPercent((gwByte)B(a, 0x0e))) return;
    s->line = 1;
    s->lc.r = (gwByte)B(a, 5); s->lc.g = (gwByte)B(a, 6); s->lc.b = (gwByte)B(a, 7);
    GwBlend(&s->lc, GwMaskPercent((gwByte)B(a, 0x0e)));
    s->lw = WWF(a, 0x0a) * scale;
    if (s->lw < 0.25) s->lw = 0.25;     /* Haarlinie */
    if (s->lw > 200) s->lw = 200;
    s->dash = B(a, 0x0f) <= 4 ? (int)B(a, 0x0f) : 0;
    s->arrows = (B(a, 0x17) & 0x80 ? 1 : 0) | (B(a, 0x17) & 0x40 ? 2 : 0);
}

/* ---- Bild und Textrahmen ---- */

/* Zeichnung mit den Massen bw x bh ab (0,0), Matrix m zur Seite: als
 * Bild von der Groesse ihres umschliessenden Rechtecks */
static void Picture(ShCtx *c, DocGraphic *g, const double *m, double bw, double bh)
{
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    GwShape *s;
    int i;
    for (i = 0; i < 4; i++) {
        double x = i & 1 ? bw : 0, y = i & 2 ? bh : 0;
        MatPt(m, &x, &y);
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    if (!(x1 - x0 < 5000 && y1 - y0 < 5000 && fabs(x0) < 20000)) return;
    s = NewShape(c, GWS_PICTURE);
    s->x = x0; s->y = y0;
    s->w = x1 - x0 < 1 ? 1 : ceil(x1 - x0 - 0.01);
    s->h = y1 - y0 < 1 ? 1 : ceil(y1 - y0 - 0.01);
    MatMul(g->m, g->m, m);
    g->m[4] -= x0; g->m[5] -= y0;
    g->g.kind = GWG_IMAGE;
    g->g.w = (gwWord)s->w; g->g.h = (gwWord)s->h;
    g->alpha = 1;
    s->gr = AddGraphic(c->d, g);
}

/* Schrift und Absatz mitvergroessern, wenn der Rahmen gestreckt ist */
static void ScaleText(Doc *d, DocPart *p, double f)
{
    size_t i;
    for (i = 0; i < p->runs; i++) {
        GwChar c = d->ch[p->run[i].ch];
        GwPara a = d->pa[p->run[i].pa];
        int k;
        c.halfPoints = (gwWord)(c.halfPoints * f + 0.5);
        if (!c.halfPoints) c.halfPoints = 1;
        c.spacing = (int)(c.spacing * f);
        a.left = (gwWord)(a.left * f); a.right = (gwWord)(a.right * f);
        a.first = (gwWord)(a.first * f); a.leading = (gwWord)(a.leading * f);
        a.top = (gwWord)(a.top * f); a.bottom = (gwWord)(a.bottom * f);
        for (k = 0; k < a.tabCount; k++) a.tabs[k].pos = (gwWord)(a.tabs[k].pos * f);
        p->run[i].ch = AddChar(d, &c);
        p->run[i].pa = AddPara(d, &a);
    }
}
/* Rahmen ohne sichtbaren Rand etwas groesser machen: Die Schriften am
 * PC laufen leicht anders, und ein Rahmen fester Groesse schneidet ab,
 * was nicht hineinpasst. Steht jeder Absatz auf einer einzigen Zeile,
 * soll er das auch bleiben, darum dann deutlich breiter. */
static void Loosen(Doc *d, GwShape *s, int wrap)
{
    const DocPart *p = &d->part[s->text];
    double need = 0, big = 0, low = 1e9, dw = 0, dh, dx, a = s->rot * PI / 180;
    int just;
    size_t i, k;
    if (s->fill || s->line || !p->runs) return;
    for (i = 0; i < p->runs; i++) {     /* Hoehe, wenn nichts umbricht */
        double pt = d->ch[p->run[i].ch].halfPoints * 0.55 *
                    d->pa[p->run[i].pa].lineSpacing / 256;
        if (pt > big) big = pt;
        for (k = 0; k < p->run[i].len; k++) {
            char c = p->text[p->run[i].pos + k];
            if (c != '\r' && c != '\n') continue;
            need += big; if (big < low) low = big;
            big = k + 1 < p->run[i].len ? pt : 0;
        }
    }
    need += big; if (big && big < low) low = big;
    if (s->h < need + 0.65 * low) dw = s->w * 0.15;
    dh = wrap ? 0 : s->h * 0.15 + low * 0.5;
    if (wrap) dw = 0;
    /* nicht ueber den Papierrand: LibreOffice schoebe den Rahmen fort */
    if (s->rot == 0 && s->x + s->w + dw > d->page.w) dw = d->page.w - s->x - s->w;
    if (dw < 0) dw = 0;
    just = d->pa[p->run[0].pa].just;
    dx = just == 1 ? -dw / 2 : just == 2 ? 0 : dw / 2;
    /* neue Mitte; der Textanfang bleibt, wo er war */
    s->x += dx * cos(a) - dh / 2 * sin(a) - dw / 2;
    s->y += dx * sin(a) + dh / 2 * cos(a) - dh / 2;
    s->w += dw; s->h += dh;
}
static void FirstLine(Doc *d, GwShape *s)
{
    const DocPart *p = &d->part[s->text];
    if (p->runs && d->pa[p->run[0].pa].lineSpacing > 256)
        s->lead = d->ch[p->run[0].ch].halfPoints * 0.575 *
                  (d->pa[p->run[0].pa].lineSpacing / 256.0 - 1);
}
static void TextFrame(ShCtx *c, Mem g, unsigned go, Mem block, Mem o, unsigned chunk,
                      const double *m, double w, double h)
{
    Doc *d = c->d;
    unsigned v = W(o, 4);
    double sx = sqrt(m[0] * m[0] + m[1] * m[1]), sy = sqrt(m[2] * m[2] + m[3] * m[3]);
    GwShape *s;
    DocPart *p;
    if (d->parts >= DOC_PARTS || sx < 0.01 || sy < 0.01 || sx > 100 || sy > 100) {
        d->floating = 1;
        return;
    }
    p = &d->part[d->parts];
    Text2(d, p, block, chunk, 0);
    s = NewShape(c, GWS_TEXT);
    AreaAttr(c, s, W(g, go + 0x15), 1);
    LineAttr(c, s, W(g, go + 0x17), sqrt(sx * sy));
    if (IsEmpty(p) && !s->fill && !s->line) {   /* leerer Rahmen */
        c->d->shape[c->part == GW_BODY].n--;
        free(p->text); free(p->run);
        memset(p, 0, sizeof *p);
        return;
    }
    s->text = d->parts++;
    if (fabs(sy - 1) > 0.02) ScaleText(d, p, sy);
    w = fabs(w) * sx; h = fabs(h) * sy;
    s->rot = atan2(m[1], m[0]) * 180 / PI;
    if (fabs(s->rot) < 0.5) s->rot = 0;
    if (s->rot < 0) s->rot += 360;
    s->x = m[4] - w / 2; s->y = m[5] - h / 2;
    s->w = w; s->h = h;
    s->inX = B(o, v + 0x4c) * sx; s->inY = B(o, v + 0x4d) * sy;
    FirstLine(d, s);
    Loosen(d, s, (W(g, go + 8) & 3) == 1 || (W(g, go + 8) & 3) == 2);
}

/* ---- Objekte durchlaufen ---- */

/* Verweis auf ein Objekt: Chunk und Block. Block 0x4000 = derselbe,
 * sonst Nummer des VM-Blocks in den unteren zwoelf Bits */
static unsigned RefBlock(Mem o, unsigned at, unsigned cur)
{
    unsigned h = W(o, at + 2);
    return (h & 0xf000) == 0x4000 ? cur : h ? (h & 0xfff) * 12 + 0x20 : 0;
}

static void Objects(ShCtx *c, unsigned chunk, unsigned h, const double *up, int depth)
{
    Doc *d = c->d;
    while (h && !(chunk & 1)) {
        Mem b = VMBlock(&d->f, h), o = Chunk(b, chunk), t, wb, wo;
        unsigned g = W(o, 4), lib = W(o, 0), cls = W(o, 2), wh, wv, info = W(o, g + 8);
        double m[6], w, ht, sc;
        GwShape *s = 0;
        int k;
        if (!o.n || c->guard++ > 100000UL) return;
        t = Chunk(b, W(o, g + 0x11));   /* GOI_normalTransform */
        chunk = W(o, g);
        wh = h;                         /* Block dieses Objekts */
        h = RefBlock(o, g, wh);
        /* nicht druckende Hinweise und gesperrte auslassen */
        if ((info & 8) || (W(o, g + 0x0d) & 0x2003) || t.n < 44) continue;
        for (k = 0; k < 4; k++) m[k] = WWF(t, 0x1c + 4 * k);
        for (k = 0; k < 2; k++)
            m[4 + k] = (double)(int)D(t, 2 + 6 * k) + W(t, 6 * k) / 65536.0;
        w = WWF(t, 0x0c); ht = WWF(t, 0x10);
        MatMul(m, m, up);
        sc = sqrt(fabs(m[0] * m[3] - m[1] * m[2]));
        if (!depth) {
            c->page = 0;
            if (c->part == GW_BODY && m[5] > 0) c->page = (int)(m[5] / d->page.h);
            if (c->page > 5000) continue;
            c->group = 0;
        }
        if (lib == LIB_WRITE && cls == W_WRAPFRAME) {
            s = NewShape(c, GWS_SPACER);
            RectPath(s, w, ht, 0);
        } else if (lib == LIB_GROBJ) switch (cls) {
        case G_RECT: s = NewShape(c, GWS_PATH); RectPath(s, w, ht, 0); break;
        case G_RRECT: s = NewShape(c, GWS_PATH); RectPath(s, w, ht, W(o, g + 0x19)); break;
        case G_ELLIPSE: s = NewShape(c, GWS_PATH);
            MOVE(w / 2, 0); ArcTo(s, 0, 0, w / 2, ht / 2, 0, 2 * PI); SHUT(); break;
        case G_LINE: s = NewShape(c, GWS_PATH);
            MOVE(-w / 2, -ht / 2); LINE(w / 2, ht / 2); break;
        case G_ARC: s = NewShape(c, GWS_PATH);
            ArcPath(s, w, ht, (int)W(o, g + 0x19), WWF(o, g + 0x1b), WWF(o, g + 0x1f)); break;
        case G_GSTRING: {
            DocGraphic q;
            double n[6] = {1, 0, 0, 1, 0, 0};
            memset(&q, 0, sizeof q);
            q.block = W(o, g + 0x19);
            q.m[0] = q.m[3] = 1;
            /* der GString beginnt bei centerTrans, das Rechteck bei -w/2 */
            q.m[4] = WWF(o, g + 0x1b) + fabs(w) / 2; q.m[5] = WWF(o, g + 0x1f) + fabs(ht) / 2;
            n[4] = -fabs(w) / 2; n[5] = -fabs(ht) / 2;
            MatMul(n, n, m);
            Picture(c, &q, n, fabs(w), fabs(ht));
            break; }
        case G_GROUP:
            if (depth < 20) {
                if (!depth) c->group = ++c->groups;
                Objects(c, W(o, g + 0x19), RefBlock(o, g + 0x19, wh), m, depth + 1);
            }
            break;
        case G_BITMAP: case G_SPLINE: case G_TEXT: case G_TEXT + 1: case G_TEXTLAST:
            wb = VMBlock(&d->f, RefBlock(o, g + 0x19, wh));
            wo = Chunk(wb, W(o, g + 0x19));
            wv = W(wo, 4);
            if (!wo.n) break;
            if (cls >= G_TEXT) TextFrame(c, o, g, wb, wo, W(o, g + 0x19), m, w, ht);
            else if (cls == G_SPLINE) {
                s = NewShape(c, GWS_PATH);
                SplinePath(c, s, wb, wo, w, ht);
            } else {                    /* HugeBitmap */
                DocGraphic q;
                double n[6] = {1, 0, 0, 1, 0, 0};
                double bw = SW(wo, wv + 4) - SW(wo, wv), bh = SW(wo, wv + 6) - SW(wo, wv + 2);
                memset(&q, 0, sizeof q);
                q.block = W(wo, wv + 0x14);
                q.huge = 1;
                q.m[0] = q.m[3] = 1;
                if (bw < 1 || bh < 1) break;
                n[0] = w / bw; n[3] = ht / bh;
                n[4] = -w / 2; n[5] = -ht / 2;
                MatMul(n, n, m);
                Picture(c, &q, n, bw, bh);
            }
            break;
        default: d->floating = 1;       /* unbekannte Art */
        }
        if (s) {
            if (!Place(s, m)) { free(s->step); d->shape[c->part == GW_BODY].n--; continue; }
            if (s->kind == GWS_PATH) {
                /* offene Umrisse fuellt GEOS nicht */
                if (s->steps && s->step[s->steps - 1].cmd == 'Z') AreaAttr(c, s, W(o, g + 0x15), 0);
                if (s->grad == 1 || s->grad == 2) {
                    /* gespiegelt oder gedreht: Richtung auf der Seite */
                    double dx = s->grad == 1 ? m[0] * w : m[2] * ht;
                    double dy = s->grad == 1 ? m[1] * w : m[3] * ht;
                    s->grad = fabs(dx) >= fabs(dy) ? 1 : 2;
                    if ((s->grad == 1 ? dx : dy) < 0) {
                        GwColor t = s->fc; s->fc = s->fc2; s->fc2 = t;
                    }
                }
                LineAttr(c, s, W(o, g + 0x17), sc);
            }
        }
        /* Seite und Umfliessen fuer alles, was dieses Objekt ergab */
        if (!depth) {
            ShapeList *l = &d->shape[c->part == GW_BODY];
            size_t i;
            for (i = l->n; i-- > 0 && !l->s[i].page;) {
                GwShape *q = &l->s[i];
                int j;
                if (q->group != c->group || (!c->group && i + 1 < l->n)) break;
                q->page = c->page + 1;  /* +1 = schon versorgt */
                q->y -= (double)c->page * d->page.h;
                for (j = 0; j < q->steps; j++)
                    for (k = 1; k < 6; k += 2) q->step[j].x[k] -= (double)c->page * d->page.h;
                /* duenne Linien verdraengen Text in GeoWrite kaum, in
                 * Word dagegen ganze Zeilen */
                if (q->w > 6 && q->h > 6 &&
                    (q->kind == GWS_SPACER || (info & 3) == 1 || (info & 3) == 2)) q->wrap = 1;
            }
        }
    }
}

/* Lage in einem Bereich, der in alle Zahlen der Ausgabe passt? */
static int Sane(double v) { return v > -30000 && v < 30000; }

/* alle Objekte eines Koerpers; block enthaelt ihn als zweiten Chunk */
static void ReadShapes(Doc *d, int part, unsigned block)
{
    static const double one[6] = {1, 0, 0, 1, 0, 0};
    Mem map = VMBlock(&d->f, d->f.map), b = VMBlock(&d->f, block), o;
    ShapeList *l = &d->shape[part == GW_BODY];
    unsigned v;
    size_t i, n;
    ShCtx c;
    memset(&c, 0, sizeof c);
    c.d = d; c.part = part;
    c.area = VMBlock(&d->f, W(map, 0x1e)); c.area = Chunk(c.area, W(c.area, 2));
    c.line = VMBlock(&d->f, W(map, 0x1c)); c.line = Chunk(c.line, W(c.line, 2));
    o = Chunk(b, W(b, 2) + 2);
    v = W(o, 4) + 0x2d;                 /* GBI_drawComp: erstes Kind */
    if (!o.n || !d->page.h) return;
    Objects(&c, W(o, v), RefBlock(o, v, block), one, 0);
    for (i = n = 0; i < l->n; i++) {
        GwShape *s = &l->s[i];
        int k, j, ok = Sane(s->x) && Sane(s->y) && Sane(s->w) && Sane(s->h);
        for (k = 0; k < s->steps; k++) for (j = 0; j < 6; j++) ok &= Sane(s->step[k].x[j]);
        if (s->page) s->page--;
        if (ok) l->s[n++] = *s; else { free(s->step); d->floating = 1; }
    }
    l->n = n;
}

/* nach Ankern ordnen; bei gleichem Anker bleibt die Reihenfolge */
static void SortShapes(ShapeList *l)
{
    GwShape *t = malloc((l->n + 1) * sizeof *t);
    size_t w, i, j, e, k, n = l->n;
    if (!t) return;
    for (w = 1; w < n; w *= 2) {        /* Mischen, von unten herauf */
        for (k = i = 0; i < n; i += 2 * w) {
            size_t a = i, m = i + w < n ? i + w : n;
            e = i + 2 * w < n ? i + 2 * w : n;
            j = m;
            while (a < m || j < e)
                t[k++] = j >= e || (a < m && l->s[a].anchor <= l->s[j].anchor) ? l->s[a++] : l->s[j++];
        }
        memcpy(l->s, t, n * sizeof *t);
    }
    free(t);
}

/* Abschnitt mit den meisten Zeichen. Der erste zaehlt nur als
 * Deckblatt, wenn er hoechstens eine Seite und kaum Text hat. */
static unsigned MainSection(Mem article)
{
    Mem a = Chunk(article, W(article, 2) + 4);
    unsigned n = ArrayCount(a), i, best = 0;
    unsigned long sum = 0, most = 0, first = 0;
    for (i = 0; i < n; i++) {
        Mem e = ArrayElem(a, i);
        if (i && W(e, 8) != W(ArrayElem(a, i - 1), 8)) sum = 0;
        sum += D(e, 0);
        if (!W(e, 8)) first = sum;
        if (sum > most) { most = sum; best = W(e, 8); }
    }
    return first > 200 ? 0 : best;
}

/* ---- Textbereiche ---- */

/* Jede Spalte jeder Seite ist ein Bereich (Region), den man in
 * GeoWrite verschieben kann. Word und ODT kennen nur Raender und
 * Spalten. Darum:
 * - Die Seitenraender richten sich nach den Bereichen.
 * - Weicht eine Seite ab, haelt ein unsichtbares Rechteck den Rest frei.
 * - Ein weiterer Bereich auf derselben Seite wird zum Textrahmen, wenn
 *   sein Text mit einem Absatz beginnt und endet. */
typedef struct { size_t start, len; int page; double x, y, w, h; } Region;

static int IsBreak(char c) { return c == 0x0b || c == 0x0c; }
static int BreakAt(const DocPart *p, size_t pos)
{
    return pos && pos <= p->len && IsBreak(p->text[pos - 1]);
}
static int ParaAt(const DocPart *p, size_t pos)     /* beginnt dort ein Absatz? */
{
    return !pos || pos >= p->len || IsBreak(p->text[pos - 1]) || p->text[pos - 1] == '\r';
}
/* Text von..bis aus den Laeufen von p nehmen, wahlweise nach q */
static void CutRuns(DocPart *p, size_t from, size_t to, DocPart *q)
{
    DocRun *r = 0;
    size_t n = 0, cap = 0, i;
    for (i = 0; i < p->runs; i++) {
        DocRun a = p->run[i], x;
        size_t end = a.pos + a.len, s, e;
        s = a.pos > from ? a.pos : from; e = end < to ? end : to;
        r = Grow(r, &cap, n + 2, sizeof *r);
        if (s >= e) { r[n++] = a; continue; }
        if (q) {
            x = a; x.pos = q->len; x.len = e - s;
            q->text = Grow(q->text, &q->cap, q->len + x.len + 1, 1);
            memcpy(q->text + q->len, p->text + s, x.len);
            q->len += x.len;
            q->run = Grow(q->run, &q->runCap, q->runs + 1, sizeof x);
            q->run[q->runs++] = x;
        }
        if (s > a.pos) { x = a; x.len = s - a.pos; r[n++] = x; }
        if (e < end) { x = a; x.pos = e; x.len = end - e; r[n++] = x; }
    }
    free(p->run);
    p->run = r; p->runs = n; p->runCap = cap;
}

static void Spacer(ShCtx *c, int page, double x, double y, double w, double h)
{
    GwShape *s = NewShape(c, GWS_SPACER);
    s->page = page; s->x = x; s->y = y; s->w = w; s->h = h; s->wrap = 1;
}

static void Layout(Doc *d, Mem article)
{
    DocPart *body = &d->part[GW_BODY];
    ShapeList *l = &d->shape[1];
    Mem a = Chunk(article, W(article, 2) + 4);
    unsigned n = ArrayCount(a), i;
    int pages = 0, last = -1, k, multi = 0;
    size_t pos = 0, j, *begin;
    double W0 = d->page.w, H0 = d->page.h, L = 1e9, T = 1e9, R = 1e9, B0 = 1e9, bot;
    Region *r;
    ShCtx c;
    memset(&c, 0, sizeof c);
    c.d = d; c.part = GW_BODY;
    if (W0 < 1 || H0 < 1 || n > 20000) n = 0;
    r = calloc(n + 1, sizeof *r);
    if (!r) return;
    for (i = 0; i < n; i++) {           /* VisLargeTextRegionArrayElement */
        Mem e = ArrayElem(a, i);
        double y = (double)(int)D(e, 14);
        r[i].start = pos;
        r[i].len = D(e, 0);
        if (r[i].len > body->len - pos) r[i].len = body->len - pos;
        pos += r[i].len;
        r[i].page = y > 0 ? (int)(y / H0) : 0;
        if (r[i].page > 5000) r[i].page = 5000;
        r[i].x = (double)(int)D(e, 10); r[i].y = y - r[i].page * H0;
        r[i].w = W(e, 18); r[i].h = W(e, 20);
        if (r[i].len && r[i].page > last) last = r[i].page;
    }
    pages = last + 1;
    for (j = 0; j < l->n; j++) if (l->s[j].page + 1 > pages) pages = l->s[j].page + 1;
    if (pages < 1) pages = 1;
    /* Bereiche, die Seite 0 und groesser sind, muessen aufsteigen */
    for (i = 1; i < n; i++) if (r[i].page < r[i - 1].page) n = i;
    begin = calloc((size_t)pages + 1, sizeof *begin);
    if (!begin) { free(r); return; }

    if (d->page.cols <= 1) {
        /* weitere Bereiche derselben Seite in Textrahmen verwandeln */
        for (i = 1; i < n; i++) {
            size_t s = r[i].start, e = s + r[i].len, from = s, to = e;
            int more = i + 1 < n && r[i + 1].page == r[i].page;
            GwShape *f;
            if (r[i].page != r[i - 1].page || !r[i].len || !ParaAt(body, s) || !ParaAt(body, e) ||
                d->parts >= DOC_PARTS) continue;
            if (IsBreak(body->text[e - 1]) && e < body->len && !more) to--;
            else if (s && IsBreak(body->text[s - 1]) && (more || e >= body->len)) from--;
            c.group = 0;
            f = NewShape(&c, GWS_TEXT);
            f->page = r[i].page; f->x = r[i].x; f->y = r[i].y; f->w = r[i].w; f->h = r[i].h;
            f->text = d->parts;
            if (to > s) {
                size_t x = IsBreak(body->text[to - 1]) ? to - 1 : to;
                CutRuns(body, s, x, &d->part[d->parts]);
            }
            d->parts++;
            /* den Umbruch vor oder hinter dem Bereich ebenfalls */
            CutRuns(body, from, to, 0);
            if (to < e && from == s && s && IsBreak(body->text[s - 1])) CutRuns(body, s - 1, s, 0);
            FirstLine(d, f);
            r[i].len = 0;
        }
    } else multi = 1;

    /* Raender aus den Bereichen; Seiten fast ohne Text zaehlen nicht */
    for (k = 0; k < 2 && L > 1e8; k++) for (i = 0; i < n; i++) {
        if (!multi && i && r[i].page == r[i - 1].page) continue;
        if (!k && !multi && r[i].len <= 5) continue;
        if (r[i].w < 18 || r[i].x < 0 || r[i].x + r[i].w > W0) continue;
        if (r[i].x < L) L = r[i].x;
        if (r[i].y < T) T = r[i].y;
        if (W0 - r[i].x - r[i].w < R) R = W0 - r[i].x - r[i].w;
        if (H0 - r[i].y - r[i].h < B0) B0 = H0 - r[i].y - r[i].h;
    }
    if (L < 1e8) {
        bot = d->page.bottom / 8.0;
        if (B0 < 0) B0 = 0;
        if (fabs(L - d->page.left / 8.0) > 1) d->page.left = (gwWord)(L * 8);
        if (fabs(R - d->page.right / 8.0) > 1) d->page.right = (gwWord)(R * 8);
        if (fabs(T - d->page.top / 8.0) > 1) d->page.top = (gwWord)(T * 8);
        if (B0 < bot - 1) d->page.bottom = (gwWord)(B0 * 8);
        c.group = 0;
        for (i = 0; i < n; i++) {
            const Region *q = &r[i];
            if ((!multi && i && q->page == q[-1].page) || q->len <= 5) continue;
            if (q->y - T > 6)
                Spacer(&c, q->page, multi ? q->x : L, T, multi ? q->w : W0 - L - R, q->y - T);
            /* nach unten, wenn der Text in den naechsten Bereich weiterlaeuft */
            if (i + 1 < n && r[i + 1].len && !BreakAt(body, r[i + 1].start) && H0 - d->page.bottom / 8.0 - q->y - q->h > 6)
                Spacer(&c, q->page, multi ? q->x : L, q->y + q->h, multi ? q->w : W0 - L - R,
                       H0 - d->page.bottom / 8.0 - q->y - q->h);
            if (multi) continue;
            if (q->x - L > 6) Spacer(&c, q->page, L, q->y, q->x - L, q->h);
            if (W0 - R - q->x - q->w > 6)
                Spacer(&c, q->page, q->x + q->w, q->y, W0 - R - q->x - q->w, q->h);
        }
    }

    /* Textanfang jeder Seite; Seiten ohne Text am Ende bekommen einen
     * Seitenumbruch, damit ihre Zeichnungen einen Platz haben */
    for (k = pages - 1, i = n; k >= 0; k--) {
        begin[k] = k == pages - 1 ? body->len : begin[k + 1];
        while (i && r[i - 1].page >= k) { i--; if (r[i].page == k && r[i].len) begin[k] = r[i].start; }
    }
    begin[0] = 0;
    if (last < 0) last = 0;
    for (k = last + 1; k < pages; k++) {
        DocRun x;
        memset(&x, 0, sizeof x);
        x.gr = GW_NONE; x.pos = body->len; x.len = 1;
        x.ch = body->runs ? body->run[body->runs - 1].ch : AddChar(d, NewChar());
        x.pa = body->runs ? body->run[body->runs - 1].pa : AddPara(d, NewPara());
        body->text = Grow(body->text, &body->cap, body->len + 2, 1);
        body->text[body->len++] = 0x0b;
        body->run = Grow(body->run, &body->runCap, body->runs + 1, sizeof x);
        body->run[body->runs++] = x;
        begin[k] = body->len;
    }
    begin[pages] = body->len + 1;

    /* Anker: erster Absatz, der auf der Seite beginnt, sonst der
     * letzte davor. Gesucht wird nur in dem Text, der uebrig ist. */
    {
        size_t *at = calloc((size_t)pages, sizeof *at), prev = 0;
        char was = '\r';
        k = 0;
        for (i = 0; at && i <= body->runs; i++) {
            size_t from = i < body->runs ? body->run[i].pos : body->len;
            size_t len = i < body->runs ? body->run[i].len : (size_t)IsBreak(was);
            for (j = 0; j < len; j++) {
                size_t p = from + j;
                if (was == '\r' || IsBreak(was)) {
                    while (k < pages && p >= begin[k + 1]) { at[k] = at[k] ? at[k] - 1 : prev; k++; }
                    if (k < pages && p >= begin[k] && !at[k]) at[k] = p + 1;
                    prev = p;
                }
                was = p < body->len ? body->text[p] : 0;
            }
        }
        for (; at && k < pages; k++) at[k] = at[k] ? at[k] - 1 : prev;
        for (j = 0; at && j < l->n; j++) l->s[j].anchor = (unsigned long)at[l->s[j].page];
        free(at);
        SortShapes(l);
    }
    free(begin);
    free(r);
}
