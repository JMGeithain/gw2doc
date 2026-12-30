/* gwfile.c - GeoWrite-Dokumente lesen: FreeGEOS/GEOS 2.x bis 6 und
 * GeoWorks 1.x. Lizenz: Apache 2.0.
 *
 * Leseanleitung:
 * Ein GEOS-Dokument ist eine VM-Datei. Vorn steht der GEOS-Dateikopf
 * (256 Bytes, in 1.x 200), dahinter der VMFileHeader mit der Lage des
 * VM-Kopfs. Dessen Tabelle nennt zu jedem Block Lage und Groesse.
 * Bloecke enthalten meist einen LMem-Heap: eine Handle-Tabelle mit
 * "Chunks". Darin liegen Tabellen (ChunkArrays) und ganze Objekte.
 *
 * GeoWrite 2.x und neuer (Read2):
 *   Map-Block -> Section (Raender, Spalten), Article (Haupttext) und
 *   Master Page (Kopf-/Fusszeile). Der Haupttext ist ein grosses
 *   Textobjekt: Text und Formatlaeufe liegen in HugeArrays. Kopf- und
 *   Fusszeile sind kleine Textobjekte mit allem in Chunks.
 * GeoWrite 1.x (Read1):
 *   Map-Block -> Seitenliste -> je Seite ein Block mit Kopf- und
 *   Fusszeile, daran verkettet je Spalte ein Textobjekt. Der Text wird
 *   einfach aneinandergehaengt.
 * Quellen: FreeGEOS, Appl/GeoWrite (*.def), CInclude/Objects und fuer
 * 1.x Library/Convert, die FreeGEOS selbst zum Umwandeln benutzt.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gwfile.h"
#include "gwutil.c"
#include "fontname.h"           /* erzeugt aus CInclude/fontID.h */

/* ---- Speicherzugriff ---- */

unsigned B(Mem m, size_t o) { return o < m.n ? m.p[o] : 0; }
unsigned W(Mem m, size_t o) { return B(m, o) | B(m, o + 1) << 8; }
unsigned long D(Mem m, size_t o)
{
    return W(m, o) | (unsigned long)W(m, o + 2) << 16;
}
long SW(Mem m, size_t o)
{
    unsigned v = W(m, o);
    return v & 0x8000 ? (long)v - 0x10000L : (long)v;
}
double WWF(Mem m, size_t o) { return SW(m, o + 2) + W(m, o) / 65536.0; }
Mem Sub(Mem m, size_t o, size_t n)
{
    Mem r;
    if (o > m.n) o = m.n;
    r.p = m.p + o;
    r.n = n < m.n - o ? n : m.n - o;
    return r;
}
void *Grow(void *p, size_t *cap, size_t need, size_t item)
{
    if (need <= *cap) return p;
    while (*cap < need) *cap = *cap ? *cap * 2 : 64;
    p = realloc(p, *cap * item);
    if (!p) { fputs("Zu wenig Speicher.\n", stderr); exit(3); }
    return p;
}

/* ---- VM-Datei ---- */

/* VMBlockHandle, 12 Bytes: memHandle(2) sig(1) flags(1) uid(2)
 * fileSize(2) filePos(4). Unterstes Bit von sig = Block in Benutzung. */
Mem VMBlock(const VMFile *f, unsigned h)
{
    Mem all, e, r;
    unsigned long pos;
    all.p = f->d; all.n = f->size;
    r.p = f->d; r.n = 0;
    if (h < 0x20 || (h - 0x20) % 12 || h + 12 > f->hdrSize) return r;
    e = Sub(all, f->hdr + h, 12);
    if (!(B(e, 2) & 1)) return r;
    if (B(e, 3) & 0x10) return r;       /* VMBF_COMPRESSED */
    pos = D(e, 8) + f->base;
    return Sub(all, pos, W(e, 6));
}

/* Chunk ch eines LMem-Blocks. Das Wort vor dem Chunk ist seine Groesse
 * einschliesslich dieses Wortes. */
Mem Chunk(Mem b, unsigned ch)
{
    unsigned o, n;
    Mem none;
    none.p = b.p; none.n = 0;
    if (ch < W(b, 2) || ch >= W(b, 2) + 2 * W(b, 10)) return none;
    o = W(b, ch);
    if (o < 2 || o == 0xffff) return none;
    n = W(b, o - 2);
    return n < 2 ? none : Sub(b, o, n - 2);
}

/* Element i eines ChunkArrays: Anzahl(2) Elementgroesse(2) ...(2)
 * Anfang(2). Groesse 0 heisst: verschieden lang, am Anfang steht dann
 * eine Tabelle der Lagen. */
static unsigned ArrayCount(Mem a) { return W(a, 0); }
static Mem ArrayElem(Mem a, unsigned i)
{
    unsigned es = W(a, 2), first = W(a, 6), o, e;
    if (i >= W(a, 0)) return Sub(a, a.n, 0);
    if (es) return Sub(a, first + (size_t)i * es, es);
    o = W(a, first + 2 * i);
    e = i + 1 < W(a, 0) ? W(a, first + 2 * i + 2) : (unsigned)a.n;
    return Sub(a, o, e > o ? e - o : 0);
}

