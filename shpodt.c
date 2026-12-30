/* shpodt.c - freie Objekte in das ODT schreiben.
 * Lizenz: Apache 2.0. Wird von gwexp.c eingebunden (GW_SHAPES).
 *
 * Leseanleitung:
 * Umrisse werden draw:path oder draw:line, Bilder und Textrahmen
 * draw:frame, gedrehter Text draw:custom-shape. Jedes Objekt haengt am
 * Absatz, seine Lage zaehlt ab der Seitenecke. Das Aussehen steht in
 * Vorlagen: K<n> fuer Objekte der Kopfzeile (Master Page), G<n> fuer
 * die im Text. Verlaeufe, Stricharten und Pfeilspitzen brauchen
 * zusaetzlich benannte Eintraege in office:styles (ShDefs).
 */

/* Zahl mit drei Stellen hinter dem Komma */
GWFN void Dec(double v)
{
    long n;
    if (v < 0) { v = -v; if (v >= 0.0005) Putc('-'); }
    n = (long)(v * 1000 + 0.5);
    Num(n / 1000);
    n %= 1000;
    if (n) { Putc('.'); Putc((char)('0' + n / 100)); Putc((char)('0' + n / 10 % 10)); Putc((char)('0' + n % 10)); }
}
GWFN void AttrDec(const char *name, double v)
{
    Putc(' '); Puts(name); Puts("=\""); Dec(v); Puts("pt\"");
}
GWFN void ShName(int part, unsigned i) { Putc(part == GW_HEADER ? 'K' : 'G'); Num(i); }
GWFN int ShTurned(const GwShape *s) { return s->kind == GWS_TEXT && s->rot != 0; }

GWFN void ShDefs(void)
{
    const GwShape *s;
    int part;
    unsigned i;
    Puts("<draw:marker draw:name=\"Pfeil\" draw:display-name=\"Pfeil\" svg:viewBox=\"0 0 20 30\""
         " svg:d=\"M10 0L0 30H20Z\"/>"
         "<draw:stroke-dash draw:name=\"Strich1\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"400%\" draw:distance=\"300%\"/>"
         "<draw:stroke-dash draw:name=\"Strich2\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"100%\" draw:distance=\"100%\"/>"
         "<draw:stroke-dash draw:name=\"Strich3\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"400%\" draw:dots2=\"1\" draw:dots2-length=\"100%\" draw:distance=\"300%\"/>"
         "<draw:stroke-dash draw:name=\"Strich4\" draw:style=\"rect\" draw:dots1=\"1\" draw:dots1-length=\"400%\" draw:dots2=\"2\" draw:dots2-length=\"100%\" draw:distance=\"300%\"/>");
    for (part = GW_HEADER; part <= GW_BODY; part += GW_BODY)
        for (i = 0; (s = GwHostShape(part, i)) != 0; i++) {
            if (s->fill != 2) continue;
            Puts("<draw:gradient draw:name=\"V"); ShName(part, i);
            Puts(s->grad == 3 ? "\" draw:style=\"rectangular\"" :
                 s->grad == 4 ? "\" draw:style=\"ellipsoid\"" : "\" draw:style=\"linear\"");
            if (s->grad >= 3) Puts(" draw:cx=\"50%\" draw:cy=\"50%\"");
            AttrColor("draw:start-color", &s->fc);
            AttrColor("draw:end-color", &s->fc2);
            Puts(" draw:start-intensity=\"100%\" draw:end-intensity=\"100%\" draw:border=\"0%\"");
            Puts(s->grad == 1 ? " draw:angle=\"90deg\"/>" : " draw:angle=\"0deg\"/>");
        }
}

GWFN void ShStyles(int part)
{
    const GwShape *s;
    unsigned i;
    for (i = 0; (s = GwHostShape(part, i)) != 0 && !gw->err; i++) {
        int frame = s->kind == GWS_TEXT && !ShTurned(s);
        Puts("<style:style style:name=\""); ShName(part, i);
        Puts("\" style:family=\"graphic\"><style:graphic-properties"
             " style:horizontal-pos=\"from-left\" style:horizontal-rel=\"page\""
             " style:vertical-pos=\"from-top\" style:vertical-rel=\"page\""
             " fo:margin-left=\"0pt\" fo:margin-right=\"0pt\" fo:margin-top=\"0pt\" fo:margin-bottom=\"0pt\""
             " style:flow-with-text=\"false\" style:number-wrapped-paragraphs=\"no-limit\"");
        if (part == GW_HEADER) Puts(" style:wrap=\"run-through\" style:run-through=\"background\"");
        else if (!s->wrap) Puts(" style:wrap=\"run-through\" style:run-through=\"foreground\"");
        else Puts(" style:wrap=\"parallel\"");
        if (frame) {
            if (s->line) {
                Puts(" fo:border=\""); Dec(s->lw);
                Puts(s->dash == 0 ? "pt solid #" : s->dash == 2 ? "pt dotted #" : "pt dashed #");
                PutColor(&s->lc); Putc('"');
            } else Puts(" fo:border=\"none\"");
            Puts(" draw:stroke=\"none\"");
        } else if (s->line) {
            Puts(s->dash ? " draw:stroke=\"dash\" draw:stroke-dash=\"Strich" : " draw:stroke=\"solid\"");
            if (s->dash) { Num(s->dash); Putc('"'); }
            AttrDec("svg:stroke-width", s->lw); AttrColor("svg:stroke-color", &s->lc);
            Puts(" draw:stroke-linejoin=\"miter\"");
            if (s->arrows & 1) { Puts(" draw:marker-start=\"Pfeil\""); AttrDec("draw:marker-start-width", 4 + 3 * s->lw); }
            if (s->arrows & 2) { Puts(" draw:marker-end=\"Pfeil\""); AttrDec("draw:marker-end-width", 4 + 3 * s->lw); }
        } else Puts(" draw:stroke=\"none\"");
        if (!s->fill) Puts(frame ? " fo:background-color=\"transparent\" draw:fill=\"none\"" : " draw:fill=\"none\"");
        else if (s->fill == 2) {
            Puts(" draw:fill=\"gradient\" draw:fill-gradient-name=\"V"); ShName(part, i); Putc('"');
        } else {
            Puts(" draw:fill=\"solid\""); AttrColor("draw:fill-color", &s->fc);
            if (frame) AttrColor("fo:background-color", &s->fc);
            if (s->alpha < 100) { Puts(" draw:opacity=\""); Num(s->alpha); Puts("%\""); }
        }
        if (s->kind == GWS_TEXT) {
            AttrDec("fo:padding-left", s->inX); AttrDec("fo:padding-right", s->inX);
            AttrDec("fo:padding-top", s->inY); AttrDec("fo:padding-bottom", s->inY);
            if (!frame) Puts(" draw:textarea-vertical-align=\"top\" draw:auto-grow-height=\"false\""
                             " fo:wrap-option=\"wrap\"");
        }
        Puts("/></style:style>");
    }
}

