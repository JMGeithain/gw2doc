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
enum {
    G_RECT = 7,
    G_RRECT,
    G_ELLIPSE,
    G_LINE,
    G_ARC,
    G_GSTRING,
    G_GROUP,
    G_BITMAP = 16,
    G_SPLINE = 18,
    G_TEXT = 20,
    G_TEXTLAST = 22,
    W_WRAPFRAME = 7
};

typedef struct {
    Doc *doc;
    Mem areaAttrs, lineAttrs; /* Tabellen der Flaechen- und Linienattribute */
    int part;                 /* GW_HEADER oder GW_BODY */
    int group, groupCount;    /* laufende Gruppe, Zaehler */
    int page;                 /* Seite der Gruppe */
    unsigned long loopGuard;  /* gegen Ringe in beschaedigten Dateien */
} ShapeReader;

/* r = a gefolgt von b (Zeilenvektoren wie in GEOS) */
static void MatrixProduct(double *result, const double *first, const double *second)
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

/* Punkt mit einer Matrix umrechnen */
static void TransformXY(const double *matrix, double *x, double *y)
{
    double newX = *x * matrix[0] + *y * matrix[2] + matrix[4];
    *y = *x * matrix[1] + *y * matrix[3] + matrix[5];
    *x = newX;
}

/* neues, leeres Objekt am Ende der Liste (gilt bis zum naechsten Aufruf) */
static GwShape *NewShape(ShapeReader *reader, int kind)
{
    ShapeList *list = &reader->doc->shapes[reader->part == GW_BODY];
    GwShape *shape;
    list->shapes =
        GrowArray(list->shapes, &list->capacity, list->count + 1, sizeof *shape);
    shape = &list->shapes[list->count++];
    memset(shape, 0, sizeof *shape);
    shape->kind = kind;
    shape->group = reader->group;
    shape->opacity = 100;
    shape->graphicToken = GW_NONE;
    return shape;
}

/* ---- Umrisse ---- */

/* Schritt an einen Umriss haengen. Die Kapazitaet waechst mit den
 * Zweierpotenzen, darum muss sie nicht gespeichert werden. */
static void AddStep(GwShape *shape, char command, double x1, double y1, double x2,
                    double y2, double x3, double y3)
{
    size_t capacity = (size_t)shape->stepCount;
    GwStep *step;
    if (!(shape->stepCount & (shape->stepCount - 1)) ||
        !shape->stepCount) { /* 1, 2, 4, 8 ... */
        capacity = shape->stepCount ? (size_t)shape->stepCount * 2 : 1;
        step = realloc(shape->steps, capacity * sizeof *step);
        if (!step) {
            fputs("Zu wenig Speicher.\n", stderr);
            exit(3);
        }
        shape->steps = step;
    }
    step = &shape->steps[shape->stepCount++];
    step->command = command;
    step->coord[0] = x1;
    step->coord[1] = y1;
    step->coord[2] = x2;
    step->coord[3] = y2;
    step->coord[4] = x3;
    step->coord[5] = y3;
}

/* Kurzformen: Umriss beginnen, Linie ziehen, schliessen */
static void StartAt(GwShape *s, double x, double y) { AddStep(s, 'M', x, y, 0, 0, 0, 0); }
static void LineTo(GwShape *s, double x, double y) { AddStep(s, 'L', x, y, 0, 0, 0, 0); }
static void ClosePath(GwShape *s) { AddStep(s, 'Z', 0, 0, 0, 0, 0, 0); }

/* Ellipsenbogen um (cx,cy) von Winkel a bis b (Bogenmass), in Stuecken
 * von hoechstens 90 Grad als Bezierkurven */
static void ArcTo(GwShape *shape, double centerX, double centerY, double radiusX,
                  double radiusY, double angle, double endAngle)
{
    int pieces = (int)ceil(fabs(endAngle - angle) / (PI / 2) - 1e-6), pieceNo;
    double handle, delta;
    if (pieces < 1) return;
    delta = (endAngle - angle) / pieces;
    handle = 4.0 / 3 * tan(delta / 4);
    for (pieceNo = 0; pieceNo < pieces; pieceNo++, angle += delta)
        AddStep(shape, 'C', centerX + radiusX * (cos(angle) - handle * sin(angle)),
                centerY + radiusY * (sin(angle) + handle * cos(angle)),
                centerX + radiusX * (cos(angle + delta) + handle * sin(angle + delta)),
                centerY + radiusY * (sin(angle + delta) - handle * cos(angle + delta)),
                centerX + radiusX * cos(angle + delta),
                centerY + radiusY * sin(angle + delta));
}

/* Rechteck, bei radius > 0 mit runden Ecken. halfWidth und halfHeight
 * kommen als ganze Breite und Hoehe und werden hier halbiert. */