int HugeEach(const VMFile *f, unsigned h, HugeFn fn, void *ctx)
{
    Mem dir = VMBlock(f, h), a;
    unsigned i, k, n;
    /* HugeArrayDirectory: LMem-Kopf(16) data(2) dir(2) ... */
    a = Chunk(dir, W(dir, 18));
    if (!a.n) {                         /* Handle relativ zum Heap */
        unsigned o = W(dir, W(dir, 18));
        a = Sub(dir, o, dir.n);
    }
    n = ArrayCount(a);
    for (i = 0; i < n; i++) {
        /* HugeArrayDirEntry: last(4) size(2) handle(2) */
        Mem e = Sub(a, W(a, 6) + (size_t)i * 8, 8), b, c;
        if (e.n < 8) break;
        if (!W(e, 6)) continue;         /* Eintrag 0 ist leer */
        b = VMBlock(f, W(e, 6));
        c = Chunk(b, W(b, 2));
        for (k = 0; k < ArrayCount(c); k++) {
            Mem x = ArrayElem(c, k);
            if (!x.n || !fn(ctx, x)) return 0;
        }
    }
    return 1;
}

/* ---- Farben und Schriften ---- */

/* GEOS-Standardpalette: 16 EGA-Farben, 16 Graustufen, 8 unbenutzt,
 * dann ein Farbwuerfel 6x6x6 */
void GeosColor(GwColor *c, unsigned i)
{
    static const unsigned long ega[16] = {
        0x000000,0x0000AA,0x00AA00,0x00AAAA,0xAA0000,0xAA00AA,0xAA5500,0xAAAAAA,
        0x555555,0x5555FF,0x55FF55,0x55FFFF,0xFF5555,0xFF55FF,0xFFFF55,0xFFFFFF };
    if (i < 16) {
        c->r = (gwByte)(ega[i] >> 16); c->g = (gwByte)(ega[i] >> 8); c->b = (gwByte)ega[i];
    } else if (i < 32) c->r = c->g = c->b = (gwByte)((i - 16) * 17);
    else if (i < 40 || i > 255) c->r = c->g = c->b = 0;
    else {
        i -= 40;
        c->r = (gwByte)(i / 36 * 51); c->g = (gwByte)(i / 6 % 6 * 51); c->b = (gwByte)(i % 6 * 51);
    }
}
/* ColorQuad: rot oder Index, CF_RGB = 0x80, gruen, blau */
static void QuadColor(GwColor *c, Mem q, int rgb, unsigned percent)
{
    if (rgb) { c->r = (gwByte)B(q, 0); c->g = (gwByte)B(q, 2); c->b = (gwByte)B(q, 3); }
    else GeosColor(c, B(q, 0));
    GwBlend(c, (gwByte)percent);
}
static void SetFont(GwChar *c, unsigned id)
{
    const char *pc = GwPcFont((gwWord)id);
    size_t i;
    c->family = (gwByte)((id >> 9) & 7);
    if (!pc && (id & 0xf000) != 0x5000)         /* 0x5... = TrueType */
        for (i = 0; i < sizeof(fontName) / sizeof(fontName[0]); i++)
            if (fontName[i].id == (id & 0x0fff)) pc = fontName[i].name;
    if (!pc) pc = c->family == 1 ? "Arial" : c->family == 5 ? "Courier New"
                                           : "Times New Roman";
    strcpy(c->font, pc);
}

/* ---- Formate sammeln; gleiche bekommen dieselbe Nummer ---- */

static gwWord AddChar(Doc *d, const GwChar *c)
{
    size_t i;
    for (i = 0; i < d->chs; i++)
        if (!memcmp(&d->ch[i], c, sizeof *c)) return (gwWord)i;
    d->ch = Grow(d->ch, &d->chCap, d->chs + 1, sizeof *c);
    d->ch[d->chs] = *c;
    return (gwWord)d->chs++;
}
static gwWord AddPara(Doc *d, const GwPara *p)
{
    size_t i;
    for (i = 0; i < d->pas; i++)
        if (!memcmp(&d->pa[i], p, sizeof *p)) return (gwWord)i;
    d->pa = Grow(d->pa, &d->paCap, d->pas + 1, sizeof *p);
    d->pa[d->pas] = *p;
    return (gwWord)d->pas++;
}
static gwWord AddGraphic(Doc *d, const DocGraphic *g)
{
    d->gr = Grow(d->gr, &d->grCap, d->grs + 1, sizeof *g);
    d->gr[d->grs] = *g;
    return (gwWord)d->grs++;
}
static GwChar *NewChar(void)
{
    static GwChar c;
    memset(&c, 0, sizeof c);            /* auch Fuellbytes: memcmp */
    strcpy(c.font, "Times New Roman");
    c.halfPoints = 24;
    return &c;
}
static GwPara *NewPara(void)
{
    static GwPara p;
    memset(&p, 0, sizeof p);
    p.lineSpacing = 256;
    return &p;
}

/* ---- Textlaeufe ---- */

/* Liste: ab Zeichen pos gilt Format token (schon als Nummer in Doc) */
typedef struct { unsigned long pos; gwWord tok; } RunPos;
typedef struct { RunPos *r; size_t n, cap; } RunList;
static void RunAdd(RunList *l, unsigned long pos, gwWord tok)
{
    l->r = Grow(l->r, &l->cap, l->n + 1, sizeof(RunPos));
    l->r[l->n].pos = pos;
    l->r[l->n++].tok = tok;
}

