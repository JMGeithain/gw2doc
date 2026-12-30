/* shpdocx.c - freie Objekte als DrawingML in das DOCX schreiben.
 * Lizenz: Apache 2.0. Wird von gwexp.c eingebunden (GW_SHAPES).
 *
 * Leseanleitung:
 * Jedes Objekt haengt an einem Absatz (wp:anchor), seine Lage zaehlt
 * aber ab der Seitenecke. Umrisse und Textrahmen sind "wps:wsp" aus
 * Word 2010; aeltere Programme ueberlesen sie, weil sie in
 * mc:AlternateContent stehen. Gruppen (wpg:wgp) behalten fuer ihre
 * Teile die Seitenkoordinaten. Masse in EMU, 12700 je Punkt.
 */
#define EMU(v) ((long)((v) * 12700.0 + ((v) < 0 ? -0.5 : 0.5)))

GWCONST drawingNs[] =
    " xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"";

/* Fuellung: keine, Farbe (auch durchscheinend) oder Verlauf */
GWFN void PutShapeFill(const GwShape *shape)
{
    GwColor color;
    if (!shape->fill) {
        PutText("<a:noFill/>");
        return;
    }
    if (shape->fill == 1) {
        PutText("<a:solidFill><a:srgbClr val=\"");
        PutColor(&shape->fillColor);
        PutText("\">");
        if (shape->opacity < 100) {
            PutText("<a:alpha");
            PutAttrNumber("val", shape->opacity * 1000L);
            PutText("/>");
        }
        PutText("</a:srgbClr></a:solidFill>");
        return;
    }
    /* Rechteck und Ellipse zaehlen in DrawingML von innen nach aussen */
    color = shape->gradient >= 3 ? shape->endColor : shape->fillColor;
    PutText("<a:gradFill rotWithShape=\"1\"><a:gsLst><a:gs pos=\"0\"><a:srgbClr val=\"");
    PutColor(&color);
    color = shape->gradient >= 3 ? shape->fillColor : shape->endColor;
    PutText("\"/></a:gs><a:gs pos=\"100000\"><a:srgbClr val=\"");
    PutColor(&color);
    PutText("\"/></a:gs></a:gsLst>");
    if (shape->gradient >= 3) {
        PutText(shape->gradient == 3 ? "<a:path path=\"rect\">"
                                     : "<a:path path=\"circle\">");
        PutText(
            "<a:fillToRect l=\"50000\" t=\"50000\" r=\"50000\" b=\"50000\"/></a:path>");
    } else
        PutText(shape->gradient == 1 ? "<a:lin ang=\"0\" scaled=\"0\"/>"
                                     : "<a:lin ang=\"5400000\" scaled=\"0\"/>");
    PutText("</a:gradFill>");
}

/* Linie: Farbe, Breite, Strichart, Pfeilspitzen */
GWFN void PutShapeLine(const GwShape *shape)
{
    static const char *const dashNames[] = {"", "dash", "sysDot", "dashDot",
                                            "lgDashDotDot"};
    if (!shape->hasLine) {
        PutText("<a:ln><a:noFill/></a:ln>");
        return;
    }
    PutText("<a:ln");
    PutAttrNumber("w", EMU(shape->lineWidth));
    PutText("><a:solidFill><a:srgbClr val=\"");
    PutColor(&shape->lineColor);
    PutText("\"/></a:solidFill>");
    if (shape->dash) {
        PutText("<a:prstDash val=\"");
        PutText(dashNames[shape->dash]);
        PutText("\"/>");
    }
    PutText("<a:miter lim=\"800000\"/>");
    if (shape->arrows & 1) PutText("<a:headEnd type=\"triangle\"/>");
    if (shape->arrows & 2) PutText("<a:tailEnd type=\"triangle\"/>");
    PutText("</a:ln>");
}

/* Lage und Groesse. In Gruppen zaehlt die Lage ab der Seitenecke, sonst
 * ist sie 0, denn dann steht sie schon im Anker. */
