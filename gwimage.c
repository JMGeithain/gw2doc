/* gwimage.c - Bilder aus GeoWrite-Dokumenten als PNG.
 * Lizenz: Apache 2.0.
 *
 * Leseanleitung:
 * GEOS speichert Grafik im Text als GString, eine Folge von Zeichen-
 * befehlen. Unter GEOS zeichnet der Kernel sie; hier uebernimmt das
 * ein kleiner Nachbau: Bitmaps, Linien, Rechtecke, Vielecke, Ellipsen,
 * Farben und Transformationen. Nicht nachgebildet sind Text, Boegen,
 * Kurven, Pfade und Fuellmuster.
 * - 2.x: Der GString ist ein HugeArray, jedes Element ein Befehl.
 * - 1.x: Er ist ein Bytestrom ueber eine Kette von VM-Bloecken. Die
 *   Laenge der Befehle steht nicht dabei, darum gibt es Next1.
 *   Next1 setzt die Befehlsnummern gleich auf die von 2.x um.
 * Zwei Durchgaenge: Der erste sucht die feinste Bitmap und bestimmt
 * daraus die Aufloesung, der zweite zeichnet.
 */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <zlib.h>
#include "gwfile.h"

/* Befehlsnummern von 2.x (Include/gstring.def) */
enum { O_END = 0, O_ROT = 0x10, O_SCALE, O_TRANS, O_XFORM, O_TRANSD,
       O_SETX, O_NULLX, O_DEFX, O_INITX, O_SAVEX, O_RESTX,
       O_LINE = 0x20, O_LINETO, O_RLINETO, O_HLINE, O_HLINETO, O_VLINE,
       O_VLINETO, O_POLYLINE, O_RECT = 0x2c, O_RECTTO, O_RRECT, O_RRECTTO,
       O_ELLIPSE = 0x35, O_POLYGON,
       O_FRECT = 0x42, O_FRECTTO, O_FRRECT, O_FRRECTTO, O_FARC, O_FPOLY,
       O_FELLIPSE, O_FBM = 0x4c, O_FBMCP, O_BM = 0x50, O_BMCP,
       O_SLICE = 0x54, O_SAVE = 0x60, O_REST, O_MOVE = 0x63, O_RMOVE,
       O_LCOL = 0x69, O_LMASK, O_LWIDTH = 0x6c, O_LATTR = 0x6f,
       O_LIDX = 0x72, O_ACOL = 0x75, O_AMASK, O_AATTR = 0x78, O_AIDX,
       O_SKIP = 0xff };

typedef struct {
    double m[6];                /* Benutzer -> Bildpunkt */
    double px, py;              /* Stift in Bildpunkten */
    GwColor area, line;
    int aMask, lMask;           /* Deckung in Prozent */
    double lw;                  /* Linienbreite, Benutzereinheiten */
} GState;

typedef struct {
    Doc *doc;
    int old;                    /* GString von 1.x */
    int measure;                /* 1 = erster Durchgang */
    double fine;                /* Bitmap-Punkte je Punkt, Maximum */
    int vector;                 /* enthaelt Linien oder Flaechen */
    int w, h;
    unsigned char *rgb;
    unsigned char *seen;        /* bemalte Punkte (fuer Durchsicht) oder 0 */
    GState s, st[16], base;
    double sx[16][6];
    int depth, xdepth;
    /* laufende Bitmap (kommt in Stuecken) */
    int by;                     /* naechste Zeile einer HugeBitmap */
    int bw, bh, bfmt, bmask, bcomp;
    int fill, bmono;            /* einfarbige Bitmap als Schablone */
    unsigned char *bits;        /* RGB und Maske, 4 Bytes je Punkt */
    unsigned char pal[768];
    double bm[6];
    unsigned long steps;
} Draw;

/* ---- Rechnen ---- */

/* r = a gefolgt von b (Zeilenvektoren wie in GEOS) */
static void Mul(double *r, const double *a, const double *b)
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
static void Apply(Draw *d, double a, double b, double c, double e, double x, double y)
{
    double t[6];
    t[0] = a; t[1] = b; t[2] = c; t[3] = e; t[4] = x; t[5] = y;
    Mul(d->s.m, t, d->s.m);
}
static void Pt(const double *m, double x, double y, double *ox, double *oy)
{
    *ox = x * m[0] + y * m[2] + m[4];
    *oy = x * m[1] + y * m[3] + m[5];
}
static int Inv(const double *m, double *r)
{
    double det = m[0] * m[3] - m[1] * m[2];
    if (fabs(det) < 1e-9) return 0;
    r[0] = m[3] / det; r[1] = -m[1] / det;
    r[2] = -m[2] / det; r[3] = m[0] / det;
    r[4] = -(m[4] * r[0] + m[5] * r[2]);
    r[5] = -(m[4] * r[1] + m[5] * r[3]);
    return 1;
}
/* Stift in Benutzerkoordinaten */
static void Pen(Draw *d, double *x, double *y)
{
    double i[6];
    if (Inv(d->s.m, i)) Pt(i, d->s.px, d->s.py, x, y); else *x = *y = 0;
}
static void MoveTo(Draw *d, double x, double y) { Pt(d->s.m, x, y, &d->s.px, &d->s.py); }

