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
 *   Laenge der Befehle steht nicht dabei, darum gibt es PlayOldGString.
 *   Sie setzt die Befehlsnummern gleich auf die von 2.x um.
 * Zwei Durchgaenge: Der erste sucht die feinste Bitmap und bestimmt
 * daraus die Aufloesung, der zweite zeichnet.
 */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <zlib.h>
#include "gwfile.h"

/* Befehlsnummern von 2.x (Include/gstring.def). F... = gefuellt, ...TO =
 * vom Stift aus, ...X = Transformation, L... und A... = Linien- und
 * Flaechenattribute, BM = Bitmap (CP: an der Stiftposition). */
enum {
    O_END = 0,
    O_ROT = 0x10,
    O_SCALE,
    O_TRANS,
    O_XFORM,
    O_TRANSD,
    O_SETX,
    O_NULLX,
    O_DEFX,
    O_INITX,
    O_SAVEX,
    O_RESTX,
    O_LINE = 0x20,
    O_LINETO,
    O_RLINETO,
    O_HLINE,
    O_HLINETO,
    O_VLINE,
    O_VLINETO,
    O_POLYLINE,
    O_RECT = 0x2c,
    O_RECTTO,
    O_RRECT,
    O_RRECTTO,
    O_ELLIPSE = 0x35,
    O_POLYGON,
    O_FRECT = 0x42,
    O_FRECTTO,
    O_FRRECT,
    O_FRRECTTO,
    O_FARC,
    O_FPOLY,
    O_FELLIPSE,
    O_FBM = 0x4c,
    O_FBMCP,
    O_BM = 0x50,
    O_BMCP,
    O_SLICE = 0x54,
    O_SAVE = 0x60,
    O_REST,
    O_MOVE = 0x63,
    O_RMOVE,
    O_LCOL = 0x69,
    O_LMASK,
    O_LWIDTH = 0x6c,
    O_LATTR = 0x6f,
    O_LIDX = 0x72,
    O_ACOL = 0x75,
    O_AMASK,
    O_AATTR = 0x78,
    O_AIDX,
    O_SKIP = 0xff
};

typedef struct {
    double matrix[6];  /* Benutzer -> Bildpunkt */
    double penX, penY; /* Stift in Bildpunkten */
    GwColor areaColor, lineColor;
    int areaPercent, linePercent; /* Deckung in Prozent */
    double lineWidth;             /* Linienbreite, Benutzereinheiten */
} GState;

typedef struct {
    Doc *doc;
    int isOld;     /* GString von 1.x */
    int measuring; /* 1 = erster Durchgang */
    double finest; /* Bitmap-Punkte je Punkt, Maximum */
    int hasVector; /* enthaelt Linien oder Flaechen */
    int width, height;
    unsigned char *pixels;
    unsigned char *painted; /* bemalte Punkte (fuer Durchsicht) oder 0 */
    GState gs, savedStates[16], start;
    double savedMatrices[16][6];
    int stateDepth, matrixDepth;
    /* laufende Bitmap (kommt in Stuecken) */
    int nextRow; /* naechste Zeile einer HugeBitmap */
    int bmWidth, bmHeight, bmFormat, bmHasMask, bmPacking;
    int bmFillOp, bmStencil; /* einfarbige Bitmap als Schablone */
    unsigned char *bmPixels; /* RGB und Maske, 4 Bytes je Punkt */
    unsigned char palette[768];
    double bmMatrix[6];
    unsigned long commandCount;
} Draw;

/* ---- Rechnen ---- */

/* r = a gefolgt von b (Zeilenvektoren wie in GEOS) */
static void MatrixMul(double *result, const double *first, const double *second)
{
    double temp[6];
    temp[0] = first[0] * second[0] + first[1] * second[2];
    temp[1] = first[0] * second[1] + first[1] * second[3];
    temp[2] = first[2] * second[0] + first[3] * second[2];
    temp[3] = first[2] * second[1] + first[3] * second[3];
    temp[4] = first[4] * second[0] + first[5] * second[2] + second[4];
    temp[5] = first[4] * second[1] + first[5] * second[3] + second[5];
    memcpy(result, temp, sizeof temp);
}

/* Transformation vor die geltende setzen, wie GrApplyTransform */
static void ApplyMatrix(Draw *draw, double m11, double m12, double m21, double m22,
                        double dx, double dy)
{
    double matrix[6];
    matrix[0] = m11;
    matrix[1] = m12;
    matrix[2] = m21;
    matrix[3] = m22;
    matrix[4] = dx;
    matrix[5] = dy;
    MatrixMul(draw->gs.matrix, matrix, draw->gs.matrix);
}

/* Punkt mit einer Matrix umrechnen */
static void TransformPoint(const double *matrix, double x, double y, double *outX,
                           double *outY)
{
    *outX = x * matrix[0] + y * matrix[2] + matrix[4];
    *outY = x * matrix[1] + y * matrix[3] + matrix[5];
}

/* Umkehrmatrix; Rueckgabe 0 = gibt es nicht */
static int InvertMatrix(const double *matrix, double *inverse)
{
    double det = matrix[0] * matrix[3] - matrix[1] * matrix[2];
    if (fabs(det) < 1e-9) return 0;
    inverse[0] = matrix[3] / det;
    inverse[1] = -matrix[1] / det;
    inverse[2] = -matrix[2] / det;
    inverse[3] = matrix[0] / det;
    inverse[4] = -(matrix[4] * inverse[0] + matrix[5] * inverse[2]);
    inverse[5] = -(matrix[4] * inverse[1] + matrix[5] * inverse[3]);
    return 1;
}
/* Stift in Benutzerkoordinaten */
static void GetPen(Draw *draw, double *x, double *y)
{
    double inverse[6];
    if (InvertMatrix(draw->gs.matrix, inverse))
        TransformPoint(inverse, draw->gs.penX, draw->gs.penY, x, y);
    else
        *x = *y = 0;
}