static void RectPath(GwShape *shape, double halfWidth, double halfHeight, double radius)
{
    halfWidth = fabs(halfWidth) / 2;
    halfHeight = fabs(halfHeight) / 2;
    if (radius > halfWidth) radius = halfWidth;
    if (radius > halfHeight) radius = halfHeight;
    if (radius < 0.01) {
        StartAt(shape, -halfWidth, -halfHeight);
        LineTo(shape, halfWidth, -halfHeight);
        LineTo(shape, halfWidth, halfHeight);
        LineTo(shape, -halfWidth, halfHeight);
    } else {
        StartAt(shape, radius - halfWidth, -halfHeight);
        LineTo(shape, halfWidth - radius, -halfHeight);
        ArcTo(shape, halfWidth - radius, radius - halfHeight, radius, radius, -PI / 2, 0);
        LineTo(shape, halfWidth, halfHeight - radius);
        ArcTo(shape, halfWidth - radius, halfHeight - radius, radius, radius, 0, PI / 2);
        LineTo(shape, radius - halfWidth, halfHeight);
        ArcTo(shape, radius - halfWidth, halfHeight - radius, radius, radius, PI / 2, PI);
        LineTo(shape, -halfWidth, radius - halfHeight);
        ArcTo(shape, radius - halfWidth, radius - halfHeight, radius, radius, PI,
              PI * 1.5);
    }
    ClosePath(shape);
}
/* Bogen; das Objekt fuellt genau das Rechteck, das der Bogen (beim
 * Tortenstueck samt Mitte) braucht. type: 0 offen, 1 Sehne, 2 Torte */
static void ArcPath(GwShape *shape, double width, double height, int closeType,
                    double startAngle, double endAngle)
{
    double left = 1e9, top = 1e9, right = -1e9, bottom = -1e9, angle, scaleX, scaleY,
           centerX, centerY;
    int index, degrees;
    startAngle = fmod(startAngle, 360);
    endAngle = fmod(endAngle, 360);
    if (endAngle <= startAngle) endAngle += 360;
    degrees = (int)ceil(endAngle - startAngle);
    for (index = 0; index <= degrees + 1; index++) { /* Grenzen aus Punkten je Grad */
        double x, y;
        angle =
            index > degrees ? 0 : startAngle + (endAngle - startAngle) * index / degrees;
        x = index > degrees ? 0 : cos(angle * PI / 180);
        y = index > degrees ? 0 : -sin(angle * PI / 180);
        if (index > degrees && closeType != 2) break;
        if (x < left) left = x;
        if (x > right) right = x;
        if (y < top) top = y;
        if (y > bottom) bottom = y;
    }
    scaleX = right - left > 1e-6 ? width / (right - left) : 0;
    scaleY = bottom - top > 1e-6 ? height / (bottom - top) : 0;
    centerX = -(left + right) / 2 * scaleX;
    centerY = -(top + bottom) / 2 * scaleY;
    StartAt(shape, centerX + scaleX * cos(startAngle * PI / 180),
            centerY - scaleY * sin(startAngle * PI / 180));
    ArcTo(shape, centerX, centerY, scaleX, scaleY, -startAngle * PI / 180,
          -endAngle * PI / 180);
    if (closeType == 2) LineTo(shape, centerX, centerY);
    if (closeType) ClosePath(shape);
}

/* Kurve aus der Spline-Bibliothek: Folge aus Ankerpunkten, dazwischen
 * wahlweise "naechster" und "voriger" Stuetzpunkt. Fehlt einer, gilt
 * der Ankerpunkt selbst. Lage ab der linken oberen Ecke. */
static void SplinePath(ShapeReader *reader, GwShape *shape, Mem block, Mem spline,
                       double width, double height)
{
    unsigned visPart = GetWord(spline, OBJ_part),
             flags = GetByte(spline, visPart + VSI_state), index, count;
    double boundsWidth =
               GetSigned(spline, visPart + OBJ_part) - GetSigned(spline, visPart),
           boundsHeight = GetSigned(spline, visPart + 6) - GetSigned(spline, visPart + 2);
    double scaleX, scaleY, anchorX = 0, anchorY = 0, nextX = 0, nextY = 0, prevX = 0,
                           prevY = 0;
    double firstX = 0, firstY = 0, firstPrevX = 0, firstPrevY = 0;
    int started = 0, hasPrev = 0, hasFirstPrev = 0;
    Mem points = block;
    index = GetWord(spline, visPart + VSI_lmemBlock); /* VSI_lmemBlock */
    if (index)
        points = GetVMBlock(&reader->doc->file,
                            index & 0xf000 ? (index & 0xfff) * 12 + 0x20 : index);
    points = GetChunk(points, GetWord(spline, visPart + VSI_points));
    count = ArrayCount(points);
    if (boundsWidth <= 0) boundsWidth = 1;
    if (boundsHeight <= 0) boundsHeight = 1;
    scaleX = width / boundsWidth;
    scaleY = height / boundsHeight;
    for (index = 0; index < count; index++) {
        Mem point = ArrayElem(points, index);
        double x, y;
        unsigned info = GetByte(point, SPS_info);
        if (point.size < SPS_SIZE) break;
        x = (GetSigned(point, SPS_x) + GetByte(point, SPS_xFrac) / 256.0 -
             boundsWidth / 2) *
            scaleX;
        y = (GetSigned(point, SPS_y) + GetByte(point, SPS_yFrac) / 256.0 -
             boundsHeight / 2) *
            scaleY;
        if (info & PIF_CONTROL) {
            if (info & PIF_PREV) {
                prevX = x;
                prevY = y;
                hasPrev = 1;
            } else {
                nextX = x;
                nextY = y;
            }
            continue;
        }
        if (!hasPrev) {
            prevX = x;
            prevY = y;
        }
        if (!started) {
            StartAt(shape, x, y);
            firstX = x;
            firstY = y;
            firstPrevX = prevX;
            firstPrevY = prevY;
            hasFirstPrev = hasPrev;
        } else if (nextX == anchorX && nextY == anchorY && !hasPrev)
            LineTo(shape, x, y);
        else
            AddStep(shape, 'C', nextX, nextY, prevX, prevY, x, y);
        started = 1;
        hasPrev = 0;
        anchorX = nextX = x;
        anchorY = nextY = y;
    }
    if (started && (flags & SS_CLOSED)) {
        if (hasPrev) {
            firstPrevX = prevX;
            firstPrevY = prevY;
            hasFirstPrev = 1;
        }
        if (nextX != anchorX || nextY != anchorY || hasFirstPrev)
            AddStep(shape, 'C', nextX, nextY, firstPrevX, firstPrevY, firstX, firstY);
        ClosePath(shape);
    }
}

