/* disc_import.c - see disc_import.h.
 *
 * Steps: find the .bin (from the .cue if given) -> map it -> ISO 9660 file system (primary volume
 * descriptor at sector 16) -> NEWROM\G###.BIN (data sectors, 2,048 bytes) and SEGMENT\ITEM00##.DAT
 * (MPEG program stream in Form 2 sectors, 2,324 bytes each) -> the menu page is the first picture of
 * video stream E2 (VCD high-resolution still, 704x576), decoded with pl_mpeg -> 24-bit BMP.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdarg.h>

#define PL_MPEG_IMPLEMENTATION
#define PLM_NO_STDIO
#include "pl_mpeg.h"

#include "pack.h"
#include "disc_game.h"
#include "disc_import.h"
#include "ref_disc.h"

#define RAW 2352
#define STEPS (IMPORT_GAMES + IMPORT_PAGES)

static char g_hashes[STEPS * 80 + 64];

const char *disc_import_hash_list(void) { return g_hashes; }

/* ---------- the image ---------- */
typedef struct { const uint8_t *data; uint32_t sectors; HANDLE file, map; int cooked; } image_t;   /* cooked: 2,048-byte sectors (.iso) */

static void image_close(image_t *im) {
    if (im->data) UnmapViewOfFile(im->data);
    if (im->map) CloseHandle(im->map);
    if (im->file && im->file != INVALID_HANDLE_VALUE) CloseHandle(im->file);
    memset(im, 0, sizeof *im);
}

static const uint8_t SYNC[12] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };

static int image_open(image_t *im, const wchar_t *path, char *err, size_t errn) {
    memset(im, 0, sizeof *im);
    im->file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (im->file == INVALID_HANDLE_VALUE) { snprintf(err, errn, "The disc image could not be opened."); return -1; }
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(im->file, &sz) || sz.QuadPart < 17 * 2048) { snprintf(err, errn, "The disc image is too small."); image_close(im); return -1; }
    if (sz.QuadPart > (LONGLONG)900 * 1024 * 1024) { snprintf(err, errn, "The file is too large to be this disc."); image_close(im); return -1; }
    im->map = CreateFileMappingW(im->file, NULL, PAGE_READONLY, 0, 0, NULL);
    im->data = im->map ? (const uint8_t *)MapViewOfFile(im->map, FILE_MAP_READ, 0, 0, 0) : NULL;
    if (!im->data) { snprintf(err, errn, "The disc image could not be read."); image_close(im); return -1; }
    /* raw (2,352-byte sectors with sync marks), whatever the file is called */
    if (sz.QuadPart >= 17 * RAW && memcmp(im->data, SYNC, 12) == 0 && memcmp(im->data + 16 * RAW, SYNC, 12) == 0) {
        im->sectors = (uint32_t)(sz.QuadPart / RAW);
        return 0;
    }
    /* standard .iso: 2,048-byte sectors, the CD file system's volume descriptor at sector 16 */
    if ((sz.QuadPart % 2048) == 0 && im->data[16 * 2048] == 1 && memcmp(im->data + 16 * 2048 + 1, "CD001", 5) == 0) {
        im->sectors = (uint32_t)(sz.QuadPart / 2048);
        im->cooked = 1;
        return 0;
    }
    snprintf(err, errn, "This is not a CD image that can be read (no raw sectors and no CD file system found).");
    image_close(im); return -1;
}

/* user data of one sector: returns 1 for Form 2 (2,324 bytes), 0 for data (2,048), -1 if not readable */
static int payload(const image_t *im, uint32_t lba, const uint8_t **p, int *len) {
    if (lba >= im->sectors) return -1;
    if (im->cooked) { *p = im->data + (uint64_t)lba * 2048; *len = 2048; return 0; }
    const uint8_t *s = im->data + (uint64_t)lba * RAW;
    if (memcmp(s, SYNC, 12) != 0) return -1;
    if (s[15] == 1) { *p = s + 16; *len = 2048; return 0; }
    if (s[15] == 2) {
        int form2 = (s[18] >> 5) & 1;
        *p = s + 24; *len = form2 ? 2324 : 2048;
        return form2;
    }
    return -1;
}

