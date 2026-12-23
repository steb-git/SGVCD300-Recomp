/*
 * recomp.c - see recomp.h. A line-by-line port of analysis\nes_recomp.py (same discovery, same C per
 * instruction, same chunking and dispatch), so the generated code keeps the checked behaviour: identical
 * to the interpreter cycle for cycle (nes_cpu.h contract).
 */
#include "recomp.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { IMP, IMM, ZP, ZPX, ZPY, ABS, ABX, ABY, IND, IZX, IZY, REL, ACC };
static const uint8_t MODE0[256] = {
IMP,IZX,IMP,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,ACC,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
ABS,IZX,IMP,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,ACC,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
IMP,IZX,IMP,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,ACC,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
IMP,IZX,IMP,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,ACC,IMM,IND,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
IMM,IZX,IMM,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,IMP,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPY,ZPY,IMP,ABY,IMP,ABY,ABX,ABX,ABY,ABY,
IMM,IZX,IMM,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,IMP,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPY,ZPY,IMP,ABY,IMP,ABY,ABX,ABX,ABY,ABY,
IMM,IZX,IMM,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,IMP,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
IMM,IZX,IMM,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,IMP,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX };
static const uint8_t CYC0[256] = {
7,6,2,8,3,3,5,5,3,2,2,2,4,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
6,6,2,8,3,3,5,5,4,2,2,2,4,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
6,6,2,8,3,3,5,5,3,2,2,2,3,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
6,6,2,8,3,3,5,5,4,2,2,2,5,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
2,6,2,6,3,3,3,3,2,2,2,2,4,4,4,4, 2,6,2,6,4,4,4,4,2,5,2,5,5,5,5,5,
2,6,2,6,3,3,3,3,2,2,2,2,4,4,4,4, 2,5,2,5,4,4,4,4,2,4,2,4,4,4,4,4,
2,6,2,8,3,3,5,5,2,2,2,2,4,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
2,6,2,8,3,3,5,5,2,2,2,2,4,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7 };

