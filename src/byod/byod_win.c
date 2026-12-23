/* byod_win.c - see byod_win.h */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "byod_win.h"
#include "byod_core.h"
#include "pack.h"

enum { ID_TITLE = 1, ID_INFO, ID_CHOOSE, ID_PLAY, ID_REMOVE, ID_PROGRESS, ID_STATUS, ID_RESULT,
       ID_LOGLABEL, ID_MODE, ID_COPY, ID_SAVE, ID_LOG, TIMER_POLL = 1 };
#define WM_IMPORT_DONE (WM_APP + 1)
#define W 700
#define H 660

static struct {
    HWND hwnd, parent;
    const wchar_t *library;
    int have_disc, changed, running, finished, test, test_rc;
    wchar_t source[MAX_PATH * 2];
    import_report_t rep;
    volatile long done;
    int rc, recompiled, failed;
    char *log;            /* full log text (UTF-8, LF) */
    size_t log_len_shown;
    int detailed;         /* the dropdown: 0 Simple, 1 Detailed (kept between openings) */
    HFONT font, big, mono;
    HBRUSH black;
} S = { .detailed = 0 };

static HWND C(int id) { return GetDlgItem(S.hwnd, id); }
static void set_text(int id, const char *utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    wchar_t *w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (!w) return;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w, n);
    SetWindowTextW(C(id), w);
    free(w);
}
static void show(int id, int on) { ShowWindow(C(id), on ? SW_SHOW : SW_HIDE); }

/* detail lines are "[  1.23 s]   text" (two more spaces after the time); the simple view leaves them out.
 * Returns CRLF text for the edit box (malloc) */
static char *filtered(const char *full, int detailed) {
    size_t n = strlen(full);
    char *o = (char *)malloc(n * 2 + 2), *q = o;
    if (!o) return NULL;
    const char *p = full;
    while (*p) {
        const char *e = strchr(p, '\n'); if (!e) e = p + strlen(p);
        const char *br = (*p == '[') ? strstr(p, "] ") : NULL;
        int detail = br && br < e && br + 3 < e && br[2] == ' ' && br[3] == ' ';
        if (detailed || !detail) {
            if (e > p) { memcpy(q, p, (size_t)(e - p)); q += e - p; *q++ = '\r'; *q++ = '\n'; }
        }
        p = *e ? e + 1 : e;
    }
    if (q >= o + 2) q -= 2;   /* no empty line at the end */
    *q = 0;
    return o;
}

static void refresh_log(int follow) {
    char *f = filtered(S.log ? S.log : "", S.detailed);
    if (!f) return;
    HWND e = C(ID_LOG);
    SCROLLINFO si = { sizeof si, SIF_ALL };
    GetScrollInfo(e, SB_VERT, &si);
    int at_end = si.nPos + (int)si.nPage >= si.nMax;
    set_text(ID_LOG, f[0] ? f : "(nothing logged yet)");
    if (follow && at_end) { SendMessageW(e, EM_SETSEL, (WPARAM)-1, -1); SendMessageW(e, EM_SCROLLCARET, 0, 0); }
    free(f);
}

static void load_saved_log(void) {
    free(S.log); S.log = NULL;
    wchar_t p[MAX_PATH * 2]; byod_sibling(S.library, L"import.log", p, MAX_PATH * 2);
    FILE *f = _wfopen(p, L"rb");
    if (f) {
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        S.log = (char *)calloc((size_t)n + 1, 1);
        if (S.log) fread(S.log, 1, (size_t)n, f);
        fclose(f);
    } else S.log = _strdup("No log was kept for this disc (it was imported by an earlier version).");
}

static const char *info_get(const char *info, const char *key, char *out, size_t n) {
    out[0] = 0;
    size_t kl = strlen(key);
    for (const char *p = info; p && *p; ) {
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            const char *v = p + kl + 1, *e = strchr(v, '\n'); if (!e) e = v + strlen(v);
            size_t l = (size_t)(e - v); if (l >= n) l = n - 1;
            memcpy(out, v, l); out[l] = 0; break;
        }
        p = strchr(p, '\n'); if (p) p++;
    }
    return out;
}