/* a file's bytes: data files are cut to their recorded size; Form 2 files keep every sector's 2,324 bytes */
static uint8_t *read_file(const image_t *im, uint32_t lba, uint32_t size, int whole_form2, size_t *out) {
    uint32_t n = (size + 2047) / 2048;
    size_t cap = whole_form2 ? (size_t)n * 2324 : size;
    uint8_t *buf = (uint8_t *)malloc(cap ? cap : 1);
    size_t pos = 0;
    if (!buf) return NULL;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *p; int len;
        int k = payload(im, lba + i, &p, &len);
        if (k < 0) { free(buf); return NULL; }
        if (!whole_form2 && len > (int)(size - pos)) len = (int)(size - pos);
        if (pos + len > cap) len = (int)(cap - pos);
        memcpy(buf + pos, p, len); pos += len;
    }
    *out = pos;
    return buf;
}

/* ---------- ISO 9660 ---------- */
typedef struct { uint32_t lba, size; } extent_t;
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* looks a name up in a directory (names compared without case and without ";1") */
static int dir_find(const uint8_t *d, size_t n, const char *name, extent_t *e) {
    size_t want = strlen(name), pos = 0;
    while (pos < n) {
        int rec = d[pos];
        if (rec == 0) { pos = (pos / 2048 + 1) * 2048; continue; }
        if (pos + rec > n || rec < 34) break;
        int nl = d[pos + 32];
        const char *nm = (const char *)d + pos + 33;
        int l = nl;
        for (int i = 0; i < nl; i++) if (nm[i] == ';') { l = i; break; }
        if (l > 0 && nm[l - 1] == '.') l--;
        if ((size_t)l == want && _strnicmp(nm, name, l) == 0) { e->lba = le32(d + pos + 2); e->size = le32(d + pos + 10); return 0; }
        pos += rec;
    }
    return -1;
}

static uint8_t *read_dir(const image_t *im, const uint8_t *root_dir, size_t root_n, const char *name, size_t *n) {
    extent_t e;
    if (dir_find(root_dir, root_n, name, &e) != 0 || e.size > 4 * 1024 * 1024) return NULL;
    return read_file(im, e.lba, e.size, 0, n);
}

/* ---------- MPEG program stream: payload of one video stream ---------- */
static uint8_t *demux(const uint8_t *ps, size_t n, int id, size_t *out_n) {
    uint8_t *out = (uint8_t *)malloc(n ? n : 1);
    size_t on = 0, i = 0;
    if (!out) return NULL;
    while (i + 4 <= n) {
        if (ps[i] || ps[i + 1] || ps[i + 2] != 1) { i++; continue; }
        int code = ps[i + 3];
        if (code == 0xBA) {                                   /* pack header */
            if (i + 4 < n && (ps[i + 4] & 0xC0) == 0x40) {    /* MPEG-2 */
                if (i + 14 > n) break;
                i += 14 + (ps[i + 13] & 7);
            } else i += 12;                                   /* MPEG-1 */
            continue;
        }
        if (code >= 0xBB) {                                   /* system header or a PES packet */
            if (i + 6 > n) break;
            size_t start = i + 6, end = start + ((size_t)ps[i + 4] << 8 | ps[i + 5]);
            if (end > n) end = n;
            if (code == id) {
                size_t j = start;
                while (j < end && ps[j] == 0xFF) j++;                      /* stuffing */
                if (j < end && (ps[j] & 0xC0) == 0x40) j += 2;            /* STD buffer size */
                if (j < end) {
                    if ((ps[j] & 0xC0) == 0x80) j += 3 + (j + 2 < end ? ps[j + 2] : 0);   /* MPEG-2 PES header */
                    else if ((ps[j] & 0xF0) == 0x20) j += 5;                            /* PTS */
                    else if ((ps[j] & 0xF0) == 0x30) j += 10;                           /* PTS + DTS */
                    else j += 1;                                                        /* 0x0F: none */
                }
                if (j < end) { memcpy(out + on, ps + j, end - j); on += end - j; }
            }
            i = end;
            continue;
        }
        i += 4;
    }
    *out_n = on;
    return out;
}

