/* gwzip.h - Dokument als DOCX (odt = 0) oder ODT (1) schreiben.
 * Rueckgabe GW_OK, GW_EWRITE oder GW_EMEM. */
#include "gwfile.h"
int DocExport(Doc *document, const char *path, int asOdt);