/* ---- Flaechen ---- */

static void Dot(Draw *d, int x, int y, const GwColor *c)
{
    unsigned char *p;
    if (x < 0 || y < 0 || x >= d->w || y >= d->h) return;
    p = d->rgb + ((size_t)y * d->w + x) * 3;
    p[0] = c->r; p[1] = c->g; p[2] = c->b;
    if (d->seen) d->seen[(size_t)y * d->w + x] = 255;
}
static int CmpD(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}
/* Vieleck in Bildpunkten fuellen, Regel "gerade/ungerade" */
static void Fill(Draw *d, const double *xy, int n, const GwColor *col, int mask)
{
    double lo = 1e9, hi = -1e9, *cut;
    int i, y, k;
    GwColor c = *col;
    if (mask <= 0 || d->measure || n < 3) return;
    GwBlend(&c, (gwByte)mask);
    for (i = 0; i < n; i++) {
        if (xy[2 * i + 1] < lo) lo = xy[2 * i + 1];
        if (xy[2 * i + 1] > hi) hi = xy[2 * i + 1];
    }
    if (lo < 0) lo = 0;
    if (hi > d->h) hi = d->h;
    cut = malloc(sizeof(double) * (n + 1));
    if (!cut) return;
    for (y = (int)lo; y < hi; y++) {
        double cy = y + 0.5;
        int m = 0;
        for (i = 0; i < n; i++) {
            const double *a = xy + 2 * i, *b = xy + 2 * ((i + 1) % n);
            if ((a[1] <= cy) != (b[1] <= cy))
                cut[m++] = a[0] + (cy - a[1]) * (b[0] - a[0]) / (b[1] - a[1]);
        }
        qsort(cut, m, sizeof(double), CmpD);
        for (k = 0; k + 1 < m; k += 2) {
            double from = cut[k] < 0 ? 0 : cut[k], to = cut[k + 1] > d->w ? d->w : cut[k + 1];
            int x;
            for (x = (int)ceil(from - 0.5); x < to - 0.5; x++) Dot(d, x, y, &c);
        }
    }
    free(cut);
}
/* Linie als schmales Viereck, mindestens einen Bildpunkt breit */
static void Stroke(Draw *d, double x1, double y1, double x2, double y2)
{
    double q[8], a, b, c, e, l, w;
    d->vector = 1;
    if (d->measure) return;
    Pt(d->s.m, x1, y1, &a, &b);
    Pt(d->s.m, x2, y2, &c, &e);
    w = d->s.lw * sqrt(fabs(d->s.m[0] * d->s.m[3] - d->s.m[1] * d->s.m[2]));
    if (w < 1) w = 1;
    l = sqrt((c - a) * (c - a) + (e - b) * (e - b));
    x1 = l > 0 ? (c - a) / l * w / 2 : w / 2;
    y1 = l > 0 ? (e - b) / l * w / 2 : 0;
    a -= x1; b -= y1; c += x1; e += y1;
    q[0] = a - y1; q[1] = b + x1; q[2] = c - y1; q[3] = e + x1;
    q[4] = c + y1; q[5] = e - x1; q[6] = a + y1; q[7] = b - x1;
    Fill(d, q, 4, &d->s.line, d->s.lMask);
}
/* Punkte (Benutzerkoordinaten) fuellen oder umranden */
static void Shape(Draw *d, const double *u, int n, int fill, int closed)
{
    int i;
    d->vector = 1;
    if (d->measure) return;
    if (fill) {
        double *p = malloc(sizeof(double) * 2 * n);
        if (!p) return;
        for (i = 0; i < n; i++) Pt(d->s.m, u[2 * i], u[2 * i + 1], &p[2 * i], &p[2 * i + 1]);
        Fill(d, p, n, &d->s.area, d->s.aMask);
        free(p);
    } else for (i = 0; i + 1 < n + closed; i++)
        Stroke(d, u[2 * i], u[2 * i + 1], u[2 * ((i + 1) % n)], u[2 * ((i + 1) % n) + 1]);
}
static void Rect(Draw *d, double x1, double y1, double x2, double y2, int fill)
{
    double u[8];
    u[0] = x1; u[1] = y1; u[2] = x2; u[3] = y1; u[4] = x2; u[5] = y2; u[6] = x1; u[7] = y2;
    Shape(d, u, 4, fill, 1);
}
static void Ellipse(Draw *d, double x1, double y1, double x2, double y2, int fill)
{
    double u[144];
    int i;
    for (i = 0; i < 72; i++) {
        u[2 * i] = (x1 + x2) / 2 + (x2 - x1) / 2 * cos(i * 3.14159265358979 / 36);
        u[2 * i + 1] = (y1 + y2) / 2 + (y2 - y1) / 2 * sin(i * 3.14159265358979 / 36);
    }
    Shape(d, u, 72, fill, 1);
}
/* n Punkte aus m ab o */
static void Poly(Draw *d, Mem m, size_t o, unsigned n, int fill, int closed)
{
    double *u;
    unsigned i;
    if (n > (m.n - (o < m.n ? o : m.n)) / 4 || n < 2) return;
    u = malloc(sizeof(double) * 2 * n);
    if (!u) return;
    for (i = 0; i < n; i++) { u[2 * i] = SW(m, o + i * 4); u[2 * i + 1] = SW(m, o + i * 4 + 2); }
    Shape(d, u, n, fill, closed);
    free(u);
}