/* Stift setzen, Benutzerkoordinaten */
static void MoveTo(Draw *draw, double x, double y)
{
    TransformPoint(draw->gs.matrix, x, y, &draw->gs.penX, &draw->gs.penY);
}

/* ---- Flaechen ---- */

/* Bildpunkt setzen und als bemalt merken */
static void SetPixel(Draw *draw, int x, int y, const GwColor *color)
{
    unsigned char *pixel;
    if (x < 0 || y < 0 || x >= draw->width || y >= draw->height) return;
    pixel = draw->pixels + ((size_t)y * draw->width + x) * 3;
    pixel[0] = color->red;
    pixel[1] = color->green;
    pixel[2] = color->blue;
    if (draw->painted) draw->painted[(size_t)y * draw->width + x] = 255;
}

/* Vergleich fuer qsort */
static int CompareDoubles(const void *first, const void *second)
{
    double x = *(const double *)first, y = *(const double *)second;
    return x < y ? -1 : x > y;
}
/* Vieleck in Bildpunkten fuellen, Regel "gerade/ungerade" */
static void FillPolygon(Draw *draw, const double *points, int count, const GwColor *color,
                        int percent)
{
    double top = 1e9, bottom = -1e9, *crossings;
    int index, y, pair;
    GwColor blended = *color;
    if (percent <= 0 || draw->measuring || count < 3) return;
    GwBlend(&blended, (gwByte)percent);
    for (index = 0; index < count; index++) {
        if (points[2 * index + 1] < top) top = points[2 * index + 1];
        if (points[2 * index + 1] > bottom) bottom = points[2 * index + 1];
    }
    if (top < 0) top = 0;
    if (bottom > draw->height) bottom = draw->height;
    crossings = malloc(sizeof(double) * (count + 1));
    if (!crossings) return;
    for (y = (int)top; y < bottom; y++) {
        double centerY = y + 0.5;
        int crossCount = 0;
        for (index = 0; index < count; index++) {
            const double *point = points + 2 * index,
                         *next = points + 2 * ((index + 1) % count);
            if ((point[1] <= centerY) != (next[1] <= centerY))
                crossings[crossCount++] = point[0] + (centerY - point[1]) *
                                                         (next[0] - point[0]) /
                                                         (next[1] - point[1]);
        }
        qsort(crossings, crossCount, sizeof(double), CompareDoubles);
        for (pair = 0; pair + 1 < crossCount; pair += 2) {
            double from = crossings[pair] < 0 ? 0 : crossings[pair],
                   to = crossings[pair + 1] > draw->width ? draw->width
                                                          : crossings[pair + 1];
            int x;
            for (x = (int)ceil(from - 0.5); x < to - 0.5; x++)
                SetPixel(draw, x, y, &blended);
        }
    }
    free(crossings);
}
/* Linie als schmales Viereck, mindestens einen Bildpunkt breit */
static void StrokeLine(Draw *draw, double x1, double y1, double x2, double y2)
{
    double quad[8], startX, startY, endX, endY, length, width;
    draw->hasVector = 1;
    if (draw->measuring) return;
    TransformPoint(draw->gs.matrix, x1, y1, &startX, &startY);
    TransformPoint(draw->gs.matrix, x2, y2, &endX, &endY);
    width = draw->gs.lineWidth * sqrt(fabs(draw->gs.matrix[0] * draw->gs.matrix[3] -
                                           draw->gs.matrix[1] * draw->gs.matrix[2]));
    if (width < 1) width = 1;
    length = sqrt((endX - startX) * (endX - startX) + (endY - startY) * (endY - startY));
    x1 = length > 0 ? (endX - startX) / length * width / 2 : width / 2;
    y1 = length > 0 ? (endY - startY) / length * width / 2 : 0;
    startX -= x1;
    startY -= y1;
    endX += x1;
    endY += y1;
    quad[0] = startX - y1;
    quad[1] = startY + x1;
    quad[2] = endX - y1;
    quad[3] = endY + x1;
    quad[4] = endX + y1;
    quad[5] = endY - x1;
    quad[6] = startX + y1;
    quad[7] = startY - x1;
    FillPolygon(draw, quad, 4, &draw->gs.lineColor, draw->gs.linePercent);
}
/* Punkte (Benutzerkoordinaten) fuellen oder umranden */
static void DrawPoints(Draw *draw, const double *points, int count, int fill, int closed)
{
    int index;
    draw->hasVector = 1;
    if (draw->measuring) return;
    if (fill) {
        double *pixels = malloc(sizeof(double) * 2 * count);
        if (!pixels) return;
        for (index = 0; index < count; index++)
            TransformPoint(draw->gs.matrix, points[2 * index], points[2 * index + 1],
                           &pixels[2 * index], &pixels[2 * index + 1]);
        FillPolygon(draw, pixels, count, &draw->gs.areaColor, draw->gs.areaPercent);
        free(pixels);
    } else
        for (index = 0; index + 1 < count + closed; index++)
            StrokeLine(draw, points[2 * index], points[2 * index + 1],
                       points[2 * ((index + 1) % count)],
                       points[2 * ((index + 1) % count) + 1]);
}

/* Rechteck fuellen oder umranden */
static void DrawRect(Draw *draw, double x1, double y1, double x2, double y2, int fill)
{
    double points[8];
    points[0] = x1;
    points[1] = y1;
    points[2] = x2;
    points[3] = y1;
    points[4] = x2;
    points[5] = y2;
    points[6] = x1;
    points[7] = y2;
    DrawPoints(draw, points, 4, fill, 1);
}

