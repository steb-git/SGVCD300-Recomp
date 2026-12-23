/* byod_core.c - see byod_core.h */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "byod_core.h"
#include "pack.h"
#include "disc_game.h"
#include "recomp_rt.h"
#include "game_names.h"
#include "rows.h"

#define ROW_PITCH 31
#define NROWS 10

void byod_library_path(wchar_t *out, size_t n) {
    const wchar_t *la = _wgetenv(L"LOCALAPPDATA");
    _snwprintf(out, n, L"%s\\SGVCD300\\BYOD\\disc.pak", la ? la : L".");
}

void byod_sibling(const wchar_t *library, const wchar_t *name, wchar_t *out, size_t n) {
    _snwprintf(out, n, L"%s", library);
    wchar_t *sl = wcsrchr(out, L'\\'), *fs = wcsrchr(out, L'/');
    if (fs > sl) sl = fs;
    if (sl) _snwprintf(sl + 1, n - (size_t)(sl + 1 - out), L"%s", name);
    else _snwprintf(out, n, L"%s", name);
}

void byod_native_dir(const wchar_t *library, wchar_t *out, size_t n) { byod_sibling(library, L"native", out, n); }

static void save_log(const wchar_t *library) {
    wchar_t p[MAX_PATH * 2]; byod_sibling(library, L"import.log", p, MAX_PATH * 2);
    char *t = import_log_text();
    FILE *f = t ? _wfopen(p, L"wb") : NULL;
    if (f) { fwrite(t, 1, strlen(t), f); fclose(f); }
    free(t);
}

int byod_import(const wchar_t *source, const wchar_t *library, import_report_t *rep, volatile long *done,
                int *recompiled, int *recomp_failed) {
    int total, nrec = 0, nfail = 0;
    *done = 0;
    int rc = disc_import(source, library, rep, done, &total);
    *done = IMPORT_GAMES + IMPORT_PAGES;
    if (rc != 0) { save_log(library); *done = BYOD_IMPORT_STEPS; if (recompiled) *recompiled = 0; if (recomp_failed) *recomp_failed = 0; return rc; }
    wchar_t native[MAX_PATH * 2]; byod_native_dir(library, native, MAX_PATH * 2);
    if (!rrt_available()) import_log(0, "Recompiling: not possible on this PC (%s); the games will run on the built-in emulator", rrt_last_error());
    else if (pack_use_file(library) != 0) import_log(0, "Recompiling: skipped (the saved disc copy could not be reopened)");
    else {
        char dir8[MAX_PATH * 3]; WideCharToMultiByte(CP_UTF8, 0, native, -1, dir8, sizeof dir8, NULL, NULL);
        import_log(0, "Recompiling the games for this PC: each game's 6502 code is translated to C and compiled by TinyCC into %s", dir8);
        import_log(1, "games that hold the same NES program share one recompiled file");
        LARGE_INTEGER f, t0, t1, t2; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
        static uint8_t seen[IMPORT_GAMES][8]; static int seen_game[IMPORT_GAMES]; int nseen = 0;
        size_t total_obj = 0; long total_instr = 0;
        for (int g = 1; g <= IMPORT_GAMES; g++, InterlockedIncrement(done)) {
            char name[32]; uint8_t *d; size_t dn; disc_game_t dg;
            snprintf(name, sizeof name, "NEWROM/G%03d.BIN", g);
            if (pack_read(name, &d, &dn) != 0) { import_log(1, "G%03d: not in the disc copy, skipped", g); continue; }
            int ok = disc_game_load_mem(&dg, d, dn) == 0;
            free(d);
            if (!ok) { import_log(1, "G%03d: no NES game inside, skipped", g); disc_game_free(&dg); continue; }
            uint8_t h[32]; pack_sha256(dg.prg, dg.prg_size, h);
            int dup = -1;
            for (int i = 0; i < nseen && dup < 0; i++) if (!memcmp(seen[i], h, 8)) dup = seen_game[i];
            if (dup >= 0) import_log(1, "G%03d %s: same program as G%03d, shares its recompiled file", g, GAME_NAMES[g - 1], dup);
            else {
                memcpy(seen[nseen], h, 8); seen_game[nseen++] = g;
                QueryPerformanceCounter(&t1);
                int instr = rrt_build(native, dg.prg, dg.prg_size, dg.mapper == 2);
                QueryPerformanceCounter(&t2);
                double ms = (double)(t2.QuadPart - t1.QuadPart) * 1000.0 / (double)f.QuadPart;
                char obj[64]; size_t ob, cb; rrt_last_build(obj, sizeof obj, &ob, &cb);
                if (instr > 0) {
                    nrec++; total_obj += ob; total_instr += instr;
                    import_log(1, "G%03d %s: %d instructions -> %zu KB of C -> %s (%zu KB) in %.0f ms",
                               g, GAME_NAMES[g - 1], instr, (cb + 1023) / 1024, obj, (ob + 1023) / 1024, ms);
                } else {
                    nfail++;
                    import_log(1, "G%03d %s: NOT recompiled (%s); it will run on the built-in emulator", g, GAME_NAMES[g - 1], rrt_last_error());
                }
            }
            disc_game_free(&dg);
        }
        pack_close_file();
        QueryPerformanceCounter(&t2);
        import_log(0, "Recompiled %d games (%ld instructions, %.1f MB) in %.1f s%s", nrec, total_instr,
                   (double)total_obj / 1048576.0, (double)(t2.QuadPart - t0.QuadPart) / (double)f.QuadPart,
                   nfail ? "; some could not be, see the detailed log" : "");
        import_log(0, "While you play, code a game runs that its recompiled file lacks is noted, and the game is recompiled when you leave it");
    }
    import_log(0, "Done");
    save_log(library);
    if (recompiled) *recompiled = nrec;
    if (recomp_failed) *recomp_failed = nfail;
    *done = BYOD_IMPORT_STEPS;
    return 0;
}