enum {
    N_NOP, N_LDA, N_LDX, N_LDY, N_STA, N_STX, N_STY, N_ORA, N_AND, N_EOR, N_ADC, N_SBC, N_CMP, N_CPX, N_CPY, N_BIT,
    N_ASL, N_LSR, N_ROL, N_ROR, N_INC, N_DEC, N_INX, N_INY, N_DEX, N_DEY, N_TAX, N_TAY, N_TXA, N_TYA, N_TSX, N_TXS,
    N_PHA, N_PLA, N_PHP, N_PLP, N_CLC, N_SEC, N_CLI, N_SEI, N_CLV, N_CLD, N_SED,
    N_BPL, N_BMI, N_BVC, N_BVS, N_BCC, N_BCS, N_BNE, N_BEQ, N_JMP, N_JMPI, N_JSR, N_RTS, N_RTI, N_BRK,
    N_LAX, N_SAX, N_DCP, N_ISC, N_SLO, N_RLA, N_SRE, N_RRA, N_NOPX
};
static const struct { int name; const char *codes; } OPS[] = {
    { N_LDA, "A9 A5 B5 AD BD B9 A1 B1" }, { N_LDX, "A2 A6 B6 AE BE" }, { N_LDY, "A0 A4 B4 AC BC" },
    { N_STA, "85 95 8D 9D 99 81 91" }, { N_STX, "86 96 8E" }, { N_STY, "84 94 8C" },
    { N_ORA, "09 05 15 0D 1D 19 01 11" }, { N_AND, "29 25 35 2D 3D 39 21 31" },
    { N_EOR, "49 45 55 4D 5D 59 41 51" }, { N_ADC, "69 65 75 6D 7D 79 61 71" },
    { N_SBC, "E9 EB E5 F5 ED FD F9 E1 F1" }, { N_CMP, "C9 C5 D5 CD DD D9 C1 D1" },
    { N_CPX, "E0 E4 EC" }, { N_CPY, "C0 C4 CC" }, { N_BIT, "24 2C" },
    { N_ASL, "0A 06 16 0E 1E" }, { N_LSR, "4A 46 56 4E 5E" }, { N_ROL, "2A 26 36 2E 3E" }, { N_ROR, "6A 66 76 6E 7E" },
    { N_INC, "E6 F6 EE FE" }, { N_DEC, "C6 D6 CE DE" },
    { N_INX, "E8" }, { N_INY, "C8" }, { N_DEX, "CA" }, { N_DEY, "88" },
    { N_TAX, "AA" }, { N_TAY, "A8" }, { N_TXA, "8A" }, { N_TYA, "98" }, { N_TSX, "BA" }, { N_TXS, "9A" },
    { N_PHA, "48" }, { N_PLA, "68" }, { N_PHP, "08" }, { N_PLP, "28" },
    { N_CLC, "18" }, { N_SEC, "38" }, { N_CLI, "58" }, { N_SEI, "78" }, { N_CLV, "B8" }, { N_CLD, "D8" }, { N_SED, "F8" },
    { N_BPL, "10" }, { N_BMI, "30 EF" }, { N_BVC, "50" }, { N_BVS, "70" }, { N_BCC, "90 F3" }, { N_BCS, "B0" },
    { N_BNE, "D0 F2 FB" }, { N_BEQ, "F0 F4 FA FC" },
    { N_JMP, "4C F7 FF" }, { N_JMPI, "6C" }, { N_JSR, "20" }, { N_RTS, "60" }, { N_RTI, "40" }, { N_BRK, "00" },
    { N_LAX, "A7 B7 AF BF A3 B3" }, { N_SAX, "87 97 8F 83" }, { N_DCP, "C7 D7 CF DF DB C3 D3" },
    { N_ISC, "E7 E3" }, { N_SLO, "07 17 0F 1F 1B 03 13" }, { N_RLA, "27 37 2F 3F 3B 23 33" },
    { N_SRE, "47 57 4F 5F 5B 43 53" }, { N_RRA, "67 77 6F 7F 7B 63 73" }, { N_NOPX, "1C 3C 5C 7C DC" },
};
static uint8_t MODE[256], CYC[256], NAME[256], LEN[256];
static void tables(void) {
    static int done;
    if (done) return;
    static const uint8_t ML[] = { 1, 2, 2, 2, 2, 3, 3, 3, 3, 2, 2, 2, 1 };
    memcpy(MODE, MODE0, 256); memcpy(CYC, CYC0, 256);
    static const uint8_t MARK2[] = { 0xEF, 0xF2, 0xF3, 0xF4, 0xFA, 0xFB, 0xFC };   /* disc idle-loop branches */
    for (int i = 0; i < 7; i++) { MODE[MARK2[i]] = REL; CYC[MARK2[i]] = 2; }
    MODE[0xF7] = MODE[0xFF] = ABS; CYC[0xF7] = CYC[0xFF] = 3;                       /* disc idle-loop jumps */
    memset(NAME, N_NOP, 256);
    for (size_t i = 0; i < sizeof OPS / sizeof OPS[0]; i++)
        for (const char *p = OPS[i].codes; *p; ) { NAME[strtol(p, (char **)&p, 16)] = (uint8_t)OPS[i].name; while (*p == ' ') p++; }
    for (int i = 0; i < 256; i++) LEN[i] = ML[MODE[i]];
    done = 1;
}
static int is_branch(int n) { return n >= N_BPL && n <= N_BEQ; }
static int is_stop(int n) { return n == N_JMP || n == N_JMPI || n == N_RTS || n == N_RTI || n == N_BRK; }
static int has_penalty(int n) {
    return n == N_LDA || n == N_LDX || n == N_LDY || n == N_ORA || n == N_AND || n == N_EOR || n == N_ADC ||
           n == N_SBC || n == N_CMP || n == N_LAX || n == N_NOPX;
}
static int is_writer(int n) {
    return n == N_STA || n == N_STX || n == N_STY || n == N_SAX || n == N_INC || n == N_DEC || n == N_ASL ||
           n == N_LSR || n == N_ROL || n == N_ROR || n == N_DCP || n == N_ISC || n == N_SLO || n == N_RLA ||
           n == N_SRE || n == N_RRA;
}
static const char *BRANCH_COND[] = { "!(P & FN)", "(P & FN)", "!(P & FV)", "(P & FV)", "!(P & FC)", "(P & FC)", "!(P & FZ)", "(P & FZ)" };

