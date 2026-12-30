/* gwshape.h - frei auf der Seite liegende Objekte: Zeichnungen, Bilder
 * und Textrahmen. Lizenz: Apache 2.0.
 *
 * Nur im PC-Programm: Unter FreeGEOS gibt GeoWrite diese Objekte beim
 * Export nicht heraus. gwshape.c liest sie aus dem Dokument,
 * shpdocx.c und shpodt.c schreiben sie. Alle Masse in Punkt, gemessen
 * ab der linken oberen Ecke der Seite.
 */
#ifndef GWSHAPE_H
#define GWSHAPE_H
#include "gwexp.h"

/* Ein Schritt eines Umrisses: M = Anfang, L = Linie bis (x[0],x[1]),
 * C = Bezierkurve (zwei Stuetzpunkte, Endpunkt), Z = schliessen */
typedef struct {
    char command;
    double coord[6];
} GwStep;

#define GWS_PATH    1 /* Umriss aus step[] */
#define GWS_PICTURE 2 /* Bild, gr = Token fuer GwHostImage */
#define GWS_TEXT    3 /* Rahmen mit Text aus Teil "text" */
#define GWS_SPACER  4 /* unsichtbar, haelt nur Platz frei */

/* GwShape.dash, wie LineStyle */
#define GWD_SOLID    0
#define GWD_DASH     1
#define GWD_DOT      2
#define GWD_DASHDOT  3
#define GWD_DASHDDOT 4

typedef struct {
    int kind;                    /* GWS_... */
    int group;                   /* gleiche Zahl > 0 = gruppiert */
    int page;                    /* Seite ab 0; Master Page: 0 */
    unsigned long anchor;        /* ab dieser Textposition verankert */
    int wrap;                    /* 1 = der Text laeuft darum herum */
    double x, y, width, height;  /* Umriss, Bild oder ungedrehter Rahmen */
    double rotation;             /* Textrahmen: Grad im Uhrzeigersinn */
    int fill;                    /* 0 keine, 1 Farbe, 2 Verlauf */
    int gradient;                /* 1 nach rechts, 2 nach unten,
                                 * 3 Rechteck, 4 Ellipse (von aussen) */
    int opacity;                 /* Deckung in Prozent */
    GwColor fillColor, endColor; /* Farbe, Endfarbe des Verlaufs */
    int hasLine, dash;           /* Linie vorhanden, Strichart */
    int arrows;                  /* 1 Pfeil am Anfang, 2 am Ende */
    GwColor lineColor;
    double lineWidth;
    GwStep *steps;
    int stepCount;
    gwWord graphicToken;
    int textPart;
    double firstLineExtra; /* Zuschlag der ersten Zeile durch den
                                 * Zeilenabstand, siehe shpodt.c */
    double insetX, insetY; /* Rand zwischen Rahmen und Text */
} GwShape;

/* vom Host: Objekte des Teils (GW_HEADER = Master Page, GW_BODY) in
 * Zeichenreihenfolge, 0 = keins mehr */
const GwShape *GwHostShape(int part, unsigned index);
unsigned long GwHostPos(void); /* Lage des letzten Textstuecks */
void *GwHostPush(void);        /* Leseposition merken ... */
void GwHostPop(void *saved);   /* ... und zurueckholen */
#endif