/* Umriss auf die Seite bringen und seine Grenzen bestimmen */
static double BezierAt(double start, double control1, double control2, double end,
                       double t)
{
    double rest = 1 - t;
    return rest * rest * rest * start + 3 * rest * rest * t * control1 +
           3 * rest * t * t * control2 + t * t * t * end;
}

/* Umriss mit matrix auf die Seite bringen, seine Grenzen bestimmen.
 * Rueckgabe 0 = liegt weit ausserhalb, vermutlich beschaedigt. */
static int PlaceOnPage(GwShape *shape, const double *matrix)
{
    double low[2] = {1e9, 1e9}, high[2] = {-1e9, -1e9}, current[2] = {0, 0};
    int stepNo, index, sample;
    for (stepNo = 0; stepNo < shape->stepCount; stepNo++) {
        GwStep *step = &shape->steps[stepNo];
        int points = step->command == 'Z' ? 0 : step->command == 'C' ? 3 : 1;
        for (index = 0; index < points; index++)
            TransformXY(matrix, &step->coord[2 * index], &step->coord[2 * index + 1]);
        for (index = 0; index < 2 && points; index++) {
            double value = step->coord[2 * (points - 1) + index];
            if (value < low[index]) low[index] = value;
            if (value > high[index]) high[index] = value;
            for (sample = 1; points == 3 && sample < 16; sample++) {
                double curve = BezierAt(current[index], step->coord[index],
                                        step->coord[2 + index], value, sample / 16.0);
                if (curve < low[index]) low[index] = curve;
                if (curve > high[index]) high[index] = curve;
            }
            current[index] = value;
        }
    }
    shape->x = low[0];
    shape->y = low[1];
    shape->width = high[0] - low[0];
    shape->height = high[1] - low[1];
    return high[0] >= low[0] && fabs(low[0]) < 20000 && fabs(high[0]) < 20000 &&
           shape->height < 20000;
}

/* ---- Attribute ---- */

/* back = Hintergrund eines Textrahmens: nur die zweite Farbe zaehlt */
static void ReadAreaAttr(ShapeReader *reader, GwShape *shape, unsigned token,
                         int isTextFrame)
{
    Mem attr = ArrayElem(reader->areaAttrs, token);
    int transparent;
    if (attr.size < 0x11) return;
    transparent = GetByte(attr, GOBAAE_areaInfo) & 1; /* GOAAIR_TRANSPARENT */
    shape->fillColor.red = (gwByte)GetByte(attr, GOBAAE_r);
    shape->fillColor.green = (gwByte)GetByte(attr, GOBAAE_g);
    shape->fillColor.blue = (gwByte)GetByte(attr, GOBAAE_b);
    shape->endColor.red = (gwByte)GetByte(attr, GOBAAE_backR);
    shape->endColor.green = (gwByte)GetByte(attr, GOBAAE_backG);
    shape->endColor.blue = (gwByte)GetByte(attr, GOBAAE_backB);
    if (isTextFrame) {
        if (!transparent) {
            shape->fill = 1;
            shape->fillColor = shape->endColor;
        }
        return;
    }
    shape->opacity = GwMaskPercent((gwByte)GetByte(attr, GOBAAE_mask));
    /* Schraffuren und Muster: als halb gedeckte Flaeche */
    if (GetByte(attr, GOBAAE_pattern) && shape->opacity) shape->opacity = 50;
    if (GetByte(attr, GOBAAE_aaeType) == GOAAET_GRADIENT && shape->opacity) {
        shape->gradient = (int)GetByte(attr, GOGAAE_type);
        shape->endColor.red = (gwByte)GetByte(attr, GOGAAE_endR);
        shape->endColor.green = (gwByte)GetByte(attr, GOGAAE_endG);
        shape->endColor.blue = (gwByte)GetByte(attr, GOGAAE_endB);
        shape->fill = shape->gradient >= 1 && shape->gradient <= 4 ? 2 : 1;
        return;
    }
    if (!transparent && shape->opacity < 100) { /* deckender Hintergrund: mischen */
        int percent = shape->opacity;
        shape->fillColor.red = (gwByte)((shape->fillColor.red * percent +
                                         shape->endColor.red * (100 - percent)) /
                                        100);
        shape->fillColor.green = (gwByte)((shape->fillColor.green * percent +
                                           shape->endColor.green * (100 - percent)) /
                                          100);
        shape->fillColor.blue = (gwByte)((shape->fillColor.blue * percent +
                                          shape->endColor.blue * (100 - percent)) /
                                         100);
        shape->opacity = 100;
    }
    shape->fill = shape->opacity > 0;
}

