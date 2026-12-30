/* shpodt.c - freie Objekte in das ODT schreiben.
 * Lizenz: Apache 2.0. Wird von gwexp.c eingebunden (GW_SHAPES).
 *
 * Leseanleitung:
 * Umrisse werden draw:path oder draw:line, Bilder und Textrahmen
 * draw:frame, gedrehter Text draw:custom-shape. Jedes Objekt haengt am
 * Absatz, seine Lage zaehlt ab der Seitenecke. Das Aussehen steht in
 * Vorlagen: K<n> fuer Objekte der Kopfzeile (Master Page), G<n> fuer
 * die im Text. Verlaeufe, Stricharten und Pfeilspitzen brauchen
 * zusaetzlich benannte Eintraege in office:styles (PutShapeDefinitions).
 */

/* Zahl mit drei Stellen hinter dem Komma */
GWFN void PutDecimal(double value)
{
    long thousandths;
    if (value < 0) {
        value = -value;
        if (value >= 0.0005) PutChar('-');
    }
    thousandths = (long)(value * 1000 + 0.5);
    PutNumber(thousandths / 1000);
    thousandths %= 1000;
    if (thousandths) {
        PutChar('.');
        PutChar((char)('0' + thousandths / 100));
        PutChar((char)('0' + thousandths / 10 % 10));
        PutChar((char)('0' + thousandths % 10));
    }
}

/* Attribut mit einem Mass in Punkt */
GWFN void PutAttrDecimal(const char *name, double points)
{
    PutChar(' ');
    PutText(name);
    PutText("=\"");
    PutDecimal(points);
    PutText("pt\"");
}

/* Name der Vorlage: K<n> Kopfzeile, G<n> Haupttext */
GWFN void PutShapeStyleName(int part, unsigned index)
{
    PutChar(part == GW_HEADER ? 'K' : 'G');
    PutNumber(index);
}

/* gedrehter Textrahmen? */
GWFN int IsTurnedText(const GwShape *shape)
{
    return shape->kind == GWS_TEXT && shape->rotation != 0;
}

/* Pfeilspitze, Stricharten und Verlaeufe fuer office:styles */
GWFN void PutShapeDefinitions(void)
{
    const GwShape *shape;
    int part;
    unsigned index;
    PutText(
        "<draw:marker draw:name=\"Pfeil\" draw:display-name=\"Pfeil\" svg:viewBox=\"0 0 20 30\""
        " svg:d=\"M10 0L0 30H20Z\"/>"
        "<draw:stroke-dash draw:name=\"Strich1\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"400%\" draw:distance=\"300%\"/>"
        "<draw:stroke-dash draw:name=\"Strich2\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"100%\" draw:distance=\"100%\"/>"
        "<draw:stroke-dash draw:name=\"Strich3\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"400%\" draw:dots2=\"1\" draw:dots2-length=\"100%\" draw:distance=\"300%\"/>"
        "<draw:stroke-dash draw:name=\"Strich4\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"400%\" draw:dots2=\"2\" draw:dots2-length=\"100%\" draw:distance=\"300%\"/>");
    for (part = GW_HEADER; part <= GW_BODY; part += GW_BODY)
        for (index = 0; (shape = GwHostShape(part, index)) != 0; index++) {
            if (shape->fill != 2) continue;
            PutText("<draw:gradient draw:name=\"V");
            PutShapeStyleName(part, index);
            PutText(shape->gradient == 3   ? "\" draw:style=\"rectangular\""
                    : shape->gradient == 4 ? "\" draw:style=\"ellipsoid\""
                                           : "\" draw:style=\"linear\"");
            if (shape->gradient >= 3) PutText(" draw:cx=\"50%\" draw:cy=\"50%\"");
            PutAttrColor("draw:start-color", &shape->fillColor);
            PutAttrColor("draw:end-color", &shape->endColor);
            PutText(
                " draw:start-intensity=\"100%\" draw:end-intensity=\"100%\" draw:border=\"0%\"");
            PutText(shape->gradient == 1 ? " draw:angle=\"90deg\"/>"
                                         : " draw:angle=\"0deg\"/>");
        }
}

