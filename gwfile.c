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
#include <sys/stat.h>
#include <time.h>
#include "gwfile.h"
#include "gwutil.c"
#include "geosoffs.h"
#include "fontname.h" /* erzeugt aus CInclude/fontID.h */

/* ---- Speicherzugriff ---- */

/* ein Byte */
unsigned GetByte(Mem mem, size_t offset)
{
    return offset < mem.size ? mem.data[offset] : 0;
}

/* Wort, niederes Byte zuerst */
unsigned GetWord(Mem mem, size_t offset)
{
    return GetByte(mem, offset) | GetByte(mem, offset + 1) << 8;
}

/* Doppelwort */
unsigned long GetDword(Mem mem, size_t offset)
{
    return GetWord(mem, offset) | (unsigned long)GetWord(mem, offset + 2) << 16;
}

/* Wort mit Vorzeichen */
long GetSigned(Mem mem, size_t offset)
{
    unsigned value = GetWord(mem, offset);
    return value & 0x8000 ? (long)value - 0x10000L : (long)value;
}

/* WWFixed: Bruchteil (Wort), dann ganze Zahl mit Vorzeichen */
double GetFixed(Mem mem, size_t offset)
{
    return GetSigned(mem, offset + 2) + GetWord(mem, offset) / 65536.0;
}

/* Ausschnitt ab offset; er endet spaetestens mit mem selbst */
Mem SubMem(Mem mem, size_t offset, size_t size)
{
    Mem result;
    if (offset > mem.size) offset = mem.size;
    result.data = mem.data + offset;
    result.size = size < mem.size - offset ? size : mem.size - offset;
    return result;
}

/* Array vergroessern, bis needed Elemente hineinpassen. Bei
 * Speichermangel endet das Programm. */
void *GrowArray(void *array, size_t *capacity, size_t needed, size_t itemSize)
{
    if (needed <= *capacity) return array;
    while (*capacity < needed) *capacity = *capacity ? *capacity * 2 : 64;
    array = realloc(array, *capacity * itemSize);
    if (!array) {
        fputs("Zu wenig Speicher.\n", stderr);
        exit(3);
    }
    return array;
}

/* ---- VM-Datei ---- */

/* VMBlockHandle, 12 Bytes: memHandle(2) sig(1) flags(1) uid(2)
 * fileSize(2) filePos(4). Unterstes Bit von sig = Block in Benutzung. */
Mem GetVMBlock(const VMFile *file, unsigned handle)
{
    Mem wholeFile, entry, result;
    unsigned long filePos;
    wholeFile.data = file->data;
    wholeFile.size = file->size;
    result.data = file->data;
    result.size = 0;
    if (handle < 0x20 || (handle - 0x20) % 12 || handle + 12 > file->headerSize)
        return result;
    entry = SubMem(wholeFile, file->header + handle, VMBH_SIZE);
    if (!(GetByte(entry, VMBH_signature) & 1)) return result;
    if (GetByte(entry, VMBH_flags) & VMBF_COMPRESSED) return result;
    filePos = GetDword(entry, VMBH_filePos) + file->baseOffset;
    return SubMem(wholeFile, filePos, GetWord(entry, VMBH_fileSize));
}

/* Chunk handle eines LMem-Blocks. Das Wort vor dem Chunk ist seine Groesse
 * einschliesslich dieses Wortes. */
Mem GetChunk(Mem block, unsigned handle)
{
    unsigned start, size;
    Mem empty;
    empty.data = block.data;
    empty.size = 0;
    if (handle < GetWord(block, LMBH_offset) ||
        handle >= GetWord(block, LMBH_offset) + 2 * GetWord(block, LMBH_nHandles))
        return empty;
    start = GetWord(block, handle);
    if (start < 2 || start == 0xffff) return empty;
    size = GetWord(block, start - 2);
    return size < 2 ? empty : SubMem(block, start, size - 2);
}

/* Element i eines ChunkArrays: Anzahl(2) Elementgroesse(2) ...(2)
 * Anfang(2). Groesse 0 heisst: verschieden lang, am Anfang steht dann
 * eine Tabelle der Lagen. */
static unsigned ArrayCount(Mem array) { return GetWord(array, CAH_count); }

/* Element index, leer wenn es keins gibt */
static Mem ArrayElem(Mem array, unsigned index)
{
    unsigned elemSize = GetWord(array, CAH_elementSize),
             firstOffset = GetWord(array, CAH_offset), start, end;
    if (index >= GetWord(array, CAH_count)) return SubMem(array, array.size, 0);
    if (elemSize) return SubMem(array, firstOffset + (size_t)index * elemSize, elemSize);
    start = GetWord(array, firstOffset + CAH_elementSize * index);
    end = index + 1 < GetWord(array, CAH_count)
              ? GetWord(array, firstOffset + 2 * index + 2)
              : (unsigned)array.size;
    return SubMem(array, start, end > start ? end - start : 0);
}

/* Ein HugeArray verteilt seine Elemente auf viele Bloecke. Das
 * Verzeichnis nennt sie der Reihe nach; jeder enthaelt ein ChunkArray. */
int ForEachHugeElement(const VMFile *file, unsigned handle, HugeFn callback,
                       void *context)
{
    Mem directory = GetVMBlock(file, handle), table;
    unsigned entryNo, elemNo, entries;
    /* HugeArrayDirectory: LMem-Kopf(16) data(2) dir(2) ... */
    table = GetChunk(directory, GetWord(directory, HAD_dir));
    if (!table.size) { /* Handle relativ zum Heap */
        unsigned start = GetWord(directory, GetWord(directory, HAD_dir));
        table = SubMem(directory, start, directory.size);
    }
    entries = ArrayCount(table);
    for (entryNo = 0; entryNo < entries; entryNo++) {
        /* HugeArrayDirEntry: last(4) size(2) handle(2) */
        Mem entry =
                SubMem(table, GetWord(table, CAH_offset) + (size_t)entryNo * HADE_SIZE,
                       HADE_SIZE),
            block, elems;
        if (entry.size < 8) break;
        if (!GetWord(entry, HADE_handle)) continue; /* Eintrag 0 ist leer */
        block = GetVMBlock(file, GetWord(entry, HADE_handle));
        elems = GetChunk(block, GetWord(block, LMBH_offset));
        for (elemNo = 0; elemNo < ArrayCount(elems); elemNo++) {
            Mem elem = ArrayElem(elems, elemNo);
            if (!elem.size || !callback(context, elem)) return 0;
        }
    }
    return 1;
}

/* ---- Farben und Schriften ---- */

/* GEOS-Standardpalette: 16 EGA-Farben, 16 Graustufen, 8 unbenutzt,
 * dann ein Farbwuerfel 6x6x6 */