/* the screen for the current state */
static void layout_state(void) {
    if (S.have_disc && !S.running && !S.finished) {
        set_text(ID_TITLE, "Your disc");
        char info[1200] = "", a[300], b[64], c[64], d[64], e[64], f[64], g[64], k[MAX_PATH * 3], text[2000], pg[200];
        uint8_t *dd; size_t dn;
        if (pack_read("disc/info.txt", &dd, &dn) == 0) { if (dn >= sizeof info) dn = sizeof info - 1; memcpy(info, dd, dn); info[dn] = 0; free(dd); }
        WideCharToMultiByte(CP_UTF8, 0, S.library, -1, k, sizeof k, NULL, NULL);
        info_get(info, "image", a, sizeof a); info_get(info, "imported", b, sizeof b);
        info_get(info, "games_playable", c, sizeof c); info_get(info, "games_match", d, sizeof d);
        info_get(info, "pages_decoded", e, sizeof e); info_get(info, "pages_match", f, sizeof f); info_get(info, "iso", g, sizeof g);
        snprintf(pg, sizeof pg, "Menu pages: %s of 30 readable, %s match.", e, f);
        snprintf(text, sizeof text,
                 "Imported from %s on %s.\nGames: %s of 300 readable, %s match the known-good disc.\n%s\nKept at %s",
                 a, b, c, d, !strcmp(g, "1") ? "Menu pages: not in this image (an .iso, not a complete rip); the menu shown is drawn by the app."
                                               : pg, k);
        set_text(ID_INFO, text);
        set_text(ID_CHOOSE, "Import a different dump...");
        set_text(ID_PLAY, "Close"); show(ID_PLAY, 1);
        show(ID_REMOVE, 1);
    } else if (!S.running && !S.finished) {
        set_text(ID_TITLE, "Add your Super Game VCD 300 disc");
        set_text(ID_INFO, "This edition comes without any games or disc pictures. Choose the .cue file (or the .bin or .iso) of your "
                          "own dump of the disc, or drop it on this window. The 300 games and the 30 menu pages are copied to this PC "
                          "(about 16 MB) and checked against a known-good disc; then every game is recompiled into native code for this PC.\n"
                          "Best is a complete rip (BIN/CUE, 2,352-byte sectors). An .iso works for all the games, but it cannot hold the "
                          "disc's menu pictures, so the app then draws its own game menu.");
        set_text(ID_CHOOSE, "Choose disc image...");
        show(ID_PLAY, 0); show(ID_REMOVE, 0);
    }
}

static char g_result[1600];
static void show_result(void) {
    const import_report_t *r = &S.rep;
    char m[1600];
    if (S.rc != 0) snprintf(m, sizeof m, "That file could not be used.\n%s", r->error);
    else {
        int differ = (r->games_found - r->games_match) + (r->pages_found - r->pages_match);
        int missing = (300 - r->games_found) + (r->iso_image ? 0 : 30 - r->pages_found);
        if (r->iso_image)
            snprintf(m, sizeof m, "This is not a complete rip of the disc. %s The disc's 30 menu pictures are in the part of each CD sector "
                     "an .iso leaves out, so the app draws its own game menu. For the disc's own menu, import a complete rip (BIN/CUE) later.",
                     r->have_reference && r->games_match == 300 && r->games_playable == 300 ? "All 300 games were found and match the known-good disc."
                                                                                            : "Some games differ from the known-good disc or are missing.");
        else if (r->have_reference && differ == 0 && missing == 0 && r->games_playable == 300 && r->pages_decoded == 30)
            snprintf(m, sizeof m, "Your disc is ready: all 300 games and 30 menu pages match the known-good disc.");
        else
            snprintf(m, sizeof m, "Your disc is ready, with differences: %d of 300 games and %d of 30 menu pages could be read; "
                     "%d file(s) differ from the known-good disc and %d are missing (another pressing, or a damaged dump). They are kept and tried anyway.%s%s",
                     r->games_playable, r->pages_decoded, differ, missing, r->differ[0] ? "\n" : "", r->differ);
        size_t l = strlen(m);
        if (S.recompiled > 0)
            snprintf(m + l, sizeof m - l, "\n%d games were recompiled into native code for this PC%s", S.recompiled,
                     S.failed ? " (some could not be; they run on the built-in emulator)." : ".");
        else snprintf(m + l, sizeof m - l, "\nThe games could not be recompiled on this PC; they run on the built-in emulator.");
    }
    set_text(ID_RESULT, m);
    snprintf(g_result, sizeof g_result, "%s", m);
    show(ID_RESULT, 1);
}

static DWORD WINAPI import_thread(LPVOID p) {
    (void)p;
    S.rc = byod_import(S.source, S.library, &S.rep, &S.done, &S.recompiled, &S.failed);
    PostMessageW(S.hwnd, WM_IMPORT_DONE, 0, 0);
    return 0;
}