/* ---- Bitmaps ---- */

/* fertige Bitmap in das Bild zeichnen: zu jedem Zielpunkt den
 * Quellpunkt suchen */
static void BitmapDone(Draw *d)
{
    double inv[6], x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9, a, b;
    int i, x, y;
    if (!d->bits) return;
    if (Inv(d->bm, inv)) {
        for (i = 0; i < 4; i++) {
            Pt(d->bm, i & 1 ? d->bw : 0, i & 2 ? d->bh : 0, &a, &b);
            if (a < x0) x0 = a;
            if (a > x1) x1 = a;
            if (b < y0) y0 = b;
            if (b > y1) y1 = b;
        }
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > d->w) x1 = d->w;
        if (y1 > d->h) y1 = d->h;
        for (y = (int)y0; y < y1; y++) for (x = (int)x0; x < x1; x++) {
            const unsigned char *s;
            GwColor c;
            int sx, sy;
            Pt(inv, x + 0.5, y + 0.5, &a, &b);
            sx = (int)floor(a); sy = (int)floor(b);
            if (sx < 0 || sy < 0 || sx >= d->bw || sy >= d->bh) continue;
            s = d->bits + ((size_t)sy * d->bw + sx) * 4;
            if (!s[3]) continue;
            c.r = s[0]; c.g = s[1]; c.b = s[2];
            Dot(d, x, y, &c);
        }
    }
    free(d->bits);
    d->bits = 0;
}

/* Bildzeilen first..first+count-1 auspacken. Zeile: bei Maske zuerst
 * die Maskenbits, dann die Punkte; PackBits laeuft je Zeile neu an. */
static void BitmapLines(Draw *d, Mem s, int first, int count)
{
    size_t maskB = d->bmask ? (size_t)(d->bw + 7) / 8 : 0, pixB, line, in = 0;
    unsigned char *buf;
    int y, x;
    pixB = d->bfmt == 0 ? (size_t)(d->bw + 7) / 8 : d->bfmt == 1 ? (size_t)(d->bw + 1) / 2 :
           d->bfmt == 2 ? (size_t)d->bw : (size_t)d->bw * 3;
    line = maskB + pixB;
    if (!(buf = malloc(line + 130))) return;
    for (y = first; y < first + count && y < d->bh && in < s.n; y++) {
        unsigned char *o = d->bits + (size_t)y * d->bw * 4, *q = buf + maskB;
        size_t n = 0;
        memset(buf, 0, line);
        while (n < line && in < s.n) {
            unsigned c;
            if (d->bcomp != 1) { buf[n++] = (unsigned char)B(s, in++); continue; }
            c = B(s, in++);
            if (c < 128) {              /* c+1 Bytes unveraendert */
                for (c++; c && n < line; c--) buf[n++] = (unsigned char)B(s, in++);
            } else if (c > 128) {       /* ein Byte 257-c mal */
                for (c = 257 - c; c && n < line; c--) buf[n++] = (unsigned char)B(s, in);
                in++;
            }
        }
        for (x = 0; x < d->bw; x++, o += 4) {
            unsigned i;
            o[3] = d->bmask ? (buf[x >> 3] >> (7 - (x & 7))) & 1 : 1;
            if (d->bfmt == 3) { memcpy(o, q + x * 3, 3); continue; }
            i = d->bfmt == 0 ? (q[x >> 3] >> (7 - (x & 7))) & 1u :
                d->bfmt == 1 ? (x & 1 ? q[x >> 1] & 15u : q[x >> 1] >> 4u) : q[x];
            if (d->bmono) {             /* gesetzte Punkte in Flaechenfarbe */
                GwColor c = d->s.area;
                if (!i) o[3] = 0;
                GwBlend(&c, (gwByte)d->s.aMask);
                o[0] = c.r; o[1] = c.g; o[2] = c.b;
            } else if (d->bfmt == 0) o[0] = o[1] = o[2] = i ? 0 : 255;
            else memcpy(o, d->pal + 3 * i, 3);
        }
    }
    free(buf);
}

