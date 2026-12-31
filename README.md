# gw2doc – GeoWrite nach Word und OpenDocument

Wandelt GeoWrite-Dokumente am PC in `.docx` und `.odt` um, aus
GeoWorks 1.x ebenso wie aus GEOS 2.x und FreeGEOS 6.
Eine GEOS-Installation ist nicht nötig, die Originale bleiben unverändert.

## Windows

`gw2doc.exe` starten und Dateien oder Ordner in das Fenster ziehen.
Die neuen Dateien heißen wie das Dokument in GEOS, z. B.
`Rechnung 1.docx`. Vorhandene Dateien werden nicht überschrieben.
„Zielordner öffnen“ zeigt die zuletzt geschriebene Datei im Explorer.

![Fenster](shots/fenster.png)

## Linux

    chmod +x gw2doc
    ./gw2doc -both -r -o ~/Texte /pfad/zu/DOCUMENT

Ohne Angaben öffnet sich ein Auswahlfenster (zenity oder kdialog).

## Optionen (Windows und Linux)

| Option | Wirkung |
|---|---|
| `-odt` | ODT statt DOCX |
| `-both` | beides |
| `-r` | auch Unterordner |
| `-o ORDNER` | Ziel für die neuen Dateien |

## Was übernommen wird

Text, Schrift samt Zeichenbreite, Farben, Absatzformate, Tabstopps,
Rahmen, Spalten, Umbrüche, Seitenformat, Kopf- und Fußzeile,
Seitenzahl und Datum, Bilder im Text.
Datumsfelder zeigen das Datum aus dem Dokument; Word und LibreOffice
finden es auch in den Dateieigenschaften.

Aus GEOS 2.x und neuer außerdem alles, was frei auf der Seite liegt:
Linien, Rechtecke, Ellipsen, Bögen, Kurven, Verläufe, Pfeile, Gruppen,
Bilder und Textrahmen, auch gedreht und gestreckt, dazu die Objekte der
Master Page. Zeichnungen bleiben Zeichnungen und lassen sich in Word
und LibreOffice weiter bearbeiten. GeoWrite 1.x kennt keine solchen
Objekte.

- Hinweise, die in GeoWrite nicht gedruckt werden, fehlen absichtlich.
- Verschobene Textbereiche ergeben Seitenränder, Textrahmen oder
  unsichtbare Platzhalter („Platzhalter 1“ …), denen der Text ausweicht.
- Seitenränder, Kopf- und Fußzeile gibt es nur einmal, und zwar die des
  Abschnitts mit dem meisten Text. Ein Deckblatt davor bleibt ohne
  Kopf- und Fußzeile.

Es fehlen: Schrift und Kurven in eingeklebter Vektorgrafik, Muster und
Schraffuren (sie werden halbtransparent), Namen der Formatvorlagen,
Hyperlinks. Schriften, die es am PC nicht gibt, laufen anders breit;
dadurch kann Text auf die nächste Seite rutschen.

## Bauen

`make` (gcc, zlib), Windows-Fassung mit `make windows` (MinGW-w64).
Lizenz: Apache 2.0. Enthält zlib (zlib-Lizenz).

## Aufbau des Quelltextes

Jede Datei beginnt mit einer „Leseanleitung“. In dieser Reihenfolge
liest es sich am leichtesten:

| Datei | Aufgabe |
|---|---|
| `main.c` | Kommandozeile, Windows-Fenster, Dateinamen |
| `gwfile.c/.h` | GeoWrite-Dokument einlesen (`Read2` ab GEOS 2, `Read1` für 1.x) |
| `geosoffs.h` | Lage der Felder in den GEOS-Strukturen, Namen wie in den GEOS-Quellen |
| `gwshape.c/.h` | freie Zeichnungen, Bilder und Textrahmen einlesen |
| `gwlayout.c` | verschobene Textbereiche in Ränder, Rahmen und Platzhalter umsetzen |
| `gwimage.c` | Bitmaps und GStrings als PNG zeichnen |
| `gwzip.c` | ZIP schreiben, Bindeglied zum Kern |
| `core/gwexp.c/.h` | Kern: läuft durch den Text und ruft das Ausgabeformat auf |
| `core/gwdocx.c`, `core/gwodt.c` | schreiben DOCX bzw. ODT |
| `shpdocx.c`, `shpodt.c` | schreiben die freien Objekte |

`core/` ist derselbe Quelltext wie in den FreeGEOS-Übersetzern
[freegeos-docx-impex](https://github.com/JMGeithain/freegeos-docx-impex) und
[freegeos-odt-impex](https://github.com/JMGeithain/freegeos-odt-impex).

## Geprüft (30.12.2026)

26 GeoWrite-Vorlagen aus FreeGEOS und 11 Dokumente aus GeoWorks 1.x,
Ansicht in LibreOffice, mehrere Vorlagen neben GeoWrite selbst
verglichen. Das Windows-Programm lief dabei unter Wine. Nicht geprüft
in Microsoft Word.
