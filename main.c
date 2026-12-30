/* main.c - gw2doc: GeoWrite-Dokumente nach DOCX und ODT umwandeln.
 * Lizenz: Apache 2.0.
 *
 * Leseanleitung:
 * - Kommandozeile (Windows und Linux): gw2doc [-odt|-both] [-r]
 *   [-o Ordner] Datei-oder-Ordner ...
 * - Ohne Angaben: unter Windows ein kleines Fenster, in das man Dateien
 *   ziehen kann (Teil _WIN32 unten), unter Linux ein Auswahlfenster
 *   ueber zenity oder kdialog, wenn eines davon installiert ist.
 * - Ob eine Datei ein GeoWrite-Dokument ist, entscheidet der Inhalt,
 *   nicht die Endung (.000, .001 ...).
 * - Die neue Datei heisst wie das Dokument in GEOS, z. B.
 *   "Rechnung 1.docx". Vorhandene Dateien werden nie ueberschrieben.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <dirent.h>
#include "gwfile.h"
#include "gwzip.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#endif

#define VERSION "1.1"
#ifdef _WIN32
#define SEP "\\"
#else
#define SEP "/"
#endif
static int wantDocx = 1, wantOdt = 0, recurse = 0;
static const char *outDir = 0;
static int filesWritten, filesFailed;
static char *lastFile = 0; /* zuletzt geschriebene Datei */

/* Meldungen gehen auf die Konsole oder in das Fenster */
static void Say(const char *format, ...);

/* ---- Dateien, Pfade in UTF-8 ---- */
#ifdef _WIN32
/* UTF-8 in die Zeichen von Windows umwandeln; Ergebnis mit free */
static wchar_t *ToUtf16(const char *text)
{
    int length = MultiByteToWideChar(CP_UTF8, 0, text, -1, 0, 0);
    wchar_t *wide = malloc(length * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, length);
    return wide;
}

/* ... und zurueck */
static char *ToUtf8(const wchar_t *wide)
{
    int length = WideCharToMultiByte(CP_UTF8, 0, wide, -1, 0, 0, 0, 0);
    char *text = malloc(length);
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, length, 0, 0);
    return text;
}

/* fopen fuer Pfade in UTF-8 */
FILE *OpenUtf8(const char *path, const char *mode)
{
    wchar_t *widePath = ToUtf16(path), *wideMode = ToUtf16(mode);
    FILE *stream = _wfopen(widePath, wideMode);
    free(widePath);
    free(wideMode);
    return stream;
}

/* Ist path ein Ordner? */
static int IsDir(const char *path)
{
    wchar_t *widePath = ToUtf16(path);
    DWORD attrs = GetFileAttributesW(widePath);
    free(widePath);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY);
}
#else
/* Ist path ein Ordner? */
static int IsDir(const char *path)
{
    struct stat info;
    return !stat(path, &info) && S_ISDIR(info.st_mode);
}
#endif
/* Gibt es die Datei? */
static int Exists(const char *path)
{
    FILE *stream = OpenUtf8(path, "rb");
    if (stream) fclose(stream);
    return stream != 0;
}

/* ---- Umwandeln ---- */

/* Zielname: Ordner, GEOS-Name in UTF-8, Endung. Zeichen, die Windows
 * in Dateinamen verbietet, werden zu "_". Gibt es die Datei schon,
 * kommt eine Nummer dazu. */
static char *OutName(const char *inputPath, const char *geosName, const char *extension)
{
    size_t dirLen = 0, index, length;
    char name[160], *result;
    int number;
    for (index = 0; inputPath[index]; index++)
        if (inputPath[index] == '/' || inputPath[index] == '\\') dirLen = index + 1;
    for (length = index = 0; geosName[index] && index < 36; index++) {
        unsigned ch = (unsigned char)geosName[index];
        gwWord code;
        if (ch < 32) continue;
        if (strchr("\\/:*?\"<>|", (int)ch)) ch = '_';
        code = ch < 128 ? (gwWord)ch : GwUni[ch - 128];
        if (code < 0x80)
            name[length++] = (char)code;
        else if (code < 0x800) {
            name[length++] = (char)(0xC0 | code >> 6);
            name[length++] = (char)(0x80 | (code & 63));
        } else {
            name[length++] = (char)(0xE0 | code >> 12);
            name[length++] = (char)(0x80 | (code >> 6 & 63));
            name[length++] = (char)(0x80 | (code & 63));
        }
    }
    while (length && (name[length - 1] == ' ' || name[length - 1] == '.')) length--;
    name[length] = 0;
    if (!length) {
        strncpy(name, inputPath + dirLen, 100);
        name[100] = 0;
    }
    result = malloc((outDir ? strlen(outDir) : dirLen) + 200);
    for (number = 1; number < 1000; number++) {
        if (outDir)
            sprintf(result, "%s" SEP, outDir);
        else {
            memcpy(result, inputPath, dirLen);
            result[dirLen] = 0;
        }
        if (number > 1)
            sprintf(result + strlen(result), "%s (%d).%s", name, number, extension);
        else
            sprintf(result + strlen(result), "%s.%s", name, extension);
        if (!Exists(result)) break;
    }
    return result;
}