void GeosColor(GwColor *color, unsigned index)
{
    static const unsigned long egaColors[16] = {0x000000, 0x0000AA, 0x00AA00, 0x00AAAA,
                                                0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
                                                0x555555, 0x5555FF, 0x55FF55, 0x55FFFF,
                                                0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF};
    if (index < 16) {
        color->red = (gwByte)(egaColors[index] >> 16);
        color->green = (gwByte)(egaColors[index] >> 8);
        color->blue = (gwByte)egaColors[index];
    } else if (index < 32)
        color->red = color->green = color->blue = (gwByte)((index - 16) * 17);
    else if (index < 40 || index > 255)
        color->red = color->green = color->blue = 0;
    else {
        index -= 40;
        color->red = (gwByte)(index / 36 * 51);
        color->green = (gwByte)(index / 6 % 6 * 51);
        color->blue = (gwByte)(index % 6 * 51);
    }
}
/* ColorQuad: rot oder Index, CF_RGB = 0x80, gruen, blau */
static void ReadColorQuad(GwColor *color, Mem quad, int isRgb, unsigned percent)
{
    if (isRgb) {
        color->red = (gwByte)GetByte(quad, 0);
        color->green = (gwByte)GetByte(quad, 2);
        color->blue = (gwByte)GetByte(quad, 3);
    } else
        GeosColor(color, GetByte(quad, 0));
    GwBlend(color, (gwByte)percent);
}

/* PC-Schrift zur FontID: Grundschriften aus GwPcFont, andere GEOS-
 * Schriften unter ihrem Namen, sonst nach der Schriftfamilie */
static void SetFont(GwChar *format, unsigned fontID)
{
    const char *pcName = GwPcFont((gwWord)fontID);
    size_t index;
    format->family = (gwByte)((fontID >> 9) & 7);
    if (!pcName && (fontID & 0xf000) != 0x5000) /* 0x5... = TrueType */
        for (index = 0; index < sizeof(fontName) / sizeof(fontName[0]); index++)
            if (fontName[index].id == (fontID & 0x0fff)) pcName = fontName[index].name;
    if (!pcName)
        pcName = format->family == 1   ? "Arial"
                 : format->family == 5 ? "Courier New"
                                       : "Times New Roman";
    strcpy(format->font, pcName);
}

/* ---- Formate sammeln; gleiche bekommen dieselbe Nummer ---- */

/* Zeichenformat aufnehmen; Rueckgabe seine Nummer */
static gwWord AddChar(Doc *doc, const GwChar *format)
{
    size_t index;
    for (index = 0; index < doc->charCount; index++)
        if (!memcmp(&doc->charFormats[index], format, sizeof *format))
            return (gwWord)index;
    doc->charFormats =
        GrowArray(doc->charFormats, &doc->charCap, doc->charCount + 1, sizeof *format);
    doc->charFormats[doc->charCount] = *format;
    return (gwWord)doc->charCount++;
}

/* Absatzformat aufnehmen; Rueckgabe seine Nummer */
static gwWord AddPara(Doc *doc, const GwPara *format)
{
    size_t index;
    for (index = 0; index < doc->paraCount; index++)
        if (!memcmp(&doc->paraFormats[index], format, sizeof *format))
            return (gwWord)index;
    doc->paraFormats =
        GrowArray(doc->paraFormats, &doc->paraCap, doc->paraCount + 1, sizeof *format);
    doc->paraFormats[doc->paraCount] = *format;
    return (gwWord)doc->paraCount++;
}

/* Grafik aufnehmen; Rueckgabe ihre Nummer */
static gwWord AddGraphic(Doc *doc, const DocGraphic *graphic)
{
    doc->graphics = GrowArray(doc->graphics, &doc->graphicCap, doc->graphicCount + 1,
                              sizeof *graphic);
    doc->graphics[doc->graphicCount] = *graphic;
    return (gwWord)doc->graphicCount++;
}

/* leeres Zeichenformat zum Ausfuellen (nur bis zum naechsten Aufruf) */
static GwChar *NewChar(void)
{
    static GwChar format;
    memset(&format, 0, sizeof format); /* auch Fuellbytes: memcmp */
    strcpy(format.font, "Times New Roman");
    format.halfPoints = 24;
    return &format;
}

/* leeres Absatzformat, ebenso */
static GwPara *NewPara(void)
{
    static GwPara format;
    memset(&format, 0, sizeof format);
    format.lineSpacing = 256;
    return &format;
}

/* ---- Textlaeufe ---- */

/* Liste: ab Zeichen pos gilt Format token (schon als Nummer in Doc) */
typedef struct {
    unsigned long start;
    gwWord token;
} RunPos;
typedef struct {
    RunPos *items;
    size_t count, capacity;
} RunList;

/* an eine Laufliste anhaengen: ab start gilt token */
static void AddRunStart(RunList *list, unsigned long start, gwWord token)
{
    list->items =
        GrowArray(list->items, &list->capacity, list->count + 1, sizeof(RunPos));
    list->items[list->count].start = start;
    list->items[list->count++].token = token;
}

/* Text mit seinen drei Laeufen an einen Teil des Dokuments haengen */
static void AddText(DocPart *docPart, const char *text, size_t length, RunList lists[3],
                    const gwWord defaults[3])
{
    size_t pos = 0, nextItem[3] = {0, 0, 0};
    int kind;
    docPart->text =
        GrowArray(docPart->text, &docPart->textCap, docPart->length + length + 1, 1);
    memcpy(docPart->text + docPart->length, text, length);
    while (pos < length) {
        size_t runEnd = length;
        gwWord tokens[3];
        DocRun *run;
        for (kind = 0; kind < 3; kind++) {
            while (nextItem[kind] < lists[kind].count &&
                   lists[kind].items[nextItem[kind]].start <= pos)
                nextItem[kind]++;
            tokens[kind] = nextItem[kind] ? lists[kind].items[nextItem[kind] - 1].token
                                          : defaults[kind];
            if (nextItem[kind] < lists[kind].count &&
                lists[kind].items[nextItem[kind]].start < runEnd)
                runEnd = lists[kind].items[nextItem[kind]].start;
        }
        docPart->runs = GrowArray(docPart->runs, &docPart->runCap, docPart->runCount + 1,
                                  sizeof(DocRun));
        run = &docPart->runs[docPart->runCount++];
        run->start = docPart->length + pos;
        run->length = runEnd - pos;
        run->charToken = tokens[0];
        run->paraToken = tokens[1];
        run->graphicToken = tokens[2];
        pos = runEnd;
    }
    docPart->length += length;
    for (kind = 0; kind < 3; kind++) free(lists[kind].items);
}

/* Teil ohne sichtbaren Inhalt (leere Kopfzeile)? */
static int IsEmpty(const DocPart *docPart)
{
    size_t index;
    for (index = 0; index < docPart->length; index++)
        if (!strchr(" \r\t\n", docPart->text[index])) return 0;
    return 1;
}

/* ================= GeoWrite 2.x bis 6 ================= */

/* Formate aus den ElementArrays; Lagen wie in CInclude/Objects/Text */
static Mem GetFormatElement(const VMFile *file, unsigned block, unsigned token)
{
    Mem mem = GetVMBlock(file, block);
    return ArrayElem(GetChunk(mem, GetWord(mem, LMBH_offset)), token);
}

