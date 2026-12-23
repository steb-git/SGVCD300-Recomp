/* disc_game.c - see disc_game.h */
#include "disc_game.h"
#include "nes.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t MARK[] = { 'N','e','e','d',':','%','x',0 };
static const uint8_t PAL_SIG[] = { 0x0f,0x16,0x19,0x12,0x66,0x66,0x66,0x00 };

static long find(const uint8_t *d, size_t n, const uint8_t *pat, size_t m, size_t from) {
    for (size_t i = from; i + m <= n; i++)
        if (!memcmp(d + i, pat, m)) return (long)i;
    return -1;
}

/* the 16 KB bank that ends at 'end' (exclusive) has NMI/RESET in $8000-$FFFF and init code at RESET */
static int bank_has_vectors(const uint8_t *p, size_t end, size_t bank_size) {
    if (end < bank_size) return 0;
    const uint8_t *v = p + end - 6;
    unsigned nmi = v[0] | v[1] << 8, rst = v[2] | v[3] << 8;
    unsigned base = 0x10000 - (unsigned)bank_size;
    /* NMI may point into RAM: G060 copies its NMI routine to $004A */
    if (rst < base || (nmi >= 0x0800 && nmi < 0x8000)) return 0;
    uint8_t op = p[end - bank_size + (rst - base)];
    /* any standard opcode: most games start with SEI or CLD, but G041/G097/G140 start by polling $2002,
     * G071 with JMP, G127/G138 with LDA/LDY (all four checked by disassembly) */
    int lo = op & 0x0F;
    if (op == 0x00 || (lo == 0x02 && op != 0xA2) || lo == 0x03 || lo == 0x07 || lo == 0x0B || lo == 0x0F) return 0;
    return 1;
}

/* MMC1 is programmed with 5 one-bit writes: STA $8000-$FFFF / LSR A, repeated */
static int looks_mmc1(const uint8_t *p, size_t n) {
    for (size_t i = 0; i + 16 < n; i++) {
        int k = 0; size_t j = i;
        while (j + 4 <= n && p[j] == 0x8D && p[j + 2] >= 0x80 && p[j + 3] == 0x4A) { k++; j += 4; }
        if (k >= 4) return 1;
    }
    return 0;
}

/* MMC3 is programmed through $8000 (bank select) / $8001 (bank data): count STA/STX/STY to both */
static int looks_mmc3(const uint8_t *p, size_t n) {
    int sel = 0, dat = 0;
    for (size_t i = 0; i + 3 <= n; i++) {
        if ((p[i] == 0x8D || p[i] == 0x8E || p[i] == 0x8C) && p[i + 2] == 0x80) {
            if (p[i + 1] == 0x00) sel++;
            if (p[i + 1] == 0x01) dat++;
        }
    }
    return sel >= 4 && dat >= 4;
}

static int parse_overlay(disc_game_t *g);

int disc_game_load(disc_game_t *g, const char *path) {
    memset(g, 0, sizeof *g);
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(g->note, sizeof g->note, "cannot open %s", path); return -1; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    g->file = (uint8_t *)malloc(n > 0 ? n : 1); g->file_size = (size_t)n;
    if (!g->file || fread(g->file, 1, n, f) != (size_t)n) { fclose(f); snprintf(g->note, sizeof g->note, "read error"); return -1; }
    fclose(f);
    return parse_overlay(g);
}

/* the same, from an overlay already in memory (the portable build's built-in copy); the data is copied */
int disc_game_load_mem(disc_game_t *g, const uint8_t *data, size_t size) {
    memset(g, 0, sizeof *g);
    g->file = (uint8_t *)malloc(size ? size : 1); g->file_size = size;
    if (!g->file) { snprintf(g->note, sizeof g->note, "out of memory"); return -1; }
    memcpy(g->file, data, size);
    return parse_overlay(g);
}