GWFN void PutShapeTransform(const GwShape *shape, double x, double y, double width,
                            double height, int rotated, int inGroup)
{
    PutText("<a:xfrm");
    if (rotated) PutAttrNumber("rot", (long)(shape->rotation * 60000));
    if (shape->kind == GWS_PATH && shape->stepCount == 2 &&
        (shape->steps[0].coord[0] > shape->steps[1].coord[0]) !=
            (shape->steps[0].coord[1] > shape->steps[1].coord[1]))
        PutText(" flipV=\"1\"");
    PutText("><a:off");
    PutAttrNumber("x", inGroup ? EMU(x) : 0);
    PutAttrNumber("y", inGroup ? EMU(y) : 0);
    PutText("/><a:ext");
    PutAttrNumber("cx", EMU(width));
    PutAttrNumber("cy", EMU(height));
    PutText("/></a:xfrm>");
}
/* Umriss relativ zur Ecke des Objekts */
GWFN void PutShapePath(const GwShape *shape)
{
    int stepNo, pointNo, points;
    PutText("<a:custGeom><a:avLst/><a:gdLst/><a:ahLst/><a:cxnLst/>"
            "<a:rect l=\"0\" t=\"0\" r=\"r\" b=\"b\"/><a:pathLst><a:path");
    PutAttrNumber("w", EMU(shape->width) ? EMU(shape->width) : 1);
    PutAttrNumber("h", EMU(shape->height) ? EMU(shape->height) : 1);
    PutChar('>');
    for (stepNo = 0; stepNo < shape->stepCount; stepNo++) {
        const GwStep *step = &shape->steps[stepNo];
        const char *tagName = step->command == 'M'   ? "a:moveTo"
                              : step->command == 'L' ? "a:lnTo"
                                                     : "a:cubicBezTo";
        if (step->command == 'Z') {
            PutText("<a:close/>");
            continue;
        }
        points = step->command == 'C' ? 3 : 1;
        PutChar('<');
        PutText(tagName);
        PutChar('>');
        for (pointNo = 0; pointNo < points; pointNo++) {
            PutText("<a:pt");
            PutAttrNumber("x", EMU(step->coord[2 * pointNo] - shape->x));
            PutAttrNumber("y", EMU(step->coord[2 * pointNo + 1] - shape->y));
            PutText("/>");
        }
        PutText("</");
        PutText(tagName);
        PutChar('>');
    }
    PutText("</a:path></a:pathLst></a:custGeom>");
}

/* Rahmen in seiner Lage; um 90 Grad gedrehter Text bekommt statt der
 * Drehung eine andere Schreibrichtung, das verstehen mehr Programme */
GWFN int GetShapeBox(const GwShape *shape, double *x, double *y, double *width,
                     double *height)
{
    int quarterTurns = 0;
    *x = shape->x;
    *y = shape->y;
    *width = shape->width;
    *height = shape->height;
    if (shape->kind != GWS_TEXT) return 0;
    if (shape->rotation > 89 && shape->rotation < 91) quarterTurns = 1;
    if (shape->rotation > 269 && shape->rotation < 271) quarterTurns = 3;
    if (quarterTurns) {
        *x = shape->x + (shape->width - shape->height) / 2;
        *y = shape->y + (shape->height - shape->width) / 2;
        *width = shape->height;
        *height = shape->width;
    }
    return quarterTurns;
}

/* ein Objekt ohne seinen Anker; page = Lage auf der Seite nennen */
GWFN void PutShape(const GwShape *shape, unsigned objectId, int inGroup)
{
    double x, y, width, height;
    int quarterTurns = GetShapeBox(shape, &x, &y, &width, &height);
    if (shape->kind == GWS_PICTURE) {
        PutText(
            "<pic:pic xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
            "<pic:nvPicPr><pic:cNvPr");
        PutAttrNumber("id", objectId);
        PutText(" name=\"image");
        PutNumber(state->imageCount);
        PutText(
            ".png\"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed=\"rId");
        PutNumber(100L + state->imageCount);
        PutText("\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr>");
        PutShapeTransform(shape, x, y, width, height, 0, inGroup);
        PutText("<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic>");
        return;
    }
    PutText("<wps:wsp>");
    if (inGroup) {
        PutText("<wps:cNvPr");
        PutAttrNumber("id", objectId);
        PutText(" name=\"Objekt ");
        PutNumber(objectId);
        PutText("\"/>");
    }
    PutText(shape->kind == GWS_TEXT ? "<wps:cNvSpPr txBox=\"1\"/><wps:spPr>"
                                    : "<wps:cNvSpPr/><wps:spPr>");
    PutShapeTransform(shape, x, y, width, height,
                      shape->kind == GWS_TEXT && shape->rotation && !quarterTurns,
                      inGroup);
    if (shape->kind != GWS_PATH)
        PutText("<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom>");
    else if (shape->stepCount == 2)
        PutText("<a:prstGeom prst=\"line\"><a:avLst/></a:prstGeom>");
    else
        PutShapePath(shape);
    PutShapeFill(shape);
    /* die Vorlage "line" laeuft von links nach rechts */
    if (shape->stepCount == 2 && shape->steps[0].coord[0] > shape->steps[1].coord[0]) {
        GwShape swapped = *shape;
        swapped.arrows = (shape->arrows & 1) << 1 | shape->arrows >> 1;
        PutShapeLine(&swapped);
    } else
        PutShapeLine(shape);
    PutText("</wps:spPr>");
    if (shape->kind == GWS_TEXT) {
        PutText("<wps:txbx><w:txbxContent>");
        WalkFrameText(shape->textPart);
        PutText("</w:txbxContent></wps:txbx><wps:bodyPr rot=\"0\"");
        PutText(quarterTurns == 1   ? " vert=\"vert\""
                : quarterTurns == 3 ? " vert=\"vert270\""
                                    : " vert=\"horz\"");
        PutText(" wrap=\"square\"");
        PutAttrNumber("lIns", EMU(shape->insetX));
        PutAttrNumber("tIns", EMU(shape->insetY));
        PutAttrNumber("rIns", EMU(shape->insetX));
        PutAttrNumber("bIns", EMU(shape->insetY));
        PutText(" anchor=\"t\"><a:noAutofit/></wps:bodyPr></wps:wsp>");
    } else
        PutText("<wps:bodyPr/></wps:wsp>");
}