/* Text mit seinen drei Laeufen an einen Teil des Dokuments haengen */
static void AddText(DocPart *p, const char *text, size_t len,
                    RunList l[3], const gwWord def[3])
{
    size_t pos = 0, i[3] = {0, 0, 0};
    int k;
    p->text = Grow(p->text, &p->cap, p->len + len + 1, 1);
    memcpy(p->text + p->len, text, len);
    while (pos < len) {
        size_t next = len;
        gwWord tok[3];
        DocRun *r;
        for (k = 0; k < 3; k++) {
            while (i[k] < l[k].n && l[k].r[i[k]].pos <= pos) i[k]++;
            tok[k] = i[k] ? l[k].r[i[k] - 1].tok : def[k];
            if (i[k] < l[k].n && l[k].r[i[k]].pos < next) next = l[k].r[i[k]].pos;
        }
        p->run = Grow(p->run, &p->runCap, p->runs + 1, sizeof(DocRun));
        r = &p->run[p->runs++];
        r->pos = p->len + pos; r->len = next - pos;
        r->ch = tok[0]; r->pa = tok[1]; r->gr = tok[2];
        pos = next;
    }
    p->len += len;
    for (k = 0; k < 3; k++) free(l[k].r);
}

/* Teil ohne sichtbaren Inhalt (leere Kopfzeile)? */
static int IsEmpty(const DocPart *p)
{
    size_t i;
    for (i = 0; i < p->len; i++)
        if (!strchr(" \r\t\n", p->text[i])) return 0;
    return 1;
}

/* ================= GeoWrite 2.x bis 6 ================= */

/* Formate aus den ElementArrays; Lagen wie in CInclude/Objects/Text */
static Mem Element2(const VMFile *f, unsigned block, unsigned tok)
{
    Mem b = VMBlock(f, block);
    return ArrayElem(Chunk(b, W(b, 2)), tok);
}

static gwWord Char2(Doc *d, unsigned block, unsigned tok)
{
    Mem a = Element2(&d->f, block, tok);
    GwChar *c = NewChar();
    unsigned x;
    if (a.n < 0x1d) return AddChar(d, c);
    SetFont(c, W(a, 0x05));
    c->halfPoints = (gwWord)(W(a, 0x08) * 2 + (B(a, 0x07) + 64) / 128);
    c->flags = B(a, 0x0a) & 0x7f;
    QuadColor(&c->color, Sub(a, 0x0b, 4), B(a, 0x0c) == 0x80,
              GwMaskPercent((gwByte)B(a, 0x15)));
    c->spacing = (int)(SW(a, 0x0f) * c->halfPoints * 10 / 256);
    c->width = (gwByte)B(a, 0x12);      /* VTCA_fontWidth */
    x = W(a, 0x13);                     /* VisTextExtendedStyles */
    if (x & 0x1000) c->flags |= GWC_ALLCAP;
    if (x & 0x0800) c->flags |= GWC_SMALLCAP;
    if (x & 0x0400) c->flags |= GWC_HIDDEN;
    if (x & 0x8000) c->flags |= GWC_BOXED;
    if (x & 0x0100) {
        c->flags |= GWC_BG;
        QuadColor(&c->bg, Sub(a, 0x18, 4), B(a, 0x19) == 0x80,
                  GwMaskPercent((gwByte)B(a, 0x1c)));
    }
    return AddChar(d, c);
}

static void SetBackground(GwPara *p, Mem q, int rgb, unsigned percent)
{
    if (!percent) return;
    QuadColor(&p->bg, q, rgb, percent);
    if (p->bg.r != 255 || p->bg.g != 255 || p->bg.b != 255) p->flags |= GWP_BG;
    else memset(&p->bg, 0, sizeof p->bg);
}
static void SetBorder(GwPara *p, unsigned f)
{
    if (f & 0x8000) p->border |= GWB_LEFT;
    if (f & 0x4000) p->border |= GWB_TOP;
    if (f & 0x2000) p->border |= GWB_RIGHT;
    if (f & 0x1000) p->border |= GWB_BOTTOM;
    if (f & 0x0800) p->border |= GWB_DOUBLE;
    if (f & 0x0400) p->border |= GWB_INNER;
}

static gwWord Para2(Doc *d, unsigned block, unsigned tok)
{
    Mem a = Element2(&d->f, block, tok), t;
    GwPara *p = NewPara();
    unsigned f, i;
    if (a.n < 0x48) return AddPara(d, p);
    f = W(a, 0x0b);                     /* VisTextParaAttrAttributes */
    p->just = (gwByte)(f >> 14);
    if (f & 0x2000) p->flags |= GWP_KEEPNEXT;
    if (f & 0x1000) p->flags |= GWP_KEEPTOG;
    if (f & 0x0200) p->flags |= GWP_COLBREAK;
    p->left = (gwWord)W(a, 0x0d);
    p->right = (gwWord)W(a, 0x0f);
    p->first = (gwWord)W(a, 0x11);
    p->lineSpacing = (gwWord)W(a, 0x13);
    p->leading = (gwWord)W(a, 0x15);
    p->top = (gwWord)W(a, 0x17);
    p->bottom = (gwWord)W(a, 0x19);
    SetBorder(p, W(a, 0x05));
    if (p->border) {
        p->borderWidth = (gwByte)B(a, 0x20);
        p->borderSpace = (gwByte)B(a, 0x21);
        QuadColor(&p->borderColor, Sub(a, 0x07, 4), B(a, 0x08) == 0x80,
                  GwMaskPercent((gwByte)B(a, 0x23)));
    }
    SetBackground(p, Sub(a, 0x1b, 4), B(a, 0x1c) == 0x80,
                  GwMaskPercent((gwByte)B(a, 0x24)));
    if (!d->page.defTab) d->page.defTab = (gwWord)W(a, 0x29);
    p->tabCount = (gwByte)B(a, 0x1f);
    if (p->tabCount > GW_MAX_TABS) p->tabCount = GW_MAX_TABS;
    for (i = 0; i < p->tabCount; i++) {
        t = Sub(a, 0x48 + i * 8, 8);
        p->tabs[i].pos = (gwWord)W(t, 0);
        p->tabs[i].type = B(t, 2) & 3;
        p->tabs[i].leader = (B(t, 2) >> 2) & 7;
        p->tabs[i].anchor = (char)B(t, 6);
    }
    return AddPara(d, p);
}