static int parse_overlay(disc_game_t *g) {
    long m = find(g->file, g->file_size, MARK, sizeof MARK, 0);
    size_t start; long pal;
    if (m >= 0) {
        start = (size_t)m + sizeof MARK;
        pal = find(g->file, g->file_size, PAL_SIG, sizeof PAL_SIG, start);
    } else {
        /* G144-G150: an emulator build without the debug strings. The image is 40 KB (NROM 32+8) ending at the
         * palette block (checked: all 7 have valid vectors and SEI/CLD/LDX start-up code there) */
        pal = find(g->file, g->file_size, PAL_SIG, sizeof PAL_SIG, 0);
        if (pal < 0xA000 || !bank_has_vectors(g->file + pal - 0xA000, 0x8000, 0x8000)) {
            snprintf(g->note, sizeof g->note, "no NES image found"); return -1;
        }
        start = (size_t)pal - 0xA000; m = (long)start;
    }
    if (pal < 0) { snprintf(g->note, sizeof g->note, "no palette block"); return -1; }
    const uint8_t *rom = g->file + start; size_t len = (size_t)pal - start;

    /* the disc's own NES palette: 64 entries of R, G, B, 0 after a 4-byte header */
    for (int i = 0; i < 64; i++) memcpy(&g->palette[i * 3], g->file + pal + 4 + i * 4, 3);

    /* mirroring flag set by this emulator build: sb $v0,0x1C7($gp) (v0 = 1) or sb $zero,0x1C7($gp) */
    g->mirror_flag = -1;
    for (size_t i = 0; i + 4 <= (size_t)m; i += 4) {
        uint32_t w = (uint32_t)g->file[i] << 24 | g->file[i + 1] << 16 | g->file[i + 2] << 8 | g->file[i + 3];
        if (w == 0xA38001C7u) { g->mirror_flag = 0; break; }
        if (w == 0xA38201C7u) { g->mirror_flag = 1; break; }
    }
    /* verified on G001 (1942, a vertical scroller): flag 1 = horizontal mirroring, 0 = vertical */
    g->mirroring = g->mirror_flag == 1 ? NES_MIRROR_HORIZONTAL : NES_MIRROR_VERTICAL;

    g->prg = rom;
    if (len == 0xA000) { g->prg_size = 0x8000; g->chr = rom + 0x8000; g->chr_size = 0x2000; g->mapper = 0; }
    else if (len == 0x6000) { g->prg_size = 0x4000; g->chr = rom + 0x4000; g->chr_size = 0x2000; g->mapper = 0; }
    /* 48 KB: 32 KB PRG + 16 KB CHR, CNROM (these all bank through $6802; nes.c takes $6000-$7FFF too) */
    else if (len == 0xC000) { g->prg_size = 0x8000; g->chr = rom + 0x8000; g->chr_size = 0x4000; g->mapper = 3; }
    else if (bank_has_vectors(rom, len, 0x4000)) {
        g->prg_size = len; g->chr = NULL; g->chr_size = 0;
        g->mapper = looks_mmc1(rom, len) ? 1 : looks_mmc3(rom, len) ? 4 : 2;
    } else if (bank_has_vectors(rom, 0x8000, 0x8000)) {
        g->prg_size = 0x8000; g->chr = rom + 0x8000; g->chr_size = len - 0x8000; g->mapper = 3;
    } else if (bank_has_vectors(rom, len / 2, 0x4000)) {
        g->prg_size = len / 2; g->chr = rom + len / 2; g->chr_size = len / 2;
        g->mapper = looks_mmc1(rom, len / 2) ? 1 : 4;
    } else {
        snprintf(g->note, sizeof g->note, "ROM %u KB: PRG/CHR split not recognised", (unsigned)(len / 1024));
        return -1;
    }
    snprintf(g->note, sizeof g->note, "PRG %uK CHR %uK mapper %d, mirroring flag %d",
             (unsigned)(g->prg_size / 1024), (unsigned)(g->chr_size / 1024), g->mapper, g->mirror_flag);
    return 0;
}

void disc_game_free(disc_game_t *g) {
    free(g->file);
    memset(g, 0, sizeof *g);
}
