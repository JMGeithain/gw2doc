/* gwlayout.c - Textbereiche von GeoWrite auf Seitenraender, Textrahmen
 * und Platzhalter abbilden. Lizenz: Apache 2.0. Wird von gwshape.c
 * eingebunden.
 *
 * Leseanleitung:
 * Jede Spalte jeder Seite ist in GeoWrite ein eigener Bereich (Region),
 * den man verschieben und in der Groesse aendern kann. Word und ODT
 * kennen nur Raender und Spalten. AdjustLayout gleicht das in fuenf
 * Schritten aus:
 *   1. ReadRegions        Bereiche lesen: welcher Text steht wo?
 *   2. RegionsToFrames    Hat eine einspaltige Seite mehrere Bereiche,
 *                         werden alle ausser dem ersten zu Textrahmen.
 *   3. SetMargins         Die Seitenraender richten sich nach den
 *                         Bereichen.
 *   4. FillGaps           Weicht eine Seite davon ab, haelt ein
 *                         unsichtbares Rechteck (GWS_SPACER) den Rest frei.
 *   5. FindPageStarts und Welcher Absatz steht auf welcher Seite? Daran
 *      SetAnchors         werden die freien Objekte der Seite verankert.
 * Alle Masse in Punkt.
 */

#define MAX_REGIONS   20000 /* mehr gilt als beschaedigte Datei */
#define MAX_PAGE      5000
#define UNKNOWN       1e9  /* Rand noch nicht bestimmt */
#define GAP           6    /* kleinere Abweichungen zaehlen nicht */
#define HARDLY_TEXT   5    /* Zeichen; so wenig hat ein Deckblatt */
#define SECTION_BREAK 0x0b /* C_SECTION_BREAK, neue Seite */
#define COLUMN_BREAK  0x0c /* C_COLUMN_BREAK */

/* ein Textbereich */
typedef struct {
    size_t start, length;       /* sein Text im Haupttext */
    int page;                   /* Seite ab 0 */
    double x, y, width, height; /* Lage auf der Seite */
} Region;

/* gemeinsame Daten der fuenf Schritte */
typedef struct {
    Doc *doc;
    DocPart *body;      /* der Haupttext */
    ShapeList *shapes;  /* freie Objekte des Haupttextes */
    ShapeReader reader; /* nur fuer NewShape */
    Region *regions;
    unsigned regionCount;
    int hasColumns;   /* mehrspaltiges Dokument */
    int lastTextPage; /* letzte Seite mit Text, -1 = keine */
    int pageCount;
    size_t *pageStart; /* Textanfang jeder Seite */
    double pageWidth, pageHeight;
    double left, top, right, bottom; /* neue Seitenraender */
} Layout;

/* Abschnitt mit den meisten Zeichen. Der erste zaehlt nur als
 * Deckblatt, wenn er hoechstens eine Seite und kaum Text hat. */
static unsigned FindMainSection(Mem article)
{
    Mem regions = GetChunk(article, GetWord(article, LMBH_offset) + 4);
    unsigned count = ArrayCount(regions), index, mainSection = 0, previous = 0;
    unsigned long sectionChars = 0, mostChars = 0, firstChars = 0;
    for (index = 0; index < count; index++) {
        Mem region = ArrayElem(regions, index);
        unsigned section = GetWord(region, VLTRAE_section);
        if (index && section != previous) sectionChars = 0;
        previous = section;
        sectionChars += GetDword(region, VLTRAE_charCount);
        if (!section) firstChars = sectionChars;
        if (sectionChars > mostChars) {
            mostChars = sectionChars;
            mainSection = section;
        }
    }
    return firstChars > 200 ? 0 : mainSection;
}

/* ---- Hilfen fuer den Text ---- */

static int IsBreak(char ch) { return ch == SECTION_BREAK || ch == COLUMN_BREAK; }

/* Steht unmittelbar vor pos ein Umbruch? */
static int FollowsBreak(const DocPart *docPart, size_t pos)
{
    return pos && pos <= docPart->length && IsBreak(docPart->text[pos - 1]);
}

/* Beginnt bei pos ein Absatz? Das Textende zaehlt auch. */
static int IsParaStart(const DocPart *docPart, size_t pos)
{
    return !pos || pos >= docPart->length || FollowsBreak(docPart, pos) ||
           docPart->text[pos - 1] == '\r';
}