/* Beginn einer Bitmap bei (x,y). Bitmap: Breite(2) Hoehe(2) Packung(1)
 * Art(1); mit BMT_COMPLEX folgen startScan numScans devInfo data
 * palette xres yres (je 2). Rueckgabe: fehlen noch Zeilen? */
static int BitmapPart(Draw *d, Mem b, int begin, double x, double y)
{
    unsigned type = B(b, 5), i, first = 0, count, data = 6;
    if (begin) {
        double sx, t[6];
        free(d->bits);
        d->bits = 0;
        d->bw = (int)W(b, 0); d->bh = (int)W(b, 2);
        d->bcomp = (int)B(b, 4);
        d->bfmt = type & 7; d->bmask = type & 0x10;
        d->bmono = d->fill && !d->bfmt;
        if (!d->bw || !d->bh || d->bfmt > 3 || d->bcomp > 1 ||
            (size_t)d->bw * d->bh > 40000000u) return 0;
        t[0] = t[3] = 1; t[1] = t[2] = 0; t[4] = x; t[5] = y;
        /* Aufloesung: 72 Punkte je Zoll sind ein Punkt je Einheit */
        if (type & 8) {
            unsigned xr = W(b, 16), yr = W(b, 18);
            if (xr > 0 && xr != 72) t[0] = 72.0 / xr;
            if (yr > 0 && yr != 72) t[3] = 72.0 / yr;
        }
        Mul(d->bm, t, d->s.m);
        sx = sqrt(fabs(d->bm[0] * d->bm[3] - d->bm[1] * d->bm[2]));
        if (sx > 0 && 1 / sx > d->fine) d->fine = 1 / sx;
        if (d->measure) return 1;
        d->bits = calloc((size_t)d->bw * d->bh, 4);
        for (i = 0; i < 256; i++) {
            GwColor c;
            GeosColor(&c, i);
            d->pal[3 * i] = c.r; d->pal[3 * i + 1] = c.g; d->pal[3 * i + 2] = c.b;
        }
    }
    if (type & 8) {
        unsigned p = W(b, 14);
        first = W(b, 6); count = W(b, 8); data = W(b, 12);
        if ((type & 0x40) && p) {       /* eigene Palette: Anzahl, RGB */
            unsigned n = W(b, p);
            for (i = 0; i < n * 3 && i < 768; i++) d->pal[i] = (unsigned char)B(b, p + 2 + i);
        }
    } else count = (unsigned)d->bh;
    if (d->bits) {
        BitmapLines(d, Sub(b, data, b.n), (int)first, (int)count);
        if ((int)(first + count) >= d->bh) BitmapDone(d);
    }
    return (int)(first + count) < d->bh && count;
}

/* ---- Befehle ausfuehren ---- */

/* e = ganzer Befehl in der Form von 2.x: Nummer(1) und Daten.
 * Rueckgabe 0 = Ende. */