/* Ellipse als Vieleck mit 72 Ecken */
static void DrawEllipse(Draw *draw, double x1, double y1, double x2, double y2, int fill)
{
    double points[144];
    int index;
    for (index = 0; index < 72; index++) {
        points[2 * index] =
            (x1 + x2) / 2 + (x2 - x1) / 2 * cos(index * 3.14159265358979 / 36);
        points[2 * index + 1] =
            (y1 + y2) / 2 + (y2 - y1) / 2 * sin(index * 3.14159265358979 / 36);
    }
    DrawPoints(draw, points, 72, fill, 1);
}
/* n Punkte aus m ab o */
static void DrawPolygon(Draw *draw, Mem mem, size_t offset, unsigned count, int fill,
                        int closed)
{
    double *points;
    unsigned index;
    if (count > (mem.size - (offset < mem.size ? offset : mem.size)) / 4 || count < 2)
        return;
    points = malloc(sizeof(double) * 2 * count);
    if (!points) return;
    for (index = 0; index < count; index++) {
        points[2 * index] = GetSigned(mem, offset + index * 4);
        points[2 * index + 1] = GetSigned(mem, offset + index * 4 + 2);
    }
    DrawPoints(draw, points, count, fill, closed);
    free(points);
}

/* ---- Bitmaps ---- */

/* Kopf einer Bitmap (graphics.def); ab B_startScan nur bei BMT_COMPLEX */
enum {
    B_width = 0,
    B_height = 2,
    B_compact = 4,
    B_type = 5,
    B_startScan = 6,
    B_numScans = 8,
    B_data = 12,
    B_palette = 14,
    B_xres = 16,
    B_yres = 18
};
#define BMT_FORMAT  0x07 /* 0 einfarbig, 1 16 Farben, 2 256, 3 24 Bit */
#define BMT_COMPLEX 0x08
#define BMT_MASK    0x10
#define BMT_PALETTE 0x40

/* fertige Bitmap in das Bild zeichnen: zu jedem Zielpunkt den
 * Quellpunkt suchen */
static void PaintBitmap(Draw *draw)
{
    double inverse[6], left = 1e9, top = 1e9, right = -1e9, bottom = -1e9, pointX, pointY;
    int corner, x, y;
    if (!draw->bmPixels) return;
    if (InvertMatrix(draw->bmMatrix, inverse)) {
        for (corner = 0; corner < 4; corner++) {
            TransformPoint(draw->bmMatrix, corner & 1 ? draw->bmWidth : 0,
                           corner & 2 ? draw->bmHeight : 0, &pointX, &pointY);
            if (pointX < left) left = pointX;
            if (pointX > right) right = pointX;
            if (pointY < top) top = pointY;
            if (pointY > bottom) bottom = pointY;
        }
        if (left < 0) left = 0;
        if (top < 0) top = 0;
        if (right > draw->width) right = draw->width;
        if (bottom > draw->height) bottom = draw->height;
        for (y = (int)top; y < bottom; y++)
            for (x = (int)left; x < right; x++) {
                const unsigned char *source;
                GwColor color;
                int sourceX, sourceY;
                TransformPoint(inverse, x + 0.5, y + 0.5, &pointX, &pointY);
                sourceX = (int)floor(pointX);
                sourceY = (int)floor(pointY);
                if (sourceX < 0 || sourceY < 0 || sourceX >= draw->bmWidth ||
                    sourceY >= draw->bmHeight)
                    continue;
                source = draw->bmPixels + ((size_t)sourceY * draw->bmWidth + sourceX) * 4;
                if (!source[3]) continue;
                color.red = source[0];
                color.green = source[1];
                color.blue = source[2];
                SetPixel(draw, x, y, &color);
            }
    }
    free(draw->bmPixels);
    draw->bmPixels = 0;
}

/* Bildzeilen first..first+count-1 auspacken. Zeile: bei Maske zuerst
 * die Maskenbits, dann die Punkte; PackBits laeuft je Zeile neu an. */
