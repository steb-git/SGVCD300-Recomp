/*
 * nes.h - a small NES (Famicom) emulator core, written for the SGVCD300 preservation project.
 *
 * The disc's NEWROM\G###.BIN overlays are the console's own NES emulator (MIPS) with a headerless
 * NES cartridge image inside (see CONTEXT.md, "BREAKTHROUGH"). This core runs those images natively:
 * 6502 CPU, scanline PPU, APU (pulse, triangle, noise, DMC direct level), mappers 0, 1, 2, 3, 7.
 * NTSC timing. One instance (module-level state).
 *
 * Hybrid execution: the CPU state and bus are shared with statically recompiled game code
 * (see nes_cpu.h). Before each instruction the interpreter asks the native hook whether it has a
 * translated block for the current PC; if so the block runs as native x86 code, otherwise the
 * instruction is interpreted.
 */
#ifndef NES_CORE_H
#define NES_CORE_H
#include <stdint.h>
#include <stddef.h>

#define NES_W 256
#define NES_H 240
#define NES_AUDIO_RATE 44100

enum { NES_MIRROR_HORIZONTAL = 0, NES_MIRROR_VERTICAL = 1, NES_MIRROR_SINGLE0 = 2, NES_MIRROR_SINGLE1 = 3 };

/* controller bits, in the order the NES reads them */
enum { NES_A = 0x01, NES_B = 0x02, NES_SELECT = 0x04, NES_START = 0x08,
       NES_UP = 0x10, NES_DOWN = 0x20, NES_LEFT = 0x40, NES_RIGHT = 0x80 };

/* prg/chr point into the caller's buffer, which must stay valid while the game runs.
 * chr_size 0 means 8 KB of CHR RAM. Returns 0 on success, -1 for an unsupported mapper. */
int nes_load(const uint8_t *prg, size_t prg_size, const uint8_t *chr, size_t chr_size,
             int mapper, int mirroring);
void nes_reset(void);                       /* the console's reset button */
void nes_set_palette(const uint8_t *rgb);   /* 64 entries x 3 bytes (R, G, B) */
void nes_set_buttons(uint8_t pad1);         /* NES_* bits, held state */
void nes_run_frame(void);                   /* one video frame (262 scanlines) */
const uint32_t *nes_framebuffer(void);      /* NES_W x NES_H, ARGB8888 */
int nes_audio_read(int16_t *out, int max);  /* samples made since the last call (mono, 44.1 kHz) */
void nes_set_audio_ratio(double r);          /* 1.0 = 44.1 kHz; pacing.h keeps the sound queue steady with it */
int nes_rumble_level(void);                 /* 0..15: loudest low-pitched noise (explosions) since the last call */
void nes_dump_ring(void);                   /* debug: print the last 64 instructions */

/* statistics for the hybrid mode: instructions interpreted vs. run inside native blocks */
typedef struct { uint64_t interp_instr, native_instr, native_blocks, cache_instr; } nes_stats_t;   /* native_instr includes cache_instr (decode cache) */
void nes_get_stats(nes_stats_t *s);
void nes_clear_stats(void);

/* decode cache (run-time translation, see nes.c): on/off for the following runs; native_instr and
 * native_blocks count what it ran. Info: blocks, decoded instructions, bytes allocated. */
void nes_set_decode_cache(int on);
int nes_decode_cache_on(void);
void nes_decode_cache_info(uint32_t *blocks, uint32_t *instrs, uint32_t *bytes);
/* recompiler learning: map = one byte per PRG byte (caller's buffer, kept until replaced); the decode
 * cache marks each block start it meets. nes_learn_new = marks added since nes_set_learn. */
void nes_set_learn(uint8_t *map, uint32_t size);
uint32_t nes_learn_new(void);
void nes_debug_print(int frame);           /* one line of CPU/PPU state to stdout */

/* coverage for the recompiler: one byte per PRG byte, 1 = an instruction started there */
void nes_coverage_enable(void);            /* after nes_load */
int nes_coverage_save(const char *path);

#endif