/* Objekte i bis n-1 (mehr als eins = Gruppe) in einem Anker */
GWFN void BeShapes(int part, unsigned index, unsigned end)
{
    const GwShape *shape = GwHostShape(part, index), *member;
    double left = 1e9, top = 1e9, right = -1e9, bottom = -1e9, x, y, width, height;
    unsigned memberNo, objectId;
    int isGroup = end - index > 1, isPicture = !isGroup && shape->kind == GWS_PICTURE;
    for (memberNo = index; memberNo < end; memberNo++) {
        member = GwHostShape(part, memberNo);
        GetShapeBox(member, &x, &y, &width, &height);
        if (x < left) left = x;
        if (y < top) top = y;
        if (x + width > right) right = x + width;
        if (y + height > bottom) bottom = y + height;
    }
    objectId = 1000 + ++state->shapeCount;
    PutText("<w:r>");
    if (!isPicture)
        PutText(isGroup ? "<mc:AlternateContent><mc:Choice Requires=\"wpg\">"
                        : "<mc:AlternateContent><mc:Choice Requires=\"wps\">");
    PutText(
        "<w:drawing><wp:anchor distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\" simplePos=\"0\"");
    PutAttrNumber("relativeHeight", 1024L * state->shapeCount);
    PutAttrNumber("behindDoc", part == GW_HEADER);
    PutText(
        " locked=\"0\" layoutInCell=\"1\" allowOverlap=\"1\"><wp:simplePos x=\"0\" y=\"0\"/>"
        "<wp:positionH relativeFrom=\"page\"><wp:posOffset>");
    PutNumber(EMU(left));
    PutText(
        "</wp:posOffset></wp:positionH><wp:positionV relativeFrom=\"page\"><wp:posOffset>");
    PutNumber(EMU(top));
    PutText("</wp:posOffset></wp:positionV><wp:extent");
    PutAttrNumber("cx", EMU(right - left));
    PutAttrNumber("cy", EMU(bottom - top));
    PutText("/><wp:effectExtent l=\"0\" t=\"0\" r=\"0\" b=\"0\"/>");
    PutText(part == GW_HEADER || !shape->wrap
                ? "<wp:wrapNone/>"
                : "<wp:wrapSquare wrapText=\"bothSides\"/>");
    PutText("<wp:docPr");
    PutAttrNumber("id", objectId);
    PutText(shape->kind == GWS_SPACER ? " name=\"Platzhalter "
            : isGroup                 ? " name=\"Gruppe "
                                      : " name=\"Objekt ");
    PutNumber(state->shapeCount);
    PutText("\"/><wp:cNvGraphicFramePr/><a:graphic");
    PutText(drawingNs);
    PutText("><a:graphicData uri=\"http://schemas.");
    PutText(isPicture ? "openxmlformats.org/drawingml/2006/picture\">"
            : isGroup ? "microsoft.com/office/word/2010/wordprocessingGroup\">"
                      : "microsoft.com/office/word/2010/wordprocessingShape\">");
    if (isGroup) {
        PutText(
            "<wpg:wgp><wpg:cNvGrpSpPr/><wpg:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext");
        PutAttrNumber("cx", EMU(right - left));
        PutAttrNumber("cy", EMU(bottom - top));
        PutText("/><a:chOff");
        PutAttrNumber("x", EMU(left));
        PutAttrNumber("y", EMU(top));
        PutText("/><a:chExt");
        PutAttrNumber("cx", EMU(right - left));
        PutAttrNumber("cy", EMU(bottom - top));
        PutText("/></a:xfrm></wpg:grpSpPr>");
    }
    for (memberNo = index; memberNo < end; memberNo++) {
        member = GwHostShape(part, memberNo);
        if (member->kind == GWS_PICTURE && !RegisterShapeImage(member)) continue;
        PutShape(member, isGroup ? 1000 + ++state->shapeCount : objectId, isGroup);
    }
    if (isGroup) PutText("</wpg:wgp>");
    PutText("</a:graphicData></a:graphic></wp:anchor></w:drawing>");
    if (!isPicture) PutText("</mc:Choice><mc:Fallback/></mc:AlternateContent>");
    PutText("</w:r>");
}
