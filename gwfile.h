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
    unsigned char *data; /* ganze Datei */
    size_t size;
    int isOld;                             /* 1 = GeoWorks 1.x */
    size_t header, headerSize, baseOffset; /* VM-Kopf, seine Groesse, Dateiversatz */
    unsigned mapBlock;                     /* Handle des Map-Blocks */
} VMFile;

/* Ein Block, ein Chunk oder ein Stueck davon; alle Zugriffe laufen
 * ueber GetByte, GetWord usw. und liefern hinter dem Ende 0. Beschaedigte Dateien
 * koennen dadurch nicht zum Absturz fuehren. */
typedef struct {
    const unsigned char *data;
    size_t size;
} Mem;

unsigned GetByte(Mem mem, size_t offset);
unsigned GetWord(Mem mem, size_t offset);
unsigned long GetDword(Mem mem, size_t offset);
long GetSigned(Mem mem, size_t offset);  /* mit Vorzeichen */
double GetFixed(Mem mem, size_t offset); /* WWFixed */
Mem SubMem(Mem mem, size_t offset, size_t size);
Mem GetVMBlock(const VMFile *file, unsigned handle);
Mem GetChunk(Mem block, unsigned handle);

/* HugeArray (nur 2.x): fn je Element, Abbruch bei Rueckgabe 0 */
typedef int (*HugeFn)(void *ctx, Mem elem);
int ForEachHugeElement(const VMFile *file, unsigned handle, HugeFn callback,
                       void *context);

typedef struct {
    GwGraphic info;
    int isOld;               /* GString im Format von 1.x */
    unsigned block;          /* VM-Block mit dem GString */
    double matrix[6];        /* Transformation */
    double offsetX, offsetY; /* Versatz */
    int isHugeBitmap;        /* block ist eine einzelne HugeBitmap */
    int transparent;         /* unbemalte Stellen durchsichtig lassen */
} DocGraphic;

/* Textstueck mit einheitlichem Format */
typedef struct {
    size_t start, length;
    gwWord charToken, paraToken, graphicToken;
} DocRun;
typedef struct {
    char *text;
    size_t length, textCap;
    DocRun *runs;
    size_t runCount, runCap;
} DocPart;

typedef struct {
    GwShape *shapes;
    size_t count, capacity;
} ShapeList;

/* Teile: Kopfzeile, Fusszeile, Haupttext, dann die Textrahmen */
#define DOC_PARTS 500

typedef struct {
    VMFile file;
    char name[40]; /* GEOS-Dateiname, UTF-8 nicht noetig */
    GwPage page;
    DocPart parts[DOC_PARTS];
    int partCount;       /* belegte, mindestens 3 */
    ShapeList shapes[2]; /* Master Page, Haupttext */
    GwChar *charFormats;
    size_t charCount, charCap;
    GwPara *paraFormats;
    size_t paraCount, paraCap;
    DocGraphic *graphics;
    size_t graphicCount, graphicCap;
    int objectsMissing; /* ein freies Objekt fehlt im Ergebnis */
} Doc;

/* Rueckgabewerte von DocOpen */
#define DOC_OK      0
#define DOC_ENOFILE 1 /* nicht lesbar */
#define DOC_ENOGEOS 2 /* keine GEOS-Datei */
#define DOC_ENOTGW  3 /* anderes GEOS-Dokument */
#define DOC_EBAD    4 /* beschaedigt */
int DocOpen(Doc *doc, const char *path);
void DocClose(Doc *doc);

/* Bild als PNG; Rueckgabe malloc-Speicher oder 0 */
unsigned char *ImagePng(Doc *doc, const DocGraphic *graphic, size_t *size);
void GeosColor(GwColor *color, unsigned index);

void *GrowArray(void *array, size_t *capacity, size_t needed, size_t itemSize);
#ifdef _WIN32
#include <stdio.h>
FILE *OpenUtf8(const char *path, const char *mode);
#else
#define OpenUtf8 fopen
#endif
#endif