/* Linie: Farbe, Breite (mit scale gestreckt), Strichart, Pfeile */
static void ReadLineAttr(ShapeReader *reader, GwShape *shape, unsigned token,
                         double scale)
{
    Mem attr = ArrayElem(reader->lineAttrs, token);
    if (attr.size < 0x18 || !GwMaskPercent((gwByte)GetByte(attr, GOBLAE_mask))) return;
    shape->hasLine = 1;
    shape->lineColor.red = (gwByte)GetByte(attr, GOBLAE_r);
    shape->lineColor.green = (gwByte)GetByte(attr, GOBLAE_g);
    shape->lineColor.blue = (gwByte)GetByte(attr, GOBLAE_b);
    GwBlend(&shape->lineColor, GwMaskPercent((gwByte)GetByte(attr, GOBLAE_mask)));
    shape->lineWidth = GetFixed(attr, GOBLAE_width) * scale;
    if (shape->lineWidth < 0.25) shape->lineWidth = 0.25; /* Haarlinie */
    if (shape->lineWidth > 200) shape->lineWidth = 200;
    shape->dash = GetByte(attr, GOBLAE_style) <= 4 ? (int)GetByte(attr, GOBLAE_style) : 0;
    shape->arrows = (GetByte(attr, GOBLAE_lineInfo) & GOLAIR_ARROW_START ? 1 : 0) |
                    (GetByte(attr, GOBLAE_lineInfo) & GOLAIR_ARROW_END ? 2 : 0);
}

/* ---- Bild und Textrahmen ---- */

/* Zeichnung mit den Massen bw x bh ab (0,0), Matrix m zur Seite: als
 * Bild von der Groesse ihres umschliessenden Rechtecks */
static void AddPicture(ShapeReader *reader, DocGraphic *graphic, const double *matrix,
                       double width, double height)
{
    double left = 1e9, top = 1e9, right = -1e9, bottom = -1e9;
    GwShape *shape;
    int corner;
    for (corner = 0; corner < 4; corner++) {
        double x = corner & 1 ? width : 0, y = corner & 2 ? height : 0;
        TransformXY(matrix, &x, &y);
        if (x < left) left = x;
        if (x > right) right = x;
        if (y < top) top = y;
        if (y > bottom) bottom = y;
    }
    if (!(right - left < 5000 && bottom - top < 5000 && fabs(left) < 20000)) return;
    shape = NewShape(reader, GWS_PICTURE);
    shape->x = left;
    shape->y = top;
    shape->width = right - left < 1 ? 1 : ceil(right - left - 0.01);
    shape->height = bottom - top < 1 ? 1 : ceil(bottom - top - 0.01);
    MatrixProduct(graphic->matrix, graphic->matrix, matrix);
    graphic->matrix[4] -= left;
    graphic->matrix[5] -= top;
    graphic->info.kind = GWG_IMAGE;
    graphic->info.width = (gwWord)shape->width;
    graphic->info.height = (gwWord)shape->height;
    graphic->transparent = 1;
    shape->graphicToken = AddGraphic(reader->doc, graphic);
}

/* Schrift und Absatz mitvergroessern, wenn der Rahmen gestreckt ist */
static void ScaleText(Doc *doc, DocPart *docPart, double factor)
{
    size_t runNo;
    for (runNo = 0; runNo < docPart->runCount; runNo++) {
        GwChar charFormat = doc->charFormats[docPart->runs[runNo].charToken];
        GwPara paraFormat = doc->paraFormats[docPart->runs[runNo].paraToken];
        int tabNo;
        charFormat.halfPoints = (gwWord)(charFormat.halfPoints * factor + 0.5);
        if (!charFormat.halfPoints) charFormat.halfPoints = 1;
        charFormat.spacing = (int)(charFormat.spacing * factor);
        paraFormat.leftMargin = (gwWord)(paraFormat.leftMargin * factor);
        paraFormat.rightMargin = (gwWord)(paraFormat.rightMargin * factor);
        paraFormat.firstLine = (gwWord)(paraFormat.firstLine * factor);
        paraFormat.lineHeight = (gwWord)(paraFormat.lineHeight * factor);
        paraFormat.spaceAbove = (gwWord)(paraFormat.spaceAbove * factor);
        paraFormat.spaceBelow = (gwWord)(paraFormat.spaceBelow * factor);
        for (tabNo = 0; tabNo < paraFormat.tabCount; tabNo++)
            paraFormat.tabs[tabNo].position =
                (gwWord)(paraFormat.tabs[tabNo].position * factor);
        docPart->runs[runNo].charToken = AddChar(doc, &charFormat);
        docPart->runs[runNo].paraToken = AddPara(doc, &paraFormat);
    }
}
/* Rahmen ohne sichtbaren Rand etwas groesser machen: Die Schriften am
 * PC laufen leicht anders, und ein Rahmen fester Groesse schneidet ab,
 * was nicht hineinpasst. Steht jeder Absatz auf einer einzigen Zeile,
 * soll er das auch bleiben, darum dann deutlich breiter. */
