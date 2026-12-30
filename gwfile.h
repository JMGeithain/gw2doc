/* gwfile.h - GeoWrite-Dokument im Speicher des PC-Programms gw2doc.
 * Lizenz: Apache 2.0.
 */
#ifndef GWFILE_H
#define GWFILE_H
#include <stddef.h>
#include "gwexp.h"
#include "gwshape.h"

/* Eine VM-Datei von PC/GEOS: Kopf plus nummerierte Bloecke. Die
 * Nummer (Handle) eines Blocks ist seine Lage in der Tabelle des
 * VM-Kopfs. */
typedef struct {
    unsigned char *d;           /* ganze Datei */
    size_t size;
    int old;                    /* 1 = GeoWorks 1.x */
    size_t hdr, hdrSize, base;  /* VM-Kopf, seine Groesse, Dateiversatz */
    unsigned map;               /* Handle des Map-Blocks */
} VMFile;

/* Ein Block, ein Chunk oder ein Stueck davon; alle Zugriffe laufen
 * ueber B/W/D und liefern hinter dem Ende 0. Beschaedigte Dateien
 * koennen dadurch nicht zum Absturz fuehren. */
typedef struct { const unsigned char *p; size_t n; } Mem;

unsigned  B(Mem m, size_t o);
unsigned  W(Mem m, size_t o);
unsigned long D(Mem m, size_t o);
long      SW(Mem m, size_t o);          /* mit Vorzeichen */
double    WWF(Mem m, size_t o);         /* WWFixed */
Mem       Sub(Mem m, size_t o, size_t n);
Mem       VMBlock(const VMFile *f, unsigned h);
Mem       Chunk(Mem block, unsigned ch);

/* HugeArray (nur 2.x): fn je Element, Abbruch bei Rueckgabe 0 */
typedef int (*HugeFn)(void *ctx, Mem elem);
int HugeEach(const VMFile *f, unsigned h, HugeFn fn, void *ctx);

typedef struct {
    GwGraphic g;
    int old;                    /* GString im Format von 1.x */
    unsigned block;             /* VM-Block mit dem GString */
    double m[6];                /* Transformation */
    double dx, dy;              /* Versatz */
    int huge;                   /* block ist eine einzelne HugeBitmap */
    int alpha;                  /* unbemalte Stellen durchsichtig lassen */
} DocGraphic;

/* Textstueck mit einheitlichem Format */
typedef struct { size_t pos, len; gwWord ch, pa, gr; } DocRun;
typedef struct {
    char *text; size_t len, cap;
    DocRun *run; size_t runs, runCap;
} DocPart;

typedef struct { GwShape *s; size_t n, cap; } ShapeList;

/* Teile: Kopfzeile, Fusszeile, Haupttext, dann die Textrahmen */
#define DOC_PARTS 500

typedef struct {
    VMFile f;
    char name[40];              /* GEOS-Dateiname, UTF-8 nicht noetig */
    GwPage page;
    DocPart part[DOC_PARTS];
    int parts;                  /* belegte, mindestens 3 */
    ShapeList shape[2];         /* Master Page, Haupttext */
    GwChar *ch; size_t chs, chCap;
    GwPara *pa; size_t pas, paCap;
    DocGraphic *gr; size_t grs, grCap;
    int floating;               /* ein freies Objekt fehlt im Ergebnis */
} Doc;

/* Rueckgabewerte von DocOpen */
#define DOC_OK      0
#define DOC_ENOFILE 1           /* nicht lesbar */
#define DOC_ENOGEOS 2           /* keine GEOS-Datei */
#define DOC_ENOTGW  3           /* anderes GEOS-Dokument */
#define DOC_EBAD    4           /* beschaedigt */
int  DocOpen(Doc *doc, const char *path);
void DocClose(Doc *doc);

/* Bild als PNG; Rueckgabe malloc-Speicher oder 0 */
unsigned char *ImagePng(Doc *doc, const DocGraphic *g, size_t *size);
void GeosColor(GwColor *c, unsigned index);

void *Grow(void *p, size_t *cap, size_t need, size_t item);
#ifdef _WIN32
#include <stdio.h>
FILE *OpenUtf8(const char *path, const char *mode);
#else
#define OpenUtf8 fopen
#endif
#endif