static void UnpackRows(Draw *draw, Mem packed, int firstRow, int rowCount)
{
    size_t maskBytes = draw->bmHasMask ? (size_t)(draw->bmWidth + 7) / 8 : 0, pixelBytes,
           rowBytes, readPos = 0;
    unsigned char *row;
    int rowNo, column;
    pixelBytes = draw->bmFormat == 0   ? (size_t)(draw->bmWidth + 7) / 8
                 : draw->bmFormat == 1 ? (size_t)(draw->bmWidth + 1) / 2
                 : draw->bmFormat == 2 ? (size_t)draw->bmWidth
                                       : (size_t)draw->bmWidth * 3;
    rowBytes = maskBytes + pixelBytes;
    if (!(row = malloc(rowBytes + 130))) return;
    for (rowNo = firstRow;
         rowNo < firstRow + rowCount && rowNo < draw->bmHeight && readPos < packed.size;
         rowNo++) {
        unsigned char *pixel = draw->bmPixels + (size_t)rowNo * draw->bmWidth * 4,
                      *samples = row + maskBytes;
        size_t filled = 0;
        memset(row, 0, rowBytes);
        while (filled < rowBytes && readPos < packed.size) {
            unsigned code;
            if (draw->bmPacking != 1) {
                row[filled++] = (unsigned char)GetByte(packed, readPos++);
                continue;
            }
            code = GetByte(packed, readPos++);
            if (code < 128) { /* c+1 Bytes unveraendert */
                for (code++; code && filled < rowBytes; code--)
                    row[filled++] = (unsigned char)GetByte(packed, readPos++);
            } else if (code > 128) { /* ein Byte 257-c mal */
                for (code = 257 - code; code && filled < rowBytes; code--)
                    row[filled++] = (unsigned char)GetByte(packed, readPos);
                readPos++;
            }
        }
        for (column = 0; column < draw->bmWidth; column++, pixel += 4) {
            unsigned value;
            pixel[3] = draw->bmHasMask ? (row[column >> 3] >> (7 - (column & 7))) & 1 : 1;
            if (draw->bmFormat == 3) {
                memcpy(pixel, samples + column * 3, 3);
                continue;
            }
            value = draw->bmFormat == 0
                        ? (samples[column >> 3] >> (7 - (column & 7))) & 1u
                    : draw->bmFormat == 1 ? (column & 1 ? samples[column >> 1] & 15u
                                                        : samples[column >> 1] >> 4u)
                                          : samples[column];
            if (draw->bmStencil) { /* gesetzte Punkte in Flaechenfarbe */
                GwColor code = draw->gs.areaColor;
                if (!value) pixel[3] = 0;
                GwBlend(&code, (gwByte)draw->gs.areaPercent);
                pixel[0] = code.red;
                pixel[1] = code.green;
                pixel[2] = code.blue;
            } else if (draw->bmFormat == 0)
                pixel[0] = pixel[1] = pixel[2] = value ? 0 : 255;
            else
                memcpy(pixel, draw->palette + 3 * value, 3);
        }
    }
    free(row);
}

/* Beginn einer Bitmap bei (x,y). Bitmap: Breite(2) Hoehe(2) Packung(1)
 * Art(1); mit BMT_COMPLEX folgen startScan numScans devInfo data
 * palette xres yres (je 2). Rueckgabe: fehlen noch Zeilen? */
static int ReadBitmapPart(Draw *draw, Mem bitmap, int isFirst, double x, double y)
{
    unsigned type = GetByte(bitmap, B_type), index, firstRow = 0, rowCount,
             dataOffset = 6;
    if (isFirst) {
        double scale, matrix[6];
        free(draw->bmPixels);
        draw->bmPixels = 0;
        draw->bmWidth = (int)GetWord(bitmap, B_width);
        draw->bmHeight = (int)GetWord(bitmap, B_height);
        draw->bmPacking = (int)GetByte(bitmap, B_compact);
        draw->bmFormat = type & BMT_FORMAT;
        draw->bmHasMask = type & BMT_MASK;
        draw->bmStencil = draw->bmFillOp && !draw->bmFormat;
        if (!draw->bmWidth || !draw->bmHeight || draw->bmFormat > 3 ||
            draw->bmPacking > 1 || (size_t)draw->bmWidth * draw->bmHeight > 40000000u)
            return 0;
        matrix[0] = matrix[3] = 1;
        matrix[1] = matrix[2] = 0;
        matrix[4] = x;
        matrix[5] = y;
        /* Aufloesung: 72 Punkte je Zoll sind ein Punkt je Einheit */
        if (type & BMT_COMPLEX) {
            unsigned xRes = GetWord(bitmap, B_xres), yRes = GetWord(bitmap, B_yres);
            if (xRes > 0 && xRes != 72) matrix[0] = 72.0 / xRes;
            if (yRes > 0 && yRes != 72) matrix[3] = 72.0 / yRes;
        }
        MatrixMul(draw->bmMatrix, matrix, draw->gs.matrix);
        scale = sqrt(fabs(draw->bmMatrix[0] * draw->bmMatrix[3] -
                          draw->bmMatrix[1] * draw->bmMatrix[2]));
        if (scale > 0 && 1 / scale > draw->finest) draw->finest = 1 / scale;
        if (draw->measuring) return 1;
        draw->bmPixels = calloc((size_t)draw->bmWidth * draw->bmHeight, 4);
        for (index = 0; index < 256; index++) {
            GwColor color;
            GeosColor(&color, index);
            draw->palette[3 * index] = color.red;
            draw->palette[3 * index + 1] = color.green;
            draw->palette[3 * index + 2] = color.blue;
        }
    }
    if (type & BMT_COMPLEX) {
        unsigned paletteOffset = GetWord(bitmap, B_palette);
        firstRow = GetWord(bitmap, B_startScan);
        rowCount = GetWord(bitmap, B_numScans);
        dataOffset = GetWord(bitmap, B_data);
        if ((type & BMT_PALETTE) && paletteOffset) { /* eigene Palette: Anzahl, RGB */
            unsigned colorCount = GetWord(bitmap, paletteOffset);
            for (index = 0; index < colorCount * 3 && index < 768; index++)
                draw->palette[index] =
                    (unsigned char)GetByte(bitmap, paletteOffset + 2 + index);
        }
    } else
        rowCount = (unsigned)draw->bmHeight;
    if (draw->bmPixels) {
        UnpackRows(draw, SubMem(bitmap, dataOffset, bitmap.size), (int)firstRow,
                   (int)rowCount);
        if ((int)(firstRow + rowCount) >= draw->bmHeight) PaintBitmap(draw);
    }
    return (int)(firstRow + rowCount) < draw->bmHeight && rowCount;
}

/* ---- Befehle ausfuehren ---- */

/* e = ganzer Befehl in der Form von 2.x: Nummer(1) und Daten.
 * Rueckgabe 0 = Ende. */