static void LoosenFrame(Doc *doc, GwShape *shape, int wraps)
{
    const DocPart *docPart = &doc->parts[shape->textPart];
    double neededHeight = 0, lineHeight = 0, lowestLine = 1e9, extraWidth = 0,
           extraHeight, shiftX, angle = shape->rotation * PI / 180;
    int justify;
    size_t runNo, charNo;
    if (shape->fill || shape->hasLine || !docPart->runCount) return;
    for (runNo = 0; runNo < docPart->runCount;
         runNo++) { /* Hoehe, wenn nichts umbricht */
        double runHeight =
            doc->charFormats[docPart->runs[runNo].charToken].halfPoints * 0.55 *
            doc->paraFormats[docPart->runs[runNo].paraToken].lineSpacing / 256;
        if (runHeight > lineHeight) lineHeight = runHeight;
        for (charNo = 0; charNo < docPart->runs[runNo].length; charNo++) {
            char ch = docPart->text[docPart->runs[runNo].start + charNo];
            if (ch != '\r' && ch != '\n') continue;
            neededHeight += lineHeight;
            if (lineHeight < lowestLine) lowestLine = lineHeight;
            lineHeight = charNo + 1 < docPart->runs[runNo].length ? runHeight : 0;
        }
    }
    neededHeight += lineHeight;
    if (lineHeight && lineHeight < lowestLine) lowestLine = lineHeight;
    if (shape->height < neededHeight + 0.65 * lowestLine)
        extraWidth = shape->width * 0.15;
    extraHeight = wraps ? 0 : shape->height * 0.15 + lowestLine * 0.5;
    if (wraps) extraWidth = 0;
    /* nicht ueber den Papierrand: LibreOffice schoebe den Rahmen fort */
    if (shape->rotation == 0 && shape->x + shape->width + extraWidth > doc->page.width)
        extraWidth = doc->page.width - shape->x - shape->width;
    if (extraWidth < 0) extraWidth = 0;
    justify = doc->paraFormats[docPart->runs[0].paraToken].justify;
    shiftX = justify == 1 ? -extraWidth / 2 : justify == 2 ? 0 : extraWidth / 2;
    /* neue Mitte; der Textanfang bleibt, wo er war */
    shape->x += shiftX * cos(angle) - extraHeight / 2 * sin(angle) - extraWidth / 2;
    shape->y += shiftX * sin(angle) + extraHeight / 2 * cos(angle) - extraHeight / 2;
    shape->width += extraWidth;
    shape->height += extraHeight;
}

/* Zuschlag der ersten Zeile bei groesserem Zeilenabstand ausrechnen */
static void SetFirstLineExtra(Doc *doc, GwShape *shape)
{
    const DocPart *docPart = &doc->parts[shape->textPart];
    if (docPart->runCount &&
        doc->paraFormats[docPart->runs[0].paraToken].lineSpacing > 256)
        shape->firstLineExtra =
            doc->charFormats[docPart->runs[0].charToken].halfPoints * 0.575 *
            (doc->paraFormats[docPart->runs[0].paraToken].lineSpacing / 256.0 - 1);
}

/* Textrahmen: Text des Schuetzlings in einen eigenen Teil lesen, Lage
 * und Drehung aus der Matrix ableiten */
static void AddTextFrame(ShapeReader *reader, Mem guardian, unsigned grobjPart, Mem block,
                         Mem textObject, unsigned textChunk, const double *matrix,
                         double width, double height)
{
    Doc *doc = reader->doc;
    unsigned visPart = GetWord(textObject, OBJ_part);
    double scaleX = sqrt(matrix[0] * matrix[0] + matrix[1] * matrix[1]),
           scaleY = sqrt(matrix[2] * matrix[2] + matrix[3] * matrix[3]);
    GwShape *shape;
    DocPart *docPart;
    if (doc->partCount >= DOC_PARTS || scaleX < 0.01 || scaleY < 0.01 || scaleX > 100 ||
        scaleY > 100) {
        doc->objectsMissing = 1;
        return;
    }
    docPart = &doc->parts[doc->partCount];
    ReadText2(doc, docPart, block, textChunk, 0);
    shape = NewShape(reader, GWS_TEXT);
    ReadAreaAttr(reader, shape, GetWord(guardian, grobjPart + GOI_areaAttrToken), 1);
    ReadLineAttr(reader, shape, GetWord(guardian, grobjPart + GOI_lineAttrToken),
                 sqrt(scaleX * scaleY));
    if (IsEmpty(docPart) && !shape->fill && !shape->hasLine) { /* leerer Rahmen */
        reader->doc->shapes[reader->part == GW_BODY].count--;
        free(docPart->text);
        free(docPart->runs);
        memset(docPart, 0, sizeof *docPart);
        return;
    }
    shape->textPart = doc->partCount++;
    if (fabs(scaleY - 1) > 0.02) ScaleText(doc, docPart, scaleY);
    width = fabs(width) * scaleX;
    height = fabs(height) * scaleY;
    shape->rotation = atan2(matrix[1], matrix[0]) * 180 / PI;
    if (fabs(shape->rotation) < 0.5) shape->rotation = 0;
    if (shape->rotation < 0) shape->rotation += 360;
    shape->x = matrix[4] - width / 2;
    shape->y = matrix[5] - height / 2;
    shape->width = width;
    shape->height = height;
    shape->insetX = GetByte(textObject, visPart + VTI_lrMargin) * scaleX;
    shape->insetY = GetByte(textObject, visPart + VTI_tbMargin) * scaleY;
    SetFirstLineExtra(doc, shape);
    LoosenFrame(doc, shape,
                (GetWord(guardian, grobjPart + GOI_attrFlags) & 3) == 1 ||
                    (GetWord(guardian, grobjPart + GOI_attrFlags) & 3) == 2);
}