/* Zeichenformat (VisTextCharAttr) lesen */
static gwWord ReadChar2(Doc *doc, unsigned block, unsigned token)
{
    Mem elem = GetFormatElement(&doc->file, block, token);
    GwChar *format = NewChar();
    unsigned styles;
    if (elem.size < VTCA_SIZE) return AddChar(doc, format);
    SetFont(format, GetWord(elem, VTCA_fontID));
    format->halfPoints = (gwWord)(GetWord(elem, VTCA_pointSize) * 2 +
                                  (GetByte(elem, VTCA_pointSizeFrac) + 64) / 128);
    format->flags = GetByte(elem, VTCA_textStyles) & 0x7f;
    ReadColorQuad(&format->color, SubMem(elem, VTCA_color, 4),
                  GetByte(elem, VTCA_colorFlag) == 0x80,
                  GwMaskPercent((gwByte)GetByte(elem, VTCA_grayScreen)));
    format->spacing =
        (int)(GetSigned(elem, VTCA_trackKerning) * format->halfPoints * 10 / 256);
    format->widthPercent = (gwByte)GetByte(elem, VTCA_fontWidth); /* VTCA_fontWidth */
    styles = GetWord(elem, VTCA_extendedStyles); /* VisTextExtendedStyles */
    if (styles & 0x1000) format->flags |= GWC_ALLCAP;
    if (styles & 0x0800) format->flags |= GWC_SMALLCAP;
    if (styles & 0x0400) format->flags |= GWC_HIDDEN;
    if (styles & 0x8000) format->flags |= GWC_BOXED;
    if (styles & 0x0100) {
        format->flags |= GWC_BG;
        ReadColorQuad(&format->background, SubMem(elem, VTCA_bgColor, 4),
                      GetByte(elem, VTCA_bgColorFlag) == 0x80,
                      GwMaskPercent((gwByte)GetByte(elem, VTCA_bgGrayScreen)));
    }
    return AddChar(doc, format);
}

/* Hintergrundfarbe setzen; weiss gilt als "keine" */
static void SetBackground(GwPara *format, Mem quad, int isRgb, unsigned percent)
{
    if (!percent) return;
    ReadColorQuad(&format->background, quad, isRgb, percent);
    if (format->background.red != 255 || format->background.green != 255 ||
        format->background.blue != 255)
        format->flags |= GWP_BG;
    else
        memset(&format->background, 0, sizeof format->background);
}

/* VisTextParaBorderFlags in GWB_... umsetzen */
static void SetBorder(GwPara *format, unsigned borderFlags)
{
    if (borderFlags & 0x8000) format->border |= GWB_LEFT;
    if (borderFlags & 0x4000) format->border |= GWB_TOP;
    if (borderFlags & 0x2000) format->border |= GWB_RIGHT;
    if (borderFlags & 0x1000) format->border |= GWB_BOTTOM;
    if (borderFlags & 0x0800) format->border |= GWB_DOUBLE;
    if (borderFlags & 0x0400) format->border |= GWB_INNER;
}

/* Absatzformat (VisTextParaAttr) mit Tabstopps lesen */
static gwWord ReadPara2(Doc *doc, unsigned block, unsigned token)
{
    Mem elem = GetFormatElement(&doc->file, block, token), tab;
    GwPara *format = NewPara();
    unsigned attrs, index;
    if (elem.size < VTPA_SIZE) return AddPara(doc, format);
    attrs = GetWord(elem, VTPA_attributes); /* VisTextParaAttrAttributes */
    format->justify = (gwByte)(attrs >> 14);
    if (attrs & 0x2000) format->flags |= GWP_KEEPNEXT;
    if (attrs & 0x1000) format->flags |= GWP_KEEPTOG;
    if (attrs & 0x0200) format->flags |= GWP_COLBREAK;
    format->leftMargin = (gwWord)GetWord(elem, VTPA_leftMargin);
    format->rightMargin = (gwWord)GetWord(elem, VTPA_rightMargin);
    format->firstLine = (gwWord)GetWord(elem, VTPA_paraMargin);
    format->lineSpacing = (gwWord)GetWord(elem, VTPA_lineSpacing);
    format->lineHeight = (gwWord)GetWord(elem, VTPA_leading);
    format->spaceAbove = (gwWord)GetWord(elem, VTPA_spaceOnTop);
    format->spaceBelow = (gwWord)GetWord(elem, VTPA_spaceOnBottom);
    SetBorder(format, GetWord(elem, VTPA_borderFlags));
    if (format->border) {
        format->borderWidth = (gwByte)GetByte(elem, VTPA_borderWidth);
        format->borderSpace = (gwByte)GetByte(elem, VTPA_borderSpacing);
        ReadColorQuad(&format->borderColor, SubMem(elem, VTPA_borderColor, 4),
                      GetByte(elem, VTPA_borderColorFlag) == 0x80,
                      GwMaskPercent((gwByte)GetByte(elem, VTPA_borderGrayScreen)));
    }
    SetBackground(format, SubMem(elem, VTPA_bgColor, 4),
                  GetByte(elem, VTPA_bgColorFlag) == 0x80,
                  GwMaskPercent((gwByte)GetByte(elem, VTPA_bgGrayScreen)));
    if (!doc->page.defaultTab)
        doc->page.defaultTab = (gwWord)GetWord(elem, VTPA_defaultTabs);
    format->tabCount = (gwByte)GetByte(elem, VTPA_numberOfTabs);
    if (format->tabCount > GW_MAX_TABS) format->tabCount = GW_MAX_TABS;
    for (index = 0; index < format->tabCount; index++) {
        tab = SubMem(elem, VTPA_SIZE + index * TAB_SIZE, TAB_SIZE);
        format->tabs[index].position = (gwWord)GetWord(tab, T_position);
        format->tabs[index].type = GetByte(tab, T_attr) & 3;
        format->tabs[index].leader = (GetByte(tab, T_attr) >> 2) & 7;
        format->tabs[index].anchor = (char)GetByte(tab, T_anchor);
    }
    return AddPara(doc, format);
}

/* ---- Datum und Uhrzeit ---- */

/* PC-Zeit in Ortszeit umrechnen und packen wie GEOS */
static GwStamp ToStamp(time_t seconds)
{
    GwStamp stamp = {0, 0};
    const struct tm *local = localtime(&seconds);
    if (!local || local->tm_year < 80 || local->tm_year > 207) return stamp;
    stamp.date =
        (gwWord)((local->tm_year - 80) << 9 | (local->tm_mon + 1) << 5 | local->tm_mday);
    stamp.time = (gwWord)(local->tm_hour << 11 | local->tm_min << 5 | local->tm_sec / 2);
    return stamp;
}

/* wann die Datei zuletzt geaendert wurde */
static GwStamp ReadFileTime(FILE *stream)
{
    struct stat info;
    GwStamp unknown = {0, 0};
    return fstat(fileno(stream), &info) ? unknown : ToStamp(info.st_mtime);
}

/* Zeitpunkt als deutscher Text, format wie DateTimeFormat; Umlaute im
 * GEOS-Zeichensatz (8A = ae) */