static void start_import(const wchar_t *src) {
    if (S.running) return;
    _snwprintf(S.source, MAX_PATH * 2, L"%s", src);
    S.running = 1; S.finished = 0; S.done = 0;
    pack_close_file();   /* the library may be replaced */
    free(S.log); S.log = NULL; S.log_len_shown = 0;
    EnableWindow(C(ID_CHOOSE), FALSE); show(ID_PLAY, 0); show(ID_REMOVE, 0); show(ID_RESULT, 0);
    show(ID_PROGRESS, 1); show(ID_STATUS, 1);
    SendMessageW(C(ID_PROGRESS), PBM_SETPOS, 0, 0);
    const wchar_t *base = wcsrchr(src, L'\\'); base = base ? base + 1 : src;
    wchar_t st[400]; _snwprintf(st, 400, L"Reading %s ...", base); SetWindowTextW(C(ID_STATUS), st);
    set_text(ID_TITLE, "Importing your disc");
    SetTimer(S.hwnd, TIMER_POLL, 100, NULL);
    HANDLE t = CreateThread(NULL, 0, import_thread, NULL, 0, NULL);
    if (t) CloseHandle(t);
}

static void poll(void) {
    long d = S.done;
    SendMessageW(C(ID_PROGRESS), PBM_SETPOS, (WPARAM)(d * 1000 / BYOD_IMPORT_STEPS), 0);
    char st[160];
    if (d < IMPORT_GAMES) snprintf(st, sizeof st, "Games: %ld of 300", d);
    else if (d < IMPORT_GAMES + IMPORT_PAGES) snprintf(st, sizeof st, "Menu pictures: %ld of 30, then compressing and saving", d - IMPORT_GAMES);
    else if (d < BYOD_IMPORT_STEPS) snprintf(st, sizeof st, "Recompiling the games for this PC: %ld of 300", d - IMPORT_GAMES - IMPORT_PAGES);
    else snprintf(st, sizeof st, "Finishing ...");
    set_text(ID_STATUS, st);
    char *t = import_log_text();
    if (t && strlen(t) != S.log_len_shown) { free(S.log); S.log = t; S.log_len_shown = strlen(t); refresh_log(1); }
    else free(t);
}

static void choose(void) {
    wchar_t file[MAX_PATH * 2] = L"";
    OPENFILENAMEW of = { sizeof of };
    of.hwndOwner = S.hwnd;
    of.lpstrFilter = L"Disc images (*.cue, *.bin, *.iso)\0*.cue;*.bin;*.iso\0All files\0*.*\0";
    of.lpstrFile = file; of.nMaxFile = MAX_PATH * 2;
    of.lpstrTitle = L"Choose your dump of the Super Game VCD 300 disc";
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (GetOpenFileNameW(&of)) start_import(file);
}

static void copy_log(void) {
    char *f = filtered(S.log ? S.log : "", S.detailed);
    if (!f) return;
    int n = MultiByteToWideChar(CP_UTF8, 0, f, -1, NULL, 0);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (size_t)n * sizeof(wchar_t));
    if (g && OpenClipboard(S.hwnd)) {
        MultiByteToWideChar(CP_UTF8, 0, f, -1, (wchar_t *)GlobalLock(g), n); GlobalUnlock(g);
        EmptyClipboard(); if (SetClipboardData(CF_UNICODETEXT, g)) g = NULL;
        CloseClipboard();
    }
    if (g) GlobalFree(g);
    free(f);
}

static void save_log(void) {
    wchar_t file[MAX_PATH * 2] = L"SGVCD300 import log.txt";
    OPENFILENAMEW of = { sizeof of };
    of.hwndOwner = S.hwnd; of.lpstrFilter = L"Text file (*.txt)\0*.txt\0"; of.lpstrDefExt = L"txt";
    of.lpstrFile = file; of.nMaxFile = MAX_PATH * 2; of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&of)) return;
    char *f = filtered(S.log ? S.log : "", S.detailed);
    FILE *o = f ? _wfopen(file, L"wb") : NULL;
    if (o) { fwrite(f, 1, strlen(f), o); fclose(o); }
    free(f);
}