static int Exec(void *ctx, Mem e)
{
    Draw *d = ctx;
    GState *s = &d->s;
    double x, y;
    int op = (int)B(e, 0);
    if (op == O_END || ++d->steps > 2000000ul) return 0;
    if (op != O_SLICE) BitmapDone(d);
    switch (op) {
    case O_ROT: x = WWF(e, 1) * 3.14159265358979 / 180;
        Apply(d, cos(x), -sin(x), sin(x), cos(x), 0, 0); break;
    case O_SCALE: Apply(d, WWF(e, 1), 0, 0, WWF(e, 5), 0, 0); break;
    case O_TRANS: Apply(d, 1, 0, 0, 1, WWF(e, 1), WWF(e, 5)); break;
    case O_TRANSD: Apply(d, 1, 0, 0, 1, (double)(int)D(e, 1), (double)(int)D(e, 5)); break;
    case O_SETX: case O_XFORM:          /* setzen = Grundstellung, dann anwenden */
        if (op == O_SETX) memcpy(s->m, d->base.m, sizeof s->m);
        Apply(d, WWF(e, 1), WWF(e, 5), WWF(e, 9), WWF(e, 13),
        (double)(int)D(e, 19) + W(e, 17) / 65536.0,
        (double)(int)D(e, 25) + W(e, 23) / 65536.0); break;
    case O_NULLX: case O_DEFX: memcpy(s->m, d->base.m, sizeof s->m); break;
    case O_SAVEX: if (d->xdepth < 16) memcpy(d->sx[d->xdepth++], s->m, sizeof s->m); break;
    case O_RESTX: if (d->xdepth) memcpy(s->m, d->sx[--d->xdepth], sizeof s->m); break;
    case O_SAVE: if (d->depth < 16) d->st[d->depth++] = *s; break;
    case O_REST: if (d->depth) *s = d->st[--d->depth]; break;
    case O_MOVE: MoveTo(d, SW(e, 1), SW(e, 3)); break;
    case O_RMOVE: Pen(d, &x, &y); MoveTo(d, x + WWF(e, 1), y + WWF(e, 5)); break;
    case O_LINE: Stroke(d, SW(e, 1), SW(e, 3), SW(e, 5), SW(e, 7));
        MoveTo(d, SW(e, 5), SW(e, 7)); break;
    case O_LINETO: Pen(d, &x, &y); Stroke(d, x, y, SW(e, 1), SW(e, 3));
        MoveTo(d, SW(e, 1), SW(e, 3)); break;
    case O_RLINETO: Pen(d, &x, &y); Stroke(d, x, y, x + WWF(e, 1), y + WWF(e, 5));
        MoveTo(d, x + WWF(e, 1), y + WWF(e, 5)); break;
    case O_HLINE: Stroke(d, SW(e, 1), SW(e, 3), SW(e, 5), SW(e, 3)); break;
    case O_VLINE: Stroke(d, SW(e, 1), SW(e, 3), SW(e, 1), SW(e, 5)); break;
    case O_HLINETO: Pen(d, &x, &y); Stroke(d, x, y, SW(e, 1), y); MoveTo(d, SW(e, 1), y); break;
    case O_VLINETO: Pen(d, &x, &y); Stroke(d, x, y, x, SW(e, 1)); MoveTo(d, x, SW(e, 1)); break;
    case O_POLYLINE: Poly(d, e, 3, W(e, 1), 0, 0); break;
    case O_POLYGON: Poly(d, e, 3, W(e, 1), 0, 1); break;
    case O_FPOLY: Poly(d, e, 4, W(e, 1), 1, 1); break;
    case O_RECT: Rect(d, SW(e, 1), SW(e, 3), SW(e, 5), SW(e, 7), 0); break;
    case O_FRECT: Rect(d, SW(e, 1), SW(e, 3), SW(e, 5), SW(e, 7), 1); break;
    case O_RECTTO: case O_FRECTTO:
        Pen(d, &x, &y); Rect(d, x, y, SW(e, 1), SW(e, 3), op == O_FRECTTO); break;
    /* abgerundete Ecken werden eckig */
    case O_RRECT: case O_FRRECT:
        Rect(d, SW(e, 3), SW(e, 5), SW(e, 7), SW(e, 9), op == O_FRRECT); break;
    case O_ELLIPSE: Ellipse(d, SW(e, 1), SW(e, 3), SW(e, 5), SW(e, 7), 0); break;
    case O_FELLIPSE: Ellipse(d, SW(e, 1), SW(e, 3), SW(e, 5), SW(e, 7), 1); break;
    case O_LCOL: s->line.r = (gwByte)B(e, 1); s->line.g = (gwByte)B(e, 2); s->line.b = (gwByte)B(e, 3); break;
    case O_ACOL: s->area.r = (gwByte)B(e, 1); s->area.g = (gwByte)B(e, 2); s->area.b = (gwByte)B(e, 3); break;
    case O_LIDX: GeosColor(&s->line, B(e, 1)); break;
    case O_AIDX: GeosColor(&s->area, B(e, 1)); break;
    case O_LMASK: s->lMask = GwMaskPercent((gwByte)B(e, 1)); break;
    case O_AMASK: s->aMask = GwMaskPercent((gwByte)B(e, 1)); break;
    case O_LWIDTH: s->lw = WWF(e, 1); break;
    case O_LATTR: case O_AATTR: {       /* Flag, rot/Index, gruen, blau, Maske */
        GwColor c;
        if (B(e, 1) == 0x80) { c.r = (gwByte)B(e, 2); c.g = (gwByte)B(e, 3); c.b = (gwByte)B(e, 4); }
        else GeosColor(&c, B(e, 2));
        if (op == O_AATTR) { s->area = c; s->aMask = GwMaskPercent((gwByte)B(e, 5)); }
        else { s->line = c; s->lMask = GwMaskPercent((gwByte)B(e, 5)); s->lw = WWF(e, 10); }
        break; }
    /* GrFillBitmap nimmt fuer einfarbige Bitmaps die Flaechenfarbe,
     * GrDrawBitmap Schwarz und Weiss; 1.x kannte nur das erste */
    case O_FBM: case O_BM:
        d->fill = d->old || op == O_FBM;
        BitmapPart(d, Sub(e, 7, W(e, 5)), 1, SW(e, 1), SW(e, 3)); break;
    case O_FBMCP: case O_BMCP:
        d->fill = d->old || op == O_FBMCP;
        Pen(d, &x, &y); BitmapPart(d, Sub(e, 3, W(e, 1)), 1, x, y); break;
    case O_SLICE: BitmapPart(d, Sub(e, 3, W(e, 1)), 0, 0, 0); break;
    }
    return 1;
}