/* ---- Objekte durchlaufen ---- */

/* Verweis auf ein Objekt: Chunk und Block. Block 0x4000 = derselbe,
 * sonst Nummer des VM-Blocks in den unteren zwoelf Bits */
static unsigned GetRefBlock(Mem object, unsigned offset, unsigned currentBlock)
{
    unsigned blockRef = GetWord(object, offset + 2);
    return (blockRef & 0xf000) == 0x4000 ? currentBlock
           : blockRef                    ? (blockRef & 0xfff) * 12 + 0x20
                                         : 0;
}

static void ReadObjects(ShapeReader *reader, unsigned chunk, unsigned blockHandle,
                        const double *parentMatrix, int depth);

/* Transformation eines Objekts: Matrix (samt Mitte) und Groesse */
static void ReadTransform(Mem transform, double *matrix, double *width, double *height)
{
    int index;
    for (index = 0; index < 4; index++)
        matrix[index] = GetFixed(transform, OT_matrix + 4 * index);
    for (index = 0; index < 2; index++) { /* DWFixed: Bruch(2) ganz(4) */
        size_t center = OT_centerX + 6 * (size_t)index;
        matrix[4 + index] = (double)(int)GetDword(transform, center + 2) +
                            GetWord(transform, center) / 65536.0;
    }
    *width = GetFixed(transform, OT_width);
    *height = GetFixed(transform, OT_height);
}

/* GString-Objekt: Der GString beginnt bei "centerTrans", gemessen von
 * der Mitte des Objekts; das Bild beginnt an dessen Ecke. */
static void AddGString(ShapeReader *reader, Mem object, unsigned grobjPart,
                       const double *matrix, double width, double height)
{
    DocGraphic graphic;
    double local[6] = {1, 0, 0, 1, 0, 0};
    width = fabs(width);
    height = fabs(height);
    memset(&graphic, 0, sizeof graphic);
    graphic.block = GetWord(object, grobjPart + GSI_gstringBlock);
    graphic.matrix[0] = graphic.matrix[3] = 1;
    graphic.matrix[4] = GetFixed(object, grobjPart + GSI_centerX) + width / 2;
    graphic.matrix[5] = GetFixed(object, grobjPart + GSI_centerY) + height / 2;
    local[4] = -width / 2;
    local[5] = -height / 2;
    MatrixProduct(local, local, matrix);
    AddPicture(reader, &graphic, local, width, height);
}

/* Bitmap-Objekt: seine Punkte auf die Groesse des Objekts strecken */
static void AddBitmap(ShapeReader *reader, Mem ward, const double *matrix, double width,
                      double height)
{
    unsigned visPart = GetWord(ward, OBJ_part);
    DocGraphic graphic;
    double local[6] = {1, 0, 0, 1, 0, 0};
    double boundsWidth =
        GetSigned(ward, visPart + VI_right) - GetSigned(ward, visPart + VI_left);
    double boundsHeight =
        GetSigned(ward, visPart + VI_bottom) - GetSigned(ward, visPart + VI_top);
    if (boundsWidth < 1 || boundsHeight < 1) return;
    memset(&graphic, 0, sizeof graphic);
    graphic.block = GetWord(ward, visPart + VBI_mainKit);
    graphic.isHugeBitmap = 1;
    graphic.matrix[0] = graphic.matrix[3] = 1;
    local[0] = width / boundsWidth;
    local[3] = height / boundsHeight;
    local[4] = -width / 2;
    local[5] = -height / 2;
    MatrixProduct(local, local, matrix);
    AddPicture(reader, &graphic, local, boundsWidth, boundsHeight);
}

/* Umriss eines einfachen Objekts, um den Nullpunkt gelegen.
 * Rueckgabe 0 = classNo ist keine einfache Form. */