static gwWord Graphic2(Doc *d, unsigned block, unsigned tok)
{
    Mem a = Element2(&d->f, block, tok), v = Sub(a, 0x12, 32);
    DocGraphic g;
    int i;
    memset(&g, 0, sizeof g);
    if (a.n < 0x32) return GW_NONE;
    g.g.w = (gwWord)W(a, 7);
    g.g.h = (gwWord)W(a, 9);
    if (B(a, 0x0b) == 0) {              /* VTGT_GSTRING */
        if (W(a, 3) || !W(a, 5)) return GW_NONE;    /* nur VM-Block */
        g.g.kind = GWG_IMAGE;
        g.block = W(a, 5);
        for (i = 0; i < 4; i++) g.m[i] = WWF(v, i * 4);
        for (i = 0; i < 2; i++)         /* DWFixed: Bruch(2) ganz(4) */
            g.m[4 + i] = (double)(int)D(v, 18 + i * 6) + W(v, 16 + i * 6) / 65536.0;
        g.dx = SW(v, 28);
        g.dy = SW(v, 30);
    } else {                            /* VTGT_VARIABLE */
        static const signed char map[9] = { GWF_PAGE, GWF_PAGE, GWF_PAGES,
            GWF_PAGES, GWF_SECTION, -1, GWF_CREATED, GWF_MODIFIED, GWF_NOW };
        unsigned type = W(v, 2);
        if (W(v, 0)) return GW_NONE;    /* fremder Hersteller */
        g.g.kind = GWG_FIELD;
        g.g.format = (gwWord)W(v, 4);
        if (type < 9 && map[type] >= 0) g.g.field = (gwByte)map[type];
        else if (type == 9) {           /* festes Datum */
            unsigned dt = W(v, 6), tm = W(v, 8);
            g.g.kind = GWG_TEXT;
            if (g.g.format >= 15)
                sprintf(g.g.text, "%02u:%02u", tm >> 11 & 31, tm >> 5 & 63);
            else
                sprintf(g.g.text, "%02u.%02u.%u", dt & 31, dt >> 5 & 15, 1980 + (dt >> 9));
        } else return GW_NONE;
    }
    return AddGraphic(d, &g);
}

/* Ein Lauf; Element: Position (3 Bytes), Token (2 Bytes) */
typedef gwWord (*Conv)(Doc *, unsigned block, unsigned tok);
typedef struct { Doc *d; RunList *l; Conv conv; unsigned block;
                 unsigned tok[256]; gwWord num[256]; int cached; } RunCtx;
static int RunElem(void *ctx, Mem e)
{
    RunCtx *c = ctx;
    unsigned long pos = W(e, 0) | (unsigned long)B(e, 2) << 16;
    unsigned tok = W(e, 3);
    gwWord n = GW_NONE;
    int i;
    if (pos == 0xffffff) return 0;      /* TEXT_ADDRESS_PAST_END */
    if (tok != 0xffff) {
        for (i = 0; i < c->cached && c->tok[i] != tok; i++) ;
        if (i < c->cached) n = c->num[i];
        else {
            n = c->conv(c->d, c->block, tok);
            if (c->cached < 256) { c->tok[c->cached] = tok; c->num[c->cached++] = n; }
        }
    }
    RunAdd(c->l, pos, n);
    return 1;
}
/* Laeufe aus einem HugeArray (grosses Textobjekt) ... */
static void HugeRuns(Doc *d, RunList *l, unsigned h, Conv conv)
{
    RunCtx c;
    memset(&c, 0, sizeof c);
    c.d = d; c.l = l; c.conv = conv;
    c.block = W(VMBlock(&d->f, h), 0x1a);   /* TLRAH_elementVMBlock */
    HugeEach(&d->f, h, RunElem, &c);
}
/* ... oder aus einem Chunk (kleines Textobjekt) */
static void ChunkRuns(Doc *d, RunList *l, Mem a, Conv conv)
{
    RunCtx c;
    unsigned i;
    memset(&c, 0, sizeof c);
    c.d = d; c.l = l; c.conv = conv;
    c.block = W(a, 8);
    for (i = 0; i < ArrayCount(a); i++)
        if (!RunElem(&c, ArrayElem(a, i))) break;
}

/* vardata-Eintrag ATTR_VIS_TEXT_GRAPHIC_RUNS suchen. Er steht am Ende
 * des Objekts: Art 0x4804 mit gesetzten Bits "hat Daten" (1) und "wird
 * gespeichert" (2), Laenge 6, Wert. */
