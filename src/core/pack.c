/* pack.c - reading the built-in data pack (see pack.h) */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <compressapi.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pack.h"

static const uint8_t *g_pack;
static size_t g_pack_size;
static int g_looked;
static uint8_t *g_file_pack;   /* pack_use_file: owned copy */

static void find_pack(void) {
    if (g_looked || g_file_pack) return;
    g_looked = 1;
    HMODULE mod = NULL;   /* the module this code is in: the program, or engine.dll in the WinUI version */
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)(void *)find_pack, &mod)) return;
    HRSRC r = FindResourceW(mod, L"SGVPACK", MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    if (!r) return;
    HGLOBAL h = LoadResource(mod, r);
    const uint8_t *p = h ? (const uint8_t *)LockResource(h) : NULL;
    DWORD n = SizeofResource(mod, r);
    if (!p || n < 12 || memcmp(p, PACK_MAGIC, 8) != 0) return;
    g_pack = p; g_pack_size = n;
}

int pack_present(void) { find_pack(); return g_pack != NULL; }

int pack_read(const char *name, uint8_t **data, size_t *size) {
    find_pack();
    if (!g_pack) return -1;
    uint32_t count; memcpy(&count, g_pack + 8, 4);
    const pack_entry_t *e = (const pack_entry_t *)(g_pack + 12);
    if (12 + (size_t)count * sizeof *e > g_pack_size) return -1;
    for (uint32_t i = 0; i < count; i++) {
        if (_stricmp(e[i].name, name) != 0) continue;
        if ((size_t)e[i].offset + e[i].csize > g_pack_size) return -1;
        uint8_t *out = (uint8_t *)malloc(e[i].size ? e[i].size : 1);
        if (!out) return -1;
        DECOMPRESSOR_HANDLE d;
        if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, NULL, &d)) { free(out); return -1; }
        SIZE_T got = 0;
        BOOL ok = Decompress(d, g_pack + e[i].offset, e[i].csize, out, e[i].size, &got);
        CloseDecompressor(d);
        if (!ok || got != e[i].size) { free(out); return -1; }
        *data = out; *size = e[i].size;
        return 0;
    }
    return -1;
}

int pack_prepare_sdl(void) {
    uint8_t *dll; size_t n;
    if (pack_read("SDL2.dll", &dll, &n) != 0) return 0;   /* not a portable build: SDL2.dll sits next to the program */
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (!len || len >= MAX_PATH - 64) GetTempPathW(MAX_PATH, dir);
    /* one folder per SDL2.dll size, so a newer SDL in a later build does not clash with an older copy */
    _snwprintf(path, MAX_PATH, L"%s\\SGVCD300", dir); CreateDirectoryW(path, NULL);
    _snwprintf(path, MAX_PATH, L"%s\\SGVCD300\\runtime-%u", dir, (unsigned)n); CreateDirectoryW(path, NULL);
    _snwprintf(path, MAX_PATH, L"%s\\SGVCD300\\runtime-%u\\SDL2.dll", dir, (unsigned)n);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    int have = GetFileAttributesExW(path, GetFileExInfoStandard, &fa) && fa.nFileSizeLow == n && fa.nFileSizeHigh == 0;
    if (!have) {
        HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        DWORD w = 0;
        if (f != INVALID_HANDLE_VALUE) { WriteFile(f, dll, (DWORD)n, &w, NULL); CloseHandle(f); }
        if (w != n) { free(dll); return -1; }
    }
    free(dll);
    /* loaded now under the name SDL2.dll, so the delay-load helper finds this copy */
    return LoadLibraryW(path) ? 0 : -1;
}