static void remove_disc(void) {
    if (MessageBoxW(S.hwnd, L"Remove the imported disc, its recompiled games and its import log from this PC?\n"
                            L"You can import your dump again at any time.", L"Remove from this PC", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
    pack_close_file();
    DeleteFileW(S.library);
    wchar_t p[MAX_PATH * 2 + 2];
    byod_sibling(S.library, L"import.log", p, MAX_PATH * 2); DeleteFileW(p);
    byod_native_dir(S.library, p, MAX_PATH * 2);
    p[wcslen(p) + 1] = 0;   /* SHFileOperation wants two zeros at the end */
    SHFILEOPSTRUCTW op = { 0 }; op.wFunc = FO_DELETE; op.pFrom = p; op.fFlags = FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    SHFileOperationW(&op);
    S.have_disc = 0; S.changed = 0;
    free(S.log); S.log = NULL;
    show(ID_RESULT, 0);
    layout_state(); refresh_log(0);
}

static HWND make(const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id, HFONT f) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, S.hwnd, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    return c;
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_CREATE: {
        S.hwnd = h;
        NONCLIENTMETRICSW nc = { sizeof nc };
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof nc, &nc, 0);
        S.font = CreateFontIndirectW(&nc.lfMessageFont);
        LOGFONTW lf = nc.lfMessageFont; lf.lfHeight = -22; lf.lfWeight = FW_SEMIBOLD; S.big = CreateFontIndirectW(&lf);
        S.mono = CreateFontW(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
        S.black = CreateSolidBrush(RGB(0, 0, 0));
        make(L"STATIC", L"", SS_LEFT, 20, 14, W - 40, 32, ID_TITLE, S.big);
        make(L"STATIC", L"", SS_LEFT, 20, 52, W - 40, 100, ID_INFO, S.font);
        make(L"BUTTON", L"", BS_DEFPUSHBUTTON | WS_TABSTOP, 20, 158, 200, 30, ID_CHOOSE, S.font);
        make(L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, 230, 158, 140, 30, ID_PLAY, S.font);
        make(L"BUTTON", L"Remove from this PC", BS_PUSHBUTTON | WS_TABSTOP, 380, 158, 170, 30, ID_REMOVE, S.font);
        HWND pb = make(PROGRESS_CLASSW, L"", 0, 20, 200, W - 40, 16, ID_PROGRESS, S.font);
        SendMessageW(pb, PBM_SETRANGE32, 0, 1000);
        make(L"STATIC", L"", SS_LEFT, 20, 220, W - 40, 20, ID_STATUS, S.font);
        make(L"STATIC", L"", SS_LEFT, 20, 244, W - 40, 92, ID_RESULT, S.font);
        make(L"STATIC", L"Import log      Show:", SS_LEFT, 20, 348, 130, 20, ID_LOGLABEL, S.font);
        HWND cb = make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 152, 344, 120, 200, ID_MODE, S.font);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"Simple"); SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"Detailed");
        SendMessageW(cb, CB_SETCURSEL, S.detailed, 0);
        make(L"BUTTON", L"Copy", BS_PUSHBUTTON | WS_TABSTOP, 282, 343, 80, 26, ID_COPY, S.font);
        make(L"BUTTON", L"Save...", BS_PUSHBUTTON | WS_TABSTOP, 368, 343, 80, 26, ID_SAVE, S.font);
        make(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_AUTOHSCROLL | WS_VSCROLL | WS_HSCROLL | WS_BORDER,
             20, 376, W - 40, H - 376 - 20, ID_LOG, S.mono);
        SendMessageW(C(ID_LOG), EM_SETLIMITTEXT, 0, 0);
        show(ID_PROGRESS, 0); show(ID_STATUS, 0); show(ID_RESULT, 0);
        DragAcceptFiles(h, TRUE);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == C(ID_LOG)) {   /* the log: black, light grey text (console look) */
            SetTextColor((HDC)wp, RGB(0xCC, 0xCC, 0xCC)); SetBkColor((HDC)wp, RGB(0, 0, 0));
            return (LRESULT)S.black;
        }
        break;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_CHOOSE: choose(); return 0;
        case ID_PLAY: DestroyWindow(h); return 0;
        case ID_REMOVE: remove_disc(); return 0;
        case ID_COPY: copy_log(); return 0;
        case ID_SAVE: save_log(); return 0;
        case ID_MODE:
            if (HIWORD(wp) == CBN_SELCHANGE) { S.detailed = (int)SendMessageW(C(ID_MODE), CB_GETCURSEL, 0, 0) == 1; refresh_log(0); }
            return 0;
        case IDCANCEL: if (!S.running) DestroyWindow(h); return 0;
        }
        break;
    case WM_DROPFILES: {
        wchar_t f[MAX_PATH * 2];
        if (!S.running && DragQueryFileW((HDROP)wp, 0, f, MAX_PATH * 2)) start_import(f);
        DragFinish((HDROP)wp);
        return 0;
    }
    case WM_TIMER: if (wp == TIMER_POLL) poll(); return 0;
    case WM_IMPORT_DONE:
        KillTimer(h, TIMER_POLL);
        poll();
        free(S.log); S.log = import_log_text(); refresh_log(1);
        S.running = 0; S.finished = 1;
        show(ID_PROGRESS, 0); show(ID_STATUS, 0);
        if (S.rc == 0) { S.have_disc = 1; S.changed = 1; }
        else if (GetFileAttributesW(S.library) != INVALID_FILE_ATTRIBUTES) S.have_disc = 1;   /* an earlier disc is still there */
        set_text(ID_TITLE, S.rc == 0 ? "Your disc is ready" : "That file could not be used");
        show_result();
        EnableWindow(C(ID_CHOOSE), TRUE);
        set_text(ID_CHOOSE, "Import a different dump...");
        if (S.have_disc) { set_text(ID_PLAY, "Start playing"); show(ID_PLAY, 1); SetFocus(C(ID_PLAY)); }
        if (S.test) { S.test_rc = S.rc; DestroyWindow(h); }
        return 0;
    case WM_CLOSE: if (!S.running) DestroyWindow(h); return 0;
    case WM_DESTROY:
        DeleteObject(S.font); DeleteObject(S.big); DeleteObject(S.mono); DeleteObject(S.black);
        S.hwnd = NULL;
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static HWND create(HWND parent, int visible) {
    static int reg;
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    if (!reg) {
        WNDCLASSW wc = { 0 };
        wc.lpfnWndProc = proc; wc.hInstance = GetModuleHandleW(NULL); wc.lpszClassName = L"SGVCD300Disc";
        wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hIcon = LoadIconW(wc.hInstance, MAKEINTRESOURCEW(1));
        RegisterClassW(&wc); reg = 1;
    }
    RECT r = { 0, 0, W, H };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&r, style, FALSE);
    int ww = r.right - r.left, wh = r.bottom - r.top, x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (parent) { RECT pr; GetWindowRect(parent, &pr); x = pr.left + (pr.right - pr.left - ww) / 2; y = pr.top + (pr.bottom - pr.top - wh) / 2; if (y < 0) y = 0; }
    HWND h = CreateWindowExW(WS_EX_DLGMODALFRAME, L"SGVCD300Disc", L"SGVCD300 Recompiled - Your disc", style,
                             x, y, ww, wh, parent, NULL, GetModuleHandleW(NULL), NULL);
    if (h && visible) ShowWindow(h, SW_SHOW);
    return h;
}