/* die Vorlagen aller Objekte eines Teils */
GWFN void PutShapeStyles(int part)
{
    const GwShape *shape;
    unsigned index;
    for (index = 0; (shape = GwHostShape(part, index)) != 0 && !state->error; index++) {
        int isFrame = shape->kind == GWS_TEXT && !IsTurnedText(shape);
        PutText("<style:style style:name=\"");
        PutShapeStyleName(part, index);
        PutText(
            "\" style:family=\"graphic\"><style:graphic-properties"
            " style:horizontal-pos=\"from-left\" style:horizontal-rel=\"page\""
            " style:vertical-pos=\"from-top\" style:vertical-rel=\"page\""
            " fo:margin-left=\"0pt\" fo:margin-right=\"0pt\" fo:margin-top=\"0pt\" fo:margin-bottom=\"0pt\""
            " style:flow-with-text=\"false\" style:number-wrapped-paragraphs=\"no-limit\"");
        if (part == GW_HEADER)
            PutText(" style:wrap=\"run-through\" style:run-through=\"background\"");
        else if (!shape->wrap)
            PutText(" style:wrap=\"run-through\" style:run-through=\"foreground\"");
        else
            PutText(" style:wrap=\"parallel\"");
        if (isFrame) {
            if (shape->hasLine) {
                PutText(" fo:border=\"");
                PutDecimal(shape->lineWidth);
                PutText(shape->dash == 0   ? "pt solid #"
                        : shape->dash == 2 ? "pt dotted #"
                                           : "pt dashed #");
                PutColor(&shape->lineColor);
                PutChar('"');
            } else
                PutText(" fo:border=\"none\"");
            PutText(" draw:stroke=\"none\"");
        } else if (shape->hasLine) {
            PutText(shape->dash ? " draw:stroke=\"dash\" draw:stroke-dash=\"Strich"
                                : " draw:stroke=\"solid\"");
            if (shape->dash) {
                PutNumber(shape->dash);
                PutChar('"');
            }
            PutAttrDecimal("svg:stroke-width", shape->lineWidth);
            PutAttrColor("svg:stroke-color", &shape->lineColor);
            PutText(" draw:stroke-linejoin=\"miter\"");
            if (shape->arrows & 1) {
                PutText(" draw:marker-start=\"Pfeil\"");
                PutAttrDecimal("draw:marker-start-width", 4 + 3 * shape->lineWidth);
            }
            if (shape->arrows & 2) {
                PutText(" draw:marker-end=\"Pfeil\"");
                PutAttrDecimal("draw:marker-end-width", 4 + 3 * shape->lineWidth);
            }
        } else
            PutText(" draw:stroke=\"none\"");
        if (!shape->fill)
            PutText(isFrame ? " fo:background-color=\"transparent\" draw:fill=\"none\""
                            : " draw:fill=\"none\"");
        else if (shape->fill == 2) {
            PutText(" draw:fill=\"gradient\" draw:fill-gradient-name=\"V");
            PutShapeStyleName(part, index);
            PutChar('"');
        } else {
            PutText(" draw:fill=\"solid\"");
            PutAttrColor("draw:fill-color", &shape->fillColor);
            if (isFrame) PutAttrColor("fo:background-color", &shape->fillColor);
            if (shape->opacity < 100) {
                PutText(" draw:opacity=\"");
                PutNumber(shape->opacity);
                PutText("%\"");
            }
        }
        if (shape->kind == GWS_TEXT) {
            PutAttrDecimal("fo:padding-left", shape->insetX);
            PutAttrDecimal("fo:padding-right", shape->insetX);
            PutAttrDecimal("fo:padding-top", shape->insetY);
            PutAttrDecimal("fo:padding-bottom", shape->insetY);
            if (!isFrame)
                PutText(
                    " draw:textarea-vertical-align=\"top\" draw:auto-grow-height=\"false\""
                    " fo:wrap-option=\"wrap\"");
        }
        PutText("/></style:style>");
    }
}

/* Anfang eines Objekts: Vorlage, Anker, Ebene */
GWFN void PutShapeHead(const char *tag, int part, unsigned index)
{
    PutChar('<');
    PutText(tag);
    PutText(" draw:style-name=\"");
    PutShapeStyleName(part, index);
    PutChar('"');
    PutText(" text:anchor-type=\"paragraph\"");
    PutAttrNumber("draw:z-index", ++state->shapeCount);
}
/* d-Angabe eines Pfades, in 1/100 Punkt ab der Ecke des Objekts */
GWFN void PutPathData(const GwShape *shape)
{
    int stepNo, coordNo, coords;
    for (stepNo = 0; stepNo < shape->stepCount; stepNo++) {
        const GwStep *step = &shape->steps[stepNo];
        PutChar(step->command);
        coords = step->command == 'Z' ? 0 : step->command == 'C' ? 6 : 2;
        for (coordNo = 0; coordNo < coords; coordNo++) {
            double hundredths =
                (step->coord[coordNo] - (coordNo & 1 ? shape->y : shape->x)) * 100;
            if (coordNo) PutChar(' ');
            PutNumber((long)(hundredths < 0 ? hundredths - 0.5 : hundredths + 0.5));
        }
    }
}