/* ---- GString von 1.x ---- */

/* 1.x-Nummer -> 2.x-Nummer und Laenge der Daten; -1 = Laenge steht im
 * Befehl. O_SKIP = ueberlesen. */
static const struct { unsigned char op; signed char len; } old[90] = {
    {O_END,0},{O_SKIP,-1},{O_SKIP,0},{O_SKIP,-1},{O_SAVE,0},{O_REST,0},{O_SKIP,0},{O_ROT,4},{O_SCALE,8},{O_TRANS,8},
    {O_SETX,24},{O_XFORM,24},{O_NULLX,0},{O_LINE,8},{O_LINETO,4},{O_RECT,8},{O_RECTTO,4},{O_HLINE,6},{O_HLINETO,2},{O_VLINE,6},
    {O_VLINETO,2},{O_END,0},{O_END,0},{O_SKIP,4},{O_SKIP,0},{O_BM,-1},{O_BMCP,-1},{O_END,0},{O_END,0},{O_SKIP,5},
    {O_SKIP,1},{O_SKIP,-1},{O_SKIP,-1},{O_END,0},{O_END,0},{O_POLYLINE,-1},{O_ELLIPSE,8},{O_END,0},{O_SKIP,-1},{O_POLYGON,-1},
    {O_FRECT,8},{O_FRECTTO,4},{O_END,0},{O_END,0},{O_END,0},{O_FPOLY,-1},{O_FELLIPSE,8},{O_SKIP,1},{O_RMOVE,4},{O_MOVE,4},
    {O_LCOL,3},{O_LMASK,1},{O_SKIP,1},{O_LWIDTH,2},{O_SKIP,1},{O_SKIP,1},{O_LATTR,10},{O_SKIP,4},{O_SKIP,2},{O_ACOL,3},
    {O_AMASK,1},{O_SKIP,1},{O_AATTR,6},{O_SKIP,3},{O_SKIP,1},{O_SKIP,1},{O_SKIP,2},{O_SKIP,2},{O_SKIP,3},{O_SKIP,21},
    {O_SKIP,5},{O_SKIP,0},{O_SKIP,2},{O_SKIP,2},{O_SKIP,2},{O_SKIP,2},{O_SKIP,2},{O_SKIP,1},{O_LIDX,1},{O_SKIP,8},
    {O_AIDX,1},{O_SKIP,8},{O_SKIP,1},{O_SKIP,8},{O_SKIP,-1},{O_SKIP,2},{O_SKIP,0},{O_SKIP,0},{O_SKIP,10},{O_SKIP,10}
};

/* Die Bloecke der Kette (naechster(2) Laenge(2) Daten) zu einem Strom
 * verbinden und Befehl fuer Befehl in die Form von 2.x bringen */