/* Ein Stueck Text samt Format an das Ende eines Teils kopieren */
static void AppendRun(DocPart *target, const char *text, DocRun run)
{
    run.start = target->length;
    target->text =
        GrowArray(target->text, &target->textCap, target->length + run.length + 1, 1);
    memcpy(target->text + target->length, text, run.length);
    target->length += run.length;
    target->runs =
        GrowArray(target->runs, &target->runCap, target->runCount + 1, sizeof run);
    target->runs[target->runCount++] = run;
}

/* Den Text from..to aus source herausnehmen und, wenn target nicht 0
 * ist, dort anhaengen. Die Zeichen selbst bleiben in source stehen, nur
 * kein Lauf (DocRun) zeigt mehr auf sie. So behalten alle anderen
 * Textstellen ihre Position. */
static void CutText(DocPart *source, size_t from, size_t to, DocPart *target)
{
    DocRun *kept = 0; /* die neue Laufliste von source */
    size_t keptCount = 0, capacity = 0, index;
    for (index = 0; index < source->runCount; index++) {
        DocRun run = source->runs[index], piece = run;
        size_t runEnd = run.start + run.length;
        size_t cutStart = run.start > from ? run.start : from;
        size_t cutEnd = runEnd < to ? runEnd : to;
        kept = GrowArray(kept, &capacity, keptCount + 2, sizeof *kept);
        if (cutStart >= cutEnd) { /* Lauf liegt ganz ausserhalb */
            kept[keptCount++] = run;
            continue;
        }
        if (target) {
            piece.length = cutEnd - cutStart;
            AppendRun(target, source->text + cutStart, piece);
        }
        if (cutStart > run.start) { /* Rest davor */
            piece = run;
            piece.length = cutStart - run.start;
            kept[keptCount++] = piece;
        }
        if (cutEnd < runEnd) { /* Rest dahinter */
            piece = run;
            piece.start = cutEnd;
            piece.length = runEnd - cutEnd;
            kept[keptCount++] = piece;
        }
    }
    free(source->runs);
    source->runs = kept;
    source->runCount = keptCount;
    source->runCap = capacity;
}

/* ---- Schritt 1: Bereiche lesen ---- */

/* Rueckgabe 0 = zu wenig Speicher */
static int ReadRegions(Layout *layout, Mem article)
{
    /* das Bereichs-Array ist der dritte Chunk im Article-Block */
    Mem array = GetChunk(article, GetWord(article, LMBH_offset) + 4);
    unsigned count = ArrayCount(array), index;
    size_t textPos = 0, shapeNo;
    if (layout->pageWidth < 1 || layout->pageHeight < 1 || count > MAX_REGIONS) count = 0;
    layout->regions = calloc(count + 1, sizeof(Region));
    if (!layout->regions) return 0;
    layout->lastTextPage = -1;
    for (index = 0; index < count; index++) {
        Mem elem = ArrayElem(array, index);
        Region *region = &layout->regions[index];
        double y = (double)(int)GetDword(elem, VLTRAE_top);
        region->start = textPos;
        region->length = GetDword(elem, VLTRAE_charCount);
        if (region->length > layout->body->length - textPos)
            region->length = layout->body->length - textPos;
        textPos += region->length;
        /* die Seiten liegen in GeoWrite lueckenlos untereinander */
        region->page = y > 0 ? (int)(y / layout->pageHeight) : 0;
        if (region->page > MAX_PAGE) region->page = MAX_PAGE;
        region->x = (double)(int)GetDword(elem, VLTRAE_left);
        region->y = y - region->page * layout->pageHeight;
        region->width = GetWord(elem, VLTRAE_width);
        region->height = GetWord(elem, VLTRAE_height);
        if (region->length && region->page > layout->lastTextPage)
            layout->lastTextPage = region->page;
    }
    /* Seitenzahlen muessen aufsteigen; ab dem ersten Fehler aufhoeren */
    for (index = 1; index < count; index++)
        if (layout->regions[index].page < layout->regions[index - 1].page) count = index;
    layout->regionCount = count;

    layout->pageCount = layout->lastTextPage + 1;
    for (shapeNo = 0; shapeNo < layout->shapes->count; shapeNo++)
        if (layout->shapes->shapes[shapeNo].page + 1 > layout->pageCount)
            layout->pageCount = layout->shapes->shapes[shapeNo].page + 1;
    if (layout->pageCount < 1) layout->pageCount = 1;
    return 1;
}

