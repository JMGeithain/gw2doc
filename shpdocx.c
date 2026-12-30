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

GWCONST aNs[] = " xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"";

GWFN void ShFill(const GwShape *s)
{
    GwColor c;
    if (!s->fill) { Puts("<a:noFill/>"); return; }
    if (s->fill == 1) {
        Puts("<a:solidFill><a:srgbClr val=\""); PutColor(&s->fc); Puts("\">");
        if (s->alpha < 100) { Puts("<a:alpha"); AttrNum("val", s->alpha * 1000L); Puts("/>"); }
        Puts("</a:srgbClr></a:solidFill>");
        return;
    }
    /* Rechteck und Ellipse zaehlen in DrawingML von innen nach aussen */
    c = s->grad >= 3 ? s->fc2 : s->fc;
    Puts("<a:gradFill rotWithShape=\"1\"><a:gsLst><a:gs pos=\"0\"><a:srgbClr val=\"");
    PutColor(&c);
    c = s->grad >= 3 ? s->fc : s->fc2;
    Puts("\"/></a:gs><a:gs pos=\"100000\"><a:srgbClr val=\""); PutColor(&c);
    Puts("\"/></a:gs></a:gsLst>");
    if (s->grad >= 3) {
        Puts(s->grad == 3 ? "<a:path path=\"rect\">" : "<a:path path=\"circle\">");
        Puts("<a:fillToRect l=\"50000\" t=\"50000\" r=\"50000\" b=\"50000\"/></a:path>");
    } else Puts(s->grad == 1 ? "<a:lin ang=\"0\" scaled=\"0\"/>" : "<a:lin ang=\"5400000\" scaled=\"0\"/>");
    Puts("</a:gradFill>");
}
GWFN void ShLine(const GwShape *s)
{
    static const char *const dash[] = { "", "dash", "sysDot", "dashDot", "lgDashDotDot" };
    if (!s->line) { Puts("<a:ln><a:noFill/></a:ln>"); return; }
    Puts("<a:ln"); AttrNum("w", EMU(s->lw));
    Puts("><a:solidFill><a:srgbClr val=\""); PutColor(&s->lc); Puts("\"/></a:solidFill>");
    if (s->dash) { Puts("<a:prstDash val=\""); Puts(dash[s->dash]); Puts("\"/>"); }
    Puts("<a:miter lim=\"800000\"/>");
    if (s->arrows & 1) Puts("<a:headEnd type=\"triangle\"/>");
    if (s->arrows & 2) Puts("<a:tailEnd type=\"triangle\"/>");
    Puts("</a:ln>");
}
GWFN void ShXfrm(const GwShape *s, double x, double y, double w, double h, int turn, int page)
{
    Puts("<a:xfrm");
    if (turn) AttrNum("rot", (long)(s->rot * 60000));
    if (s->kind == GWS_PATH && s->steps == 2 &&
        (s->step[0].x[0] > s->step[1].x[0]) != (s->step[0].x[1] > s->step[1].x[1])) Puts(" flipV=\"1\"");
    Puts("><a:off"); AttrNum("x", page ? EMU(x) : 0); AttrNum("y", page ? EMU(y) : 0);
    Puts("/><a:ext"); AttrNum("cx", EMU(w)); AttrNum("cy", EMU(h)); Puts("/></a:xfrm>");
}
/* Umriss relativ zur Ecke des Objekts */
GWFN void ShPath(const GwShape *s)
{
    int i, k, n;
    Puts("<a:custGeom><a:avLst/><a:gdLst/><a:ahLst/><a:cxnLst/>"
         "<a:rect l=\"0\" t=\"0\" r=\"r\" b=\"b\"/><a:pathLst><a:path");
    AttrNum("w", EMU(s->w) ? EMU(s->w) : 1); AttrNum("h", EMU(s->h) ? EMU(s->h) : 1);
    Putc('>');
    for (i = 0; i < s->steps; i++) {
        const GwStep *p = &s->step[i];
        const char *tag = p->cmd == 'M' ? "a:moveTo" : p->cmd == 'L' ? "a:lnTo" : "a:cubicBezTo";
        if (p->cmd == 'Z') { Puts("<a:close/>"); continue; }
        n = p->cmd == 'C' ? 3 : 1;
        Putc('<'); Puts(tag); Putc('>');
        for (k = 0; k < n; k++) {
            Puts("<a:pt"); AttrNum("x", EMU(p->x[2 * k] - s->x)); AttrNum("y", EMU(p->x[2 * k + 1] - s->y));
            Puts("/>");
        }
        Puts("</"); Puts(tag); Putc('>');
    }
    Puts("</a:path></a:pathLst></a:custGeom>");
}