/* ---- the game: keys are (bank, address); bank -1 = fixed. Encoded as one int (sorted like the tuples). */
typedef struct { const uint8_t *prg; size_t size; int banked, nb; } game_t;
#define NONE (-1)
static int enc(int b, int a) { return b < 0 ? a : 0x10000 + b * 0x4000 + (a - 0x8000); }
static int kbank(int k) { return k < 0x10000 ? -1 : (k - 0x10000) / 0x4000; }
static int kaddr(int k) { return k < 0x10000 ? k : 0x8000 + (k - 0x10000) % 0x4000; }
static int norm(const game_t *g, int b, int a) {
    a &= 0xFFFF;
    if (a < 0x8000) return NONE;
    if (!g->banked || a >= 0xC000) return enc(-1, a);
    return b >= 0 ? enc(b, a) : NONE;
}
static int byte_at(const game_t *g, int b, int a) {
    a &= 0xFFFF;
    if (!g->banked) return g->prg[((size_t)a + 0x10000 - 0x8000) % g->size];
    if (a >= 0xC000) return g->prg[(size_t)(g->nb - 1) * 0x4000 + a - 0xC000];
    if (a < 0x8000 || b < 0) return 0;
    return g->prg[(size_t)b * 0x4000 + a - 0x8000];
}
static int word_at(const game_t *g, int b, int a) { return byte_at(g, b, a) | (byte_at(g, b, a + 1) << 8); }

/* ---- string builder */
typedef struct { char *p; size_t n, cap; int bad; } sb_t;
static void W(sb_t *s, const char *fmt, ...) {
    if (s->bad) return;
    for (;;) {
        va_list ap; va_start(ap, fmt);
        int k = vsnprintf(s->p + s->n, s->cap - s->n, fmt, ap);
        va_end(ap);
        if (k >= 0 && (size_t)k < s->cap - s->n) { s->n += (size_t)k; return; }
        size_t nc = s->cap * 2 + (k > 0 ? (size_t)k : 4096);
        char *np = (char *)realloc(s->p, nc);
        if (!np) { s->bad = 1; return; }
        s->p = np; s->cap = nc;
    }
}

static void lab(char *out, int k) {
    if (kbank(k) < 0) sprintf(out, "L_%04X", kaddr(k)); else sprintf(out, "L%d_%04X", kbank(k), kaddr(k));
}

enum { CHUNK = 256 };

