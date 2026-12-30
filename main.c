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
static int done, failed;
static char *lastFile = 0;      /* zuletzt geschriebene Datei */

/* Meldungen gehen auf die Konsole oder in das Fenster */
static void Say(const char *fmt, ...);

/* ---- Dateien, Pfade in UTF-8 ---- */
#ifdef _WIN32
static wchar_t *Wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, 0, 0);
    wchar_t *w = malloc(n * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
static char *Narrow(const wchar_t *w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, 0, 0, 0, 0);
    char *s = malloc(n);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, 0, 0);
    return s;
}
FILE *OpenUtf8(const char *path, const char *mode)
{
    wchar_t *p = Wide(path), *m = Wide(mode);
    FILE *f = _wfopen(p, m);
    free(p); free(m);
    return f;
}
static int IsDir(const char *path)
{
    wchar_t *p = Wide(path);
    DWORD a = GetFileAttributesW(p);
    free(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
#else
static int IsDir(const char *path)
{
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}
#endif
static int Exists(const char *path)
{
    FILE *f = OpenUtf8(path, "rb");
    if (f) fclose(f);
    return f != 0;
}

/* ---- Umwandeln ---- */

/* Zielname: Ordner, GEOS-Name in UTF-8, Endung. Zeichen, die Windows
 * in Dateinamen verbietet, werden zu "_". Gibt es die Datei schon,
 * kommt eine Nummer dazu. */
static char *OutName(const char *in, const char *geos, const char *ext)
{
    size_t dir = 0, i, n;
    char name[160], *r;
    int no;
    for (i = 0; in[i]; i++) if (in[i] == '/' || in[i] == '\\') dir = i + 1;
    for (n = i = 0; geos[i] && i < 36; i++) {
        unsigned c = (unsigned char)geos[i];
        gwWord u;
        if (c < 32) continue;
        if (strchr("\\/:*?\"<>|", (int)c)) c = '_';
        u = c < 128 ? (gwWord)c : GwUni[c - 128];
        if (u < 0x80) name[n++] = (char)u;
        else if (u < 0x800) { name[n++] = (char)(0xC0 | u >> 6); name[n++] = (char)(0x80 | (u & 63)); }
        else { name[n++] = (char)(0xE0 | u >> 12); name[n++] = (char)(0x80 | (u >> 6 & 63));
               name[n++] = (char)(0x80 | (u & 63)); }
    }
    while (n && (name[n - 1] == ' ' || name[n - 1] == '.')) n--;
    name[n] = 0;
    if (!n) { strncpy(name, in + dir, 100); name[100] = 0; }
    r = malloc((outDir ? strlen(outDir) : dir) + 200);
    for (no = 1; no < 1000; no++) {
        if (outDir) sprintf(r, "%s" SEP, outDir);
        else { memcpy(r, in, dir); r[dir] = 0; }
        if (no > 1) sprintf(r + strlen(r), "%s (%d).%s", name, no, ext);
        else sprintf(r + strlen(r), "%s.%s", name, ext);
        if (!Exists(r)) break;
    }
    return r;
}

/* Eine Datei umwandeln. quiet = beim Durchsuchen von Ordnern: Dateien,
 * die keine GeoWrite-Dokumente sind, stillschweigend uebergehen. */
static void Convert(const char *path, int quiet)
{
    static const char *const why[] = { "", "nicht lesbar", "keine GEOS-Datei",
        "ein GEOS-Dokument, aber nicht von GeoWrite", "beschädigt oder unbekannter Aufbau" };
    Doc d;
    int rc = DocOpen(&d, path), odt;
    if (rc) {
        if (!quiet || rc == DOC_EBAD) { Say("FEHLER  %s: %s", path, why[rc]); failed++; }
        DocClose(&d);
        return;
    }
    for (odt = 0; odt < 2; odt++) {
        char *to;
        if (!(odt ? wantOdt : wantDocx)) continue;
        to = OutName(path, d.name, odt ? "odt" : "docx");
        rc = DocExport(&d, to, odt);
        if (rc) { Say("FEHLER  %s: kann nicht geschrieben werden", to); remove(to); failed++; }
        else { Say("OK      %s  ->  %s", path, to); done++;
               free(lastFile); lastFile = to; to = 0; }
        free(to);
    }
    if (d.floating)
        Say("        Hinweis: Ein frei platziertes Objekt konnte nicht übernommen werden.");
    DocClose(&d);
}

static void Walk(const char *path, int depth);
static void Visit(const char *dir, const char *name, int depth)
{
    char *p;
    if (!strcmp(name, ".") || !strcmp(name, "..")) return;
    p = malloc(strlen(dir) + strlen(name) + 2);
    sprintf(p, "%s" SEP "%s", dir, name);
    if (IsDir(p)) { if (recurse && depth < 30) Walk(p, depth + 1); }
    else Convert(p, 1);
    free(p);
}
/* alle GeoWrite-Dokumente eines Ordners, mit -r auch der Unterordner */
static void Walk(const char *path, int depth)
{
#ifdef _WIN32
    wchar_t *w = Wide(path);
    _WDIR *d = _wopendir(w);
    struct _wdirent *e;
    free(w);
    if (!d) return;
    while ((e = _wreaddir(d)) != 0) { char *n = Narrow(e->d_name); Visit(path, n, depth); free(n); }
    _wclosedir(d);
#else
    DIR *d = opendir(path);
    struct dirent *e;
    if (!d) return;
    while ((e = readdir(d)) != 0) Visit(path, e->d_name, depth);
    closedir(d);
#endif
}
static void Path(const char *p)
{
    if (IsDir(p)) Walk(p, 0); else Convert(p, 0);
}

static void Usage(void)
{
    Say("gw2doc " VERSION " - GeoWrite-Dokumente nach Word (DOCX) und OpenDocument (ODT)\n"
        "Liest GeoWrite aus GeoWorks 1.x, GEOS 2.x, Breadbox Ensemble und FreeGEOS 6.\n\n"
        "  gw2doc [Optionen] Datei oder Ordner ...\n\n"
        "  -odt        ODT statt DOCX schreiben\n"
        "  -both       beides schreiben\n"
        "  -r          Ordner mit allen Unterordnern\n"
        "  -o ORDNER   neue Dateien in diesen Ordner legen");
}

/* Argumente auswerten; Rueckgabe Anzahl der Pfade */
static int Args(int argc, char **argv)
{
    int i, n = 0;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-odt")) { wantOdt = 1; wantDocx = 0; }
        else if (!strcmp(argv[i], "-both")) wantOdt = wantDocx = 1;
        else if (!strcmp(argv[i], "-r")) recurse = 1;
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) outDir = argv[++i];
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) return 0;
        else argv[++n] = argv[i];
    }
    if (outDir && !IsDir(outDir)) { Say("FEHLER  Den Ordner %s gibt es nicht.", outDir); exit(2); }
    for (i = 1; i <= n; i++) Path(argv[i]);
    return n;
}