static GwShape *SimpleShape(ShapeReader *reader, unsigned classNo, Mem object,
                            unsigned grobjPart, double width, double height)
{
    GwShape *shape;
    if (classNo < G_RECT || classNo > G_ARC) return 0;
    shape = NewShape(reader, GWS_PATH);
    switch (classNo) {
    case G_RECT: RectPath(shape, width, height, 0); break;
    case G_RRECT:
        RectPath(shape, width, height, GetWord(object, grobjPart + RRI_radius));
        break;
    case G_ELLIPSE:
        StartAt(shape, width / 2, 0);
        ArcTo(shape, 0, 0, width / 2, height / 2, 0, 2 * PI);
        ClosePath(shape);
        break;
    case G_LINE:
        StartAt(shape, -width / 2, -height / 2);
        LineTo(shape, width / 2, height / 2);
        break;
    case G_ARC:
        ArcPath(shape, width, height, (int)GetWord(object, grobjPart + AI_closeType),
                GetFixed(object, grobjPart + AI_startAngle),
                GetFixed(object, grobjPart + AI_endAngle));
        break;
    }
    return shape;
}

/* Verlauf eines gespiegelten oder gedrehten Objekts: Richtung auf der
 * Seite bestimmen, notfalls die Farben tauschen */
static void TurnGradient(GwShape *shape, const double *matrix, double width,
                         double height)
{
    double dirX, dirY;
    if (shape->gradient == 1) {
        dirX = matrix[0] * width;
        dirY = matrix[1] * width;
    } else if (shape->gradient == 2) {
        dirX = matrix[2] * height;
        dirY = matrix[3] * height;
    } else
        return;
    shape->gradient = fabs(dirX) >= fabs(dirY) ? 1 : 2;
    if ((shape->gradient == 1 ? dirX : dirY) < 0) {
        GwColor oldFill = shape->fillColor;
        shape->fillColor = shape->endColor;
        shape->endColor = oldFill;
    }
}

/* Alles, was aus einem Objekt oder einer Gruppe entstand (ab Nummer
 * first), auf seine Seite setzen und das Umfliessen festlegen */
static void FinishObject(ShapeReader *reader, size_t first, unsigned attrFlags)
{
    ShapeList *list = &reader->doc->shapes[reader->part == GW_BODY];
    double pageTop = (double)reader->page * reader->doc->page.height;
    unsigned wrapMode = attrFlags & GOAF_WRAP;
    int stepNo, coordNo;
    for (; first < list->count; first++) {
        GwShape *shape = &list->shapes[first];
        shape->page = reader->page;
        shape->y -= pageTop;
        for (stepNo = 0; stepNo < shape->stepCount; stepNo++)
            for (coordNo = 1; coordNo < 6; coordNo += 2)
                shape->steps[stepNo].coord[coordNo] -= pageTop;
        /* duenne Linien verdraengen Text in GeoWrite kaum, in Word
         * dagegen ganze Zeilen */
        if (shape->width > 6 && shape->height > 6 &&
            (shape->kind == GWS_SPACER || wrapMode == 1 || wrapMode == 2))
            shape->wrap = 1;
    }
}

/* Ein Objekt der Kette lesen. matrix fuehrt schon auf die Seite. */
static void ReadObject(ShapeReader *reader, Mem object, unsigned ownBlock,
                       const double *matrix, double width, double height, int depth)
{
    Doc *doc = reader->doc;
    unsigned grobjPart = GetWord(object, OBJ_part);
    unsigned library = GetWord(object, OBJ_library), classNo = GetWord(object, OBJ_class);
    unsigned wardChunk = GetWord(object, grobjPart + OVGI_ward);
    double scale = sqrt(fabs(matrix[0] * matrix[3] - matrix[1] * matrix[2]));
    Mem wardBlock, ward;
    GwShape *shape = 0;

    if (library == LIB_WRITE && classNo == W_WRAPFRAME) {
        shape = NewShape(reader, GWS_SPACER);
        RectPath(shape, width, height, 0);
    } else if (library != LIB_GROBJ)
        return; /* Textbereiche, Kopf- und Fusszeile */
    else if (classNo == G_GSTRING)
        AddGString(reader, object, grobjPart, matrix, width, height);
    else if (classNo == G_GROUP) {
        if (depth >= 20) return;
        if (!depth) reader->group = ++reader->groupCount;
        ReadObjects(reader, GetWord(object, grobjPart + GI_firstChild),
                    GetRefBlock(object, grobjPart + GI_firstChild, ownBlock), matrix,
                    depth + 1);
    } else if (classNo == G_BITMAP || classNo == G_SPLINE ||
               (classNo >= G_TEXT && classNo <= G_TEXTLAST)) {
        /* der Inhalt steckt im Schuetzling */
        wardBlock =
            GetVMBlock(&doc->file, GetRefBlock(object, grobjPart + OVGI_ward, ownBlock));
        ward = GetChunk(wardBlock, wardChunk);
        if (!ward.size) return;
        if (classNo == G_BITMAP)
            AddBitmap(reader, ward, matrix, width, height);
        else if (classNo == G_SPLINE) {
            shape = NewShape(reader, GWS_PATH);
            SplinePath(reader, shape, wardBlock, ward, width, height);
        } else
            AddTextFrame(reader, object, grobjPart, wardBlock, ward, wardChunk, matrix,
                         width, height);
    } else if (!(shape = SimpleShape(reader, classNo, object, grobjPart, width, height)))
        doc->objectsMissing = 1; /* unbekannte Art */

    if (!shape) return;
    if (!PlaceOnPage(shape, matrix)) {
        free(shape->steps);
        doc->shapes[reader->part == GW_BODY].count--;
        return;
    }
    if (shape->kind != GWS_PATH) return;
    /* offene Umrisse fuellt GEOS nicht */
    if (shape->stepCount && shape->steps[shape->stepCount - 1].command == 'Z')
        ReadAreaAttr(reader, shape, GetWord(object, grobjPart + GOI_areaAttrToken), 0);
    TurnGradient(shape, matrix, width, height);
    ReadLineAttr(reader, shape, GetWord(object, grobjPart + GOI_lineAttrToken), scale);
}