static unsigned GraphicRuns(Mem o)
{
    size_t i;
    for (i = 6; i + 6 <= o.n; i++)
        if ((W(o, i) & ~2u) == 0x4805 && W(o, i + 2) == 6) return W(o, i + 4);
    return 0;
}

static int TextElem(void *ctx, Mem e)
{
    DocPart *t = ctx;
    if (!B(e, 0)) return 0;
    t->text = Grow(t->text, &t->cap, t->len + 1, 1);
    t->text[t->len++] = (char)B(e, 0);
    return 1;
}

/* Textobjekt lesen; large = Haupttext mit HugeArrays */
static void Text2(Doc *d, DocPart *p, Mem block, unsigned chunk, int large)
{
    static const gwWord none = GW_NONE;
    Mem o = Chunk(block, chunk);
    unsigned vis = W(o, 4), gr = GraphicRuns(o);    /* Vis_offset */
    unsigned text = W(o, vis + 0x11), ch = W(o, vis + 0x13), pa = W(o, vis + 0x15);
    RunList l[3];
    gwWord def[3];
    memset(l, 0, sizeof l);
    if (!o.n) return;
    if (large) {
        DocPart t;
        memset(&t, 0, sizeof t);
        HugeRuns(d, &l[0], ch, Char2);
        HugeRuns(d, &l[1], pa, Para2);
        if (gr) HugeRuns(d, &l[2], gr, Graphic2);
        HugeEach(&d->f, text, TextElem, &t);
        def[0] = AddChar(d, NewChar()); def[1] = AddPara(d, NewPara()); def[2] = none;
        AddText(p, t.text ? t.text : "", t.len, l, def);
        free(t.text);
    } else {
        Mem t = Chunk(block, text);
        const void *z;
        ChunkRuns(d, &l[0], Chunk(block, ch), Char2);
        ChunkRuns(d, &l[1], Chunk(block, pa), Para2);
        if (gr) ChunkRuns(d, &l[2], Chunk(block, gr), Graphic2);
        z = t.n ? memchr(t.p, 0, t.n) : 0;
        if (z) t.n = (const unsigned char *)z - t.p;
        def[0] = AddChar(d, NewChar()); def[1] = AddPara(d, NewPara()); def[2] = none;
        AddText(p, (const char *)t.p, t.n, l, def);
    }
}

/* Kopf- und Fusszeile sind in GeoWrite eigene Rahmen, meist breiter als
 * der Text; in Word und ODT reichen sie so weit wie der Text. Darum
 * Einzuege und Tabstopps um den Unterschied (1/8 Punkt) versetzen. */
static gwWord Shift(unsigned v, long by) { long n = (long)v + by; return (gwWord)(n < 0 ? 0 : n); }
static void MoveParas(Doc *d, DocPart *p, long left, long right)
{
    /* Tabstopps jenseits des rechten Rands gelten in GeoWrite am Rand */
    long width = d->page.w * 8L - d->page.left - d->page.right;
    size_t i;
    int k;
    for (i = 0; i < p->runs; i++) {
        GwPara a = d->pa[p->run[i].pa];
        a.left = Shift(a.left, left); a.first = Shift(a.first, left);
        a.right = Shift(a.right, right);
        for (k = 0; k < a.tabCount; k++) {
            a.tabs[k].pos = Shift(a.tabs[k].pos, left);
            if (a.tabs[k].pos > width && width > 0) a.tabs[k].pos = (gwWord)width;
        }
        p->run[i].pa = AddPara(d, &a);
    }
}

/* Kopf- oder Fusszeile: ref = Chunk und Block eines GrObj-Waechters,
 * dessen Schuetzling (OVGI_ward) das Textobjekt ist. Seine Lage auf
 * der Seite ergibt den Abstand vom Papierrand. */
static void HdrFtr2(Doc *d, int part, Mem master, unsigned at, double *box)
{
    Mem b = VMBlock(&d->f, W(master, at + 2));
    Mem guard = Chunk(b, W(master, at));
    Mem t = Chunk(b, W(guard, W(guard, 4) + 0x11));     /* Transformation */
    double y, h, text = 0;
    size_t i;
    const DocPart *p = &d->part[part];
    if (guard.n < W(guard, 4) + 0x1du) return;
    Text2(d, &d->part[part], b, W(guard, W(guard, 4) + 0x19), 0);
    if (t.n < 44) return;
    h = WWF(t, 0x10);
    box[0] = (double)(int)D(t, 2) - WWF(t, 0x0c) / 2;   /* links, rechts */
    box[1] = box[0] + WWF(t, 0x0c);
    y = (double)(int)D(t, 8) - h / 2;           /* obere Kante */
    if (part == GW_HEADER) { if (y > 5 && y < d->page.h / 3.0) d->page.headPos = (gwWord)(y * 8); }
    else {
        /* Word haengt die Fusszeile unten auf: Texthoehe abziehen */
        for (i = 0; i < p->runs; i++) {
            size_t k;
            double pt = d->ch[p->run[i].ch].halfPoints * 0.6;
            if (!i) text = pt;
            for (k = 0; k < p->run[i].len; k++) if (p->text[p->run[i].pos + k] == '\r') text += pt;
        }
        y = d->page.h - y - text;
        if (y > 5 && y < d->page.h / 3.0) d->page.footPos = (gwWord)(y * 8);
    }
}

#include "gwshape.c"