#ifndef _WIN32
/* ================= Linux ================= */

static void Say(const char *fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    putchar('\n');
}
int main(int argc, char **argv)
{
    char line[4096];
    FILE *p;
    int n = 0;
    if (argc > 1) {
        if (!Args(argc, argv)) { Usage(); return 2; }
        return failed ? 1 : 0;
    }
    if (!getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY")) { Usage(); return 2; }
    p = popen("if command -v zenity >/dev/null; then zenity --file-selection --multiple"
              " --separator='\n' --title='GeoWrite-Dokumente umwandeln';"
              " elif command -v kdialog >/dev/null; then kdialog --multiple"
              " --separate-output --getopenfilename . ; fi 2>/dev/null", "r");
    while (p && fgets(line, sizeof line, p)) {
        line[strcspn(line, "\n")] = 0;
        if (line[0]) { Path(line); n++; }
    }
    if (p) pclose(p);
    if (!n) { Usage(); return 2; }
    sprintf(line, "if command -v zenity >/dev/null; then zenity --info --text='%d umgewandelt, %d Fehler';"
            " else kdialog --msgbox '%d umgewandelt, %d Fehler'; fi 2>/dev/null",
            done, failed, done, failed);
    if (system(line)) { /* Meldung nicht moeglich, steht auch auf der Konsole */ }
    return failed ? 1 : 0;
}

#else
/* ================= Windows ================= */

enum { ID_PICK = 10, ID_DOCX, ID_ODT, ID_LOG, ID_OPEN };
static HWND logBox;             /* Meldungen; 0 = Konsole */

static void Say(const char *fmt, ...)
{
    char s[4000];
    wchar_t *w;
    va_list a;
    va_start(a, fmt);
    vsnprintf(s, sizeof s - 3, fmt, a);
    va_end(a);
    if (logBox) {
        strcat(s, "\r\n");
        w = Wide(s);
        SendMessageW(logBox, EM_SETSEL, (WPARAM)0x7fffffff, (LPARAM)0x7fffffff);
        SendMessageW(logBox, EM_REPLACESEL, 0, (LPARAM)w);
    } else {
        DWORD n;
        HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
        strcat(s, "\n");
        w = Wide(s);
        if (!WriteConsoleW(h, w, (DWORD)wcslen(w), &n, 0))
            WriteFile(h, s, (DWORD)strlen(s), &n, 0);   /* umgeleitet */
    }
    free(w);
}

/* Haekchen auslesen; mindestens ein Format muss gewaehlt sein */
static int Formats(HWND w)
{
    wantDocx = IsDlgButtonChecked(w, ID_DOCX) == BST_CHECKED;
    wantOdt = IsDlgButtonChecked(w, ID_ODT) == BST_CHECKED;
    if (wantDocx || wantOdt) return 1;
    MessageBoxW(w, L"Bitte DOCX oder ODT ankreuzen.", L"gw2doc", MB_ICONINFORMATION);
    return 0;
}
/* Zielordner im Explorer zeigen, die letzte Datei darin markiert */
static void OpenFolder(HWND w)
{
    char *s;
    wchar_t *arg;
    if (!lastFile) return;
    s = malloc(strlen(lastFile) + 20);
    if (Exists(lastFile)) {
        sprintf(s, "/select,\"%s\"", lastFile);
        arg = Wide(s);
        ShellExecuteW(w, L"open", L"explorer.exe", arg, 0, SW_SHOWNORMAL);
    } else {                            /* inzwischen geloescht: nur der Ordner */
        char *p = strrchr(strcpy(s, lastFile), '\\');
        if (p) p[1] = 0;
        arg = Wide(p ? s : ".");
        ShellExecuteW(w, L"open", arg, 0, 0, SW_SHOWNORMAL);
    }
    free(arg); free(s);
}
static void Result(HWND w)
{
    EnableWindow(GetDlgItem(w, ID_OPEN), lastFile != 0);
    Say("%d Datei(en) geschrieben, %d Fehler.\n", done, failed);
    done = failed = 0;
}

static LRESULT CALLBACK Proc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    static HWND pick, text;
    static wchar_t names[65536];
    HFONT font;
    switch (msg) {
    case WM_CREATE:
        font = CreateFontW(-MulDiv(9, GetDeviceCaps(GetDC(w), LOGPIXELSY), 72), 0, 0, 0, 0, 0, 0, 0,
                           DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        text = CreateWindowW(L"STATIC", L"GeoWrite-Dokumente oder ganze Ordner in dieses Fenster ziehen.\n"
            L"Die neuen Dateien entstehen im selben Ordner.", WS_CHILD | WS_VISIBLE, 14, 12, 560, 40, w, 0, 0, 0);
        pick = CreateWindowW(L"BUTTON", L"Dateien w\u00e4hlen\u2026", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            14, 58, 150, 30, w, (HMENU)ID_PICK, 0, 0);
        CreateWindowW(L"BUTTON", L"Zielordner \u00f6ffnen", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_DISABLED,
            174, 58, 160, 30, w, (HMENU)ID_OPEN, 0, 0);
        CreateWindowW(L"BUTTON", L"Word (DOCX)", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            352, 62, 110, 22, w, (HMENU)ID_DOCX, 0, 0);
        CreateWindowW(L"BUTTON", L"OpenDocument (ODT)", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            468, 62, 170, 22, w, (HMENU)ID_ODT, 0, 0);
        CheckDlgButton(w, ID_DOCX, BST_CHECKED);
        logBox = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL |
            ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 14, 100, 620, 260, w, (HMENU)ID_LOG, 0, 0);
        SendMessageW(logBox, EM_SETLIMITTEXT, 0, 0);
        SendMessageW(text, WM_SETFONT, (WPARAM)font, 1);
        SendMessageW(pick, WM_SETFONT, (WPARAM)font, 1);
        SendMessageW(logBox, WM_SETFONT, (WPARAM)font, 1);
        SendDlgItemMessageW(w, ID_DOCX, WM_SETFONT, (WPARAM)font, 1);
        SendDlgItemMessageW(w, ID_OPEN, WM_SETFONT, (WPARAM)font, 1);
        SendDlgItemMessageW(w, ID_ODT, WM_SETFONT, (WPARAM)font, 1);
        DragAcceptFiles(w, TRUE);
        return 0;
    case WM_SIZE:
        MoveWindow(logBox, 14, 100, LOWORD(lp) - 28, HIWORD(lp) - 114, TRUE);
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush((HWND)lp == logBox ? COLOR_WINDOW : COLOR_BTNFACE);
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wp;
        UINT i, n = DragQueryFileW(drop, 0xffffffff, 0, 0);
        if (Formats(w)) {
            for (i = 0; i < n; i++) {
                char *p;
                DragQueryFileW(drop, i, names, 32768);
                p = Narrow(names);
                Path(p);
                free(p);
            }
            Result(w);
        }
        DragFinish(drop);
        return 0; }
    case WM_COMMAND:
        if (LOWORD(wp) == ID_OPEN) OpenFolder(w);
        if (LOWORD(wp) == ID_PICK && Formats(w)) {
            OPENFILENAMEW o;
            memset(&o, 0, sizeof o);
            names[0] = 0;
            o.lStructSize = sizeof o;
            o.hwndOwner = w;
            o.lpstrFilter = L"GEOS-Dateien (*.000, *.001 \u2026)\0*.0??;*.1??\0Alle Dateien\0*.*\0";
            o.lpstrFile = names;
            o.nMaxFile = 65536;
            o.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
            if (GetOpenFileNameW(&o)) {
                /* eine Datei: ganzer Pfad; mehrere: Ordner, dann Namen */
                wchar_t *q = names + wcslen(names) + 1;
                char *dir = Narrow(names);
                if (!*q) Path(dir);
                for (; *q; q += wcslen(q) + 1) {
                    char *n = Narrow(q), *p = malloc(strlen(dir) + strlen(n) + 2);
                    sprintf(p, "%s\\%s", dir, n);
                    Path(p);
                    free(p); free(n);
                }
                free(dir);
                Result(w);
            }
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSW c;
    MSG m;
    HWND w;
    int argc, i;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &argc);
    (void)prev; (void)cmd;
    if (argc > 1) {                     /* Kommandozeile */
        char **argv = malloc((argc + 1) * sizeof(char *));
        DWORD kind = GetFileType(GetStdHandle(STD_OUTPUT_HANDLE));
        if (kind != FILE_TYPE_DISK && kind != FILE_TYPE_PIPE && AttachConsole(ATTACH_PARENT_PROCESS))
            SetStdHandle(STD_OUTPUT_HANDLE, CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0));
        for (i = 0; i < argc; i++) argv[i] = Narrow(wide[i]);
        if (!Args(argc, argv)) { Usage(); return 2; }
        return failed ? 1 : 0;
    }
    memset(&c, 0, sizeof c);
    c.lpfnWndProc = Proc;
    c.hInstance = inst;
    c.lpszClassName = L"gw2doc";
    c.hCursor = LoadCursor(0, IDC_ARROW);
    c.hIcon = LoadIcon(inst, MAKEINTRESOURCE(1));
    c.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    RegisterClassW(&c);
    w = CreateWindowW(L"gw2doc", L"gw2doc \u2013 GeoWrite nach Word und OpenDocument", WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 680, 440, 0, 0, inst, 0);
    ShowWindow(w, show);
    while (GetMessageW(&m, 0, 0, 0) > 0)
        if (!IsDialogMessageW(w, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}
#endif