/* Eine Datei umwandeln. quiet = beim Durchsuchen von Ordnern: Dateien,
 * die keine GeoWrite-Dokumente sind, stillschweigend uebergehen. */
static void Convert(const char *path, int quiet)
{
    static const char *const reasons[] = {"", "nicht lesbar", "keine GEOS-Datei",
                                          "ein GEOS-Dokument, aber nicht von GeoWrite",
                                          "beschädigt oder unbekannter Aufbau"};
    Doc doc;
    int result = DocOpen(&doc, path), asOdt;
    if (result) {
        if (!quiet || result == DOC_EBAD) {
            Say("FEHLER  %s: %s", path, reasons[result]);
            filesFailed++;
        }
        DocClose(&doc);
        return;
    }
    for (asOdt = 0; asOdt < 2; asOdt++) {
        char *outputPath;
        if (!(asOdt ? wantOdt : wantDocx)) continue;
        outputPath = OutName(path, doc.name, asOdt ? "odt" : "docx");
        result = DocExport(&doc, outputPath, asOdt);
        if (result) {
            Say("FEHLER  %s: kann nicht geschrieben werden", outputPath);
            remove(outputPath);
            filesFailed++;
        } else {
            Say("OK      %s  ->  %s", path, outputPath);
            filesWritten++;
            free(lastFile);
            lastFile = outputPath;
            outputPath = 0;
        }
        free(outputPath);
    }
    if (doc.objectsMissing)
        Say("        Hinweis: Ein frei platziertes Objekt konnte nicht übernommen werden.");
    DocClose(&doc);
}

static void ConvertDir(const char *path, int depth);

/* einen Eintrag eines Ordners behandeln: Unterordner nur mit -r */
static void ConvertDirEntry(const char *dir, const char *name, int depth)
{
    char *fullPath;
    if (!strcmp(name, ".") || !strcmp(name, "..")) return;
    fullPath = malloc(strlen(dir) + strlen(name) + 2);
    sprintf(fullPath, "%s" SEP "%s", dir, name);
    if (IsDir(fullPath)) {
        if (recurse && depth < 30) ConvertDir(fullPath, depth + 1);
    } else
        Convert(fullPath, 1);
    free(fullPath);
}
/* alle GeoWrite-Dokumente eines Ordners, mit -r auch der Unterordner */
static void ConvertDir(const char *path, int depth)
{
#ifdef _WIN32
    wchar_t *widePath = ToUtf16(path);
    _WDIR *dir = _wopendir(widePath);
    struct _wdirent *entry;
    free(widePath);
    if (!dir) return;
    while ((entry = _wreaddir(dir)) != 0) {
        char *name = ToUtf8(entry->d_name);
        ConvertDirEntry(path, name, depth);
        free(name);
    }
    _wclosedir(dir);
#else
    DIR *dir = opendir(path);
    struct dirent *entry;
    if (!dir) return;
    while ((entry = readdir(dir)) != 0) ConvertDirEntry(path, entry->d_name, depth);
    closedir(dir);
#endif
}

/* Datei oder Ordner, wie vom Benutzer angegeben */
static void ConvertPath(const char *path)
{
    if (IsDir(path))
        ConvertDir(path, 0);
    else
        Convert(path, 0);
}