static int Read2(Doc *d)
{
    const VMFile *f = &d->f;
    Mem map = VMBlock(f, f->map), tab, art, sec, m, b;
    unsigned h = W(map, 2), n;
    GwPage *g = &d->page;
    double box[2][2] = {{0, 0}, {0, 0}};
    /* MapBlockHeader hinter dem LMem-Kopf(16): Bloecke der Formate,
     * grobj 0x22, Seitengroesse 0x28/0x2a, Ausrichtung 0x2c */
    if (map.n < 0x64) return DOC_EBAD;
    g->w = (gwWord)W(map, 0x28);
    g->h = (gwWord)W(map, 0x2a);
    /* Section- und Article-Tabelle sind die ersten beiden Chunks */
    tab = Chunk(map, h);
    sec = ArrayElem(tab, 0);
    art = ArrayElem(Chunk(map, h + 2), 0);
    if (sec.n < 0x3c || art.n < 5) return DOC_EBAD;
    b = VMBlock(f, W(art, 3));
    if (!b.n) return DOC_EBAD;
    /* Raender, Kopf- und Fusszeile gibt es je Abschnitt; Word und ODT
     * bekommen die des Abschnitts mit dem meisten Text. Ist davor nur
     * ein Deckblatt, bleibt dieses ohne Kopf- und Fusszeile. */
    n = MainSection(b);
    if (n) { g->titlePage = n == 1; sec = ArrayElem(tab, n); }
    if (sec.n < 0x3c) return DOC_EBAD;
    /* SectionArrayElement: refCount(3) flags start masters cols rule
     * colSpace left top right bottom masterPages[4] */
    g->cols = (gwWord)W(sec, 9);
    g->rule = W(sec, 11) != 0;
    g->colSpace = (gwWord)W(sec, 13);
    g->left = (gwWord)W(sec, 15);
    g->top = (gwWord)W(sec, 17);
    g->right = (gwWord)W(sec, 19);
    g->bottom = (gwWord)W(sec, 21);
    /* Haupttext: das Textobjekt ist der zweite Chunk im Article-Block */
    Text2(d, &d->part[GW_BODY], b, W(b, 2) + 2, 1);
    m = VMBlock(f, W(sec, 23));         /* MasterPageBlockHeader */
    if (m.n > 0x24) {
        HdrFtr2(d, GW_HEADER, m, 0x1a, box[0]);
        HdrFtr2(d, GW_FOOTER, m, 0x1e, box[1]);
    }
    /* freie Objekte: erst die der Master Page, dann die des Textes */
    ReadShapes(d, GW_HEADER, W(sec, 23));
    ReadShapes(d, GW_BODY, W(map, 0x22));
    Layout(d, b);
    for (n = 0; n < 2; n++) if (box[n][1] > box[n][0])
        MoveParas(d, &d->part[n ? GW_FOOTER : GW_HEADER], (long)(box[n][0] * 8) - g->left,
                  (long)((g->w - box[n][1]) * 8) - g->right);
    return DOC_OK;
}

/* ================= GeoWrite 1.x ================= */

/* In gespeicherten Objekten steht statt eines Handles eine
 * Relokation: Nummer des VM-Blocks in den unteren zwoelf Bits */
static unsigned Reloc(unsigned w) { return w ? (w & 0x0fff) * 12 + 0x20 : 0; }

/* OVisTextColorMapModes: 0x80 = RGB, 0x60 = Raster 25/50/75/100 % */
static gwWord Char1(Doc *d, Mem arr, unsigned tok)
{
    static const unsigned char gray[4] = { 25, 50, 75, 100 };
    Mem a = Sub(arr, tok, 18);          /* Token = Lage im Array */
    GwChar *c = NewChar();
    if (a.n < 18) return AddChar(d, c);
    SetFont(c, W(a, 4));
    c->halfPoints = (gwWord)(W(a, 7) * 2 + (B(a, 6) + 64) / 128);
    c->flags = B(a, 9) & 0x7f;
    QuadColor(&c->color, Sub(a, 10, 4), B(a, 11) & 0x80, gray[B(a, 11) >> 5 & 3]);
    c->spacing = (int)(SW(a, 14) * c->halfPoints * 10 / 256);
    return AddChar(d, c);
}

static gwWord Para1(Doc *d, Mem arr, unsigned tok)
{
    static const unsigned char gray[4] = { 13, 25, 50, 100 };
    static const gwWord defTab[4] = { 0, 288, 576, 227 };
    GwPara *p = NewPara();
    size_t o = 6;
    unsigned i, n = W(arr, 0), f;
    Mem a;
    /* Elemente sind verschieden lang (Tabstopps), Token steht darin */
    for (i = 0; i < n; i++) {
        a = Sub(arr, o, arr.n);
        if (a.n < 36 || W(a, 4) == tok) break;
        o += 36 + 4 * B(a, 31);
    }
    if (i == n || a.n < 36) return AddPara(d, p);
    f = B(a, 12);
    p->just = (gwByte)(f >> 6);
    if (!d->page.defTab) d->page.defTab = defTab[f >> 4 & 3];
    p->left = (gwWord)(W(a, 13) * 8);
    p->right = (gwWord)(W(a, 15) * 8);
    p->first = (gwWord)(W(a, 17) * 8);
    p->lineSpacing = (gwWord)W(a, 19);
    p->leading = (gwWord)(W(a, 21) * 8);
    p->top = (gwWord)(W(a, 23) >> 5);           /* BBFixed -> 1/8 Punkt */
    p->bottom = (gwWord)(W(a, 25) >> 5);
    f = W(a, 6);                        /* OVisTextBorderFlags */
    SetBorder(p, f);
    if (p->border) {
        p->borderWidth = (gwByte)(((f >> 7 & 7) + 1) * 8);
        p->borderSpace = (gwByte)((f >> 4 & 7) * 8);
        QuadColor(&p->borderColor, Sub(a, 8, 4), B(a, 9) & 0x80, 100);
    }
    if (!(B(a, 28) & 0x10))
        SetBackground(p, Sub(a, 27, 4), B(a, 28) & 0x80, gray[B(a, 28) >> 5 & 3]);
    p->tabCount = (gwByte)B(a, 31);
    if (p->tabCount > GW_MAX_TABS) p->tabCount = GW_MAX_TABS;
    for (i = 0; i < p->tabCount; i++) {
        Mem t = Sub(a, 36 + i * 4, 4);
        p->tabs[i].pos = (gwWord)(W(t, 0) * 8);
        p->tabs[i].type = B(t, 2) & 3;
        p->tabs[i].leader = B(t, 2) >> 2 & 3;
        p->tabs[i].anchor = (char)B(t, 3);
    }
    return AddPara(d, p);
}