static void Run1(Draw *d, unsigned h)
{
    unsigned char *s = 0, *t;
    size_t n = 0, cap = 0, i = 0;
    int guard = 0;
    Mem m;
    while (h && guard++ < 4000) {
        Mem b = VMBlock(&d->doc->f, h);
        Mem x = Sub(b, 4, W(b, 2) > 4 ? W(b, 2) - 4 : 0);
        s = Grow(s, &cap, n + x.n + 1, 1);
        memcpy(s + n, x.p, x.n);
        n += x.n;
        h = W(b, 0);
        if (!b.n) break;
    }
    if (!s) return;
    m.p = s; m.n = n;
    t = malloc(70000);
    while (t && i < n) {
        unsigned c = s[i++], k, len;
        int op, more = 0;
        Mem e;
        if (c >= 90) break;
        op = old[c].op;
        if (old[c].len >= 0) len = (unsigned)old[c].len;
        else switch (c) {
        case 1: case 32: len = 2 + W(m, i); break;              /* Kommentar, Text */
        case 3: len = 4 + W(m, i + 2); break;                   /* Escape */
        case 31: len = 6 + W(m, i + 4); break;                  /* Text an Stelle */
        case 25: len = 6 + W(m, i + 4); break;                  /* Bitmap */
        case 26: len = 2 + W(m, i); break;
        case 35: case 39: len = 2 + 4 * W(m, i); break;         /* Vielecke */
        case 38: case 45: len = 3 + 4 * W(m, i + 1); break;     /* erst ein Flagbyte */
        case 84: len = 3 + 2 * W(m, i + 1); break;
        default: len = 0;
        }
        if (len > n - i) len = (unsigned)(n - i);
        if (len > 69000) break;
        t[0] = (unsigned char)op;
        memcpy(t + 1, s + i, len);
        e.p = t; e.n = 1 + len;
        /* abweichender Aufbau */
        if (c == 45) { t[1] = s[i + 1]; t[2] = s[i + 2]; t[3] = s[i]; }
        if (c == 10 || c == 11) {       /* Versatz: WWFixed -> DWFixed */
            for (k = 0; k < 2; k++) {
                unsigned char *q = t + 17 + k * 6;
                memcpy(q, s + i + 16 + k * 4, 4);
                q[4] = q[5] = q[3] & 0x80 ? 0xff : 0;
            }
            e.n = 29;
        }
        if (c == 53) { t[1] = t[2] = 0; t[3] = s[i]; t[4] = s[i + 1]; e.n = 5; }
        if (c == 48) {                  /* ganze Zahlen -> WWFixed */
            t[1] = t[2] = t[5] = t[6] = 0;
            t[3] = s[i]; t[4] = s[i + 1]; t[7] = s[i + 2]; t[8] = s[i + 3];
            e.n = 9;
        }
        if (c == 56 || c == 62) {       /* Farbflag 0 = Index, sonst RGB */
            t[1] = s[i] ? 0x80 : 0;
            t[5] = s[i + 5];            /* Maske steht hinter der Farbabbildung */
            if (c == 56) { t[10] = t[11] = 0; t[12] = s[i + 6]; t[13] = s[i + 7]; e.n = 14; }
        }
        if (c == 25 || c == 26) {
            size_t bo = i + (c == 25 ? 6 : 2);
            if (B(m, bo + 5) & 8) more = W(m, bo + 6) + W(m, bo + 8) < W(m, bo + 2);
        }
        i += len;
        if (op == O_END) break;
        if (op == O_SKIP) continue;
        if (!Exec(d, e)) break;
        /* weitere Stuecke der Bitmap: nur Laenge(2) und Daten */
        while (more && i + 2 < n) {
            len = W(m, i);
            if (len < 20 || len > n - i - 2 || len > 69000) { i = n; break; }
            t[0] = O_SLICE;
            memcpy(t + 1, s + i, len + 2);
            e.p = t; e.n = len + 3;
            Exec(d, e);
            more = B(e, 8) & 8 && W(e, 9) + W(e, 11) < W(e, 5);
            i += len + 2;
        }
    }
    free(t);
    free(s);
}

/* ---- PNG ---- */

static void Be32(unsigned char *p, unsigned long v)
{
    p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v;
}
static size_t PngChunk(unsigned char *o, const char *id, const unsigned char *d, size_t n)
{
    Be32(o, (unsigned long)n);
    memcpy(o + 4, id, 4);
    if (n) memmove(o + 8, d, n);
    Be32(o + 8 + n, crc32(0, o + 4, (uInt)(n + 4)));
    return n + 12;
}
/* seen = Deckung je Punkt oder 0 */
static unsigned char *WritePng(const unsigned char *rgb, const unsigned char *seen,
                               int w, int h, size_t *size)
{
    size_t px = seen ? 4 : 3, row = (size_t)w * px + 1, n = 8;
    uLongf z = compressBound((uLong)(row * h));
    unsigned char *raw = malloc(row * h), *zip = malloc(z), *o = malloc(z + 100), hd[13];
    int y, x;
    if (!raw || !zip || !o) { free(raw); free(zip); free(o); return 0; }
    for (y = 0; y < h; y++) {           /* Filter 0: Zeile unveraendert */
        raw[row * y] = 0;
        if (!seen) memcpy(raw + row * y + 1, rgb + (row - 1) * y, row - 1);
        else for (x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            memcpy(raw + row * y + 1 + x * 4, rgb + i * 3, 3);
            raw[row * y + 4 + x * 4] = seen[i];
        }
    }
    compress2(zip, &z, raw, (uLong)(row * h), 9);
    memcpy(o, "\211PNG\r\n\032\n", 8);
    Be32(hd, (unsigned long)w); Be32(hd + 4, (unsigned long)h);
    hd[8] = 8; hd[9] = seen ? 6 : 2; hd[10] = hd[11] = hd[12] = 0;
    n += PngChunk(o + n, "IHDR", hd, 13);
    n += PngChunk(o + n, "IDAT", zip, z);
    n += PngChunk(o + n, "IEND", hd, 0);
    free(raw); free(zip);
    *size = n;
    return o;
}