/* first picture of an MPEG-1 video stream -> 24-bit BMP file in memory */
static uint8_t *decode_still(uint8_t *es, size_t n, size_t *bmp_n) {
    plm_buffer_t *b = plm_buffer_create_with_memory(es, n, 0);
    if (!b) return NULL;
    plm_buffer_signal_end(b);
    plm_video_t *v = plm_video_create_with_buffer(b, 1);
    if (!v) return NULL;
    plm_frame_t *f = plm_video_decode(v);
    uint8_t *bmp = NULL;
    if (f && f->width >= 64 && f->height >= 64 && f->width <= 1024 && f->height <= 1024) {
        int w = (int)f->width, h = (int)f->height, stride = (w * 3 + 3) & ~3;
        uint8_t *bgra = (uint8_t *)malloc((size_t)w * h * 4);
        size_t size = 54 + (size_t)stride * h;
        bmp = bgra ? (uint8_t *)calloc(1, size) : NULL;
        if (bmp) {
            plm_frame_to_bgra(f, bgra, w * 4);
            uint8_t *hd = bmp;
            hd[0] = 'B'; hd[1] = 'M';
            *(uint32_t *)(hd + 2) = (uint32_t)size; *(uint32_t *)(hd + 10) = 54;
            *(uint32_t *)(hd + 14) = 40; *(int32_t *)(hd + 18) = w; *(int32_t *)(hd + 22) = h;
            *(uint16_t *)(hd + 26) = 1; *(uint16_t *)(hd + 28) = 24;
            *(uint32_t *)(hd + 34) = (uint32_t)(stride * h);
            for (int y = 0; y < h; y++) {          /* BMP rows go bottom-up */
                const uint8_t *s = bgra + (size_t)y * w * 4;
                uint8_t *d = bmp + 54 + (size_t)(h - 1 - y) * stride;
                for (int x = 0; x < w; x++) { d[x * 3] = s[x * 4]; d[x * 3 + 1] = s[x * 4 + 1]; d[x * 3 + 2] = s[x * 4 + 2]; }
            }
            *bmp_n = size;
        }
        free(bgra);
    }
    plm_video_destroy(v);
    return bmp;
}

/* ---------- helpers ---------- */
static void hex(const uint8_t h[32], char out[65]) {
    static const char *X = "0123456789abcdef";
    for (int i = 0; i < 32; i++) { out[i * 2] = X[h[i] >> 4]; out[i * 2 + 1] = X[h[i] & 15]; }
    out[64] = 0;
}

/* ---------- the import log ---------- */
static SRWLOCK g_log_lock = SRWLOCK_INIT;
static char *g_log; static size_t g_log_len, g_log_cap;
static LARGE_INTEGER g_log_t0;

void import_log_reset(void) {
    AcquireSRWLockExclusive(&g_log_lock);
    g_log_len = 0; if (g_log) g_log[0] = 0;
    QueryPerformanceCounter(&g_log_t0);
    ReleaseSRWLockExclusive(&g_log_lock);
}