/* Liegt der Bereich auf derselben Seite wie der vorige? */
static int SamePageAsPrevious(const Layout *layout, unsigned index)
{
    return index && layout->regions[index].page == layout->regions[index - 1].page;
}

/* ---- Schritt 2: weitere Bereiche einer Seite werden Textrahmen ---- */

/* Das geht nur, wenn der Text des Bereichs mit einem Absatz beginnt und
 * endet; sonst fliesst er weiter und bleibt im Haupttext. */
static void RegionsToFrames(Layout *layout)
{
    Doc *doc = layout->doc;
    DocPart *body = layout->body;
    unsigned index;
    for (index = 1; index < layout->regionCount; index++) {
        Region *region = &layout->regions[index];
        size_t start = region->start, end = start + region->length;
        size_t cutFrom = start, cutTo = end;
        int moreOnPage = index + 1 < layout->regionCount &&
                         layout->regions[index + 1].page == region->page;
        GwShape *frame;
        if (!SamePageAsPrevious(layout, index) || !region->length ||
            !IsParaStart(body, start) || !IsParaStart(body, end) ||
            doc->partCount >= DOC_PARTS)
            continue;
        /* Zwischen den Bereichen steht meist ein Spaltenumbruch. Er waere
         * im Haupttext ein Seitenwechsel und muss weg, ausser der Text
         * geht auf der naechsten Seite weiter. */
        if (IsBreak(body->text[end - 1]) && end < body->length && !moreOnPage)
            cutTo--;
        else if (FollowsBreak(body, start) && (moreOnPage || end >= body->length))
            cutFrom--;

        frame = NewShape(&layout->reader, GWS_TEXT);
        frame->page = region->page;
        frame->x = region->x;
        frame->y = region->y;
        frame->width = region->width;
        frame->height = region->height;
        frame->textPart = doc->partCount;
        if (cutTo > start) {
            size_t textEnd = IsBreak(body->text[cutTo - 1]) ? cutTo - 1 : cutTo;
            CutText(body, start, textEnd, &doc->parts[doc->partCount]);
        }
        doc->partCount++;
        CutText(body, cutFrom, cutTo, 0);
        if (cutTo < end && cutFrom == start && FollowsBreak(body, start))
            CutText(body, start - 1, start, 0);
        SetFirstLineExtra(doc, frame);
        region->length = 0;
    }
}

/* ---- Schritt 3: Seitenraender ---- */

static double Smaller(double a, double b) { return a < b ? a : b; }

/* neuer Rand in 1/8 Punkt; Rundungsfehler bis 1 Punkt nicht beachten */
static void SetMargin(gwWord *margin, double value)
{
    if (fabs(value - *margin / 8.0) > 1) *margin = (gwWord)(value * 8);
}

/* Raender so waehlen, dass alle Bereiche hineinpassen. Seiten fast ohne
 * Text (Deckblatt) zaehlen erst, wenn es keine anderen gibt. */
static void SetMargins(Layout *layout)
{
    GwPage *page = &layout->doc->page;
    int attempt;
    unsigned index;
    layout->left = layout->top = layout->right = layout->bottom = UNKNOWN;
    for (attempt = 0; attempt < 2 && layout->left == UNKNOWN; attempt++)
        for (index = 0; index < layout->regionCount; index++) {
            const Region *region = &layout->regions[index];
            double spaceRight = layout->pageWidth - region->x - region->width;
            double spaceBelow = layout->pageHeight - region->y - region->height;
            if (!layout->hasColumns && SamePageAsPrevious(layout, index)) continue;
            if (!attempt && !layout->hasColumns && region->length <= HARDLY_TEXT)
                continue;
            if (region->width < 18 || region->x < 0 || spaceRight < 0) continue;
            layout->left = Smaller(layout->left, region->x);
            layout->top = Smaller(layout->top, region->y);
            layout->right = Smaller(layout->right, spaceRight);
            layout->bottom = Smaller(layout->bottom, spaceBelow);
        }
    if (layout->left == UNKNOWN) return;
    SetMargin(&page->leftMargin, layout->left);
    SetMargin(&page->rightMargin, layout->right);
    SetMargin(&page->topMargin, layout->top);
    /* unten nur vergroessern: ein niedriger Bereich, z. B. fuer eine
     * Ueberschrift, soll nicht die ganze Seite begrenzen */
    if (layout->bottom < 0) layout->bottom = 0;
    if (layout->bottom < page->bottomMargin / 8.0)
        SetMargin(&page->bottomMargin, layout->bottom);
    layout->bottom = page->bottomMargin / 8.0;
}