/* Hilfe zur Kommandozeile */
static void ShowUsage(void)
{
    Say("gw2doc " VERSION
        " - GeoWrite-Dokumente nach Word (DOCX) und OpenDocument (ODT)\n"
        "Liest GeoWrite aus GeoWorks 1.x, GEOS 2.x, Breadbox Ensemble und FreeGEOS 6.\n\n"
        "  gw2doc [Optionen] Datei oder Ordner ...\n\n"
        "  -odt        ODT statt DOCX schreiben\n"
        "  -both       beides schreiben\n"
        "  -r          Ordner mit allen Unterordnern\n"
        "  -o ORDNER   neue Dateien in diesen Ordner legen");
}

/* Argumente auswerten; Rueckgabe Anzahl der Pfade */
static int ParseArgs(int argc, char **argv)
{
    int argNo, pathCount = 0;
    for (argNo = 1; argNo < argc; argNo++) {
        if (!strcmp(argv[argNo], "-odt")) {
            wantOdt = 1;
            wantDocx = 0;
        } else if (!strcmp(argv[argNo], "-both"))
            wantOdt = wantDocx = 1;
        else if (!strcmp(argv[argNo], "-r"))
            recurse = 1;
        else if (!strcmp(argv[argNo], "-o") && argNo + 1 < argc)
            outDir = argv[++argNo];
        else if (!strcmp(argv[argNo], "-h") || !strcmp(argv[argNo], "--help"))
            return 0;
        else
            argv[++pathCount] = argv[argNo];
    }
    if (outDir && !IsDir(outDir)) {
        Say("FEHLER  Den Ordner %s gibt es nicht.", outDir);
        exit(2);
    }
    for (argNo = 1; argNo <= pathCount; argNo++) ConvertPath(argv[argNo]);
    return pathCount;
}

#ifndef _WIN32
/* ================= Linux ================= */

/* Meldung ausgeben */
static void Say(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    putchar('\n');
}

/* Start unter Linux */
int main(int argc, char **argv)
{
    char line[4096];
    FILE *dialog;
    int fileCount = 0;
    if (argc > 1) {
        if (!ParseArgs(argc, argv)) {
            ShowUsage();
            return 2;
        }
        return filesFailed ? 1 : 0;
    }
    if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY")) {
        ShowUsage();
        return 2;
    }
    dialog =
        popen("if command -v zenity >/dev/null; then zenity --file-selection --multiple"
              " --separator='\n' --title='GeoWrite-Dokumente umwandeln';"
              " elif command -v kdialog >/dev/null; then kdialog --multiple"
              " --separate-output --getopenfilename . ; fi 2>/dev/null",
              "r");
    while (dialog && fgets(line, sizeof line, dialog)) {
        line[strcspn(line, "\n")] = 0;
        if (line[0]) {
            ConvertPath(line);
            fileCount++;
        }
    }
    if (dialog) pclose(dialog);
    if (!fileCount) {
        ShowUsage();
        return 2;
    }
    sprintf(
        line,
        "if command -v zenity >/dev/null; then zenity --info --text='%d umgewandelt, %d Fehler';"
        " else kdialog --msgbox '%d umgewandelt, %d Fehler'; fi 2>/dev/null",
        filesWritten, filesFailed, filesWritten, filesFailed);
    if (system(line)) { /* Meldung nicht moeglich, steht auch auf der Konsole */
    }
    return filesFailed ? 1 : 0;
}

#else
/* ================= Windows ================= */

enum { ID_PICK = 10, ID_DOCX, ID_ODT, ID_LOG, ID_OPEN };
static HWND logBox; /* Meldungen; 0 = Konsole */

/* Meldung ausgeben */
static void Say(const char *format, ...)
{
    char text[4000];
    wchar_t *wide;
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text - 3, format, args);
    va_end(args);
    if (logBox) {
        strcat(text, "\r\n");
        wide = ToUtf16(text);
        SendMessageW(logBox, EM_SETSEL, (WPARAM)0x7fffffff, (LPARAM)0x7fffffff);
        SendMessageW(logBox, EM_REPLACESEL, 0, (LPARAM)wide);
    } else {
        DWORD written;
        HANDLE console = GetStdHandle(STD_OUTPUT_HANDLE);
        strcat(text, "\n");
        wide = ToUtf16(text);
        if (!WriteConsoleW(console, wide, (DWORD)wcslen(wide), &written, 0))
            WriteFile(console, text, (DWORD)strlen(text), &written, 0); /* umgeleitet */
    }
    free(wide);
}