static int RunCommand(void *context, Mem cmd)
{
    Draw *draw = context;
    GState *gs = &draw->gs;
    double x, y;
    int op = (int)GetByte(cmd, 0);
    if (op == O_END || ++draw->commandCount > 2000000ul) return 0;
    if (op != O_SLICE) PaintBitmap(draw);
    switch (op) {
    case O_ROT:
        x = GetFixed(cmd, 1) * 3.14159265358979 / 180;
        ApplyMatrix(draw, cos(x), -sin(x), sin(x), cos(x), 0, 0);
        break;
    case O_SCALE:
        ApplyMatrix(draw, GetFixed(cmd, 1), 0, 0, GetFixed(cmd, 5), 0, 0);
        break;
    case O_TRANS:
        ApplyMatrix(draw, 1, 0, 0, 1, GetFixed(cmd, 1), GetFixed(cmd, 5));
        break;
    case O_TRANSD:
        ApplyMatrix(draw, 1, 0, 0, 1, (double)(int)GetDword(cmd, 1),
                    (double)(int)GetDword(cmd, 5));
        break;
    case O_SETX:
    case O_XFORM: /* setzen = Grundstellung, dann anwenden */
        if (op == O_SETX) memcpy(gs->matrix, draw->start.matrix, sizeof gs->matrix);
        ApplyMatrix(draw, GetFixed(cmd, 1), GetFixed(cmd, 5), GetFixed(cmd, 9),
                    GetFixed(cmd, 13),
                    (double)(int)GetDword(cmd, 19) + GetWord(cmd, 17) / 65536.0,
                    (double)(int)GetDword(cmd, 25) + GetWord(cmd, 23) / 65536.0);
        break;
    case O_NULLX:
    case O_DEFX: memcpy(gs->matrix, draw->start.matrix, sizeof gs->matrix); break;
    case O_SAVEX:
        if (draw->matrixDepth < 16)
            memcpy(draw->savedMatrices[draw->matrixDepth++], gs->matrix,
                   sizeof gs->matrix);
        break;
    case O_RESTX:
        if (draw->matrixDepth)
            memcpy(gs->matrix, draw->savedMatrices[--draw->matrixDepth],
                   sizeof gs->matrix);
        break;
    case O_SAVE:
        if (draw->stateDepth < 16) draw->savedStates[draw->stateDepth++] = *gs;
        break;
    case O_REST:
        if (draw->stateDepth) *gs = draw->savedStates[--draw->stateDepth];
        break;
    case O_MOVE: MoveTo(draw, GetSigned(cmd, 1), GetSigned(cmd, 3)); break;
    case O_RMOVE:
        GetPen(draw, &x, &y);
        MoveTo(draw, x + GetFixed(cmd, 1), y + GetFixed(cmd, 5));
        break;
    case O_LINE:
        StrokeLine(draw, GetSigned(cmd, 1), GetSigned(cmd, 3), GetSigned(cmd, 5),
                   GetSigned(cmd, 7));
        MoveTo(draw, GetSigned(cmd, 5), GetSigned(cmd, 7));
        break;
    case O_LINETO:
        GetPen(draw, &x, &y);
        StrokeLine(draw, x, y, GetSigned(cmd, 1), GetSigned(cmd, 3));
        MoveTo(draw, GetSigned(cmd, 1), GetSigned(cmd, 3));
        break;
    case O_RLINETO:
        GetPen(draw, &x, &y);
        StrokeLine(draw, x, y, x + GetFixed(cmd, 1), y + GetFixed(cmd, 5));
        MoveTo(draw, x + GetFixed(cmd, 1), y + GetFixed(cmd, 5));
        break;
    case O_HLINE:
        StrokeLine(draw, GetSigned(cmd, 1), GetSigned(cmd, 3), GetSigned(cmd, 5),
                   GetSigned(cmd, 3));
        break;
    case O_VLINE:
        StrokeLine(draw, GetSigned(cmd, 1), GetSigned(cmd, 3), GetSigned(cmd, 1),
                   GetSigned(cmd, 5));
        break;
    case O_HLINETO:
        GetPen(draw, &x, &y);
        StrokeLine(draw, x, y, GetSigned(cmd, 1), y);
        MoveTo(draw, GetSigned(cmd, 1), y);
        break;
    case O_VLINETO:
        GetPen(draw, &x, &y);
        StrokeLine(draw, x, y, x, GetSigned(cmd, 1));
        MoveTo(draw, x, GetSigned(cmd, 1));
        break;
    case O_POLYLINE: DrawPolygon(draw, cmd, 3, GetWord(cmd, 1), 0, 0); break;
    case O_POLYGON: DrawPolygon(draw, cmd, 3, GetWord(cmd, 1), 0, 1); break;
    case O_FPOLY: DrawPolygon(draw, cmd, 4, GetWord(cmd, 1), 1, 1); break;
    case O_RECT:
        DrawRect(draw, GetSigned(cmd, 1), GetSigned(cmd, 3), GetSigned(cmd, 5),
                 GetSigned(cmd, 7), 0);
        break;
    case O_FRECT:
        DrawRect(draw, GetSigned(cmd, 1), GetSigned(cmd, 3), GetSigned(cmd, 5),
                 GetSigned(cmd, 7), 1);
        break;
    case O_RECTTO:
    case O_FRECTTO:
        GetPen(draw, &x, &y);
        DrawRect(draw, x, y, GetSigned(cmd, 1), GetSigned(cmd, 3), op == O_FRECTTO);
        break;
    /* abgerundete Ecken werden eckig */
    case O_RRECT:
    case O_FRRECT:
        DrawRect(draw, GetSigned(cmd, 3), GetSigned(cmd, 5), GetSigned(cmd, 7),
                 GetSigned(cmd, 9), op == O_FRRECT);
        break;
    case O_ELLIPSE:
        DrawEllipse(draw, GetSigned(cmd, 1), GetSigned(cmd, 3), GetSigned(cmd, 5),
                    GetSigned(cmd, 7), 0);
        break;
    case O_FELLIPSE:
        DrawEllipse(draw, GetSigned(cmd, 1), GetSigned(cmd, 3), GetSigned(cmd, 5),
                    GetSigned(cmd, 7), 1);
        break;
    case O_LCOL:
        gs->lineColor.red = (gwByte)GetByte(cmd, 1);
        gs->lineColor.green = (gwByte)GetByte(cmd, 2);
        gs->lineColor.blue = (gwByte)GetByte(cmd, 3);
        break;
    case O_ACOL:
        gs->areaColor.red = (gwByte)GetByte(cmd, 1);
        gs->areaColor.green = (gwByte)GetByte(cmd, 2);
        gs->areaColor.blue = (gwByte)GetByte(cmd, 3);
        break;
    case O_LIDX: GeosColor(&gs->lineColor, GetByte(cmd, 1)); break;
    case O_AIDX: GeosColor(&gs->areaColor, GetByte(cmd, 1)); break;
    case O_LMASK: gs->linePercent = GwMaskPercent((gwByte)GetByte(cmd, 1)); break;
    case O_AMASK: gs->areaPercent = GwMaskPercent((gwByte)GetByte(cmd, 1)); break;
    case O_LWIDTH: gs->lineWidth = GetFixed(cmd, 1); break;
    case O_LATTR:
    case O_AATTR: { /* Flag, rot/Index, gruen, blau, Maske */
        GwColor color;
        if (GetByte(cmd, 1) == 0x80) {
            color.red = (gwByte)GetByte(cmd, 2);
            color.green = (gwByte)GetByte(cmd, 3);
            color.blue = (gwByte)GetByte(cmd, 4);
        } else
            GeosColor(&color, GetByte(cmd, 2));
        if (op == O_AATTR) {
            gs->areaColor = color;
            gs->areaPercent = GwMaskPercent((gwByte)GetByte(cmd, 5));
        } else {
            gs->lineColor = color;
            gs->linePercent = GwMaskPercent((gwByte)GetByte(cmd, 5));
            gs->lineWidth = GetFixed(cmd, 10);
        }
        break;
    }
    /* GrFillBitmap nimmt fuer einfarbige Bitmaps die Flaechenfarbe,
     * GrDrawBitmap Schwarz und Weiss; 1.x kannte nur das erste */
    case O_FBM:
    case O_BM:
        draw->bmFillOp = draw->isOld || op == O_FBM;
        ReadBitmapPart(draw, SubMem(cmd, 7, GetWord(cmd, 5)), 1, GetSigned(cmd, 1),
                       GetSigned(cmd, 3));
        break;
    case O_FBMCP:
    case O_BMCP:
        draw->bmFillOp = draw->isOld || op == O_FBMCP;
        GetPen(draw, &x, &y);
        ReadBitmapPart(draw, SubMem(cmd, 3, GetWord(cmd, 1)), 1, x, y);
        break;
    case O_SLICE: ReadBitmapPart(draw, SubMem(cmd, 3, GetWord(cmd, 1)), 0, 0, 0); break;
    }
    return 1;
}

