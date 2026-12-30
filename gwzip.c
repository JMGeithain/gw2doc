/* gwzip.c - ZIP schreiben und die GwHost...-Funktionen fuer den
 * Export-Kern (Vertrag in gwexp.h). Lizenz: Apache 2.0.
 *
 * Jeder Eintrag wird erst im Speicher gesammelt, dann gepackt. So
 * stehen Laengen und Pruefsumme gleich im Kopf des Eintrags.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>
#include "gwfile.h"
#include "gwzip.h"

static Doc *doc;
static FILE *out;
static struct {
    char name[64];
    unsigned long crc, packedSize, size, filePos;
    int method;
} entry[256];
static int entries, storeOnly, writeFailed;
static unsigned char *data;
static size_t dataLen, dataCap;
static unsigned dosTime, dosDate;
/* Leseposition im Text */
static int readPart;
static size_t readRun;

/* Zahl mit bytes Bytes, niederstes zuerst, direkt in die Datei */
static void PutLittleEndian(unsigned long value, int bytes)
{
    while (bytes--) {
        if (putc((int)(value & 255), out) == EOF) writeFailed = 1;
        value >>= 8;
    }
}

/* Kopf eines Eintrags: vor den Daten oder im Verzeichnis am Ende */
static void PutEntryHeader(int entryNo, int central)
{
    PutLittleEndian(central ? 0x02014b50UL : 0x04034b50UL, 4);
    if (central) PutLittleEndian(20, 2);
    PutLittleEndian(20, 2);
    PutLittleEndian(0, 2);
    PutLittleEndian((unsigned)entry[entryNo].method, 2);
    PutLittleEndian(dosTime, 2);
    PutLittleEndian(dosDate, 2);
    PutLittleEndian(entry[entryNo].crc, 4);
    PutLittleEndian(entry[entryNo].packedSize, 4);
    PutLittleEndian(entry[entryNo].size, 4);
    PutLittleEndian((unsigned long)strlen(entry[entryNo].name), 2);
    PutLittleEndian(0, 2);
    if (central) {
        PutLittleEndian(0, 2);
        PutLittleEndian(0, 2);
        PutLittleEndian(0, 2);
        PutLittleEndian(0, 4);
        PutLittleEndian(entry[entryNo].filePos, 4);
    }
    fputs(entry[entryNo].name, out);
}

/* Die folgenden Funktionen erfuellen den Vertrag aus gwexp.h.
 * Eintrag beginnen: Name merken, Sammelpuffer leeren */
int GwHostOpen(const char *name, int uncompressed)
{
    if (entries >= 256) return 0;
    strcpy(entry[entries].name, name);
    storeOnly = uncompressed;
    dataLen = 0;
    return 1;
}

/* Daten des Eintrags sammeln */
int GwHostWrite(const char *bytes, unsigned count)
{
    data = GrowArray(data, &dataCap, dataLen + count, 1);
    memcpy(data + dataLen, bytes, count);
    dataLen += count;
    return 1;
}