/* Haekchen auslesen; mindestens ein Format muss gewaehlt sein */
static int ReadFormatBoxes(HWND window)
{
    wantDocx = IsDlgButtonChecked(window, ID_DOCX) == BST_CHECKED;
    wantOdt = IsDlgButtonChecked(window, ID_ODT) == BST_CHECKED;
    if (wantDocx || wantOdt) return 1;
    MessageBoxW(window, L"Bitte DOCX oder ODT ankreuzen.", L"gw2doc", MB_ICONINFORMATION);
    return 0;
}
/* Zielordner im Explorer zeigen, die letzte Datei darin markiert */
static void OpenFolder(HWND window)
{
    char *command;
    wchar_t *wideArg;
    if (!lastFile) return;
    command = malloc(strlen(lastFile) + 20);
    if (Exists(lastFile)) {
        sprintf(command, "/select,\"%s\"", lastFile);
        wideArg = ToUtf16(command);
        ShellExecuteW(window, L"open", L"explorer.exe", wideArg, 0, SW_SHOWNORMAL);
    } else { /* inzwischen geloescht: nur der Ordner */
        char *lastSlash = strrchr(strcpy(command, lastFile), '\\');
        if (lastSlash) lastSlash[1] = 0;
        wideArg = ToUtf16(lastSlash ? command : ".");
        ShellExecuteW(window, L"open", wideArg, 0, 0, SW_SHOWNORMAL);
    }
    free(wideArg);
    free(command);
}

/* Zusammenfassung zeigen, Knopf "Zielordner oeffnen" freigeben */
static void ShowResult(HWND window)
{
    EnableWindow(GetDlgItem(window, ID_OPEN), lastFile != 0);
    Say("%d Datei(en) geschrieben, %d Fehler.\n", filesWritten, filesFailed);
    filesWritten = filesFailed = 0;
}

/* Fensterprozedur: baut das Fenster auf und reagiert auf Knoepfe und
 * hineingezogene Dateien */