GWFN void ShHead(const char *tag, int part, unsigned i)
{
    Putc('<'); Puts(tag);
    Puts(" draw:style-name=\""); ShName(part, i); Putc('"');
    Puts(" text:anchor-type=\"paragraph\"");
    AttrNum("draw:z-index", ++gw->shapeId);
}
/* d-Angabe eines Pfades, in 1/100 Punkt ab der Ecke des Objekts */
GWFN void ShD(const GwShape *s)
{
    int i, k, n;
    for (i = 0; i < s->steps; i++) {
        const GwStep *p = &s->step[i];
        Putc(p->cmd);
        n = p->cmd == 'Z' ? 0 : p->cmd == 'C' ? 6 : 2;
        for (k = 0; k < n; k++) {
            double v = (p->x[k] - (k & 1 ? s->y : s->x)) * 100;
            if (k) Putc(' ');
            Num((long)(v < 0 ? v - 0.5 : v + 0.5));
        }
    }
}
GWFN void BeShapes(int part, unsigned i, unsigned n)
{
    const GwShape *s;
    for (; i < n; i++) {
        s = GwHostShape(part, i);
        if (s->kind == GWS_PATH && s->steps == 2) {
            const GwStep *p = s->step;
            ShHead("draw:line", part, i);
            AttrDec("svg:x1", p[0].x[0]); AttrDec("svg:y1", p[0].x[1]);
            AttrDec("svg:x2", p[1].x[0]); AttrDec("svg:y2", p[1].x[1]);
            Puts("><text:p/></draw:line>");
        } else if (s->kind == GWS_PATH) {
            ShHead("draw:path", part, i);
            AttrDec("svg:x", s->x); AttrDec("svg:y", s->y);
            AttrDec("svg:width", s->w); AttrDec("svg:height", s->h);
            Puts(" svg:viewBox=\"0 0 "); Num((long)(s->w * 100 + 0.5));
            Putc(' '); Num((long)(s->h * 100 + 0.5));
            Puts("\" svg:d=\""); ShD(s); Puts("\"/>");
        } else if (ShTurned(s)) {
            /* gedreht wird um die linke obere Ecke, gegen den Uhrzeiger */
            double a = s->rot * 3.14159265358979 / 180, cx = s->x + s->w / 2, cy = s->y + s->h / 2;
            ShHead("draw:custom-shape", part, i);
            AttrDec("svg:width", s->w); AttrDec("svg:height", s->h);
            Puts(" draw:transform=\"rotate("); Dec(-a);
            Puts(") translate("); Dec(cx - (s->w * cos(a) - s->h * sin(a)) / 2);
            Puts("pt, "); Dec(cy - (s->w * sin(a) + s->h * cos(a)) / 2);
            Puts("pt)\">");
            Nested(s->text);
            Puts("<draw:enhanced-geometry svg:viewBox=\"0 0 21600 21600\" draw:type=\"rectangle\""
                 " draw:enhanced-path=\"M 0 0 L 21600 0 21600 21600 0 21600 0 0 Z N\"/></draw:custom-shape>");
        } else {
            char name[32];
            if (s->kind == GWS_PICTURE && !ShImage(s)) continue;
            ShHead("draw:frame", part, i);
            /* LibreOffice legt groesseren Zeilenabstand auch ueber die
             * erste Zeile, GeoWrite nicht: Rahmen entsprechend hoeher */
            AttrDec("svg:x", s->x); AttrDec("svg:y", s->y - s->lead);
            AttrDec("svg:width", s->w);
            if (s->kind == GWS_PICTURE) {
                AttrDec("svg:height", s->h);
                Puts("><draw:image xlink:type=\"simple\" xlink:show=\"embed\""
                     " xlink:actuate=\"onLoad\" xlink:href=\"");
                BeImageName(name, gw->imageCount);
                Puts(name); Puts("\"/></draw:frame>");
            } else {
                AttrDec("svg:height", s->h + s->lead);
                Puts("><draw:text-box>");
                if (s->kind == GWS_TEXT) Nested(s->text); else Puts("<text:p/>");
                Puts("</draw:text-box></draw:frame>");
            }
        }
    }
}