/* Eintrag packen und schreiben */
int GwHostClose(void)
{
    unsigned char *packed = 0;
    uLong packedSize = (uLong)dataLen;
    entry[entries].size = packedSize;
    entry[entries].crc = crc32(0, data, (uInt)dataLen);
    entry[entries].method = 0;
    if (!storeOnly && dataLen) {
        z_stream stream;
        memset(&stream, 0, sizeof stream);
        if (deflateInit2(&stream, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK)
            return 0;
        packedSize = deflateBound(&stream, (uLong)dataLen);
        packed = malloc(packedSize);
        if (!packed) {
            deflateEnd(&stream);
            return 0;
        }
        stream.next_in = data;
        stream.avail_in = (uInt)dataLen;
        stream.next_out = packed;
        stream.avail_out = (uInt)packedSize;
        deflate(&stream, Z_FINISH);
        packedSize = stream.total_out;
        deflateEnd(&stream);
        entry[entries].method = 8;
    }
    entry[entries].packedSize = packedSize;
    entry[entries].filePos = (unsigned long)ftell(out);
    PutEntryHeader(entries, 0);
    if (fwrite(packed ? packed : data, 1, packedSize, out) != packedSize) writeFailed = 1;
    free(packed);
    entries++;
    return !writeFailed;
}

/* Speicher, mit Nullen gefuellt */
void *GwHostAlloc(unsigned size) { return calloc(1, size); }

/* ... und wieder freigeben */
void GwHostFree(void *memory) { free(memory); }

/* an den Anfang eines Teils */
void GwHostRewind(int newPart)
{
    readPart = newPart;
    readRun = 0;
}

/* naechstes Textstueck mit einheitlichem Format */
int GwHostNext(GwRun *run)
{
    const DocPart *docPart = &doc->parts[readPart];
    const DocRun *source;
    if (readRun >= docPart->runCount) return 0;
    source = &docPart->runs[readRun++];
    run->text = docPart->text + source->start;
    run->length = (unsigned)source->length;
    run->charToken = source->charToken;
    run->paraToken = source->paraToken;
    run->graphicToken = source->graphicToken;
    return 1;
}

/* Lage des zuletzt gelieferten Stuecks im Text */
unsigned long GwHostPos(void)
{
    return readRun ? (unsigned long)doc->parts[readPart].runs[readRun - 1].start : 0;
}

/* freies Objekt index der Master Page oder des Haupttextes */
const GwShape *GwHostShape(int whichPart, unsigned index)
{
    const ShapeList *list = &doc->shapes[whichPart == GW_BODY];
    return (whichPart == GW_BODY || whichPart == GW_HEADER) && index < list->count
               ? &list->shapes[index]
               : 0;
}

/* Leseposition merken, damit ein Textrahmen dazwischen kann */
void *GwHostPush(void)
{
    size_t *saved = malloc(2 * sizeof *saved);
    if (!saved) {
        fputs("Zu wenig Speicher.\n", stderr);
        exit(3);
    }
    saved[0] = (size_t)readPart;
    saved[1] = readRun;
    return saved;
}

/* gemerkte Leseposition wiederherstellen */
void GwHostPop(void *savedPos)
{
    size_t *saved = savedPos;
    readPart = (int)saved[0];
    readRun = saved[1];
    free(saved);
}

/* Zeichenformat zur Nummer token */
void GwHostChar(gwWord token, GwChar *format)
{
    memset(format, 0, sizeof *format);
    if (token < doc->charCount)
        *format = doc->charFormats[token];
    else {
        strcpy(format->font, "Times New Roman");
        format->halfPoints = 24;
    }
}

/* Absatzformat zur Nummer token */
void GwHostPara(gwWord token, GwPara *format)
{
    memset(format, 0, sizeof *format);
    if (token < doc->paraCount)
        *format = doc->paraFormats[token];
    else
        format->lineSpacing = 256;
}

/* Art und Groesse einer Grafik */
void GwHostGraphic(gwWord token, GwGraphic *graphic)
{
    memset(graphic, 0, sizeof *graphic);
    if (token < doc->graphicCount) *graphic = doc->graphics[token].info;
}

/* Grafik als PNG in den offenen Eintrag schreiben */
int GwHostImage(gwWord token)
{
    size_t size;
    unsigned char *png;
    if (token >= doc->graphicCount ||
        !(png = ImagePng(doc, &doc->graphics[token], &size)))
        return 0;
    data = GrowArray(data, &dataCap, dataLen + size, 1);
    memcpy(data + dataLen, png, size);
    dataLen += size;
    free(png);
    return 1;
}

/* Dokument unter path als DOCX oder ODT speichern */
int DocExport(Doc *document, const char *path, int asOdt)
{
    time_t now = time(0);
    struct tm *local = localtime(&now);
    unsigned long directoryPos;
    int result, entryNo;
    doc = document;
    entries = writeFailed = 0;
    dosTime = (unsigned)(local->tm_hour << 11 | local->tm_min << 5 | local->tm_sec / 2);
    dosDate = (unsigned)((local->tm_year - 80) << 9 | (local->tm_mon + 1) << 5 |
                         local->tm_mday);
    out = OpenUtf8(path, "wb");
    if (!out) return GW_EWRITE;
    result = asOdt ? GwExportOdt(&document->page) : GwExportDocx(&document->page);
    directoryPos = (unsigned long)ftell(out);
    for (entryNo = 0; entryNo < entries; entryNo++) PutEntryHeader(entryNo, 1);
    {
        unsigned long endPos = (unsigned long)ftell(out);
        PutLittleEndian(0x06054b50UL, 4);
        PutLittleEndian(0, 4);
        PutLittleEndian((unsigned)entries, 2);
        PutLittleEndian((unsigned)entries, 2);
        PutLittleEndian(endPos - directoryPos, 4);
        PutLittleEndian(directoryPos, 4);
        PutLittleEndian(0, 2);
    }
    if (fclose(out)) writeFailed = 1;
    return result ? result : writeFailed ? GW_EWRITE : GW_OK;
}