static void FormatStamp(char *text, unsigned format, const GwStamp *stamp)
{
    static const char *const months[] = {"Januar",
                                         "Februar",
                                         "M\x8A"
                                         "rz",
                                         "April",
                                         "Mai",
                                         "Juni",
                                         "Juli",
                                         "August",
                                         "September",
                                         "Oktober",
                                         "November",
                                         "Dezember"};
    static const char *const weekdays[] = {"Sonntag",  "Montag",     "Dienstag",
                                           "Mittwoch", "Donnerstag", "Freitag",
                                           "Samstag"};
    static const char monthShift[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    unsigned year = 1980 + (stamp->date >> 9), month = stamp->date >> 5 & 15,
             day = stamp->date & 31, hour = stamp->time >> 11,
             minute = stamp->time >> 5 & 63, second = (stamp->time & 31) * 2, shifted;
    const char *monthName, *weekday;
    text[0] = 0;
    if (!stamp->date || month < 1 || month > 12) return;
    monthName = months[month - 1];
    shifted = year - (month < 3); /* Wochentag nach Sakamoto */
    weekday = weekdays[(shifted + shifted / 4 - shifted / 100 + shifted / 400 +
                        monthShift[month - 1] + day) %
                       7];
    switch (format) {
    case 0:
    case 1: sprintf(text, "%s, %u. %s %u", weekday, day, monthName, year); break;
    case 2:
    case 3: sprintf(text, "%u. %s %u", day, monthName, year); break;
    case 6: sprintf(text, "%s, %u. %s", weekday, day, monthName); break;
    case 7: sprintf(text, "%u. %s", day, monthName); break;
    case 8: sprintf(text, "%02u.%02u.", day, month); break;
    case 9: sprintf(text, "%s %u", monthName, year); break;
    case 10: sprintf(text, "%02u.%u", month, year); break;
    case 11: sprintf(text, "%u", year); break;
    case 12: strcpy(text, monthName); break;
    case 13: sprintf(text, "%u", day); break;
    case 14: strcpy(text, weekday); break;
    case 15:
    case 19: sprintf(text, "%02u:%02u:%02u", hour, minute, second); break;
    case 16:
    case 20: sprintf(text, "%02u:%02u", hour, minute); break;
    case 17: sprintf(text, "%02u", hour); break;
    case 18: sprintf(text, "%02u:%02u", minute, second); break;
    default: sprintf(text, "%02u.%02u.%u", day, month, year);
    }
}

/* Bild oder Feld im Text (VisTextGraphic) lesen */
static gwWord ReadGraphic2(Doc *doc, unsigned block, unsigned token)
{
    Mem elem = GetFormatElement(&doc->file, block, token),
        data = SubMem(elem, VTG_data, 32);
    DocGraphic graphic;
    int index;
    memset(&graphic, 0, sizeof graphic);
    if (elem.size < VTG_SIZE) return GW_NONE;
    graphic.info.width = (gwWord)GetWord(elem, VTG_width);
    graphic.info.height = (gwWord)GetWord(elem, VTG_height);
    if (GetByte(elem, VTG_type) == 0) { /* VTGT_GSTRING */
        if (GetWord(elem, VTG_vmChainLow) || !GetWord(elem, VTG_vmChainBlock))
            return GW_NONE; /* nur VM-Block */
        graphic.info.kind = GWG_IMAGE;
        graphic.block = GetWord(elem, VTG_vmChainBlock);
        for (index = 0; index < 4; index++)
            graphic.matrix[index] = GetFixed(data, index * 4);
        for (index = 0; index < 2; index++) /* DWFixed: Bruch(2) ganz(4) */
            graphic.matrix[4 + index] = (double)(int)GetDword(data, 18 + index * 6) +
                                        GetWord(data, 16 + index * 6) / 65536.0;
        graphic.offsetX = GetSigned(data, 28);
        graphic.offsetY = GetSigned(data, 30);
    } else { /* VTGT_VARIABLE */
        static const signed char fieldKinds[9] = {GWF_PAGE,    GWF_PAGE,     GWF_PAGES,
                                                  GWF_PAGES,   GWF_SECTION,  -1,
                                                  GWF_CREATED, GWF_MODIFIED, GWF_NOW};
        unsigned type = GetWord(data, 2);
        if (GetWord(data, 0)) return GW_NONE; /* fremder Hersteller */
        graphic.info.kind = GWG_FIELD;
        graphic.info.format = (gwWord)GetWord(data, 4);
        if (type < 9 && fieldKinds[type] >= 0)
            graphic.info.field = (gwByte)fieldKinds[type];
        else if (type == 9) { /* festes Datum */
            graphic.info.kind = GWG_TEXT;
            graphic.info.stamp.date = (gwWord)GetWord(data, 6);
            graphic.info.stamp.time = (gwWord)GetWord(data, 8);
        } else
            return GW_NONE;
        if (type == 6) graphic.info.stamp = doc->page.created;
        if (type == 7) graphic.info.stamp = doc->page.modified;
        if (type == 8) graphic.info.stamp = ToStamp(time(0));
        if (type >= 6)
            FormatStamp(graphic.info.text, graphic.info.format, &graphic.info.stamp);
    }
    return AddGraphic(doc, &graphic);
}

/* Ein Lauf; Element: Position (3 Bytes), Token (2 Bytes) */
typedef gwWord (*FormatReader)(Doc *, unsigned block, unsigned tok);
typedef struct {
    Doc *doc;
    RunList *list;
    FormatReader conv;
    unsigned block;
    unsigned geosToken[256];
    gwWord docToken[256];
    int cached;
} RunCtx;

/* Rueckruf je Lauf: Token in die Nummer aus Doc umsetzen und an die
 * Liste haengen. Schon umgesetzte Tokens merkt sich der Zwischenspeicher. */
static int ReadRunElement(void *context, Mem elem)
{
    RunCtx *runs = context;
    unsigned long start = GetWord(elem, TRAE_position) |
                          (unsigned long)GetByte(elem, TRAE_positionHigh) << 16;
    unsigned token = GetWord(elem, TRAE_token);
    gwWord docToken = GW_NONE;
    int index;
    if (start == 0xffffff) return 0; /* TEXT_ADDRESS_PAST_END */
    if (token != 0xffff) {
        for (index = 0; index < runs->cached && runs->geosToken[index] != token; index++);
        if (index < runs->cached)
            docToken = runs->docToken[index];
        else {
            docToken = runs->conv(runs->doc, runs->block, token);
            if (runs->cached < 256) {
                runs->geosToken[runs->cached] = token;
                runs->docToken[runs->cached++] = docToken;
            }
        }
    }
    AddRunStart(runs->list, start, docToken);
    return 1;
}
/* Laeufe aus einem HugeArray (grosses Textobjekt) ... */
static void ReadHugeRuns(Doc *doc, RunList *list, unsigned handle, FormatReader reader)
{
    RunCtx context;
    memset(&context, 0, sizeof context);
    context.doc = doc;
    context.list = list;
    context.conv = reader;
    context.block = GetWord(GetVMBlock(&doc->file, handle),
                            TLRAH_elementVMBlock); /* TLRAH_elementVMBlock */
    ForEachHugeElement(&doc->file, handle, ReadRunElement, &context);
}
/* ... oder aus einem Chunk (kleines Textobjekt) */
static void ReadChunkRuns(Doc *doc, RunList *list, Mem array, FormatReader reader)
{
    RunCtx context;
    unsigned index;
    memset(&context, 0, sizeof context);
    context.doc = doc;
    context.list = list;
    context.conv = reader;
    context.block = GetWord(array, TRAH_elementVMBlock);
    for (index = 0; index < ArrayCount(array); index++)
        if (!ReadRunElement(&context, ArrayElem(array, index))) break;
}

/* vardata-Eintrag ATTR_VIS_TEXT_GRAPHIC_RUNS suchen. Er steht am Ende
 * des Objekts: Art 0x4804 mit gesetzten Bits "hat Daten" (1) und "wird
 * gespeichert" (2), Laenge 6, Wert. */
static unsigned FindGraphicRuns(Mem object)
{
    size_t offset;
    for (offset = 6; offset + 6 <= object.size; offset++)
        if ((GetWord(object, offset) & ~2u) == 0x4805 && GetWord(object, offset + 2) == 6)
            return GetWord(object, offset + 4);
    return 0;
}

/* Rueckruf je Zeichen; das Nullzeichen beendet den Text */
static int ReadTextElement(void *context, Mem elem)
{
    DocPart *docPart = context;
    if (!GetByte(elem, 0)) return 0;
    docPart->text = GrowArray(docPart->text, &docPart->textCap, docPart->length + 1, 1);
    docPart->text[docPart->length++] = (char)GetByte(elem, 0);
    return 1;
}

/* Textobjekt lesen; large = Haupttext mit HugeArrays */
static void ReadText2(Doc *doc, DocPart *docPart, Mem block, unsigned objectChunk,
                      int isLarge)
{
    static const gwWord none = GW_NONE;
    Mem object = GetChunk(block, objectChunk);
    unsigned visPart = GetWord(object, OBJ_part),
             graphicRuns = FindGraphicRuns(object); /* Vis_offset */
    unsigned textChunk = GetWord(object, visPart + VTI_text),
             charRuns = GetWord(object, visPart + VTI_charAttrRuns),
             paraRuns = GetWord(object, visPart + VTI_paraAttrRuns);
    RunList lists[3];
    gwWord defaults[3];
    memset(lists, 0, sizeof lists);
    if (!object.size) return;
    if (isLarge) {
        DocPart text;
        memset(&text, 0, sizeof text);
        ReadHugeRuns(doc, &lists[0], charRuns, ReadChar2);
        ReadHugeRuns(doc, &lists[1], paraRuns, ReadPara2);
        if (graphicRuns) ReadHugeRuns(doc, &lists[2], graphicRuns, ReadGraphic2);
        ForEachHugeElement(&doc->file, textChunk, ReadTextElement, &text);
        defaults[0] = AddChar(doc, NewChar());
        defaults[1] = AddPara(doc, NewPara());
        defaults[2] = none;
        AddText(docPart, text.text ? text.text : "", text.length, lists, defaults);
        free(text.text);
    } else {
        Mem text = GetChunk(block, textChunk);
        const void *terminator;
        ReadChunkRuns(doc, &lists[0], GetChunk(block, charRuns), ReadChar2);
        ReadChunkRuns(doc, &lists[1], GetChunk(block, paraRuns), ReadPara2);
        if (graphicRuns)
            ReadChunkRuns(doc, &lists[2], GetChunk(block, graphicRuns), ReadGraphic2);
        terminator = text.size ? memchr(text.data, 0, text.size) : 0;
        if (terminator) text.size = (const unsigned char *)terminator - text.data;
        defaults[0] = AddChar(doc, NewChar());
        defaults[1] = AddPara(doc, NewPara());
        defaults[2] = none;
        AddText(docPart, (const char *)text.data, text.size, lists, defaults);
    }
}

/* Mass verschieben, aber nicht unter 0 */
static gwWord ShiftBy(unsigned value, long distance)
{
    long result = (long)value + distance;
    return (gwWord)(result < 0 ? 0 : result);
}

/* Kopf- und Fusszeile sind in GeoWrite eigene Rahmen, meist breiter als
 * der Text; in Word und ODT reichen sie so weit wie der Text. Darum
 * Einzuege und Tabstopps um den Unterschied (1/8 Punkt) versetzen. */
static void MoveParas(Doc *doc, DocPart *docPart, long leftShift, long rightShift)
{
    /* Tabstopps jenseits des rechten Rands gelten in GeoWrite am Rand */
    long width = doc->page.width * 8L - doc->page.leftMargin - doc->page.rightMargin;
    size_t index;
    int tabNo;
    for (index = 0; index < docPart->runCount; index++) {
        GwPara format = doc->paraFormats[docPart->runs[index].paraToken];
        format.leftMargin = ShiftBy(format.leftMargin, leftShift);
        format.firstLine = ShiftBy(format.firstLine, leftShift);
        format.rightMargin = ShiftBy(format.rightMargin, rightShift);
        for (tabNo = 0; tabNo < format.tabCount; tabNo++) {
            format.tabs[tabNo].position = ShiftBy(format.tabs[tabNo].position, leftShift);
            if (format.tabs[tabNo].position > width && width > 0)
                format.tabs[tabNo].position = (gwWord)width;
        }
        docPart->runs[index].paraToken = AddPara(doc, &format);
    }
}

/* Kopf- oder Fusszeile: Bei offset stehen Chunk und Block eines GrObj-Waechters,
 * dessen Schuetzling (OVGI_ward) das Textobjekt ist. Seine Lage auf
 * der Seite ergibt den Abstand vom Papierrand. */
static void ReadHeaderFooter2(Doc *doc, int whichPart, Mem masterPage, unsigned offset,
                              double *box)
{
    Mem block = GetVMBlock(&doc->file, GetWord(masterPage, offset + 2));
    Mem guardian = GetChunk(block, GetWord(masterPage, offset));
    Mem transform = GetChunk(block, GetWord(guardian, GetWord(guardian, OBJ_part) +
                                                          0x11)); /* Transformation */
    double top, height, textHeight = 0;
    size_t runNo;
    const DocPart *docPart = &doc->parts[whichPart];
    if (guardian.size < GetWord(guardian, OBJ_part) + OVGI_ward + 4u) return;
    ReadText2(doc, &doc->parts[whichPart], block,
              GetWord(guardian, GetWord(guardian, OBJ_part) + OVGI_ward), 0);
    if (transform.size < OT_SIZE) return;
    height = GetFixed(transform, OT_height);
    box[0] = (double)(int)GetDword(transform, OT_centerX + 2) -
             GetFixed(transform, OT_width) / 2; /* links, rechts */
    box[1] = box[0] + GetFixed(transform, OT_width);
    top = (double)(int)GetDword(transform, OT_centerY + 2) - height / 2; /* obere Kante */
    if (whichPart == GW_HEADER) {
        if (top > 5 && top < doc->page.height / 3.0)
            doc->page.headerPos = (gwWord)(top * 8);
    } else {
        /* Word haengt die Fusszeile unten auf: Texthoehe abziehen */
        for (runNo = 0; runNo < docPart->runCount; runNo++) {
            size_t charNo;
            double lineHeight =
                doc->charFormats[docPart->runs[runNo].charToken].halfPoints * 0.6;
            if (!runNo) textHeight = lineHeight;
            for (charNo = 0; charNo < docPart->runs[runNo].length; charNo++)
                if (docPart->text[docPart->runs[runNo].start + charNo] == '\r')
                    textHeight += lineHeight;
        }
        top = doc->page.height - top - textHeight;
        if (top > 5 && top < doc->page.height / 3.0)
            doc->page.footerPos = (gwWord)(top * 8);
    }
}

#include "gwshape.c"

/* Dokument von GeoWrite 2.x oder neuer einlesen */
static int Read2(Doc *doc)
{
    const VMFile *file = &doc->file;
    Mem map = GetVMBlock(file, file->mapBlock), sections, article, section, masterPage,
        articleBlock;
    unsigned firstChunk = GetWord(map, LMBH_offset), index;
    GwPage *page = &doc->page;
    double boxes[2][2] = {{0, 0}, {0, 0}};
    /* MapBlockHeader hinter dem LMem-Kopf(16): Bloecke der Formate,
     * grobj 0x22, Seitengroesse 0x28/0x2a, Ausrichtung 0x2c */
    if (map.size < MBH_SIZE) return DOC_EBAD;
    page->width = (gwWord)GetWord(map, MBH_pageWidth);
    page->height = (gwWord)GetWord(map, MBH_pageHeight);
    if (GetWord(map, MBH_revisionStamp)) {
        page->modified.date = (gwWord)GetWord(map, MBH_revisionStamp);
        page->modified.time = (gwWord)GetWord(map, MBH_revisionStamp + 2);
    }
    /* Section- und Article-Tabelle sind die ersten beiden Chunks */
    sections = GetChunk(map, firstChunk);
    section = ArrayElem(sections, 0);
    article = ArrayElem(GetChunk(map, firstChunk + 2), 0);
    if (section.size < SAE_SIZE || article.size < 5) return DOC_EBAD;
    articleBlock = GetVMBlock(file, GetWord(article, AAE_articleBlock));
    if (!articleBlock.size) return DOC_EBAD;
    /* Raender, Kopf- und Fusszeile gibt es je Abschnitt; Word und ODT
     * bekommen die des Abschnitts mit dem meisten Text. Ist davor nur
     * ein Deckblatt, bleibt dieses ohne Kopf- und Fusszeile. */
    index = FindMainSection(articleBlock);
    if (index) {
        page->titlePage = index == 1;
        section = ArrayElem(sections, index);
    }
    if (section.size < SAE_SIZE) return DOC_EBAD;
    /* SectionArrayElement: refCount(3) flags start masters cols rule
     * colSpace left top right bottom masterPages[4] */
    page->columns = (gwWord)GetWord(section, SAE_numColumns);
    page->columnRule = GetWord(section, SAE_ruleWidth) != 0;
    page->columnSpace = (gwWord)GetWord(section, SAE_columnSpacing);
    page->leftMargin = (gwWord)GetWord(section, SAE_leftMargin);
    page->topMargin = (gwWord)GetWord(section, SAE_topMargin);
    page->rightMargin = (gwWord)GetWord(section, SAE_rightMargin);
    page->bottomMargin = (gwWord)GetWord(section, SAE_bottomMargin);
    /* Haupttext: das Textobjekt ist der zweite Chunk im Article-Block */
    ReadText2(doc, &doc->parts[GW_BODY], articleBlock,
              GetWord(articleBlock, LMBH_offset) + 2, 1);
    masterPage =
        GetVMBlock(file, GetWord(section, SAE_masterPages)); /* MasterPageBlockHeader */
    if (masterPage.size > 0x24) {
        ReadHeaderFooter2(doc, GW_HEADER, masterPage, MPBH_header, boxes[0]);
        ReadHeaderFooter2(doc, GW_FOOTER, masterPage, MPBH_footer, boxes[1]);
    }
    /* freie Objekte: erst die der Master Page, dann die des Textes */
    ReadShapes(doc, GW_HEADER, GetWord(section, SAE_masterPages));
    ReadShapes(doc, GW_BODY, GetWord(map, MBH_grobjBlock));
    AdjustLayout(doc, articleBlock);
    for (index = 0; index < 2; index++)
        if (boxes[index][1] > boxes[index][0])
            MoveParas(doc, &doc->parts[index ? GW_FOOTER : GW_HEADER],
                      (long)(boxes[index][0] * 8) - page->leftMargin,
                      (long)((page->width - boxes[index][1]) * 8) - page->rightMargin);
    return DOC_OK;
}

/* ================= GeoWrite 1.x ================= */

/* In gespeicherten Objekten steht statt eines Handles eine
 * Relokation: Nummer des VM-Blocks in den unteren zwoelf Bits */
static unsigned RelocToBlock(unsigned relocation)
{
    return relocation ? (relocation & 0x0fff) * 12 + 0x20 : 0;
}

/* OVisTextColorMapModes: 0x80 = RGB, 0x60 = Raster 25/50/75/100 % */
static gwWord ReadChar1(Doc *doc, Mem array, unsigned token)
{
    static const unsigned char grayPercent[4] = {25, 50, 75, 100};
    Mem elem = SubMem(array, token, OVTS_SIZE); /* Token = Lage im Array */
    GwChar *format = NewChar();
    if (elem.size < OVTS_SIZE) return AddChar(doc, format);
    SetFont(format, GetWord(elem, OVTS_fontID));
    format->halfPoints = (gwWord)(GetWord(elem, OVTS_pointSize) * 2 +
                                  (GetByte(elem, OVTS_pointSizeFrac) + 64) / 128);
    format->flags = GetByte(elem, OVTS_textStyles) & 0x7f;
    ReadColorQuad(&format->color, SubMem(elem, OVTS_color, 4),
                  GetByte(elem, OVTS_colorFlags) & 0x80,
                  grayPercent[GetByte(elem, OVTS_colorFlags) >> 5 & 3]);
    format->spacing =
        (int)(GetSigned(elem, OVTS_trackKerning) * format->halfPoints * 10 / 256);
    return AddChar(doc, format);
}

/* Absatzformat aus 1.x lesen; Masse dort in Punkt, hier in 1/8 Punkt */
static gwWord ReadPara1(Doc *doc, Mem array, unsigned token)
{
    static const unsigned char grayPercent[4] = {13, 25, 50, 100};
    static const gwWord defaultTabs[4] = {0, 288, 576, 227};
    GwPara *format = NewPara();
    size_t offset = 6;
    unsigned index, count = GetWord(array, 0), attrs;
    Mem elem;
    /* Elemente sind verschieden lang (Tabstopps), Token steht darin */
    for (index = 0; index < count; index++) {
        elem = SubMem(array, offset, array.size);
        if (elem.size < OVTR_SIZE || GetWord(elem, OVTR_token) == token) break;
        offset += OVTR_SIZE + OLD_TAB_SIZE * GetByte(elem, OVTR_numberOfTabs);
    }
    if (index == count || elem.size < OVTR_SIZE) return AddPara(doc, format);
    attrs = GetByte(elem, OVTR_attributes);
    format->justify = (gwByte)(attrs >> 6);
    if (!doc->page.defaultTab) doc->page.defaultTab = defaultTabs[attrs >> 4 & 3];
    format->leftMargin = (gwWord)(GetWord(elem, OVTR_leftMargin) * 8);
    format->rightMargin = (gwWord)(GetWord(elem, OVTR_rightMargin) * 8);
    format->firstLine = (gwWord)(GetWord(elem, OVTR_paraMargin) * 8);
    format->lineSpacing = (gwWord)GetWord(elem, OVTR_lineSpacing);
    format->lineHeight = (gwWord)(GetWord(elem, OVTR_leading) * 8);
    format->spaceAbove =
        (gwWord)(GetWord(elem, OVTR_spaceOnTop) >> 5); /* BBFixed -> 1/8 Punkt */
    format->spaceBelow = (gwWord)(GetWord(elem, OVTR_spaceOnBottom) >> 5);
    attrs = GetWord(elem, OVTR_borderFlags); /* OVisTextBorderFlags */
    SetBorder(format, attrs);
    if (format->border) {
        format->borderWidth = (gwByte)(((attrs >> 7 & 7) + 1) * 8);
        format->borderSpace = (gwByte)((attrs >> 4 & 7) * 8);
        ReadColorQuad(&format->borderColor, SubMem(elem, OVTR_borderColor, 4),
                      GetByte(elem, OVTR_borderColorFlags) & 0x80, 100);
    }
    if (!(GetByte(elem, OVTR_bgColorFlags) & 0x10))
        SetBackground(format, SubMem(elem, OVTR_bgColor, 4),
                      GetByte(elem, OVTR_bgColorFlags) & 0x80,
                      grayPercent[GetByte(elem, OVTR_bgColorFlags) >> 5 & 3]);
    format->tabCount = (gwByte)GetByte(elem, OVTR_numberOfTabs);
    if (format->tabCount > GW_MAX_TABS) format->tabCount = GW_MAX_TABS;
    for (index = 0; index < format->tabCount; index++) {
        Mem tab = SubMem(elem, OVTR_SIZE + index * OLD_TAB_SIZE, OLD_TAB_SIZE);
        format->tabs[index].position = (gwWord)(GetWord(tab, OT_position) * 8);
        format->tabs[index].type = GetByte(tab, OT_attr) & 3;
        format->tabs[index].leader = GetByte(tab, OT_attr) >> 2 & 3;
        format->tabs[index].anchor = (char)GetByte(tab, OT_anchor);
    }
    return AddPara(doc, format);
}

/* Bild oder Seitenzahl im Text aus 1.x lesen */
static gwWord ReadGraphic1(Doc *doc, Mem array, unsigned token)
{
    /* Element(4) size(4) TransMatrix(28) reserved(4) type flags data */
    Mem elem = SubMem(array, token, 58);
    DocGraphic graphic;
    int index;
    memset(&graphic, 0, sizeof graphic);
    if (elem.size < 50) return GW_NONE;
    if (GetByte(elem, OVTG_type) == 3) { /* METHOD: Seitenzahl */
        graphic.info.kind = GWG_FIELD;
        graphic.info.field = GWF_PAGE;
    } else if (GetByte(elem, OVTG_type) == 2) { /* GString in VM-Bloecken */
        graphic.info.kind = GWG_IMAGE;
        graphic.info.width = (gwWord)GetWord(elem, OVTG_width);
        graphic.info.height = (gwWord)GetWord(elem, OVTG_height);
        graphic.isOld = 1;
        graphic.block = GetWord(elem, OVTG_vmBlock);
        for (index = 0; index < 4; index++)
            graphic.matrix[index] = GetFixed(elem, OVTG_matrix + index * 4);
        for (index = 0; index < 2; index++)
            graphic.matrix[4 + index] = (double)(int)GetDword(elem, 26 + index * 6) +
                                        GetWord(elem, OVTG_moveX + index * 6) / 65536.0;
    } else
        return GW_NONE;
    return AddGraphic(doc, &graphic);
}

/* RunArray: Elementtabelle als Chunk(2) und Block(2, Relokation, 0 =
 * selber Block), Namen(4), last(2), dann je Position(2) Token(2) bis
 * Position 0x8000. Der Aufbau der Elemente ist je Art verschieden, darum
 * liest sie die uebergebene Funktion reader. */
typedef gwWord (*OldFormatReader)(Doc *, Mem arr, unsigned tok);
static void ReadRuns1(Doc *doc, RunList *list, Mem block, unsigned runsChunk,
                      OldFormatReader reader)
{
    Mem runs = GetChunk(block, runsChunk), elements;
    unsigned relocation = GetWord(runs, ORA_elementBlock), offset;
    if (runs.size < 14) return;
    elements =
        GetChunk(relocation ? GetVMBlock(&doc->file, RelocToBlock(relocation)) : block,
                 GetWord(runs, ORA_elementChunk));
    for (offset = ORA_runs;
         offset + ORA_RUN_SIZE <= runs.size && GetWord(runs, offset) != 0x8000;
         offset += ORA_RUN_SIZE)
        AddRunStart(list, GetWord(runs, offset),
                    reader(doc, elements, GetWord(runs, offset + 2)));
}

/* Textobjekt aus 1.x lesen und an docPart anhaengen. typeFlags sagt, ob
 * es mehrere Zeichen- (0x80) und Absatzformate (0x40) hat. */
static void ReadText1(Doc *doc, DocPart *docPart, Mem block, unsigned objectChunk)
{
    Mem object = GetChunk(block, objectChunk), text;
    unsigned textPart = GetWord(object, OBJ_part) + 0x11,
             typeFlags = GetByte(object, textPart + OVTI_typeFlags);
    RunList lists[3];
    gwWord defaults[3];
    const void *terminator;
    memset(lists, 0, sizeof lists);
    if (object.size < textPart + 12) return;
    /* OldVisTextInstance: text styleRuns rulerRuns typeRuns gstringRuns
     * state(1) typeFlags(1) */
    defaults[0] = AddChar(doc, NewChar());
    defaults[1] = AddPara(doc, NewPara());
    defaults[2] = GW_NONE;
    if (typeFlags & 0x80)
        ReadRuns1(doc, &lists[0], block, GetWord(object, textPart + OVTI_charRuns),
                  ReadChar1);
    else if (!(typeFlags & 0x10))
        defaults[0] =
            ReadChar1(doc, GetChunk(block, GetWord(object, textPart + OVTI_charRuns)), 0);
    if (typeFlags & 0x40)
        ReadRuns1(doc, &lists[1], block, GetWord(object, textPart + OBJ_part), ReadPara1);
    if (GetWord(object, textPart + OVTI_graphicRuns))
        ReadRuns1(doc, &lists[2], block, GetWord(object, textPart + OVTI_graphicRuns),
                  ReadGraphic1);
    text = GetChunk(block, GetWord(object, textPart));
    terminator = text.size ? memchr(text.data, 0, text.size) : 0;
    if (terminator) text.size = (const unsigned char *)terminator - text.data;
    AddText(docPart, (const char *)text.data, text.size, lists, defaults);
}

/* Dokument von GeoWrite 1.x einlesen: Kopf- und Fusszeile der ersten
 * Seite, dann die Spalten aller Seiten hintereinander */
static int Read1(Doc *doc)
{
    const VMFile *file = &doc->file;
    Mem mapBlock = GetVMBlock(file, file->mapBlock), pages, pageData, block, object;
    unsigned pageNo, pageCount, chunk, flags, loopGuard;
    GwPage *page = &doc->page;
    /* Chunks mit festen Nummern (convertGeoWrite.def) */
    pages = GetChunk(mapBlock, OLD_PAGE_ARRAY);
    pageData = GetChunk(mapBlock, OLD_PAGE_DATA);
    if (!pages.size || pageData.size < 32) return DOC_EBAD;
    flags = GetWord(pageData, ODD_flags);
    if (flags & 0x4000) { /* USES_EXTENDED_SIZE */
        page->width = (gwWord)GetWord(pageData, ODD_width);
        page->height = (gwWord)GetWord(pageData, ODD_height);
    } else { /* alt: in 1/8 Zoll */
        page->width = (gwWord)(GetByte(pageData, ODD_width8th) * 9);
        page->height = (gwWord)(GetByte(pageData, ODD_height8th) * 9);
    }
    if (GetByte(pageData, ODD_landscape)) {
        gwWord swap = page->width;
        page->width = page->height;
        page->height = swap;
    }
    page->columns = (gwWord)GetByte(pageData, ODD_columns);
    page->columnSpace = (gwWord)(GetByte(pageData, ODD_columnSpacing) * 8);
    page->columnRule = GetByte(pageData, ODD_columnRule) != 0;
    page->leftMargin = (gwWord)(GetWord(pageData, ODD_leftMargin) * 8);
    page->topMargin = (gwWord)(GetWord(pageData, ODD_topMargin) * 8);
    page->rightMargin = (gwWord)(GetWord(pageData, ODD_rightMargin) * 8);
    page->bottomMargin = (gwWord)(GetWord(pageData, ODD_bottomMargin) * 8);
    pageCount = GetWord(pages, 0);
    loopGuard = 0;
    for (pageNo = 0; pageNo < pageCount; pageNo++) {
        block = GetVMBlock(file, GetWord(pages, 4 + pageNo * GetWord(pages, 2)));
        object = GetChunk(block, OLD_PAGE_OBJECT); /* Seite: Vis-Objekt mit Kindern */
        if (!object.size) return DOC_EBAD;
        chunk = GetWord(object, GetWord(object, OBJ_part) +
                                    OVI_firstChild); /* erstes Kind: Kopfzeile */
        if (!pageNo) ReadText1(doc, &doc->parts[GW_HEADER], block, chunk);
        object = GetChunk(block, chunk);
        chunk = GetWord(object, GetWord(object, OBJ_part) +
                                    OVI_linkChunk); /* danach: Fusszeile */
        if (!pageNo) ReadText1(doc, &doc->parts[GW_FOOTER], block, chunk);
        /* dann die Spalten; unterstes Bit = Zeiger zum Elternobjekt */
        while (loopGuard++ < 20000) {
            unsigned relocation;
            object = GetChunk(block, chunk);
            if (!object.size) break;
            chunk = GetWord(object, GetWord(object, OBJ_part) + OVI_linkChunk);
            relocation = GetWord(object, GetWord(object, OBJ_part) + OVI_linkBlock);
            if (!chunk || (chunk & 1)) break;
            block = GetVMBlock(file, RelocToBlock(relocation));
            ReadText1(doc, &doc->parts[GW_BODY], block, chunk);
        }
    }
    return DOC_OK;
}

/* ================= Datei oeffnen ================= */

/* Datei oeffnen, GEOS-Kopf pruefen und das Dokument einlesen */
int DocOpen(Doc *doc, const char *path)
{
    FILE *stream = OpenUtf8(path, "rb");
    VMFile *file = &doc->file;
    Mem wholeFile;
    long size;
    int result, partNo;
    size_t vmHeader, tokenOffset;
    GwStamp fileTime;
    memset(doc, 0, sizeof *doc);
    doc->partCount = 3;
    if (!stream) return DOC_ENOFILE;
    fileTime = ReadFileTime(stream);
    fseek(stream, 0, SEEK_END);
    size = ftell(stream);
    rewind(stream);
    if (size < 300 || size > 200000000L) {
        fclose(stream);
        return DOC_ENOGEOS;
    }
    file->data = malloc((size_t)size);
    if (!file->data) {
        fclose(stream);
        return DOC_ENOFILE;
    }
    file->size = fread(file->data, 1, (size_t)size, stream);
    fclose(stream);
    wholeFile.data = file->data;
    wholeFile.size = file->size;
    if (!memcmp(file->data, "\xC7\x45\xC1\x53", 4)) {
        vmHeader = 256;
        tokenOffset = 0x38;
    } else if (!memcmp(file->data, "\xC7\x45\xCF\x53", 4)) {
        file->isOld = 1;
        vmHeader = 200;
        tokenOffset = 0x14;
    } else
        return DOC_ENOGEOS;
    /* Dokument-Token von GeoWrite, bei Dokumenten wie bei Vorlagen */
    if (memcmp(file->data + tokenOffset, "WDAT", 4)) return DOC_ENOTGW;
    memcpy(doc->name, file->data + (file->isOld ? 0x20 : 4), 36);
    if (GetWord(wholeFile, vmHeader + VMFH_signature) != VM_FILE_SIG) return DOC_ENOTGW;
    file->baseOffset = file->isOld ? 0 : 256;
    file->headerSize = GetWord(wholeFile, vmHeader + VMFH_headerSize);
    file->header = GetDword(wholeFile, vmHeader + VMFH_headerPos) + file->baseOffset;
    if (file->header + file->headerSize > file->size ||
        GetWord(wholeFile, file->header) != VM_HDR_SIG)
        return DOC_EBAD;
    file->mapBlock = GetWord(wholeFile, file->header + VMH_mapBlock);
    /* Datum der Datei; ab GEOS 2 steht das Erstellungsdatum im Dateikopf
     * und das der letzten Aenderung im Dokument (Read2) */
    doc->page.created = doc->page.modified = fileTime;
    if (!file->isOld && GetWord(wholeFile, GFH_created)) {
        doc->page.created.date = (gwWord)GetWord(wholeFile, GFH_created);
        doc->page.created.time = (gwWord)GetWord(wholeFile, GFH_created + 2);
    }
    result = file->isOld ? Read1(doc) : Read2(doc);
    if (result) return result;
    if (doc->page.width < 36 || doc->page.height < 36) {
        doc->page.width = 595;
        doc->page.height = 842;
    }
    doc->page.landscape = doc->page.width > doc->page.height;
    doc->page.hasHeader = !IsEmpty(&doc->parts[GW_HEADER]);
    doc->page.hasFooter = !IsEmpty(&doc->parts[GW_FOOTER]);
    /* Objekte der Master Page haengen an der Kopfzeile. Ist sie sonst
     * leer, bekommt sie einen winzigen Absatz (Zeichen ohne Breite). */
    if (doc->shapes[0].count && !doc->page.hasHeader) {
        RunList lists[3];
        gwWord defaults[3];
        GwChar *format;
        memset(lists, 0, sizeof lists);
        format = NewChar();
        format->halfPoints = 2;
        defaults[0] = AddChar(doc, format);
        defaults[1] = AddPara(doc, NewPara());
        defaults[2] = GW_NONE;
        free(doc->parts[GW_HEADER].text);
        free(doc->parts[GW_HEADER].runs);
        memset(&doc->parts[GW_HEADER], 0, sizeof(DocPart));
        AddText(&doc->parts[GW_HEADER], "\x19", 1, lists, defaults);
        doc->page.hasHeader = 1;
    }
    for (partNo = 0; partNo < doc->partCount; partNo++)
        if (doc->parts[partNo].length > 100000000UL) return DOC_EBAD;
    return DOC_OK;
}

/* allen Speicher des Dokuments freigeben */
void DocClose(Doc *doc)
{
    int index;
    size_t shapeNo;
    for (index = 0; index < 2; index++) {
        for (shapeNo = 0; shapeNo < doc->shapes[index].count; shapeNo++)
            free(doc->shapes[index].shapes[shapeNo].steps);
        free(doc->shapes[index].shapes);
    }
    for (index = 0; index < DOC_PARTS; index++) {
        free(doc->parts[index].text);
        free(doc->parts[index].runs);
    }
    free(doc->charFormats);
    free(doc->paraFormats);
    free(doc->graphics);
    free(doc->file.data);
    memset(doc, 0, sizeof *doc);
}
