/* packtool.c - makes the data pack for the portable programs (format in sdk-test\menu\pack.h).
 * Usage: packtool <out.pak> <pages dir> <NEWROM dir> [SDL2.dll]
 * Each file is compressed with LZMS (Windows Compression API); identical files are stored once. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <compressapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pack.h"

typedef struct { char name[PACK_NAME_LEN]; uint8_t *data; size_t size; int same_as; uint8_t *c; size_t csize; } item_t;
static item_t items[400];
static int n_items;

static int add(const char *name, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "missing %s\n", path); return -1; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    item_t *it = &items[n_items];
    it->data = malloc(n); it->size = (size_t)n; it->same_as = -1;
    if (!it->data || fread(it->data, 1, n, f) != (size_t)n) { fclose(f); return -1; }
    fclose(f);
    snprintf(it->name, sizeof it->name, "%s", name);
    for (int i = 0; i < n_items; i++)
        if (items[i].size == it->size && memcmp(items[i].data, it->data, it->size) == 0) { it->same_as = i; break; }
    n_items++;
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: packtool <out.pak> <pages dir> <NEWROM dir> [SDL2.dll [TinyCC dir]]\n"); return 2; }
    char name[64], path[600];
    if (argc > 4 && add("SDL2.dll", argv[4]) != 0) return 1;
    if (argc > 5) {   /* TinyCC runtime (pack_prepare_tcc): compiles the games on the player's PC */
        static const char *tcc[] = { "libtcc.dll", "include/tccdefs.h", "lib/libtcc1.a" };
        for (int i = 0; i < 3; i++) {
            snprintf(name, sizeof name, "tcc/%s", tcc[i]); snprintf(path, sizeof path, "%s\\%s", argv[5], tcc[i]);
            for (char *q = path; *q; q++) if (*q == '/') *q = '\\';
            if (add(name, path) != 0) return 1;
        }
    }
    /* "-" for the pages and NEWROM folders: a pack with only the runtime (the Recompiled edition ships no disc content) */
    for (int p = 1; p <= 30 && strcmp(argv[2], "-"); p++) {
        snprintf(name, sizeof name, "pages/page%02d.bmp", p); snprintf(path, sizeof path, "%s\\page%02d.bmp", argv[2], p);
        if (add(name, path) != 0) return 1;
    }
    for (int g = 1; g <= 300 && strcmp(argv[3], "-"); g++) {
        snprintf(name, sizeof name, "NEWROM/G%03d.BIN", g); snprintf(path, sizeof path, "%s\\G%03d.BIN", argv[3], g);
        if (add(name, path) != 0) return 1;
    }
    COMPRESSOR_HANDLE c;
    if (!CreateCompressor(COMPRESS_ALGORITHM_LZMS, NULL, &c)) { fprintf(stderr, "no compressor\n"); return 1; }
    size_t raw = 0, packed = 0; int unique = 0;
    for (int i = 0; i < n_items; i++) {
        raw += items[i].size;
        if (items[i].same_as >= 0) continue;
        SIZE_T cap = items[i].size + items[i].size / 8 + 4096, out = 0;
        items[i].c = malloc(cap);
        if (!items[i].c || !Compress(c, items[i].data, items[i].size, items[i].c, cap, &out)) { fprintf(stderr, "compress failed: %s\n", items[i].name); return 1; }
        items[i].csize = out; packed += out; unique++;
    }
    CloseCompressor(c);
    FILE *o = fopen(argv[1], "wb");
    if (!o) return 1;
    uint32_t count = (uint32_t)n_items;
    fwrite(PACK_MAGIC, 1, 8, o); fwrite(&count, 4, 1, o);
    uint32_t off = 12 + count * (uint32_t)sizeof(pack_entry_t);
    uint32_t *offs = calloc(n_items, 4);
    for (int i = 0; i < n_items; i++) {
        if (items[i].same_as >= 0) { offs[i] = offs[items[i].same_as]; continue; }
        offs[i] = off; off += (uint32_t)items[i].csize;
    }
    for (int i = 0; i < n_items; i++) {
        const item_t *src = items[i].same_as >= 0 ? &items[items[i].same_as] : &items[i];
        pack_entry_t e; memset(&e, 0, sizeof e);
        memcpy(e.name, items[i].name, sizeof e.name);
        e.offset = offs[i]; e.csize = (uint32_t)src->csize; e.size = (uint32_t)src->size;
        fwrite(&e, sizeof e, 1, o);
    }
    for (int i = 0; i < n_items; i++) if (items[i].same_as < 0) fwrite(items[i].c, 1, items[i].csize, o);
    fclose(o);
    printf("pack %s: %d files (%d stored), %.1f MB -> %.1f MB\n", argv[1], n_items, unique, raw / 1048576.0, packed / 1048576.0);
    return 0;
}