/* The app's own menu page for a disc imported from an .iso (which cannot hold the disc's menu pictures):
 * the 10 game names of the page at the disc's row positions, so the arrow, underline, mouse rows and
 * paging all work as with the real pictures. Own design, drawn with Windows text (GDI). */
int byod_draw_page(int page, uint32_t *out, int row_right[10]) {
    const int MW = BYOD_MW, MH = BYOD_MH;
    BITMAPINFO bi; memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = MW; bi.bmiHeader.biHeight = -MH;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bm = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0) : NULL;
    if (!bm) { if (dc) DeleteDC(dc); return -1; }
    HGDIOBJ old = SelectObject(dc, bm);
    uint32_t *px = (uint32_t *)bits;
    for (int y = 0; y < MH; y++) {   /* deep blue to violet, with a lighter band behind the list */
        int r = 18 + 26 * y / MH, g = 22 + 8 * y / MH, b = 54 + 40 * y / MH;
        for (int x = 0; x < MW; x++) {
            int band = (x > 60 && x < 470 && y > 130 && y < 460) ? 10 : 0;
            px[y * MW + x] = (uint32_t)(((r + band) << 16) | ((g + band) << 8) | (b + band));
        }
    }
    for (int x = 0; x < MW; x++) for (int y = 0; y < 6; y++) {   /* accent stripes top and bottom */
        px[y * MW + x] = 0xF2B33D; px[(MH - 1 - y) * MW + x] = 0xF2B33D;
    }
    SetBkMode(dc, TRANSPARENT);
    HFONT head = CreateFontW(-42, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HFONT rowf = CreateFontW(-23, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HFONT pagef = CreateFontW(-24, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HFONT note = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    wchar_t w[160];
    SelectObject(dc, head); SetTextColor(dc, RGB(255, 255, 255));
    TextOutW(dc, 72, 78, L"GAME MENU", 9);
    SelectObject(dc, rowf); SetTextColor(dc, RGB(236, 238, 250));
    for (int r = 0; r < NROWS; r++) {
        int n = (page - 1) * NROWS + r + 1;
        int len = _snwprintf(w, 160, L"%d.%hs", n, GAME_NAMES[n - 1]);
        int x = 104, y = ROW_TOPS[page - 1] + ROW_PITCH * r - 9;   /* baseline just above the underline */
        TextOutW(dc, x, y, w, len);
        SIZE sz; GetTextExtentPoint32W(dc, w, len, &sz);
        if (row_right) row_right[r] = x + sz.cx - 6;
    }
    SelectObject(dc, pagef); SetTextColor(dc, RGB(255, 255, 255));
    int len = _snwprintf(w, 160, L"PAGE %d", page);
    TextOutW(dc, 78, 470, w, len);
    SelectObject(dc, note); SetTextColor(dc, RGB(170, 176, 205));
    len = _snwprintf(w, 160, L"Menu drawn by SGVCD300: the disc's menu pictures are not stored in .iso files.");
    TextOutW(dc, 78, 528, w, len);
    GdiFlush();
    for (int i = 0; i < MW * MH; i++) out[i] = px[i] | 0xFF000000u;
    SelectObject(dc, old);
    DeleteObject(head); DeleteObject(rowf); DeleteObject(pagef); DeleteObject(note);
    DeleteObject(bm); DeleteDC(dc);
    return 0;
}