void import_log(int detail, const char *fmt, ...) {
    char line[700];
    LARGE_INTEGER f, t; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t);
    int n = snprintf(line, sizeof line, "[%7.2f s] %s", (double)(t.QuadPart - g_log_t0.QuadPart) / (double)f.QuadPart, detail ? "  " : "");
    va_list a; va_start(a, fmt);
    int m = vsnprintf(line + n, sizeof line - n - 2, fmt, a);
    va_end(a);
    n += m < 0 ? 0 : (m > (int)sizeof line - n - 3 ? (int)sizeof line - n - 3 : m);
    line[n++] = '\n'; line[n] = 0;
    AcquireSRWLockExclusive(&g_log_lock);
    if (g_log_len + n + 1 > g_log_cap) {
        size_t cap = g_log_cap ? g_log_cap * 2 : 64 * 1024;
        while (cap < g_log_len + n + 1) cap *= 2;
        char *p = (char *)realloc(g_log, cap);
        if (p) { g_log = p; g_log_cap = cap; }
    }
    if (g_log_len + n + 1 <= g_log_cap) { memcpy(g_log + g_log_len, line, n + 1); g_log_len += n; }
    ReleaseSRWLockExclusive(&g_log_lock);
}

char *import_log_text(void) {
    AcquireSRWLockShared(&g_log_lock);
    char *c = (char *)malloc(g_log_len + 1);
    if (c) { if (g_log_len) memcpy(c, g_log, g_log_len); c[g_log_len] = 0; }
    ReleaseSRWLockShared(&g_log_lock);
    return c;
}

static void note_differ(import_report_t *r, const char *what) {
    size_t l = strlen(r->differ);
    if (l > sizeof r->differ - 24) { if (!strstr(r->differ, "...")) strcat_s(r->differ, sizeof r->differ, ", ..."); return; }
    snprintf(r->differ + l, sizeof r->differ - l, "%s%s", l ? ", " : "", what);
}

/* the .bin named by a .cue sheet (FILE "name" BINARY, track MODE2/2352 or MODE1/2352) */
static int bin_from_cue(const wchar_t *cue, wchar_t *bin, size_t binn, char *err, size_t errn) {
    FILE *f = _wfopen(cue, L"rb");
    if (!f) { snprintf(err, errn, "The .cue file could not be opened."); return -1; }
    char line[1024], name[600] = "";
    int raw = 0;
    while (fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!_strnicmp(p, "FILE", 4) && !name[0]) {
            p += 4; while (*p == ' ' || *p == '\t') p++;
            char *e;
            if (*p == '"') { p++; e = strchr(p, '"'); }
            else { e = p; while (*e && *e != ' ' && *e != '\t' && *e != '\r' && *e != '\n') e++; }
            if (e && e > p && (size_t)(e - p) < sizeof name) { memcpy(name, p, e - p); name[e - p] = 0; }
        } else if (!_strnicmp(p, "TRACK", 5)) {
            if (strstr(p, "/2352")) raw = 1;
        }
    }
    fclose(f);
    if (!name[0]) { snprintf(err, errn, "The .cue file names no image file."); return -1; }
    (void)raw;   /* 2,048-byte tracks (ISO-style) are accepted too: image_open tells the two kinds apart */
    /* the name is relative to the .cue's folder (UTF-8 or the local code page) */
    wchar_t wname[600];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, wname, 600) &&
        !MultiByteToWideChar(CP_ACP, 0, name, -1, wname, 600)) { snprintf(err, errn, "The .cue file name could not be read."); return -1; }
    const wchar_t *slash = wcsrchr(cue, L'\\');
    const wchar_t *fs = wcsrchr(cue, L'/');
    if (fs > slash) slash = fs;
    if (wname[0] && (wname[1] == L':' || wname[0] == L'\\')) _snwprintf(bin, binn, L"%s", wname);
    else if (slash) _snwprintf(bin, binn, L"%.*s\\%s", (int)(slash - cue), cue, wname);
    else _snwprintf(bin, binn, L"%s", wname);
    if (GetFileAttributesW(bin) == INVALID_FILE_ATTRIBUTES) {
        snprintf(err, errn, "The image file named in the .cue (%s) is not next to it.", name);
        return -1;
    }
    return 0;
}