static gwWord Graphic1(Doc *d, Mem arr, unsigned tok)
{
    /* Element(4) size(4) TransMatrix(28) reserved(4) type flags data */
    Mem a = Sub(arr, tok, 58);
    DocGraphic g;
    int i;
    memset(&g, 0, sizeof g);
    if (a.n < 50) return GW_NONE;
    if (B(a, 40) == 3) {                /* METHOD: Seitenzahl */
        g.g.kind = GWG_FIELD;
        g.g.field = GWF_PAGE;
    } else if (B(a, 40) == 2) {         /* GString in VM-Bloecken */
        g.g.kind = GWG_IMAGE;
        g.g.w = (gwWord)W(a, 4);
        g.g.h = (gwWord)W(a, 6);
        g.old = 1;
        g.block = W(a, 44);
        for (i = 0; i < 4; i++) g.m[i] = WWF(a, 8 + i * 4);
        for (i = 0; i < 2; i++)
            g.m[4 + i] = (double)(int)D(a, 26 + i * 6) + W(a, 24 + i * 6) / 65536.0;
    } else return GW_NONE;
    return AddGraphic(d, &g);
}

/* RunArray: Elementtabelle als Chunk(2) und Block(2, Relokation, 0 =
 * selber Block), Namen(4), last(2), dann je Position(2) Token(2) bis
 * Position 0x8000 */
typedef gwWord (*Conv1)(Doc *, Mem arr, unsigned tok);
static void Runs1(Doc *d, RunList *l, Mem block, unsigned chunk, Conv1 conv)
{
    Mem r = Chunk(block, chunk), arr;
    unsigned h = W(r, 2), i;
    if (r.n < 14) return;
    arr = Chunk(h ? VMBlock(&d->f, Reloc(h)) : block, W(r, 0));
    for (i = 10; i + 4 <= r.n && W(r, i) != 0x8000; i += 4)
        RunAdd(l, W(r, i), conv(d, arr, W(r, i + 2)));
}

static void Text1(Doc *d, DocPart *p, Mem block, unsigned chunk)
{
    Mem o = Chunk(block, chunk), t;
    unsigned v = W(o, 4) + 0x11, flags = B(o, v + 11);
    RunList l[3];
    gwWord def[3];
    const void *z;
    memset(l, 0, sizeof l);
    if (o.n < v + 12) return;
    /* OldVisTextInstance: text styleRuns rulerRuns typeRuns gstringRuns
     * state(1) typeFlags(1) */
    def[0] = AddChar(d, NewChar());
    def[1] = AddPara(d, NewPara());
    def[2] = GW_NONE;
    if (flags & 0x80) Runs1(d, &l[0], block, W(o, v + 2), Char1);
    else if (!(flags & 0x10)) def[0] = Char1(d, Chunk(block, W(o, v + 2)), 0);
    if (flags & 0x40) Runs1(d, &l[1], block, W(o, v + 4), Para1);
    if (W(o, v + 8)) Runs1(d, &l[2], block, W(o, v + 8), Graphic1);
    t = Chunk(block, W(o, v));
    z = t.n ? memchr(t.p, 0, t.n) : 0;
    if (z) t.n = (const unsigned char *)z - t.p;
    AddText(p, (const char *)t.p, t.n, l, def);
}