/* Eine Kette von Objekten lesen, bei Gruppen auch deren Inhalt.
 * depth = Tiefe der Verschachtelung, 0 = direkt im Koerper. */
static void ReadObjects(ShapeReader *reader, unsigned chunk, unsigned blockHandle,
                        const double *parentMatrix, int depth)
{
    Doc *doc = reader->doc;
    /* unterstes Bit gesetzt = Verweis zurueck zum Elternobjekt, Ende */
    while (blockHandle && !(chunk & 1)) {
        Mem block = GetVMBlock(&doc->file, blockHandle);
        Mem object = GetChunk(block, chunk);
        unsigned grobjPart = GetWord(object, OBJ_part);
        Mem transform = GetChunk(block, GetWord(object, grobjPart + GOI_normalTransform));
        unsigned attrFlags = GetWord(object, grobjPart + GOI_attrFlags);
        unsigned ownBlock = blockHandle;
        size_t first = doc->shapes[reader->part == GW_BODY].count;
        double matrix[6], width, height;
        if (!object.size || reader->loopGuard++ > 100000UL) return;
        /* gleich zum naechsten weitergehen, damit "continue" genuegt */
        chunk = GetWord(object, grobjPart + GOI_drawLink);
        blockHandle = GetRefBlock(object, grobjPart + GOI_drawLink, ownBlock);
        /* nicht druckende Hinweise und verborgene Objekte auslassen */
        if ((attrFlags & GOAF_INSTRUCTION) ||
            (GetWord(object, grobjPart + GOI_locks) & GOL_HIDDEN) ||
            transform.size < OT_SIZE)
            continue;
        ReadTransform(transform, matrix, &width, &height);
        MatrixProduct(matrix, matrix, parentMatrix);
        if (!depth) {
            reader->group = 0;
            reader->page = 0;
            if (reader->part == GW_BODY && matrix[5] > 0)
                reader->page = (int)(matrix[5] / doc->page.height);
            if (reader->page > 5000) continue;
        }
        ReadObject(reader, object, ownBlock, matrix, width, height, depth);
        if (!depth) FinishObject(reader, first, attrFlags);
    }
}

/* Lage in einem Bereich, der in alle Zahlen der Ausgabe passt? */
static int IsSane(double value) { return value > -30000 && value < 30000; }

/* alle Objekte eines Koerpers; block enthaelt ihn als zweiten Chunk */
static void ReadShapes(Doc *doc, int whichPart, unsigned bodyBlock)
{
    static const double identity[6] = {1, 0, 0, 1, 0, 0};
    Mem mapBlock = GetVMBlock(&doc->file, doc->file.mapBlock),
        block = GetVMBlock(&doc->file, bodyBlock), body;
    ShapeList *list = &doc->shapes[whichPart == GW_BODY];
    unsigned firstChild;
    size_t index, kept;
    ShapeReader reader;
    memset(&reader, 0, sizeof reader);
    reader.doc = doc;
    reader.part = whichPart;
    reader.areaAttrs = GetVMBlock(&doc->file, GetWord(mapBlock, MBH_areaAttrElements));
    reader.areaAttrs = GetChunk(reader.areaAttrs, GetWord(reader.areaAttrs, LMBH_offset));
    reader.lineAttrs = GetVMBlock(&doc->file, GetWord(mapBlock, MBH_lineAttrElements));
    reader.lineAttrs = GetChunk(reader.lineAttrs, GetWord(reader.lineAttrs, LMBH_offset));
    body = GetChunk(block, GetWord(block, LMBH_offset) + 2);
    firstChild = GetWord(body, OBJ_part) + GBI_firstChild;
    if (!body.size || !doc->page.height) return;
    ReadObjects(&reader, GetWord(body, firstChild),
                GetRefBlock(body, firstChild, bodyBlock), identity, 0);
    for (index = kept = 0; index < list->count; index++) {
        GwShape *shape = &list->shapes[index];
        int stepNo, coordNo,
            sane = IsSane(shape->x) && IsSane(shape->y) && IsSane(shape->width) &&
                   IsSane(shape->height);
        for (stepNo = 0; stepNo < shape->stepCount; stepNo++)
            for (coordNo = 0; coordNo < 6; coordNo++)
                sane &= IsSane(shape->steps[stepNo].coord[coordNo]);
        if (sane)
            list->shapes[kept++] = *shape;
        else {
            free(shape->steps);
            doc->objectsMissing = 1;
        }
    }
    list->count = kept;
}

#include "gwlayout.c"