/* ---- GString von 1.x ---- */

/* 1.x-Nummer -> 2.x-Nummer und Laenge der Daten; -1 = Laenge steht im
 * Befehl. O_SKIP = ueberlesen. */
/* clang-format off */
static const struct { unsigned char op; signed char len; } oldCommands[90] = {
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
/* clang-format on */

/* Die Bloecke der Kette (naechster(2) Laenge(2) Daten) zu einem Strom
 * verbinden und Befehl fuer Befehl in die Form von 2.x bringen */
static void PlayOldGString(Draw *draw, unsigned blockHandle)
{
    unsigned char *stream = 0, *cmdBytes;
    size_t length = 0, capacity = 0, pos = 0;
    int guard = 0;
    Mem streamMem;
    while (blockHandle && guard++ < 4000) {
        Mem block = GetVMBlock(&draw->doc->file, blockHandle);
        Mem payload = SubMem(block, 4, GetWord(block, 2) > 4 ? GetWord(block, 2) - 4 : 0);
        stream = GrowArray(stream, &capacity, length + payload.size + 1, 1);
        memcpy(stream + length, payload.data, payload.size);
        length += payload.size;
        blockHandle = GetWord(block, 0);
        if (!block.size) break;
    }
    if (!stream) return;
    streamMem.data = stream;
    streamMem.size = length;
    cmdBytes = malloc(70000);
    while (cmdBytes && pos < length) {
        unsigned oldOp = stream[pos++], index, dataLen;
        int newOp, moreParts = 0;
        Mem cmd;
        if (oldOp >= 90) break;
        newOp = oldCommands[oldOp].op;
        if (oldCommands[oldOp].len >= 0)
            dataLen = (unsigned)oldCommands[oldOp].len;
        else
            switch (oldOp) {
            case 1:
            case 32: dataLen = 2 + GetWord(streamMem, pos); break; /* Kommentar, Text */
            case 3: dataLen = 4 + GetWord(streamMem, pos + 2); break; /* Escape */
            case 31:
                dataLen = 6 + GetWord(streamMem, pos + 4);
                break; /* Text an Stelle */
            case 25: dataLen = 6 + GetWord(streamMem, pos + 4); break; /* Bitmap */
            case 26: dataLen = 2 + GetWord(streamMem, pos); break;
            case 35:
            case 39: dataLen = 2 + 4 * GetWord(streamMem, pos); break; /* Vielecke */
            case 38:
            case 45:
                dataLen = 3 + 4 * GetWord(streamMem, pos + 1);
                break; /* erst ein Flagbyte */
            case 84: dataLen = 3 + 2 * GetWord(streamMem, pos + 1); break;
            default: dataLen = 0;
            }
        if (dataLen > length - pos) dataLen = (unsigned)(length - pos);
        if (dataLen > 69000) break;
        cmdBytes[0] = (unsigned char)newOp;
        memcpy(cmdBytes + 1, stream + pos, dataLen);
        cmd.data = cmdBytes;
        cmd.size = 1 + dataLen;
        /* abweichender Aufbau */
        if (oldOp == 45) {
            cmdBytes[1] = stream[pos + 1];
            cmdBytes[2] = stream[pos + 2];
            cmdBytes[3] = stream[pos];
        }
        if (oldOp == 10 || oldOp == 11) { /* Versatz: WWFixed -> DWFixed */
            for (index = 0; index < 2; index++) {
                unsigned char *target = cmdBytes + 17 + index * 6;
                memcpy(target, stream + pos + 16 + index * 4, 4);
                target[4] = target[5] = target[3] & 0x80 ? 0xff : 0;
            }
            cmd.size = 29;
        }
        if (oldOp == 53) {
            cmdBytes[1] = cmdBytes[2] = 0;
            cmdBytes[3] = stream[pos];
            cmdBytes[4] = stream[pos + 1];
            cmd.size = 5;
        }
        if (oldOp == 48) { /* ganze Zahlen -> WWFixed */
            cmdBytes[1] = cmdBytes[2] = cmdBytes[5] = cmdBytes[6] = 0;
            cmdBytes[3] = stream[pos];
            cmdBytes[4] = stream[pos + 1];
            cmdBytes[7] = stream[pos + 2];
            cmdBytes[8] = stream[pos + 3];
            cmd.size = 9;
        }
        if (oldOp == 56 || oldOp == 62) { /* Farbflag 0 = Index, sonst RGB */
            cmdBytes[1] = stream[pos] ? 0x80 : 0;
            cmdBytes[5] = stream[pos + 5]; /* Maske steht hinter der Farbabbildung */
            if (oldOp == 56) {
                cmdBytes[10] = cmdBytes[11] = 0;
                cmdBytes[12] = stream[pos + 6];
                cmdBytes[13] = stream[pos + 7];
                cmd.size = 14;
            }
        }
        if (oldOp == 25 || oldOp == 26) {
            size_t bitmapPos = pos + (oldOp == 25 ? 6 : 2);
            if (GetByte(streamMem, bitmapPos + 5) & 8)
                moreParts = GetWord(streamMem, bitmapPos + 6) +
                                GetWord(streamMem, bitmapPos + 8) <
                            GetWord(streamMem, bitmapPos + 2);
        }
        pos += dataLen;
        if (newOp == O_END) break;
        if (newOp == O_SKIP) continue;
        if (!RunCommand(draw, cmd)) break;
        /* weitere Stuecke der Bitmap: nur Laenge(2) und Daten */
        while (moreParts && pos + 2 < length) {
            dataLen = GetWord(streamMem, pos);
            if (dataLen < 20 || dataLen > length - pos - 2 || dataLen > 69000) {
                pos = length;
                break;
            }
            cmdBytes[0] = O_SLICE;
            memcpy(cmdBytes + 1, stream + pos, dataLen + 2);
            cmd.data = cmdBytes;
            cmd.size = dataLen + 3;
            RunCommand(draw, cmd);
            moreParts = GetByte(cmd, 8) & 8 &&
                        GetWord(cmd, 9) + GetWord(cmd, 11) < GetWord(cmd, 5);
            pos += dataLen + 2;
        }
    }
    free(cmdBytes);
    free(stream);
}

/* ---- PNG ---- */

/* Zahl mit vier Bytes, hoechstes zuerst (PNG) */
static void PutBigEndian(unsigned char *target, unsigned long value)
{
    target[0] = (unsigned char)(value >> 24);
    target[1] = (unsigned char)(value >> 16);
    target[2] = (unsigned char)(value >> 8);
    target[3] = (unsigned char)value;
}

/* einen PNG-Abschnitt schreiben: Laenge, Name, Daten, Pruefsumme.
 * Rueckgabe: seine Groesse */
static size_t PngChunk(unsigned char *target, const char *id, const unsigned char *data,
                       size_t size)
{
    PutBigEndian(target, (unsigned long)size);
    memcpy(target + 4, id, 4);
    if (size) memmove(target + 8, data, size);
    PutBigEndian(target + 8 + size, crc32(0, target + 4, (uInt)(size + 4)));
    return size + 12;
}
/* seen = Deckung je Punkt oder 0 */
static unsigned char *WritePng(const unsigned char *pixels, const unsigned char *painted,
                               int width, int height, size_t *size)
{
    size_t pixelBytes = painted ? 4 : 3, rowBytes = (size_t)width * pixelBytes + 1,
           length = 8;
    uLongf packedSize = compressBound((uLong)(rowBytes * height));
    unsigned char *rows = malloc(rowBytes * height), *packed = malloc(packedSize),
                  *png = malloc(packedSize + 100), header[13];
    int rowNo, column;
    if (!rows || !packed || !png) {
        free(rows);
        free(packed);
        free(png);
        return 0;
    }
    for (rowNo = 0; rowNo < height; rowNo++) { /* Filter 0: Zeile unveraendert */
        rows[rowBytes * rowNo] = 0;
        if (!painted)
            memcpy(rows + rowBytes * rowNo + 1, pixels + (rowBytes - 1) * rowNo,
                   rowBytes - 1);
        else
            for (column = 0; column < width; column++) {
                size_t index = (size_t)rowNo * width + column;
                memcpy(rows + rowBytes * rowNo + 1 + column * 4, pixels + index * 3, 3);
                rows[rowBytes * rowNo + 4 + column * 4] = painted[index];
            }
    }
    compress2(packed, &packedSize, rows, (uLong)(rowBytes * height), 9);
    memcpy(png, "\211PNG\r\n\032\n", 8);
    PutBigEndian(header, (unsigned long)width);
    PutBigEndian(header + 4, (unsigned long)height);
    header[8] = 8;
    header[9] = painted ? 6 : 2;
    header[10] = header[11] = header[12] = 0;
    length += PngChunk(png + length, "IHDR", header, 13);
    length += PngChunk(png + length, "IDAT", packed, packedSize);
    length += PngChunk(png + length, "IEND", header, 0);
    free(rows);
    free(packed);
    *size = length;
    return png;
}

/* ---- Einstieg ---- */

/* HugeBitmap: HugeArray mit einer Bildzeile je Element, die Bitmap-
 * Angaben stehen hinter dem Kopf (28 Bytes) des ersten Blocks */
static int ReadHugeRow(void *context, Mem row)
{
    Draw *draw = context;
    if (!draw->bmPixels || draw->nextRow >= draw->bmHeight) return 0;
    UnpackRows(draw, row, draw->nextRow++, 1);
    return 1;
}

/* Eine HugeBitmap zeichnen. Ihr Kopf wird in die Form einer einfachen
 * Bitmap gebracht, dann folgen die Zeilen. */
static void PlayHuge(Draw *draw, unsigned block)
{
    Mem bitmap = SubMem(GetVMBlock(&draw->doc->file, block), 0x1c, 0xffff);
    unsigned char header[20 + 2 + 768];
    unsigned type = GetByte(bitmap, 5), paletteOffset = GetWord(bitmap, 14), index;
    Mem headerMem;
    if (bitmap.size < 20) return;
    memset(header, 0, sizeof header);
    for (index = 0; index < 20; index++)
        header[index] = (unsigned char)GetByte(bitmap, index);
    header[6] = header[7] = header[8] = header[9] = 0; /* noch keine Zeilen */
    header[12] = (unsigned char)(sizeof header & 255);
    header[13] = (unsigned char)(sizeof header >> 8);
    header[14] = header[15] = 0;
    if ((type & 0x40) && paletteOffset) {
        header[14] = 20;
        for (index = 0; index < 770; index++)
            header[20 + index] = (unsigned char)GetByte(bitmap, paletteOffset + index);
    }
    headerMem.data = header;
    headerMem.size = sizeof header;
    draw->bmFillOp = 0;
    ReadBitmapPart(draw, headerMem, 1, 0, 0);
    draw->nextRow = 0;
    if (!draw->measuring) ForEachHugeElement(&draw->doc->file, block, ReadHugeRow, draw);
}

/* Grafik einmal abspielen, zum Messen oder zum Zeichnen */
static void PlayGraphic(Draw *draw, const DocGraphic *graphic, double scale)
{
    static const GwColor black = {0, 0, 0};
    double matrix[6];
    memset(&draw->gs, 0, sizeof draw->gs);
    draw->gs.areaColor = draw->gs.lineColor = black;
    draw->gs.areaPercent = draw->gs.linePercent = 100;
    draw->gs.lineWidth = 1;
    draw->stateDepth = draw->matrixDepth = 0;
    draw->commandCount = 0;
    matrix[0] = matrix[3] = scale;
    matrix[1] = matrix[2] = matrix[4] = matrix[5] = 0;
    MatrixMul(draw->gs.matrix, graphic->matrix,
              matrix); /* wie DrawGraphicGString in GEOS */
    ApplyMatrix(draw, 1, 0, 0, 1, graphic->offsetX, graphic->offsetY);
    MoveTo(draw, 0, 0);
    draw->start = draw->gs;
    if (graphic->isHugeBitmap)
        PlayHuge(draw, graphic->block);
    else if (graphic->isOld)
        PlayOldGString(draw, graphic->block);
    else
        ForEachHugeElement(&draw->doc->file, graphic->block, RunCommand, draw);
    PaintBitmap(draw);
}

/* Einstieg: Grafik in passender Aufloesung zeichnen und als PNG liefern */
unsigned char *ImagePng(Doc *doc, const DocGraphic *graphic, size_t *size)
{
    Draw draw;
    int scale;
    unsigned char *png;
    memset(&draw, 0, sizeof draw);
    draw.doc = doc;
    draw.isOld = graphic->isOld;
    draw.measuring = 1;
    PlayGraphic(&draw, graphic, 1);
    scale = (int)ceil(draw.finest - 0.05); /* Bitmap-Punkte erhalten */
    if (scale < 1) scale = 1;
    if (draw.hasVector && scale < 2) scale = 2;
    if (scale > 4) scale = 4;
    draw.width = graphic->info.width * scale;
    draw.height = graphic->info.height * scale;
    if (draw.width < 1 || draw.height < 1 || (size_t)draw.width * draw.height > 60000000u)
        return 0;
    draw.pixels = malloc((size_t)draw.width * draw.height * 3);
    if (!draw.pixels) return 0;
    memset(draw.pixels, 255, (size_t)draw.width * draw.height * 3);
    if (graphic->transparent)
        draw.painted = calloc((size_t)draw.width, (size_t)draw.height);
    draw.measuring = 0;
    PlayGraphic(&draw, graphic, scale);
    png = WritePng(draw.pixels, draw.painted, draw.width, draw.height, size);
    free(draw.pixels);
    free(draw.painted);
    return png;
}