static int Read1(Doc *d)
{
    const VMFile *f = &d->f;
    Mem map = VMBlock(f, f->map), pages, dat, blk, o;
    unsigned i, n, ch, flags, guard;
    GwPage *g = &d->page;
    /* Chunks mit festen Nummern (convertGeoWrite.def) */
    pages = Chunk(map, 22 + 4);
    dat = Chunk(map, 22 + 8);
    if (!pages.n || dat.n < 32) return DOC_EBAD;
    flags = W(dat, 18);
    if (flags & 0x4000) {               /* USES_EXTENDED_SIZE */
        g->w = (gwWord)W(dat, 31);
        g->h = (gwWord)W(dat, 33);
    } else {                            /* alt: in 1/8 Zoll */
        g->w = (gwWord)(B(dat, 0) * 9);
        g->h = (gwWord)(B(dat, 1) * 9);
    }
    if (B(dat, 2)) { gwWord x = g->w; g->w = g->h; g->h = x; }
    g->cols = (gwWord)B(dat, 3);
    g->colSpace = (gwWord)(B(dat, 4) * 8);
    g->rule = B(dat, 5) != 0;
    g->left = (gwWord)(W(dat, 10) * 8);
    g->top = (gwWord)(W(dat, 12) * 8);
    g->right = (gwWord)(W(dat, 14) * 8);
    g->bottom = (gwWord)(W(dat, 16) * 8);
    n = W(pages, 0);
    guard = 0;
    for (i = 0; i < n; i++) {
        blk = VMBlock(f, W(pages, 4 + i * W(pages, 2)));
        o = Chunk(blk, 0x22);           /* Seite: Vis-Objekt mit Kindern */
        if (!o.n) return DOC_EBAD;
        ch = W(o, W(o, 4) + 0x11);      /* erstes Kind: Kopfzeile */
        if (!i) Text1(d, &d->part[GW_HEADER], blk, ch);
        o = Chunk(blk, ch);
        ch = W(o, W(o, 4) + 0x0d);      /* VI_link: Fusszeile */
        if (!i) Text1(d, &d->part[GW_FOOTER], blk, ch);
        /* dann die Spalten; unterstes Bit = Zeiger zum Elternobjekt */
        while (guard++ < 20000) {
            unsigned h;
            o = Chunk(blk, ch);
            if (!o.n) break;
            ch = W(o, W(o, 4) + 0x0d);
            h = W(o, W(o, 4) + 0x0f);
            if (!ch || (ch & 1)) break;
            blk = VMBlock(f, Reloc(h));
            Text1(d, &d->part[GW_BODY], blk, ch);
        }
    }
    return DOC_OK;
}

/* ================= Datei oeffnen ================= */

int DocOpen(Doc *d, const char *path)
{
    FILE *fp = OpenUtf8(path, "rb");
    VMFile *f = &d->f;
    Mem all;
    long n;
    int rc, i;
    size_t vh, tok;
    memset(d, 0, sizeof *d);
    d->parts = 3;
    if (!fp) return DOC_ENOFILE;
    fseek(fp, 0, SEEK_END);
    n = ftell(fp);
    rewind(fp);
    if (n < 300 || n > 200000000L) { fclose(fp); return DOC_ENOGEOS; }
    f->d = malloc((size_t)n);
    if (!f->d) { fclose(fp); return DOC_ENOFILE; }
    f->size = fread(f->d, 1, (size_t)n, fp);
    fclose(fp);
    all.p = f->d; all.n = f->size;
    if (!memcmp(f->d, "\xC7\x45\xC1\x53", 4)) { vh = 256; tok = 0x38; }
    else if (!memcmp(f->d, "\xC7\x45\xCF\x53", 4)) { f->old = 1; vh = 200; tok = 0x14; }
    else return DOC_ENOGEOS;
    /* Dokument-Token von GeoWrite, bei Dokumenten wie bei Vorlagen */
    if (memcmp(f->d + tok, "WDAT", 4)) return DOC_ENOTGW;
    memcpy(d->name, f->d + (f->old ? 0x20 : 4), 36);
    if (W(all, vh) != 0xadeb) return DOC_ENOTGW;
    f->base = f->old ? 0 : 256;
    f->hdrSize = W(all, vh + 2);
    f->hdr = D(all, vh + 4) + f->base;
    if (f->hdr + f->hdrSize > f->size || W(all, f->hdr) != 0xfb) return DOC_EBAD;
    f->map = W(all, f->hdr + 0x14);
    rc = f->old ? Read1(d) : Read2(d);
    if (rc) return rc;
    if (d->page.w < 36 || d->page.h < 36) { d->page.w = 595; d->page.h = 842; }
    d->page.landscape = d->page.w > d->page.h;
    d->page.hasHeader = !IsEmpty(&d->part[GW_HEADER]);
    d->page.hasFooter = !IsEmpty(&d->part[GW_FOOTER]);
    /* Objekte der Master Page haengen an der Kopfzeile. Ist sie sonst
     * leer, bekommt sie einen winzigen Absatz (Zeichen ohne Breite). */
    if (d->shape[0].n && !d->page.hasHeader) {
        RunList l[3];
        gwWord def[3];
        GwChar *c;
        memset(l, 0, sizeof l);
        c = NewChar();
        c->halfPoints = 2;
        def[0] = AddChar(d, c); def[1] = AddPara(d, NewPara()); def[2] = GW_NONE;
        free(d->part[GW_HEADER].text); free(d->part[GW_HEADER].run);
        memset(&d->part[GW_HEADER], 0, sizeof(DocPart));
        AddText(&d->part[GW_HEADER], "\x19", 1, l, def);
        d->page.hasHeader = 1;
    }
    for (i = 0; i < d->parts; i++)
        if (d->part[i].len > 100000000UL) return DOC_EBAD;
    return DOC_OK;
}

void DocClose(Doc *d)
{
    int i;
    size_t k;
    for (i = 0; i < 2; i++) {
        for (k = 0; k < d->shape[i].n; k++) free(d->shape[i].s[k].step);
        free(d->shape[i].s);
    }
    for (i = 0; i < DOC_PARTS; i++) { free(d->part[i].text); free(d->part[i].run); }
    free(d->ch); free(d->pa); free(d->gr); free(d->f.d);
    memset(d, 0, sizeof *d);
}