/* ---- Schritt 4: Luecken freihalten ---- */

static void AddSpacer(Layout *layout, int page, double x, double y, double width,
                      double height)
{
    GwShape *shape;
    if (width <= GAP || height <= GAP) return;
    shape = NewShape(&layout->reader, GWS_SPACER);
    shape->page = page;
    shape->x = x;
    shape->y = y;
    shape->width = width;
    shape->height = height;
    shape->wrap = 1;
}

/* Wo ein Bereich kleiner ist als der Platz zwischen den Raendern, haelt
 * ein unsichtbares Rechteck den Text fern. */
static void FillGaps(Layout *layout)
{
    unsigned index;
    double textWidth = layout->pageWidth - layout->left - layout->right;
    double rightEdge = layout->pageWidth - layout->right;
    double bottomEdge = layout->pageHeight - layout->bottom;
    for (index = 0; index < layout->regionCount; index++) {
        const Region *region = &layout->regions[index], *next = region + 1;
        /* waagerecht betrifft es die Spalte, sonst die ganze Breite */
        double gapX = layout->hasColumns ? region->x : layout->left;
        double gapWidth = layout->hasColumns ? region->width : textWidth;
        double regionRight = region->x + region->width;
        double regionBottom = region->y + region->height;
        if (!layout->hasColumns && SamePageAsPrevious(layout, index)) continue;
        if (region->length <= HARDLY_TEXT) continue;
        /* darueber */
        AddSpacer(layout, region->page, gapX, layout->top, gapWidth,
                  region->y - layout->top);
        /* darunter, wenn der Text in den naechsten Bereich weiterlaeuft */
        if (index + 1 < layout->regionCount && next->length &&
            !FollowsBreak(layout->body, next->start))
            AddSpacer(layout, region->page, gapX, regionBottom, gapWidth,
                      bottomEdge - regionBottom);
        if (layout->hasColumns) continue;
        /* links und rechts daneben */
        AddSpacer(layout, region->page, layout->left, region->y, region->x - layout->left,
                  region->height);
        AddSpacer(layout, region->page, regionRight, region->y, rightEdge - regionRight,
                  region->height);
    }
}

/* ---- Schritt 5: Anker fuer die freien Objekte ---- */

/* Textanfang jeder Seite bestimmen. Seiten ohne Text am Ende bekommen
 * einen Umbruch, damit ihre Zeichnungen einen Platz haben. */
static void FindPageStarts(Layout *layout)
{
    DocPart *body = layout->body;
    size_t *pageStart = layout->pageStart;
    unsigned index = layout->regionCount;
    int page;
    for (page = layout->pageCount - 1; page >= 0; page--) {
        pageStart[page] =
            page == layout->pageCount - 1 ? body->length : pageStart[page + 1];
        while (index && layout->regions[index - 1].page >= page) {
            const Region *region = &layout->regions[--index];
            if (region->page == page && region->length) pageStart[page] = region->start;
        }
    }
    pageStart[0] = 0;
    for (page = layout->lastTextPage < 0 ? 1 : layout->lastTextPage + 1;
         page < layout->pageCount; page++) {
        static const char pageBreak = SECTION_BREAK;
        DocRun run;
        memset(&run, 0, sizeof run);
        run.graphicToken = GW_NONE;
        run.length = 1;
        if (body->runCount) { /* Format des letzten Absatzes behalten */
            run.charToken = body->runs[body->runCount - 1].charToken;
            run.paraToken = body->runs[body->runCount - 1].paraToken;
        } else {
            run.charToken = AddChar(layout->doc, NewChar());
            run.paraToken = AddPara(layout->doc, NewPara());
        }
        AppendRun(body, &pageBreak, run);
        pageStart[page] = body->length;
    }
    pageStart[layout->pageCount] = body->length + 1;
}