/* ---- Einstieg ---- */

/* HugeBitmap: HugeArray mit einer Bildzeile je Element, die Bitmap-
 * Angaben stehen hinter dem Kopf (28 Bytes) des ersten Blocks */
static int HugeLine(void *ctx, Mem e)
{
    Draw *d = ctx;
    if (!d->bits || d->by >= d->bh) return 0;
    BitmapLines(d, e, d->by++, 1);
    return 1;
}
static void PlayHuge(Draw *d, unsigned block)
{
    Mem b = Sub(VMBlock(&d->doc->f, block), 0x1c, 0xffff);
    unsigned char hd[20 + 2 + 768];
    unsigned type = B(b, 5), p = W(b, 14), i;
    Mem m;
    if (b.n < 20) return;
    memset(hd, 0, sizeof hd);
    for (i = 0; i < 20; i++) hd[i] = (unsigned char)B(b, i);
    hd[6] = hd[7] = hd[8] = hd[9] = 0;          /* noch keine Zeilen */
    hd[12] = (unsigned char)(sizeof hd & 255); hd[13] = (unsigned char)(sizeof hd >> 8);
    hd[14] = hd[15] = 0;
    if ((type & 0x40) && p) {
        hd[14] = 20;
        for (i = 0; i < 770; i++) hd[20 + i] = (unsigned char)B(b, p + i);
    }
    m.p = hd; m.n = sizeof hd;
    d->fill = 0;
    BitmapPart(d, m, 1, 0, 0);
    d->by = 0;
    if (!d->measure) HugeEach(&d->doc->f, block, HugeLine, d);
}

static void Play(Draw *d, const DocGraphic *g, double scale)
{
    static const GwColor black = {0, 0, 0};
    double t[6];
    memset(&d->s, 0, sizeof d->s);
    d->s.area = d->s.line = black;
    d->s.aMask = d->s.lMask = 100;
    d->s.lw = 1;
    d->depth = d->xdepth = 0;
    d->steps = 0;
    t[0] = t[3] = scale; t[1] = t[2] = t[4] = t[5] = 0;
    Mul(d->s.m, g->m, t);               /* wie DrawGraphicGString in GEOS */
    Apply(d, 1, 0, 0, 1, g->dx, g->dy);
    MoveTo(d, 0, 0);
    d->base = d->s;
    if (g->huge) PlayHuge(d, g->block);
    else if (g->old) Run1(d, g->block);
    else HugeEach(&d->doc->f, g->block, Exec, d);
    BitmapDone(d);
}

unsigned char *ImagePng(Doc *doc, const DocGraphic *g, size_t *size)
{
    Draw d;
    int scale;
    unsigned char *png;
    memset(&d, 0, sizeof d);
    d.doc = doc;
    d.old = g->old;
    d.measure = 1;
    Play(&d, g, 1);
    scale = (int)ceil(d.fine - 0.05);   /* Bitmap-Punkte erhalten */
    if (scale < 1) scale = 1;
    if (d.vector && scale < 2) scale = 2;
    if (scale > 4) scale = 4;
    d.w = g->g.w * scale;
    d.h = g->g.h * scale;
    if (d.w < 1 || d.h < 1 || (size_t)d.w * d.h > 60000000u) return 0;
    d.rgb = malloc((size_t)d.w * d.h * 3);
    if (!d.rgb) return 0;
    memset(d.rgb, 255, (size_t)d.w * d.h * 3);
    if (g->alpha) d.seen = calloc((size_t)d.w, (size_t)d.h);
    d.measure = 0;
    Play(&d, g, scale);
    png = WritePng(d.rgb, d.seen, d.w, d.h, size);
    free(d.rgb);
    free(d.seen);
    return png;
}
