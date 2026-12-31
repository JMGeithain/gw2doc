/* geosoffs.h - Lage der Felder in den Datenstrukturen von PC/GEOS.
 * Lizenz: Apache 2.0.
 *
 * Leseanleitung:
 * gw2doc liest GEOS-Dateien Byte fuer Byte, statt sie auf C-Strukturen
 * abzubilden: GEOS packt Strukturen ohne Fuellbytes, PC-Compiler nicht.
 * Jeder Name hier ist der Abstand eines Feldes vom Anfang seiner
 * Struktur in Bytes. Er heisst wie in den GEOS-Quellen, damit man dort
 * nachschlagen kann; die Quelle steht jeweils dabei.
 * Bei Objekten zaehlt der Abstand ab dem Teil der jeweiligen Klasse
 * ("Master Part"). Wo er beginnt, steht im Objekt selbst (OBJ_part).
 */
#ifndef GEOSOFFS_H
#define GEOSOFFS_H

/* GeosFileHeader (Internal/fileStr.def), ab GEOS 2 */
enum { GFH_created = 200 };

/* ---- Grundlagen: VM-Dateien, LMem-Heaps, ChunkArrays ---- */

/* VMFileHeader (vm.def), steht direkt hinter dem GEOS-Dateikopf */
enum { VMFH_signature = 0, VMFH_headerSize = 2, VMFH_headerPos = 4 };
#define VM_FILE_SIG 0xadeb
/* VMHeader: Kopf mit der Tabelle aller Bloecke */
enum { VMH_blockTable = 0x20, VMH_mapBlock = 0x14 };
#define VM_HDR_SIG 0xfb
/* VMBlockHandle: ein Eintrag dieser Tabelle */
enum {
    VMBH_signature = 2,
    VMBH_flags = 3,
    VMBH_fileSize = 6,
    VMBH_filePos = 8,
    VMBH_SIZE = 12
};
#define VMBF_COMPRESSED 0x10
/* LMemBlockHeader: Kopf eines Blocks mit Chunks */
enum { LMBH_offset = 2, LMBH_nHandles = 10 };
/* ChunkArrayHeader */
enum { CAH_count = 0, CAH_elementSize = 2, CAH_offset = 6 };
/* HugeArrayDirectory (hugearr.def) und seine Eintraege */
enum { HAD_dir = 18, HAD_SIZE = 0x1c };
enum { HADE_handle = 6, HADE_SIZE = 8 };

/* Jedes Objekt: Klasse (Bibliothek und Nummer), dann die Lage der
 * einzelnen Teile. Fuer Vis- und GrObj-Klassen ist es der zweite Teil. */
enum { OBJ_library = 0, OBJ_class = 2, OBJ_part = 4 };

/* ---- Text in GEOS 2.x (Objects/Text/tCommon.h) ---- */

/* VisTextCharAttr: Zeichenformat */
enum {
    VTCA_fontID = 0x05,
    VTCA_pointSizeFrac = 0x07,
    VTCA_pointSize = 0x08,
    VTCA_textStyles = 0x0a,
    VTCA_color = 0x0b,
    VTCA_colorFlag = 0x0c,
    VTCA_trackKerning = 0x0f,
    VTCA_fontWidth = 0x12,
    VTCA_extendedStyles = 0x13,
    VTCA_grayScreen = 0x15,
    VTCA_bgColor = 0x18,
    VTCA_bgColorFlag = 0x19,
    VTCA_bgGrayScreen = 0x1c,
    VTCA_SIZE = 0x1d
};
/* VisTextParaAttr: Absatzformat, dahinter die Tabstopps */
enum {
    VTPA_borderFlags = 0x05,
    VTPA_borderColor = 0x07,
    VTPA_borderColorFlag = 0x08,
    VTPA_attributes = 0x0b,
    VTPA_leftMargin = 0x0d,
    VTPA_rightMargin = 0x0f,
    VTPA_paraMargin = 0x11,
    VTPA_lineSpacing = 0x13,
    VTPA_leading = 0x15,
    VTPA_spaceOnTop = 0x17,
    VTPA_spaceOnBottom = 0x19,
    VTPA_bgColor = 0x1b,
    VTPA_bgColorFlag = 0x1c,
    VTPA_numberOfTabs = 0x1f,
    VTPA_borderWidth = 0x20,
    VTPA_borderSpacing = 0x21,
    VTPA_borderGrayScreen = 0x23,
    VTPA_bgGrayScreen = 0x24,
    VTPA_defaultTabs = 0x29,
    VTPA_SIZE = 0x48
};
/* Tab */
enum { T_position = 0, T_attr = 2, T_anchor = 6, TAB_SIZE = 8 };
/* VisTextGraphic: Bild oder Feld im Text */
enum {
    VTG_vmChainLow = 3,
    VTG_vmChainBlock = 5,
    VTG_width = 7,
    VTG_height = 9,
    VTG_type = 0x0b,
    VTG_data = 0x12,
    VTG_SIZE = 0x32
};
/* VisTextInstance: das Textobjekt */
enum {
    VTI_text = 0x11,
    VTI_charAttrRuns = 0x13,
    VTI_paraAttrRuns = 0x15,
    VTI_lrMargin = 0x4c,
    VTI_tbMargin = 0x4d
};
/* Laeufe: Kopf im HugeArray bzw. im Chunk, dann Position und Token */
enum { TLRAH_elementVMBlock = 0x1a, TRAH_elementVMBlock = 8 };
enum { TRAE_position = 0, TRAE_positionHigh = 2, TRAE_token = 3 };
/* ein Textbereich des Haupttextes (VisLargeTextRegionArrayElement) */
enum {
    VLTRAE_charCount = 0,
    VLTRAE_section = 8,
    VLTRAE_left = 10,
    VLTRAE_top = 14,
    VLTRAE_width = 18,
    VLTRAE_height = 20
};