/* Objekte index bis end-1 schreiben. Gruppen loest ODT hier auf; ihre
 * Teile behalten Lage und Reihenfolge. */
GWFN void BeShapes(int part, unsigned index, unsigned end)
{
    const GwShape *shape;
    for (; index < end; index++) {
        shape = GwHostShape(part, index);
        if (shape->kind == GWS_PATH && shape->stepCount == 2) {
            const GwStep *steps = shape->steps;
            PutShapeHead("draw:line", part, index);
            PutAttrDecimal("svg:x1", steps[0].coord[0]);
            PutAttrDecimal("svg:y1", steps[0].coord[1]);
            PutAttrDecimal("svg:x2", steps[1].coord[0]);
            PutAttrDecimal("svg:y2", steps[1].coord[1]);
            PutText("><text:p/></draw:line>");
        } else if (shape->kind == GWS_PATH) {
            PutShapeHead("draw:path", part, index);
            PutAttrDecimal("svg:x", shape->x);
            PutAttrDecimal("svg:y", shape->y);
            PutAttrDecimal("svg:width", shape->width);
            PutAttrDecimal("svg:height", shape->height);
            PutText(" svg:viewBox=\"0 0 ");
            PutNumber((long)(shape->width * 100 + 0.5));
            PutChar(' ');
            PutNumber((long)(shape->height * 100 + 0.5));
            PutText("\" svg:d=\"");
            PutPathData(shape);
            PutText("\"/>");
        } else if (IsTurnedText(shape)) {
            /* gedreht wird um die linke obere Ecke, gegen den Uhrzeiger */
            double angle = shape->rotation * 3.14159265358979 / 180,
                   centerX = shape->x + shape->width / 2,
                   centerY = shape->y + shape->height / 2;
            PutShapeHead("draw:custom-shape", part, index);
            PutAttrDecimal("svg:width", shape->width);
            PutAttrDecimal("svg:height", shape->height);
            PutText(" draw:transform=\"rotate(");
            PutDecimal(-angle);
            PutText(") translate(");
            PutDecimal(centerX -
                       (shape->width * cos(angle) - shape->height * sin(angle)) / 2);
            PutText("pt, ");
            PutDecimal(centerY -
                       (shape->width * sin(angle) + shape->height * cos(angle)) / 2);
            PutText("pt)\">");
            WalkFrameText(shape->textPart);
            PutText(
                "<draw:enhanced-geometry svg:viewBox=\"0 0 21600 21600\" draw:type=\"rectangle\""
                " draw:enhanced-path=\"M 0 0 L 21600 0 21600 21600 0 21600 0 0 Z N\"/></draw:custom-shape>");
        } else {
            char imageName[32];
            if (shape->kind == GWS_PICTURE && !RegisterShapeImage(shape)) continue;
            PutShapeHead("draw:frame", part, index);
            /* LibreOffice legt groesseren Zeilenabstand auch ueber die
             * erste Zeile, GeoWrite nicht: Rahmen entsprechend hoeher */
            PutAttrDecimal("svg:x", shape->x);
            PutAttrDecimal("svg:y", shape->y - shape->firstLineExtra);
            PutAttrDecimal("svg:width", shape->width);
            if (shape->kind == GWS_PICTURE) {
                PutAttrDecimal("svg:height", shape->height);
                PutText("><draw:image xlink:type=\"simple\" xlink:show=\"embed\""
                        " xlink:actuate=\"onLoad\" xlink:href=\"");
                BeImageName(imageName, state->imageCount);
                PutText(imageName);
                PutText("\"/></draw:frame>");
            } else {
                PutAttrDecimal("svg:height", shape->height + shape->firstLineExtra);
                PutText("><draw:text-box>");
                if (shape->kind == GWS_TEXT)
                    WalkFrameText(shape->textPart);
                else
                    PutText("<text:p/>");
                PutText("</draw:text-box></draw:frame>");
            }
        }
    }
}