/* ---------- the import ---------- */
int disc_import(const wchar_t *source, const wchar_t *library, import_report_t *r,
                volatile long *done, int *total) {
    memset(r, 0, sizeof *r);
    g_hashes[0] = 0;
    import_log_reset();
    *total = STEPS;
    r->have_reference = REF_HAVE;
    wchar_t bin[MAX_PATH * 2];
    size_t sl = wcslen(source);
    char u8[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, source, -1, u8, sizeof u8, NULL, NULL);
    import_log(0, "Importing %s", u8);
    import_log(1, "reference list of a known-good disc: %s", REF_HAVE ? "built in (SHA-256 of every game and menu picture)" : "not in this build");
    if (sl > 4 && !_wcsicmp(source + sl - 4, L".cue")) {
        if (bin_from_cue(source, bin, sizeof bin / sizeof bin[0], r->error, sizeof r->error) != 0) { import_log(0, "Stopped: %s", r->error); return -1; }
        WideCharToMultiByte(CP_UTF8, 0, bin, -1, u8, sizeof u8, NULL, NULL);
        import_log(1, "the .cue sheet names the image file %s", u8);
    } else _snwprintf(bin, sizeof bin / sizeof bin[0], L"%s", source);

    image_t im;
    if (image_open(&im, bin, r->error, sizeof r->error) != 0) { import_log(0, "Stopped: %s", r->error); return -1; }
    import_log(0, "Disc image opened: %s, %u sectors", im.cooked ? "standard .iso (2,048-byte sectors, not a complete rip)"
                                                               : "complete raw rip (2,352-byte sectors)", im.sectors);

    int rc = -1;
    pack_writer_t *pw = NULL;
    uint8_t *root = NULL, *newrom = NULL, *segment = NULL;
    size_t root_n = 0, newrom_n = 0, segment_n = 0;
    const uint8_t *pvd; int len;
    if (payload(&im, 16, &pvd, &len) < 0 || pvd[0] != 1 || memcmp(pvd + 1, "CD001", 5) != 0) {
        snprintf(r->error, sizeof r->error, "No CD file system found in the image."); goto out;
    }
    root = read_file(&im, le32(pvd + 156 + 2), le32(pvd + 156 + 10), 0, &root_n);
    newrom = root ? read_dir(&im, root, root_n, "NEWROM", &newrom_n) : NULL;
    segment = root ? read_dir(&im, root, root_n, "SEGMENT", &segment_n) : NULL;
    {   char vol[33]; memcpy(vol, pvd + 40, 32); vol[32] = 0;
        for (int i = 31; i >= 0 && vol[i] == ' '; i--) vol[i] = 0;
        import_log(1, "CD file system found (volume \"%s\"); NEWROM folder %s, SEGMENT folder %s", vol,
                   newrom ? "found" : "missing", segment ? "found" : "missing"); }
    if (!newrom) {
        snprintf(r->error, sizeof r->error, "This disc has no NEWROM folder, so it is not the Super Game VCD 300 disc (or the dump is damaged).");
        goto out;
    }
    pw = pack_writer_new();
    if (!pw) { snprintf(r->error, sizeof r->error, "Out of memory."); goto out; }

    char name[64], hx[65];
    uint8_t h[32];
    import_log(0, "Copying and checking the 300 games (NEWROM\\G001.BIN .. G300.BIN)");
    for (int g = 1; g <= IMPORT_GAMES; g++, InterlockedIncrement(done)) {
        char fn[16]; extent_t e;
        snprintf(fn, sizeof fn, "G%03d.BIN", g);
        size_t n; uint8_t *d = NULL;
        if (dir_find(newrom, newrom_n, fn, &e) == 0 && e.size <= 4 * 1024 * 1024) d = read_file(&im, e.lba, e.size, 0, &n);
        if (!d) { snprintf(name, sizeof name, "G%03d (missing)", g); note_differ(r, name); import_log(1, "%s: missing or unreadable", fn); continue; }
        r->games_found++;
        pack_sha256(d, n, h); hex(h, hx);
        size_t hl = strlen(g_hashes);
        snprintf(g_hashes + hl, sizeof g_hashes - hl, "G%03d %s\n", g, hx);
        int match = REF_HAVE && !strcmp(hx, REF_GAMES[g - 1]);
        if (match) r->games_match++;
        else if (REF_HAVE) { snprintf(name, sizeof name, "G%03d", g); note_differ(r, name); }
        disc_game_t dg;
        int ok = disc_game_load_mem(&dg, d, n) == 0;
        if (ok) r->games_playable++;
        if (ok) import_log(1, "%s: sector %u, %zu bytes, SHA-256 %.16s..., %s; NES game: mapper %d, PRG %zu KB, CHR %zu KB",
                           fn, e.lba, n, hx, match ? "matches" : REF_HAVE ? "DIFFERS from the known-good disc" : "no reference",
                           dg.mapper, dg.prg_size / 1024, dg.chr_size / 1024);
        else import_log(1, "%s: sector %u, %zu bytes, SHA-256 %.16s..., %s; no NES game found inside (%s)",
                        fn, e.lba, n, hx, match ? "matches" : "differs", dg.note);
        disc_game_free(&dg);
        snprintf(name, sizeof name, "NEWROM/G%03d.BIN", g);
        if (pack_writer_add(pw, name, d, n) != 0) { free(d); snprintf(r->error, sizeof r->error, "Could not compress the games."); goto out; }
        free(d);
    }
    import_log(0, "Games: %d of 300 found, %d match the known-good disc, %d playable", r->games_found, r->games_match, r->games_playable);
    r->iso_image = im.cooked;
    if (im.cooked) {   /* the pictures are in Form 2 sectors, which a 2,048-byte image cannot hold */
        note_differ(r, "menu pictures (not stored in .iso files)");
        InterlockedExchangeAdd(done, IMPORT_PAGES);
        import_log(0, "Menu pictures: skipped, an .iso cannot hold them (they are in Mode 2 Form 2 sectors); the app will draw its own menu");
    } else import_log(0, "Decoding the 30 menu pictures (SEGMENT\\ITEM0001.DAT .. ITEM0030.DAT, VCD stills)");
    for (int p = 1; p <= IMPORT_PAGES && !im.cooked; p++, InterlockedIncrement(done)) {
        char fn[16]; extent_t e;
        snprintf(fn, sizeof fn, "ITEM%04d.DAT", p);
        size_t n = 0, es_n = 0, bmp_n = 0; uint8_t *d = NULL, *es = NULL, *bmp = NULL;
        if (segment && dir_find(segment, segment_n, fn, &e) == 0 && e.size <= 16 * 1024 * 1024) d = read_file(&im, e.lba, e.size, 1, &n);
        if (!d) { snprintf(name, sizeof name, "page %d (missing)", p); note_differ(r, name); import_log(1, "%s: missing or unreadable", fn); continue; }
        r->pages_found++;
        es = demux(d, n, 0xE2, &es_n);      /* VCD high-resolution still */
        free(d);
        if (!es || es_n == 0) { free(es); snprintf(name, sizeof name, "page %d (no picture)", p); note_differ(r, name); import_log(1, "%s: %zu bytes, no picture stream (E2) inside", fn, n); continue; }
        pack_sha256(es, es_n, h); hex(h, hx);
        size_t hl = strlen(g_hashes);
        snprintf(g_hashes + hl, sizeof g_hashes - hl, "P%02d %s\n", p, hx);
        int match = REF_HAVE && !strcmp(hx, REF_PAGES[p - 1]);
        if (match) r->pages_match++;
        else if (REF_HAVE) { snprintf(name, sizeof name, "page %d", p); note_differ(r, name); }
        bmp = decode_still(es, es_n, &bmp_n);
        free(es);
        import_log(1, "%s: sector %u, %zu bytes, MPEG still %zu bytes, SHA-256 %.16s..., %s, %s",
                   fn, e.lba, n, es_n, hx, match ? "matches" : REF_HAVE ? "DIFFERS from the known-good disc" : "no reference",
                   bmp ? "decoded (704x576)" : "could NOT be decoded");
        if (!bmp) { snprintf(name, sizeof name, "page %d (not decoded)", p); note_differ(r, name); continue; }
        r->pages_decoded++;
        snprintf(name, sizeof name, "pages/page%02d.bmp", p);
        int bad = pack_writer_add(pw, name, bmp, bmp_n);
        free(bmp);
        if (bad) { snprintf(r->error, sizeof r->error, "Could not compress the menu pictures."); goto out; }
    }
    if (!im.cooked) import_log(0, "Menu pictures: %d of 30 found, %d match, %d decoded", r->pages_found, r->pages_match, r->pages_decoded);
    if (r->games_playable == 0) { snprintf(r->error, sizeof r->error, "None of the games could be read from this disc."); goto out; }
    if (r->pages_decoded == 0 && !im.cooked) { snprintf(r->error, sizeof r->error, "None of the menu pictures could be read from this disc."); goto out; }

    {   /* what was imported, for Game > Disc... */
        char info[1200];
        SYSTEMTIME t; GetLocalTime(&t);
        const wchar_t *base = wcsrchr(bin, L'\\'); base = base ? base + 1 : bin;
        char base8[300] = "";
        WideCharToMultiByte(CP_UTF8, 0, base, -1, base8, sizeof base8, NULL, NULL);
        int il = snprintf(info, sizeof info,
            "image=%s\nimported=%04d-%02d-%02d %02d:%02d\ngames_found=%d\ngames_match=%d\ngames_playable=%d\n"
            "pages_found=%d\npages_match=%d\npages_decoded=%d\nreference=%d\niso=%d\ndiffer=%s\n",
            base8, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, r->games_found, r->games_match, r->games_playable,
            r->pages_found, r->pages_match, r->pages_decoded, r->have_reference, r->iso_image, r->differ);
        if (pack_writer_add(pw, "disc/info.txt", (const uint8_t *)info, (size_t)il) != 0) { snprintf(r->error, sizeof r->error, "Out of memory."); goto out; }
    }
    {   /* the library folder may not exist yet */
        wchar_t dir[MAX_PATH * 2];
        _snwprintf(dir, sizeof dir / sizeof dir[0], L"%s", library);
        for (wchar_t *p = dir + 3; *p; p++)
            if (*p == L'\\' || *p == L'/') { wchar_t c = *p; *p = 0; CreateDirectoryW(dir, NULL); *p = c; }
    }
    import_log(0, "Compressing (LZMS; duplicate games stored once) and saving the disc copy");
    if (pack_writer_save(pw, library) != 0) { snprintf(r->error, sizeof r->error, "Could not save the imported disc on this PC."); goto out; }
    {   WIN32_FILE_ATTRIBUTE_DATA fa;
        WideCharToMultiByte(CP_UTF8, 0, library, -1, u8, sizeof u8, NULL, NULL);
        if (GetFileAttributesExW(library, GetFileExInfoStandard, &fa))
            import_log(0, "Saved %s (%.1f MB)", u8, (double)fa.nFileSizeLow / 1048576.0);
        if (r->differ[0]) import_log(1, "differences from the known-good disc: %s", r->differ); }
    rc = 0;
out:
    if (rc != 0 && r->error[0]) import_log(0, "Stopped: %s", r->error);
    *done = STEPS;
    pack_writer_free(pw);
    free(root); free(newrom); free(segment);
    image_close(&im);
    return rc;
}