/* Rahmen in seiner Lage; um 90 Grad gedrehter Text bekommt statt der
 * Drehung eine andere Schreibrichtung, das verstehen mehr Programme */
GWFN int ShBox(const GwShape *s, double *x, double *y, double *w, double *h)
{
    int quarter = 0;
    *x = s->x; *y = s->y; *w = s->w; *h = s->h;
    if (s->kind != GWS_TEXT) return 0;
    if (s->rot > 89 && s->rot < 91) quarter = 1;
    if (s->rot > 269 && s->rot < 271) quarter = 3;
    if (quarter) {
        *x = s->x + (s->w - s->h) / 2; *y = s->y + (s->h - s->w) / 2;
        *w = s->h; *h = s->w;
    }
    return quarter;
}

/* ein Objekt ohne seinen Anker; page = Lage auf der Seite nennen */
GWFN void ShOne(const GwShape *s, unsigned id, int page)
{
    double x, y, w, h;
    int q = ShBox(s, &x, &y, &w, &h);
    if (s->kind == GWS_PICTURE) {
        Puts("<pic:pic xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
             "<pic:nvPicPr><pic:cNvPr"); AttrNum("id", id);
        Puts(" name=\"image"); Num(gw->imageCount);
        Puts(".png\"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed=\"rId");
        Num(100L + gw->imageCount);
        Puts("\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr>");
        ShXfrm(s, x, y, w, h, 0, page);
        Puts("<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic>");
        return;
    }
    Puts("<wps:wsp>");
    if (page) { Puts("<wps:cNvPr"); AttrNum("id", id); Puts(" name=\"Objekt "); Num(id); Puts("\"/>"); }
    Puts(s->kind == GWS_TEXT ? "<wps:cNvSpPr txBox=\"1\"/><wps:spPr>" : "<wps:cNvSpPr/><wps:spPr>");
    ShXfrm(s, x, y, w, h, s->kind == GWS_TEXT && s->rot && !q, page);
    if (s->kind != GWS_PATH) Puts("<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom>");
    else if (s->steps == 2) Puts("<a:prstGeom prst=\"line\"><a:avLst/></a:prstGeom>");
    else ShPath(s);
    ShFill(s);
    /* die Vorlage "line" laeuft von links nach rechts */
    if (s->steps == 2 && s->step[0].x[0] > s->step[1].x[0]) {
        GwShape t = *s;
        t.arrows = (s->arrows & 1) << 1 | s->arrows >> 1;
        ShLine(&t);
    } else ShLine(s);
    Puts("</wps:spPr>");
    if (s->kind == GWS_TEXT) {
        Puts("<wps:txbx><w:txbxContent>");
        Nested(s->text);
        Puts("</w:txbxContent></wps:txbx><wps:bodyPr rot=\"0\"");
        Puts(q == 1 ? " vert=\"vert\"" : q == 3 ? " vert=\"vert270\"" : " vert=\"horz\"");
        Puts(" wrap=\"square\"");
        AttrNum("lIns", EMU(s->inX)); AttrNum("tIns", EMU(s->inY));
        AttrNum("rIns", EMU(s->inX)); AttrNum("bIns", EMU(s->inY));
        Puts(" anchor=\"t\"><a:noAutofit/></wps:bodyPr></wps:wsp>");
    } else Puts("<wps:bodyPr/></wps:wsp>");
}