int pack_prepare_tcc(wchar_t *dir, size_t dir_len) {
    static const char *names[] = { "tcc/libtcc.dll", "tcc/include/tccdefs.h", "tcc/lib/libtcc1.a" };
    uint8_t *d; size_t n;
    if (pack_read(names[0], &d, &n) != 0) return -1;
    free(d);
    wchar_t base[MAX_PATH], path[MAX_PATH];
    DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (!len || len >= MAX_PATH - 80) GetTempPathW(MAX_PATH, base);
    /* one folder per libtcc.dll size, so another TinyCC in a later build does not mix with this one */
    _snwprintf(path, MAX_PATH, L"%s\\SGVCD300", base); CreateDirectoryW(path, NULL);
    _snwprintf(dir, dir_len, L"%s\\SGVCD300\\tcc-%u", base, (unsigned)n); CreateDirectoryW(dir, NULL);
    _snwprintf(path, MAX_PATH, L"%s\\include", dir); CreateDirectoryW(path, NULL);
    _snwprintf(path, MAX_PATH, L"%s\\lib", dir); CreateDirectoryW(path, NULL);
    for (int i = 0; i < 3; i++) {
        if (pack_read(names[i], &d, &n) != 0) return -1;
        _snwprintf(path, MAX_PATH, L"%s\\%hs", dir, names[i] + 4);
        for (wchar_t *q = path; *q; q++) if (*q == L'/') *q = L'\\';
        WIN32_FILE_ATTRIBUTE_DATA fa;
        int have = GetFileAttributesExW(path, GetFileExInfoStandard, &fa) && fa.nFileSizeLow == n && fa.nFileSizeHigh == 0;
        if (!have) {
            HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            DWORD w = 0;
            if (f != INVALID_HANDLE_VALUE) { WriteFile(f, d, (DWORD)n, &w, NULL); CloseHandle(f); }
            if (w != n) { free(d); return -1; }
        }
        free(d);
    }
    return 0;
}

/* ---------- packs in files ---------- */
static int pack_valid(const uint8_t *p, size_t n) {
    if (n < 12 || memcmp(p, PACK_MAGIC, 8) != 0) return 0;
    uint32_t count; memcpy(&count, p + 8, 4);
    if (12 + (uint64_t)count * sizeof(pack_entry_t) > n) return 0;
    const pack_entry_t *e = (const pack_entry_t *)(p + 12);
    for (uint32_t i = 0; i < count; i++)
        if ((uint64_t)e[i].offset + e[i].csize > n || e[i].name[PACK_NAME_LEN - 1] != 0) return 0;
    return 1;
}

int pack_use_file(const wchar_t *path) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return -1;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart < 12 || sz.QuadPart > 512 * 1024 * 1024) { CloseHandle(f); return -1; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz.QuadPart);
    DWORD got = 0;
    BOOL ok = buf && ReadFile(f, buf, (DWORD)sz.QuadPart, &got, NULL) && got == (DWORD)sz.QuadPart;
    CloseHandle(f);
    if (!ok || !pack_valid(buf, (size_t)sz.QuadPart)) { free(buf); return -1; }
    pack_close_file();
    g_file_pack = buf; g_pack = buf; g_pack_size = (size_t)sz.QuadPart; g_looked = 1;
    return 0;
}

void pack_close_file(void) {
    if (!g_file_pack) return;
    free(g_file_pack);
    g_file_pack = NULL; g_pack = NULL; g_pack_size = 0; g_looked = 0;
}

/* ---------- writing ---------- */
typedef struct { char name[PACK_NAME_LEN]; uint8_t *raw, *c; size_t csize, size; int same_as; uint8_t hash[32]; } pw_item_t;
struct pack_writer { pw_item_t *items; int n, cap; volatile LONG next; int failed; };

pack_writer_t *pack_writer_new(void) { return (pack_writer_t *)calloc(1, sizeof(pack_writer_t)); }

/* SHA-256 (Windows CNG): identical files are found by their hash and stored once */
int pack_sha256(const uint8_t *d, size_t n, uint8_t out[32]) {
    return BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (PUCHAR)d, (ULONG)n, out, 32)) ? 0 : -1;
}

/* the data is copied; compression happens in pack_writer_save, spread over the CPU cores */
int pack_writer_add(pack_writer_t *w, const char *name, const uint8_t *data, size_t size) {
    if (!w || strlen(name) >= PACK_NAME_LEN) return -1;
    if (w->n == w->cap) {
        int cap = w->cap ? w->cap * 2 : 64;
        pw_item_t *ni = (pw_item_t *)realloc(w->items, cap * sizeof *ni);
        if (!ni) return -1;
        w->items = ni; w->cap = cap;
    }
    pw_item_t *it = &w->items[w->n];
    memset(it, 0, sizeof *it);
    snprintf(it->name, sizeof it->name, "%s", name);
    it->size = size; it->same_as = -1;
    if (pack_sha256(data, size, it->hash) != 0) return -1;
    for (int i = 0; i < w->n; i++)
        if (w->items[i].same_as < 0 && w->items[i].size == size && memcmp(w->items[i].hash, it->hash, 32) == 0) {
            it->same_as = i; w->n++; return 0;
        }
    it->raw = (uint8_t *)malloc(size ? size : 1);
    if (!it->raw) return -1;
    memcpy(it->raw, data, size);
    w->n++;
    return 0;
}