/* ---- GeoWrite 2.x (Appl/GeoWrite/writeDocument.def) ---- */

/* MapBlockHeader */
enum {
    MBH_lineAttrElements = 0x1c,
    MBH_areaAttrElements = 0x1e,
    MBH_grobjBlock = 0x22,
    MBH_pageWidth = 0x28,
    MBH_pageHeight = 0x2a,
    MBH_revisionStamp = 0x44, /* zuletzt gespeichert */
    MBH_SIZE = 0x64
};
/* SectionArrayElement */
enum {
    SAE_numColumns = 9,
    SAE_ruleWidth = 11,
    SAE_columnSpacing = 13,
    SAE_leftMargin = 15,
    SAE_topMargin = 17,
    SAE_rightMargin = 19,
    SAE_bottomMargin = 21,
    SAE_masterPages = 23,
    SAE_SIZE = 0x3c
};
/* ArticleArrayElement */
enum { AAE_articleBlock = 3 };
/* MasterPageBlockHeader: je Chunk (2 Bytes) und Block (2 Bytes) */
enum { MPBH_header = 0x1a, MPBH_footer = 0x1e };

/* ---- Vis- und Grafikobjekte ---- */

/* VI_bounds: vier Woerter */
enum { VI_left = 0, VI_top = 2, VI_right = 4, VI_bottom = 6 };
/* GrObjBodyInstance: Verweis auf das unterste Objekt */
enum { GBI_firstChild = 0x2d };
/* GrObjInstance (grobj.goh) */
enum {
    GOI_drawLink = 0,
    GOI_attrFlags = 8,
    GOI_locks = 0x0d,
    GOI_normalTransform = 0x11,
    GOI_areaAttrToken = 0x15,
    GOI_lineAttrToken = 0x17,
    GOI_own = 0x19
};                              /* ab hier Eigenes der Unterklasse */
#define GOAF_WRAP        0x0003 /* Text umfliesst: 1 Rechteck, 2 eng */
#define GOAF_INSTRUCTION 0x0008 /* Hinweis, wird nicht gedruckt */
#define GOL_HIDDEN       0x2003 /* GOL_SHOW, GOL_DRAW oder GOL_PRINT */
/* Eigenes der Unterklassen */
enum {
    RRI_radius = GOI_own, /* RoundedRect */
    AI_closeType = GOI_own,
    AI_startAngle = 0x1b,
    AI_endAngle = 0x1f, /* Arc */
    GSI_gstringBlock = GOI_own,
    GSI_centerX = 0x1b,
    GSI_centerY = 0x1f,      /* GString */
    GI_firstChild = GOI_own, /* Group */
    OVGI_ward = GOI_own
}; /* GrObjVisGuardian */
/* ObjectTransform: Mitte (DWFixed), Groesse, Matrix (WWFixed) */
enum {
    OT_centerX = 0,
    OT_centerY = 6,
    OT_width = 0x0c,
    OT_height = 0x10,
    OT_matrix = 0x1c,
    OT_SIZE = 44
};
/* GrObjBaseAreaAttrElement, Verlauf: GrObjGradientAreaAttrElement */
enum {
    GOBAAE_r = 5,
    GOBAAE_g = 6,
    GOBAAE_b = 7,
    GOBAAE_mask = 8,
    GOBAAE_pattern = 0x0a,
    GOBAAE_backR = 0x0c,
    GOBAAE_backG = 0x0d,
    GOBAAE_backB = 0x0e,
    GOBAAE_aaeType = 0x0f,
    GOBAAE_areaInfo = 0x10,
    GOGAAE_type = 0x14,
    GOGAAE_endR = 0x15,
    GOGAAE_endG = 0x16,
    GOGAAE_endB = 0x17
};
#define GOAAET_GRADIENT 1
/* GrObjBaseLineAttrElement */
enum {
    GOBLAE_r = 5,
    GOBLAE_g = 6,
    GOBLAE_b = 7,
    GOBLAE_width = 0x0a,
    GOBLAE_mask = 0x0e,
    GOBLAE_style = 0x0f,
    GOBLAE_lineInfo = 0x17
};
#define GOLAIR_ARROW_START 0x80
#define GOLAIR_ARROW_END   0x40
/* VisSplineInstance und ihre Punkte (spline.def) */
enum { VSI_state = 0x11, VSI_lmemBlock = 0x13, VSI_points = 0x15 };
#define SS_CLOSED 0x40
enum { SPS_xFrac = 0, SPS_x = 1, SPS_yFrac = 3, SPS_y = 4, SPS_info = 6, SPS_SIZE = 7 };
#define PIF_CONTROL 0x80 /* Stuetzpunkt statt Ankerpunkt */
#define PIF_PREV    0x10 /* er gehoert zum naechsten Anker */
/* VisBitmapInstance */
enum { VBI_mainKit = 0x14 };