/* Objekte i bis n-1 (mehr als eins = Gruppe) in einem Anker */
GWFN void BeShapes(int part, unsigned i, unsigned n)
{
    const GwShape *s = GwHostShape(part, i), *t;
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9, x, y, w, h;
    unsigned k, id;
    int group = n - i > 1, picture = !group && s->kind == GWS_PICTURE;
    for (k = i; k < n; k++) {
        t = GwHostShape(part, k);
        ShBox(t, &x, &y, &w, &h);
        if (x < x0) x0 = x;
        if (y < y0) y0 = y;
        if (x + w > x1) x1 = x + w;
        if (y + h > y1) y1 = y + h;
    }
    id = 1000 + ++gw->shapeId;
    Puts("<w:r>");
    if (!picture) Puts(group ? "<mc:AlternateContent><mc:Choice Requires=\"wpg\">"
                             : "<mc:AlternateContent><mc:Choice Requires=\"wps\">");
    Puts("<w:drawing><wp:anchor distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\" simplePos=\"0\"");
    AttrNum("relativeHeight", 1024L * gw->shapeId);
    AttrNum("behindDoc", part == GW_HEADER);
    Puts(" locked=\"0\" layoutInCell=\"1\" allowOverlap=\"1\"><wp:simplePos x=\"0\" y=\"0\"/>"
         "<wp:positionH relativeFrom=\"page\"><wp:posOffset>");
    Num(EMU(x0));
    Puts("</wp:posOffset></wp:positionH><wp:positionV relativeFrom=\"page\"><wp:posOffset>");
    Num(EMU(y0));
    Puts("</wp:posOffset></wp:positionV><wp:extent");
    AttrNum("cx", EMU(x1 - x0)); AttrNum("cy", EMU(y1 - y0));
    Puts("/><wp:effectExtent l=\"0\" t=\"0\" r=\"0\" b=\"0\"/>");
    Puts(part == GW_HEADER || !s->wrap ? "<wp:wrapNone/>" : "<wp:wrapSquare wrapText=\"bothSides\"/>");
    Puts("<wp:docPr"); AttrNum("id", id);
    Puts(s->kind == GWS_SPACER ? " name=\"Platzhalter " : group ? " name=\"Gruppe " : " name=\"Objekt ");
    Num(gw->shapeId);
    Puts("\"/><wp:cNvGraphicFramePr/><a:graphic"); Puts(aNs);
    Puts("><a:graphicData uri=\"http://schemas.");
    Puts(picture ? "openxmlformats.org/drawingml/2006/picture\">" :
         group ? "microsoft.com/office/word/2010/wordprocessingGroup\">"
               : "microsoft.com/office/word/2010/wordprocessingShape\">");
    if (group) {
        Puts("<wpg:wgp><wpg:cNvGrpSpPr/><wpg:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext");
        AttrNum("cx", EMU(x1 - x0)); AttrNum("cy", EMU(y1 - y0));
        Puts("/><a:chOff"); AttrNum("x", EMU(x0)); AttrNum("y", EMU(y0));
        Puts("/><a:chExt"); AttrNum("cx", EMU(x1 - x0)); AttrNum("cy", EMU(y1 - y0));
        Puts("/></a:xfrm></wpg:grpSpPr>");
    }
    for (k = i; k < n; k++) {
        t = GwHostShape(part, k);
        if (t->kind == GWS_PICTURE && !ShImage(t)) continue;
        ShOne(t, group ? 1000 + ++gw->shapeId : id, group);
    }
    if (group) Puts("</wpg:wgp>");
    Puts("</a:graphicData></a:graphic></wp:anchor></w:drawing>");
    if (!picture) Puts("</mc:Choice><mc:Fallback/></mc:AlternateContent>");
    Puts("</w:r>");
}