static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam,
                                   LPARAM lParam)
{
    static HWND pickButton, infoText;
    static wchar_t fileNames[65536];
    HFONT font;
    switch (message) {
    case WM_CREATE:
        font = CreateFontW(-MulDiv(9, GetDeviceCaps(GetDC(window), LOGPIXELSY), 72), 0, 0,
                           0, 0, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                           L"Segoe UI");
        infoText = CreateWindowW(
            L"STATIC",
            L"GeoWrite-Dokumente oder ganze Ordner in dieses Fenster ziehen.\n"
            L"Die neuen Dateien entstehen im selben Ordner.",
            WS_CHILD | WS_VISIBLE, 14, 12, 560, 40, window, 0, 0, 0);
        pickButton = CreateWindowW(L"BUTTON", L"Dateien w\u00e4hlen\u2026",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP, 14, 58, 150, 30,
                                   window, (HMENU)ID_PICK, 0, 0);
        CreateWindowW(L"BUTTON", L"Zielordner \u00f6ffnen",
                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_DISABLED, 174, 58, 160, 30,
                      window, (HMENU)ID_OPEN, 0, 0);
        CreateWindowW(L"BUTTON", L"Word (DOCX)",
                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 352, 62, 110,
                      22, window, (HMENU)ID_DOCX, 0, 0);
        CreateWindowW(L"BUTTON", L"OpenDocument (ODT)",
                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 468, 62, 170,
                      22, window, (HMENU)ID_ODT, 0, 0);
        CheckDlgButton(window, ID_DOCX, BST_CHECKED);
        logBox = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE |
                                     ES_READONLY | ES_AUTOVSCROLL,
                                 14, 100, 620, 260, window, (HMENU)ID_LOG, 0, 0);
        SendMessageW(logBox, EM_SETLIMITTEXT, 0, 0);
        SendMessageW(infoText, WM_SETFONT, (WPARAM)font, 1);
        SendMessageW(pickButton, WM_SETFONT, (WPARAM)font, 1);
        SendMessageW(logBox, WM_SETFONT, (WPARAM)font, 1);
        SendDlgItemMessageW(window, ID_DOCX, WM_SETFONT, (WPARAM)font, 1);
        SendDlgItemMessageW(window, ID_OPEN, WM_SETFONT, (WPARAM)font, 1);
        SendDlgItemMessageW(window, ID_ODT, WM_SETFONT, (WPARAM)font, 1);
        DragAcceptFiles(window, TRUE);
        return 0;
    case WM_SIZE:
        MoveWindow(logBox, 14, 100, LOWORD(lParam) - 28, HIWORD(lParam) - 114, TRUE);
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wParam, TRANSPARENT);
        return (LRESULT)GetSysColorBrush((HWND)lParam == logBox ? COLOR_WINDOW
                                                                : COLOR_BTNFACE);
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wParam;
        UINT fileNo, fileCount = DragQueryFileW(drop, 0xffffffff, 0, 0);
        if (ReadFormatBoxes(window)) {
            for (fileNo = 0; fileNo < fileCount; fileNo++) {
                char *fullPath;
                DragQueryFileW(drop, fileNo, fileNames, 32768);
                fullPath = ToUtf8(fileNames);
                ConvertPath(fullPath);
                free(fullPath);
            }
            ShowResult(window);
        }
        DragFinish(drop);
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == ID_OPEN) OpenFolder(window);
        if (LOWORD(wParam) == ID_PICK && ReadFormatBoxes(window)) {
            OPENFILENAMEW dialog;
            memset(&dialog, 0, sizeof dialog);
            fileNames[0] = 0;
            dialog.lStructSize = sizeof dialog;
            dialog.hwndOwner = window;
            dialog.lpstrFilter =
                L"GEOS-Dateien (*.000, *.001 \u2026)\0*.0??;*.1??\0Alle Dateien\0*.*\0";
            dialog.lpstrFile = fileNames;
            dialog.nMaxFile = 65536;
            dialog.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST |
                           OFN_HIDEREADONLY;
            if (GetOpenFileNameW(&dialog)) {
                /* eine Datei: ganzer Pfad; mehrere: Ordner, dann Namen */
                wchar_t *nextName = fileNames + wcslen(fileNames) + 1;
                char *dirName = ToUtf8(fileNames);
                if (!*nextName) ConvertPath(dirName);
                for (; *nextName; nextName += wcslen(nextName) + 1) {
                    char *fileCount = ToUtf8(nextName),
                         *fullPath = malloc(strlen(dirName) + strlen(fileCount) + 2);
                    sprintf(fullPath, "%s\\%s", dirName, fileCount);
                    ConvertPath(fullPath);
                    free(fullPath);
                    free(fileCount);
                }
                free(dirName);
                ShowResult(window);
            }
        }
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

/* Start unter Windows: mit Angaben Kommandozeile, sonst Fenster */
int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR commandLine,
                   int showMode)
{
    WNDCLASSW windowClass;
    MSG message;
    HWND window;
    int argc, argNo;
    wchar_t **wideArgs = CommandLineToArgvW(GetCommandLineW(), &argc);
    (void)previous;
    (void)commandLine;
    if (argc > 1) { /* Kommandozeile */
        char **argv = malloc((argc + 1) * sizeof(char *));
        DWORD outputKind = GetFileType(GetStdHandle(STD_OUTPUT_HANDLE));
        if (outputKind != FILE_TYPE_DISK && outputKind != FILE_TYPE_PIPE &&
            AttachConsole(ATTACH_PARENT_PROCESS))
            SetStdHandle(STD_OUTPUT_HANDLE,
                         CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
                                     FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0));
        for (argNo = 0; argNo < argc; argNo++) argv[argNo] = ToUtf8(wideArgs[argNo]);
        if (!ParseArgs(argc, argv)) {
            ShowUsage();
            return 2;
        }
        return filesFailed ? 1 : 0;
    }
    memset(&windowClass, 0, sizeof windowClass);
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.lpszClassName = L"gw2doc";
    windowClass.hCursor = LoadCursor(0, IDC_ARROW);
    windowClass.hIcon = LoadIcon(instance, MAKEINTRESOURCE(1));
    windowClass.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    RegisterClassW(&windowClass);
    window =
        CreateWindowW(L"gw2doc", L"gw2doc \u2013 GeoWrite nach Word und OpenDocument",
                      WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 680, 440, 0, 0,
                      instance, 0);
    ShowWindow(window, showMode);
    while (GetMessageW(&message, 0, 0, 0) > 0)
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    return 0;
}
#endif
