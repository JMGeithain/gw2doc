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
static struct { char name[64]; unsigned long crc, csize, size, pos; int method; } entry[256];
static int entries, store, bad;
static unsigned char *data;
static size_t len, cap;
static unsigned dosTime, dosDate;
/* Leseposition im Text */
static int part;
static size_t runNo;

static void Put(unsigned long v, int n)
{
    while (n--) { if (putc((int)(v & 255), out) == EOF) bad = 1; v >>= 8; }
}

/* Kopf eines Eintrags: vor den Daten oder im Verzeichnis am Ende */
static void Head(int i, int central)
{
    Put(central ? 0x02014b50UL : 0x04034b50UL, 4);
    if (central) Put(20, 2);
    Put(20, 2); Put(0, 2);
    Put((unsigned)entry[i].method, 2);
    Put(dosTime, 2); Put(dosDate, 2);
    Put(entry[i].crc, 4); Put(entry[i].csize, 4); Put(entry[i].size, 4);
    Put((unsigned long)strlen(entry[i].name), 2); Put(0, 2);
    if (central) { Put(0, 2); Put(0, 2); Put(0, 2); Put(0, 4); Put(entry[i].pos, 4); }
    fputs(entry[i].name, out);
}

int GwHostOpen(const char *name, int st)
{
    if (entries >= 256) return 0;
    strcpy(entry[entries].name, name);
    store = st;
    len = 0;
    return 1;
}
int GwHostWrite(const char *buf, unsigned n)
{
    data = Grow(data, &cap, len + n, 1);
    memcpy(data + len, buf, n);
    len += n;
    return 1;
}
int GwHostClose(void)
{
    unsigned char *z = 0;
    uLong zn = (uLong)len;
    entry[entries].size = zn;
    entry[entries].crc = crc32(0, data, (uInt)len);
    entry[entries].method = 0;
    if (!store && len) {
        z_stream s;
        memset(&s, 0, sizeof s);
        if (deflateInit2(&s, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) return 0;
        zn = deflateBound(&s, (uLong)len);
        z = malloc(zn);
        if (!z) { deflateEnd(&s); return 0; }
        s.next_in = data; s.avail_in = (uInt)len;
        s.next_out = z; s.avail_out = (uInt)zn;
        deflate(&s, Z_FINISH);
        zn = s.total_out;
        deflateEnd(&s);
        entry[entries].method = 8;
    }
    entry[entries].csize = zn;
    entry[entries].pos = (unsigned long)ftell(out);
    Head(entries, 0);
    if (fwrite(z ? z : data, 1, zn, out) != zn) bad = 1;
    free(z);
    entries++;
    return !bad;
}
void *GwHostAlloc(unsigned size) { return calloc(1, size); }
void GwHostFree(void *p) { free(p); }

void GwHostRewind(int p) { part = p; runNo = 0; }
int GwHostNext(GwRun *r)
{
    const DocPart *p = &doc->part[part];
    const DocRun *q;
    if (runNo >= p->runs) return 0;
    q = &p->run[runNo++];
    r->text = p->text + q->pos;
    r->len = (unsigned)q->len;
    r->ch = q->ch; r->pa = q->pa; r->gr = q->gr;
    return 1;
}
unsigned long GwHostPos(void)
{
    return runNo ? (unsigned long)doc->part[part].run[runNo - 1].pos : 0;
}
const GwShape *GwHostShape(int p, unsigned i)
{
    const ShapeList *l = &doc->shape[p == GW_BODY];
    return (p == GW_BODY || p == GW_HEADER) && i < l->n ? &l->s[i] : 0;
}
void *GwHostPush(void)
{
    size_t *p = malloc(2 * sizeof *p);
    if (!p) { fputs("Zu wenig Speicher.\n", stderr); exit(3); }
    p[0] = (size_t)part; p[1] = runNo;
    return p;
}
void GwHostPop(void *q)
{
    size_t *p = q;
    part = (int)p[0]; runNo = p[1];
    free(p);
}
void GwHostChar(gwWord t, GwChar *c)
{
    memset(c, 0, sizeof *c);
    if (t < doc->chs) *c = doc->ch[t];
    else { strcpy(c->font, "Times New Roman"); c->halfPoints = 24; }
}
void GwHostPara(gwWord t, GwPara *p)
{
    memset(p, 0, sizeof *p);
    if (t < doc->pas) *p = doc->pa[t]; else p->lineSpacing = 256;
}
void GwHostGraphic(gwWord t, GwGraphic *g)
{
    memset(g, 0, sizeof *g);
    if (t < doc->grs) *g = doc->gr[t].g;
}
int GwHostImage(gwWord t)
{
    size_t n;
    unsigned char *p;
    if (t >= doc->grs || !(p = ImagePng(doc, &doc->gr[t], &n))) return 0;
    data = Grow(data, &cap, len + n, 1);
    memcpy(data + len, p, n);
    len += n;
    free(p);
    return 1;
}

int DocExport(Doc *d, const char *path, int odt)
{
    time_t now = time(0);
    struct tm *t = localtime(&now);
    unsigned long dir;
    int rc, i;
    doc = d;
    entries = bad = 0;
    dosTime = (unsigned)(t->tm_hour << 11 | t->tm_min << 5 | t->tm_sec / 2);
    dosDate = (unsigned)((t->tm_year - 80) << 9 | (t->tm_mon + 1) << 5 | t->tm_mday);
    out = OpenUtf8(path, "wb");
    if (!out) return GW_EWRITE;
    rc = odt ? GwExportOdt(&d->page) : GwExportDocx(&d->page);
    dir = (unsigned long)ftell(out);
    for (i = 0; i < entries; i++) Head(i, 1);
    { unsigned long end = (unsigned long)ftell(out);
      Put(0x06054b50UL, 4); Put(0, 4); Put((unsigned)entries, 2); Put((unsigned)entries, 2);
      Put(end - dir, 4); Put(dir, 4); Put(0, 2); }
    if (fclose(out)) bad = 1;
    return rc ? rc : bad ? GW_EWRITE : GW_OK;
}