/* ---- GeoWorks 1.x (Library/Convert, convertGeoWrite.def) ---- */

/* feste Chunks im Map-Block und in jedem Seitenblock */
#define OLD_PAGE_ARRAY  (22 + 4)
#define OLD_PAGE_DATA   (22 + 8)
#define OLD_PAGE_OBJECT 0x22
/* Seitenformat; Masse in Punkt */
enum {
    ODD_width8th = 0,
    ODD_height8th = 1,
    ODD_landscape = 2,
    ODD_columns = 3,
    ODD_columnSpacing = 4,
    ODD_columnRule = 5,
    ODD_leftMargin = 10,
    ODD_topMargin = 12,
    ODD_rightMargin = 14,
    ODD_bottomMargin = 16,
    ODD_flags = 18,
    ODD_width = 31,
    ODD_height = 33
};
#define ODF_EXTENDED_SIZE 0x4000
/* Vis-Teil: naechstes Geschwister und erstes Kind */
enum { OVI_linkChunk = 0x0d, OVI_linkBlock = 0x0f, OVI_firstChild = 0x11 };
/* OldVisTextInstance, ab ihrem Textzeiger */
enum {
    OVTI_text = 0x11,
    OVTI_charRuns = 2,
    OVTI_paraRuns = 4,
    OVTI_graphicRuns = 8,
    OVTI_typeFlags = 11
};
/* Zeichenformat */
enum {
    OVTS_fontID = 4,
    OVTS_pointSizeFrac = 6,
    OVTS_pointSize = 7,
    OVTS_textStyles = 9,
    OVTS_color = 10,
    OVTS_colorFlags = 11,
    OVTS_trackKerning = 14,
    OVTS_SIZE = 18
};
/* Absatzformat, dahinter die Tabstopps */
enum {
    OVTR_token = 4,
    OVTR_borderFlags = 6,
    OVTR_borderColor = 8,
    OVTR_borderColorFlags = 9,
    OVTR_attributes = 12,
    OVTR_leftMargin = 13,
    OVTR_rightMargin = 15,
    OVTR_paraMargin = 17,
    OVTR_lineSpacing = 19,
    OVTR_leading = 21,
    OVTR_spaceOnTop = 23,
    OVTR_spaceOnBottom = 25,
    OVTR_bgColor = 27,
    OVTR_bgColorFlags = 28,
    OVTR_numberOfTabs = 31,
    OVTR_SIZE = 36
};
enum { OT_position = 0, OT_attr = 2, OT_anchor = 3, OLD_TAB_SIZE = 4 };
/* Grafik */
enum {
    OVTG_width = 4,
    OVTG_height = 6,
    OVTG_matrix = 8,
    OVTG_moveX = 24,
    OVTG_type = 40,
    OVTG_vmBlock = 44
};
/* Laeufe */
enum { ORA_elementChunk = 0, ORA_elementBlock = 2, ORA_runs = 10, ORA_RUN_SIZE = 4 };
#endif