static void loop(void) {
    MSG msg;
    while (S.hwnd && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(S.hwnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
}

int byodwin_run(void *parent_hwnd, const wchar_t *library, int has_disc) {
    HWND parent = (HWND)parent_hwnd;
    S.library = library; S.have_disc = has_disc; S.changed = 0; S.running = 0; S.finished = 0; S.test = 0;
    if (!create(parent, 1)) return has_disc ? BYODWIN_KEEP : BYODWIN_NONE;
    if (has_disc) load_saved_log(); else { free(S.log); S.log = NULL; }
    layout_state(); refresh_log(0);
    if (parent) EnableWindow(parent, FALSE);
    loop();
    if (parent) { EnableWindow(parent, TRUE); SetForegroundWindow(parent); }
    if (!S.have_disc) return BYODWIN_NONE;
    return S.changed ? BYODWIN_CHANGED : BYODWIN_KEEP;
}

int byodwin_test(const wchar_t *library, const wchar_t *source, const char *out_txt) {
    S.library = library; S.have_disc = 0; S.changed = 0; S.running = 0; S.finished = 0; S.test = 1; S.test_rc = -1;
    if (!create(NULL, 0)) return -1;
    layout_state();
    start_import(source);
    loop();
    FILE *f = fopen(out_txt, "wb");
    if (f) {
        char *simple = filtered(S.log ? S.log : "", 0), *detailed = filtered(S.log ? S.log : "", 1);
        int ns = 0, nd = 0;
        for (char *p = simple; p && *p; p++) ns += *p == '\n';
        for (char *p = detailed; p && *p; p++) nd += *p == '\n';
        fprintf(f, "import %s; recompiled %d, failed %d; simple view %d lines, detailed view %d lines\r\n",
                S.test_rc == 0 ? "ok" : "FAILED", S.recompiled, S.failed, ns + 1, nd + 1);
        fprintf(f, "result: %s\r\n", g_result);
        fprintf(f, "=== simple\r\n%s\r\n=== detailed (first part)\r\n%.3000s\r\n", simple ? simple : "", detailed ? detailed : "");
        free(simple); free(detailed);
        fclose(f);
    }
    return S.test_rc;
}