char *recomp_generate(const uint8_t *prg, size_t prg_size, int banked,
                      const uint8_t *cover, size_t cover_size, int *ninstr) {
    tables();
    if (ninstr) *ninstr = 0;
    game_t g = { prg, prg_size, banked, (int)(prg_size / 0x4000) };
    if (prg_size < 0x4000 || (banked && (prg_size & (prg_size - 1)))) return NULL;
    int ksize = 0x10000 + (banked ? g.nb : 0) * 0x4000;
    int16_t *code = (int16_t *)malloc(sizeof(int16_t) * ksize);   /* op, or -1 */
    int *idx = (int *)malloc(sizeof(int) * ksize);
    int *todo = (int *)malloc(sizeof(int) * (ksize + 8));
    char *out = NULL;
    sb_t s = { NULL, 0, 0, 0 };
    int *keys = NULL, *chunk_of = NULL;
    if (!code || !idx || !todo) goto done;
    for (int i = 0; i < ksize; i++) { code[i] = -1; idx[i] = -1; }

    /* seeds: vectors, then known instruction starts */
    int nt = 0;
    static const int VEC[3] = { 0xFFFA, 0xFFFC, 0xFFFE };
    for (int v = 0; v < 3; v++) todo[nt++] = norm(&g, -1, word_at(&g, -1, VEC[v]));
    /* discover (depth-first, like the Python) */
#define PUSHK(k) do { if ((k) != NONE && nt < ksize + 8) todo[nt++] = (k); } while (0)
    size_t ci = 0;
    for (;;) {
        while (nt == 0 && cover && ci < cover_size && ci < prg_size) {   /* feed coverage seeds lazily */
            if (cover[ci]) {
                if (banked) {
                    int bank = (int)(ci / 0x4000), o = (int)(ci % 0x4000);
                    PUSHK(enc(bank, 0x8000 + o));
                    if (bank == g.nb - 1) PUSHK(enc(-1, 0xC000 + o));
                } else {
                    PUSHK(enc(-1, 0x8000 + (int)ci));
                    if (prg_size == 0x4000) PUSHK(enc(-1, 0xC000 + (int)ci));
                }
            }
            ci++;
        }
        if (nt == 0) break;
        int k = todo[--nt];
        while (k != NONE && code[k] < 0) {
            int b = kbank(k), a = kaddr(k);
            int op = byte_at(&g, b, a), n = LEN[op];
            if (a + n - 1 > 0xFFFF) break;
            code[k] = (int16_t)op;
            int name = NAME[op];
            if (is_branch(name)) {
                int rel = byte_at(&g, b, a + 1), t = (a + 2 + (rel >= 128 ? rel - 256 : rel)) & 0xFFFF;
                PUSHK(norm(&g, b, t));
            } else if (name == N_JSR || name == N_JMP) {
                PUSHK(norm(&g, b, word_at(&g, b, a + 1)));
            }
            if (is_stop(name)) break;
            k = norm(&g, b, a + n);
        }
    }

    /* sorted keys, chunks, groups per bank */
    int nk = 0;
    for (int k = 0; k < ksize; k++) if (code[k] >= 0) nk++;
    if (nk == 0) goto done;
    keys = (int *)malloc(sizeof(int) * nk);
    chunk_of = (int *)malloc(sizeof(int) * ksize);
    if (!keys || !chunk_of) goto done;
    nk = 0;
    for (int k = 0; k < ksize; k++) if (code[k] >= 0) { idx[k] = nk; chunk_of[k] = nk / CHUNK; keys[nk++] = k; }
    if (ninstr) *ninstr = nk;
    int ngroups = banked ? g.nb + 1 : 1;   /* group 0 = fixed (-1), group b+1 = bank b */
    int gfirst[64], gcount[64];
    for (int i = 0; i < 64; i++) { gfirst[i] = -1; gcount[i] = 0; }
    for (int i = 0; i < nk; i++) { int gi = kbank(keys[i]) + 1; if (gfirst[gi] < 0) gfirst[gi] = i; gcount[gi]++; }

    s.cap = 1 << 20; s.p = (char *)malloc(s.cap); if (!s.p) goto done;
    s.p[0] = 0;
    /* self-contained prologue: the nes_cpu.h contract (layout checked through game_layout) */
    W(&s, "/* Generated on this PC by recomp.c (SGVCD300) from the player's own disc (%s, PRG %d KB%s). */\n",
      banked ? "UxROM" : "fixed PRG", (int)(prg_size / 1024), banked ? ", banked" : "");
    W(&s, "typedef unsigned char uint8_t; typedef unsigned short uint16_t; typedef unsigned int uint32_t; typedef unsigned long long uint64_t;\n"
          "enum { FC = 0x01, FZ = 0x02, FI = 0x04, FD = 0x08, FB = 0x10, FU = 0x20, FV = 0x40, FN = 0x80 };\n"
          "typedef struct { uint8_t a, x, y, s, p; uint16_t pc; uint64_t cycles; uint64_t budget; uint64_t native_instr; } cpu6502_t;\n"
          /* x86: MSVC's __fastcall (ECX, EDX), which TinyCC spells as an attribute */
          "#if defined(__TINYC__) && defined(__i386__)\n#define NES_FASTCALL __attribute__((fastcall))\n"
          "#elif defined(__i386__) || defined(_M_IX86)\n#define NES_FASTCALL __fastcall\n#else\n#define NES_FASTCALL\n#endif\n"
          "#ifdef __TINYC__\n#define NES_DATA __attribute__((dllimport))\n#else\n#define NES_DATA\n#endif\n"
          "extern NES_DATA cpu6502_t g_cpu;\nextern NES_DATA uint8_t g_ram[0x800];\n"
          "uint8_t nes_read(uint16_t a);\nvoid nes_write(uint16_t a, uint8_t v);\n"
          "int NES_FASTCALL nes_native_step(uint32_t before, uint32_t next);\n"
          "int NES_FASTCALL nes_native_step_c(uint32_t c, uint32_t next);\n"
          "uint32_t nes_prg_slot_offset(int slot);\n"
          "int game_layout(void) { return (int)sizeof(cpu6502_t) * 256 + (int)(unsigned long long)&((cpu6502_t *)0)->native_instr; }\n\n");
    W(&s, "#define A g_cpu.a\n#define X g_cpu.x\n#define Y g_cpu.y\n#define S g_cpu.s\n#define P g_cpu.p\n");
    W(&s, "static inline uint8_t RDX(uint16_t a) { return a < 0x2000 ? g_ram[a & 0x7FF] : nes_read(a); }\n");
    W(&s, "static inline void WRX(uint16_t a, uint8_t v) { if (a < 0x2000) g_ram[a & 0x7FF] = v; else nes_write(a, v); }\n");
    W(&s, "static void NES_FASTCALL ZN(uint32_t v) { P = (uint8_t)((P & ~(FZ | FN)) | ((uint8_t)v ? 0 : FZ) | (v & FN)); }\n");
    W(&s, "static inline void ADC(uint8_t m) { unsigned s = A + m + (P & FC); P &= ~(FC | FV); if (s > 0xFF) P |= FC;\n"
          "  if (~(A ^ m) & (A ^ s) & 0x80) P |= FV; A = (uint8_t)s; ZN(A); }\n");
    W(&s, "static inline void CMPR(uint8_t r, uint8_t m) { P = (uint8_t)((P & ~FC) | (r >= m ? FC : 0)); ZN((uint8_t)(r - m)); }\n");
    W(&s, "static inline uint8_t ASL(uint8_t v) { P = (uint8_t)((P & ~FC) | (v >> 7)); v <<= 1; ZN(v); return v; }\n");
    W(&s, "static inline uint8_t LSR(uint8_t v) { P = (uint8_t)((P & ~FC) | (v & 1)); v >>= 1; ZN(v); return v; }\n");
    W(&s, "static inline uint8_t ROL(uint8_t v) { uint8_t c = P & FC; P = (uint8_t)((P & ~FC) | (v >> 7)); v = (uint8_t)((v << 1) | c); ZN(v); return v; }\n");
    W(&s, "static inline uint8_t ROR(uint8_t v) { uint8_t c = P & FC; P = (uint8_t)((P & ~FC) | (v & 1)); v = (uint8_t)((v >> 1) | (c << 7)); ZN(v); return v; }\n");
    W(&s, "static inline void PUSH(uint8_t v) { g_ram[0x100 | S] = v; S--; }\n");
    W(&s, "static inline uint8_t PULL(void) { S++; return g_ram[0x100 | S]; }\n");
    W(&s, "static int find(const uint16_t *k, int n, uint16_t pc) {\n"
          "    int lo = 0, hi = n - 1;\n"
          "    while (lo <= hi) { int mid = (lo + hi) >> 1; if (k[mid] == pc) return mid; if (k[mid] < pc) lo = mid + 1; else hi = mid - 1; }\n"
          "    return -1;\n}\n\n");
    W(&s, "#define BEGIN(c) before = (uint32_t)g_cpu.cycles; g_cpu.cycles += (c)\n");
    W(&s, "#define DONE(next) if (nes_native_step(before, (next))) return 1\n");
    W(&s, "#define STEP(c, next) if (nes_native_step_c((c), (next))) return 1\n\n");

    for (int gi = 0; gi < ngroups; gi++) {
        if (gfirst[gi] < 0) continue;
        if (gi == 0) W(&s, "static const uint16_t KF[%d] = {", gcount[gi]); else W(&s, "static const uint16_t K%d[%d] = {", gi - 1, gcount[gi]);
        for (int i = 0; i < gcount[gi]; i++) W(&s, "%s0x%X", i ? "," : "", kaddr(keys[gfirst[gi] + i]));
        W(&s, "};\n");
    }
    W(&s, "\n");
    int nchunks = (nk + CHUNK - 1) / CHUNK;
    for (int c = 0; c < nchunks; c++) W(&s, "static int c%d(int i);\n", c);
    W(&s, "static int (*const CH[%d])(int) = {", nchunks);
    for (int c = 0; c < nchunks; c++) W(&s, "%sc%d", c ? ", " : "", c);
    W(&s, "};\n\n");

    W(&s, "int game_native(void) {\n");
    W(&s, "    uint16_t pc = g_cpu.pc; uint64_t n0 = g_cpu.native_instr; int i, r;\n");
    W(&s, "    if (pc < 0x8000) return 0;\n");
    if (banked) {
        int fo = (g.nb - 1) * 0x4000;
        W(&s, "    if (nes_prg_slot_offset(2) != 0x%X || nes_prg_slot_offset(3) != 0x%X || nes_prg_slot_offset(1) != nes_prg_slot_offset(0) + 0x2000) return 0;\n", fo, fo + 0x2000);
    } else {
        W(&s, "    if (");
        for (int sl = 0; sl < 4; sl++) W(&s, "%snes_prg_slot_offset(%d) != 0x%X", sl ? " || " : "", sl, (int)(((size_t)sl * 0x2000 % prg_size) / 0x2000 * 0x2000));
        W(&s, ") return 0;\n");
    }
    W(&s, "    for (;;) {\n        pc = g_cpu.pc;\n");
    if (banked) {
        W(&s, "        if (pc < 0x8000) i = -1;\n");
        if (gfirst[0] >= 0) W(&s, "        else if (pc >= 0xC000) { i = find(KF, %d, pc); if (i >= 0) i += %d; }\n", gcount[0], gfirst[0]);
        else W(&s, "        else if (pc >= 0xC000) { i = -1; }\n");
        W(&s, "        else switch (nes_prg_slot_offset(0) >> 14) {\n");
        for (int gi = 1; gi < ngroups; gi++)
            if (gfirst[gi] >= 0) W(&s, "        case %d: i = find(K%d, %d, pc); if (i >= 0) i += %d; break;\n", gi - 1, gi - 1, gcount[gi], gfirst[gi]);
        W(&s, "        default: i = -1;\n        }\n");
    } else {
        W(&s, "        if (pc < 0x8000) i = -1; else { i = find(KF, %d, pc); if (i >= 0) i += %d; }\n", gcount[0], gfirst[0]);
    }
    W(&s, "        if (i < 0) return g_cpu.native_instr != n0;\n");
    W(&s, "        r = CH[i / %d](i);\n", CHUNK);
    W(&s, "        if (r != 2) return r == 1 ? 1 : g_cpu.native_instr != n0;\n");
    W(&s, "    }\n}\n\n");

    char L[32], T[32];
    int cur = 0;
    for (int i = 0; i < nk; i++) {
        int key = keys[i], b = kbank(key), a = kaddr(key);
        if (i % CHUNK == 0) {
            if (i) W(&s, "}\n\n");
            cur = i / CHUNK;
            W(&s, "static int c%d(int i) {\n", cur);
            W(&s, "    uint32_t before; uint16_t ea, pc; uint8_t m;\n    (void)ea; (void)m; (void)pc;\n");
            W(&s, "    switch (i) {\n");
            for (int j = i; j < nk && j < i + CHUNK; j++) { lab(L, keys[j]); W(&s, "    case %d: goto %s;\n", j, L); }
            W(&s, "    default: return 0;\n    }\n");
        }
        int op = code[key], m = MODE[op], n = LEN[op], name = NAME[op], nxt = (a + n) & 0xFFFF;
        int b1 = byte_at(&g, b, a + 1), w = word_at(&g, b, a + 1);
        int nkey = norm(&g, b, nxt);
        int falls = i + 1 < nk && keys[i + 1] == nkey && chunk_of[keys[i + 1]] == cur;
        lab(L, key);
        W(&s, "%s: /* ", L);
        if (b >= 0) W(&s, "bank %d ", b);
        W(&s, "%04X: ", a);
        for (int q = 0; q < n; q++) W(&s, "%s%02X", q ? " " : "", byte_at(&g, b, a + q));
        W(&s, " */\n");
        /* static jump: goto inside this chunk, else return 2 (g_cpu.pc already set) */
#define TO(tb, ta, out) do { int tk_ = norm(&g, (tb), (ta)); \
        if (tk_ != NONE && code[tk_] >= 0 && chunk_of[tk_] == cur) { char l_[32]; lab(l_, tk_); sprintf(out, "goto %s;", l_); } \
        else strcpy(out, "return 2;"); } while (0)
        if (name == N_BRK) { W(&s, "    g_cpu.pc = 0x%04X; return 0;\n", a); continue; }
        char ea[64] = "", line[192] = "", pen[64] = "";
        int has_ea = 1;
        switch (m) {
        case ZP:  sprintf(ea, "0x%02X", b1); break;
        case ZPX: sprintf(ea, "(uint8_t)(0x%02X + X)", b1); break;
        case ZPY: sprintf(ea, "(uint8_t)(0x%02X + Y)", b1); break;
        case ABS: sprintf(ea, "0x%04X", w); break;
        case ABX: case ABY:
            sprintf(line, "    ea = (uint16_t)(0x%04X + %s);\n", w, m == ABX ? "X" : "Y"); strcpy(ea, "ea");
            sprintf(pen, "if ((ea ^ 0x%04X) >> 8) g_cpu.cycles++;", w); break;
        case IZX:
            sprintf(line, "    { uint8_t z = (uint8_t)(0x%02X + X); ea = (uint16_t)(g_ram[z] | (g_ram[(uint8_t)(z + 1)] << 8)); }\n", b1); strcpy(ea, "ea"); break;
        case IZY:
            sprintf(line, "    { uint16_t b = (uint16_t)(g_ram[0x%02X] | (g_ram[0x%02X] << 8)); ea = (uint16_t)(b + Y); if (((ea ^ b) >> 8) != 0) m = 1; else m = 0; }\n",
                    b1, (b1 + 1) & 0xFF); strcpy(ea, "ea");
            strcpy(pen, "g_cpu.cycles += m;"); break;
        default: has_ea = 0;
        }
        if (!has_penalty(name)) pen[0] = 0;
        int zp = m == ZP || m == ZPX || m == ZPY;
        char rd[64], wrbuf[160];
        if (m == IMM) sprintf(rd, "0x%02X", b1);
        else if (zp) sprintf(rd, "g_ram[%s]", ea);
        else if (m == ABS && w < 0x2000) sprintf(rd, "g_ram[0x%03X]", w & 0x7FF);
        else sprintf(rd, "RDX(%s)", ea);
#define WR(v) (zp ? sprintf(wrbuf, "g_ram[%s] = %s;", ea, v) : (m == ABS && w < 0x2000) ? sprintf(wrbuf, "g_ram[0x%03X] = %s;", w & 0x7FF, v) : sprintf(wrbuf, "WRX(%s, %s);", ea, v), wrbuf)
        char txt[400]; int body = 1; txt[0] = 0;
        switch (name) {
        case N_LDA: sprintf(txt, "A = %s; ZN(A);", rd); break;
        case N_LDX: sprintf(txt, "X = %s; ZN(X);", rd); break;
        case N_LDY: sprintf(txt, "Y = %s; ZN(Y);", rd); break;
        case N_STA: strcpy(txt, WR("A")); break;
        case N_STX: strcpy(txt, WR("X")); break;
        case N_STY: strcpy(txt, WR("Y")); break;
        case N_ORA: sprintf(txt, "A |= %s; ZN(A);", rd); break;
        case N_AND: sprintf(txt, "A &= %s; ZN(A);", rd); break;
        case N_EOR: sprintf(txt, "A ^= %s; ZN(A);", rd); break;
        case N_ADC: sprintf(txt, "ADC(%s);", rd); break;
        case N_SBC: sprintf(txt, "ADC((uint8_t)~%s);", rd); break;
        case N_CMP: sprintf(txt, "CMPR(A, %s);", rd); break;
        case N_CPX: sprintf(txt, "CMPR(X, %s);", rd); break;
        case N_CPY: sprintf(txt, "CMPR(Y, %s);", rd); break;
        case N_BIT: sprintf(txt, "m = %s; P = (uint8_t)((P & ~(FZ | FV | FN)) | (m & (FV | FN)) | ((A & m) ? 0 : FZ));", rd); break;
        case N_INC: sprintf(txt, "m = (uint8_t)(%s + 1); %s ZN(m);", rd, WR("m")); break;
        case N_DEC: sprintf(txt, "m = (uint8_t)(%s - 1); %s ZN(m);", rd, WR("m")); break;
        case N_INX: strcpy(txt, "ZN(++X);"); break;
        case N_INY: strcpy(txt, "ZN(++Y);"); break;
        case N_DEX: strcpy(txt, "ZN(--X);"); break;
        case N_DEY: strcpy(txt, "ZN(--Y);"); break;
        case N_TAX: strcpy(txt, "X = A; ZN(X);"); break;
        case N_TAY: strcpy(txt, "Y = A; ZN(Y);"); break;
        case N_TXA: strcpy(txt, "A = X; ZN(A);"); break;
        case N_TYA: strcpy(txt, "A = Y; ZN(A);"); break;
        case N_TSX: strcpy(txt, "X = S; ZN(X);"); break;
        case N_TXS: strcpy(txt, "S = X;"); break;
        case N_PHA: strcpy(txt, "PUSH(A);"); break;
        case N_PLA: strcpy(txt, "A = PULL(); ZN(A);"); break;
        case N_PHP: strcpy(txt, "PUSH(P | FB | FU);"); break;
        case N_PLP: strcpy(txt, "P = (uint8_t)((PULL() & ~FB) | FU);"); break;
        case N_CLC: strcpy(txt, "P &= ~FC;"); break;
        case N_SEC: strcpy(txt, "P |= FC;"); break;
        case N_CLI: strcpy(txt, "P &= ~FI;"); break;
        case N_SEI: strcpy(txt, "P |= FI;"); break;
        case N_CLV: strcpy(txt, "P &= ~FV;"); break;
        case N_CLD: strcpy(txt, "P &= ~FD;"); break;
        case N_SED: strcpy(txt, "P |= FD;"); break;
        case N_LAX: sprintf(txt, "A = X = %s; ZN(A);", rd); break;
        case N_SAX: strcpy(txt, WR("(uint8_t)(A & X)")); break;
        case N_DCP: sprintf(txt, "m = (uint8_t)(%s - 1); %s CMPR(A, m);", rd, WR("m")); break;
        case N_ISC: sprintf(txt, "m = (uint8_t)(%s + 1); %s ADC((uint8_t)~m);", rd, WR("m")); break;
        case N_SLO: sprintf(txt, "m = ASL(%s); %s A |= m; ZN(A);", rd, WR("m")); break;
        case N_RLA: sprintf(txt, "m = ROL(%s); %s A &= m; ZN(A);", rd, WR("m")); break;
        case N_SRE: sprintf(txt, "m = LSR(%s); %s A ^= m; ZN(A);", rd, WR("m")); break;
        case N_RRA: sprintf(txt, "m = ROR(%s); %s ADC(m);", rd, WR("m")); break;
        case N_NOPX: case N_NOP: break;
        case N_ASL: case N_LSR: case N_ROL: case N_ROR: {
            const char *f = name == N_ASL ? "ASL" : name == N_LSR ? "LSR" : name == N_ROL ? "ROL" : "ROR";
            if (m == ACC) sprintf(txt, "A = %s(A);", f); else sprintf(txt, "m = %s(%s); %s", f, rd, WR("m"));
            break; }
        default: body = 0;
        }
        if (body) {
            int pure = !strstr(txt, "RDX") && !strstr(txt, "WRX") && !pen[0];
            if (!pure) W(&s, "    BEGIN(%d);\n", CYC[op]);
            if (line[0]) W(&s, "%s", line);
            if (txt[0]) W(&s, "    %s\n", txt);
            if (pen[0]) W(&s, "    %s\n", pen);
            if (pure) W(&s, "    STEP(%d, 0x%04X);\n", CYC[op], nxt);
            else W(&s, "    DONE(0x%04X);\n", nxt);
            int mapw = banked && is_writer(name) && m != ACC && !zp;
            if (mapw && m == ABS && w >= 0x8000) { W(&s, "    return 2;\n"); continue; }
            if (mapw && !strcmp(ea, "ea")) W(&s, "    if (ea >= 0x8000) return 2;\n");
            if (!falls) { TO(b, nxt, T); W(&s, "    %s\n", T); }
        } else if (is_branch(name)) {
            int t = (nxt + (b1 >= 128 ? b1 - 256 : b1)) & 0xFFFF;
            int extra = ((t ^ nxt) & 0xFF00) ? 2 : 1;
            TO(b, t, T);
            W(&s, "    if (%s) { STEP(%d, 0x%04X); %s }\n", BRANCH_COND[name - N_BPL], CYC[op] + extra, t, T);
            W(&s, "    STEP(%d, 0x%04X);\n", CYC[op], nxt);
            if (!falls) { TO(b, nxt, T); W(&s, "    %s\n", T); }
        } else if (name == N_JMP) {
            TO(b, w, T); W(&s, "    STEP(%d, 0x%04X);\n    %s\n", CYC[op], w, T);
        } else if (name == N_JMPI) {
            int hi = (w & 0xFF00) | ((w + 1) & 0xFF);
            W(&s, "    BEGIN(%d);\n", CYC[op]);
            W(&s, "    pc = (uint16_t)(RDX(0x%04X) | (RDX(0x%04X) << 8));\n", w, hi);
            W(&s, "    DONE(pc);\n    return 2;\n");
        } else if (name == N_JSR) {
            int ret = (a + 2) & 0xFFFF;
            W(&s, "    PUSH(0x%02X); PUSH(0x%02X);\n", ret >> 8, ret & 0xFF);
            TO(b, w, T); W(&s, "    STEP(%d, 0x%04X);\n    %s\n", CYC[op], w, T);
        } else if (name == N_RTS) {
            W(&s, "    { uint16_t lo = PULL(); uint16_t hi = PULL(); pc = (uint16_t)((lo | (hi << 8)) + 1); }\n");
            W(&s, "    STEP(%d, pc);\n    return 2;\n", CYC[op]);
        } else if (name == N_RTI) {
            W(&s, "    P = (uint8_t)((PULL() & ~FB) | FU);\n");
            W(&s, "    { uint16_t lo = PULL(); uint16_t hi = PULL(); pc = (uint16_t)(lo | (hi << 8)); }\n");
            W(&s, "    STEP(%d, pc);\n    return 2;\n", CYC[op]);
        }
    }
    W(&s, "}\n");
    if (!s.bad) { out = s.p; s.p = NULL; }
done:
    free(s.p); free(code); free(idx); free(todo); free(keys); free(chunk_of);
    return out;
}