static DWORD WINAPI compress_worker(LPVOID arg) {
    pack_writer_t *w = (pack_writer_t *)arg;
    COMPRESSOR_HANDLE comp;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, NULL, &comp)) { w->failed = 1; return 0; }
    for (;;) {
        LONG i = InterlockedIncrement(&w->next) - 1;
        if (i >= w->n) break;
        pw_item_t *it = &w->items[i];
        if (it->same_as >= 0) continue;
        SIZE_T cap = it->size + it->size / 8 + 4096, out = 0;
        it->c = (uint8_t *)malloc(cap);
        if (!it->c || !Compress(comp, it->raw, it->size, it->c, cap, &out)) { w->failed = 1; continue; }
        it->csize = out;
    }
    CloseCompressor(comp);
    return 0;
}

static int compress_all(pack_writer_t *w) {
    SYSTEM_INFO si; GetSystemInfo(&si);
    int n = (int)si.dwNumberOfProcessors;
    if (n > 16) n = 16;
    if (n < 1) n = 1;
    HANDLE t[16]; int made = 0;
    w->next = 0; w->failed = 0;
    for (int i = 0; i < n; i++) { t[made] = CreateThread(NULL, 0, compress_worker, w, 0, NULL); if (t[made]) made++; }
    if (!made) compress_worker(w);
    else { WaitForMultipleObjects((DWORD)made, t, TRUE, INFINITE); for (int i = 0; i < made; i++) CloseHandle(t[i]); }
    return w->failed ? -1 : 0;
}

int pack_writer_save(pack_writer_t *w, const wchar_t *path) {
    if (!w || compress_all(w) != 0) return -1;
    wchar_t tmp[MAX_PATH + 8];
    if (wcslen(path) >= MAX_PATH) return -1;
    _snwprintf(tmp, sizeof tmp / sizeof tmp[0], L"%s.tmp", path);
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return -1;
    BOOL ok = TRUE; DWORD wr;
    uint32_t count = (uint32_t)w->n, off = 12 + count * (uint32_t)sizeof(pack_entry_t);
    uint32_t *offs = (uint32_t *)calloc(w->n ? w->n : 1, 4);
    if (!offs) { CloseHandle(f); DeleteFileW(tmp); return -1; }
    for (int i = 0; i < w->n; i++) {
        if (w->items[i].same_as >= 0) { offs[i] = offs[w->items[i].same_as]; continue; }
        offs[i] = off; off += (uint32_t)w->items[i].csize;
    }
    ok &= WriteFile(f, PACK_MAGIC, 8, &wr, NULL);
    ok &= WriteFile(f, &count, 4, &wr, NULL);
    for (int i = 0; i < w->n && ok; i++) {
        const pw_item_t *src = w->items[i].same_as >= 0 ? &w->items[w->items[i].same_as] : &w->items[i];
        pack_entry_t e; memset(&e, 0, sizeof e);
        memcpy(e.name, w->items[i].name, sizeof e.name);
        e.offset = offs[i]; e.csize = (uint32_t)src->csize; e.size = (uint32_t)src->size;
        ok &= WriteFile(f, &e, sizeof e, &wr, NULL);
    }
    for (int i = 0; i < w->n && ok; i++)
        if (w->items[i].same_as < 0) ok &= WriteFile(f, w->items[i].c, (DWORD)w->items[i].csize, &wr, NULL);
    free(offs);
    ok &= FlushFileBuffers(f);
    CloseHandle(f);
    if (!ok || !MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { DeleteFileW(tmp); return -1; }
    return 0;
}

void pack_writer_free(pack_writer_t *w) {
    if (!w) return;
    for (int i = 0; i < w->n; i++) { free(w->items[i].raw); free(w->items[i].c); }
    free(w->items);
    free(w);
}