/* nach Ankern ordnen; bei gleichem Anker bleibt die Reihenfolge, denn
 * sie bestimmt, was oben liegt (Mischsortieren) */
static void SortShapes(ShapeList *list)
{
    GwShape *sorted = malloc((list->count + 1) * sizeof *sorted);
    size_t width, start, count = list->count;
    if (!sorted) return;
    for (width = 1; width < count; width *= 2) {
        size_t out = 0;
        for (start = 0; start < count; start += 2 * width) {
            size_t middle = start + width < count ? start + width : count;
            size_t end = start + 2 * width < count ? start + 2 * width : count;
            size_t left = start, right = middle;
            while (left < middle || right < end) {
                int takeLeft = right >= end ||
                               (left < middle &&
                                list->shapes[left].anchor <= list->shapes[right].anchor);
                sorted[out++] = list->shapes[takeLeft ? left++ : right++];
            }
        }
        memcpy(list->shapes, sorted, count * sizeof *sorted);
    }
    free(sorted);
}

#define NO_ANCHOR ((size_t)-1)

/* Anker einer Seite ist der erste Absatz, der auf ihr beginnt, sonst
 * der letzte davor. Gesucht wird nur in dem Text, der nach RegionsToFrames
 * uebrig ist, also in den Laeufen. */
static void SetAnchors(Layout *layout)
{
    const DocPart *body = layout->body;
    const size_t *pageStart = layout->pageStart;
    size_t *anchors = malloc((size_t)layout->pageCount * sizeof *anchors);
    size_t runNo, offset, lastPara = 0;
    char previousChar = '\r'; /* der Text beginnt mit einem Absatz */
    int page;
    if (!anchors) return;
    for (page = 0; page < layout->pageCount; page++) anchors[page] = NO_ANCHOR;
    page = 0;
    for (runNo = 0; runNo <= body->runCount; runNo++) {
        /* der letzte Durchlauf steht fuer den leeren Absatz, der auf
         * einen Umbruch am Textende folgt */
        int atEnd = runNo == body->runCount;
        size_t runStart = atEnd ? body->length : body->runs[runNo].start;
        size_t runLength =
            atEnd ? (size_t)IsBreak(previousChar) : body->runs[runNo].length;
        for (offset = 0; offset < runLength; offset++) {
            size_t pos = runStart + offset;
            if (previousChar == '\r' || IsBreak(previousChar)) {
                while (page < layout->pageCount && pos >= pageStart[page + 1]) {
                    if (anchors[page] == NO_ANCHOR) anchors[page] = lastPara;
                    page++;
                }
                if (page < layout->pageCount && pos >= pageStart[page] &&
                    anchors[page] == NO_ANCHOR)
                    anchors[page] = pos;
                lastPara = pos;
            }
            previousChar = pos < body->length ? body->text[pos] : 0;
        }
    }
    for (; page < layout->pageCount; page++)
        if (anchors[page] == NO_ANCHOR) anchors[page] = lastPara;
    for (offset = 0; offset < layout->shapes->count; offset++) {
        GwShape *shape = &layout->shapes->shapes[offset];
        shape->anchor = (unsigned long)anchors[shape->page];
    }
    free(anchors);
    SortShapes(layout->shapes);
}

/* Einstieg: article ist der Article-Block des Haupttextes */
static void AdjustLayout(Doc *doc, Mem article)
{
    Layout layout;
    memset(&layout, 0, sizeof layout);
    layout.doc = doc;
    layout.body = &doc->parts[GW_BODY];
    layout.shapes = &doc->shapes[1];
    layout.reader.doc = doc;
    layout.reader.part = GW_BODY;
    layout.pageWidth = doc->page.width;
    layout.pageHeight = doc->page.height;
    layout.hasColumns = doc->page.columns > 1;
    if (!ReadRegions(&layout, article)) return;
    layout.pageStart = calloc((size_t)layout.pageCount + 1, sizeof *layout.pageStart);
    if (layout.pageStart) {
        if (!layout.hasColumns) RegionsToFrames(&layout);
        SetMargins(&layout);
        if (layout.left != UNKNOWN) FillGaps(&layout);
        FindPageStarts(&layout);
        SetAnchors(&layout);
        free(layout.pageStart);
    }
    free(layout.regions);
}
