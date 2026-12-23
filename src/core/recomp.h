/*
 * recomp.h - static recompiler, 6502 -> C, run on the player's PC (C port of analysis\nes_recomp.py).
 *
 * Input: the game's PRG ROM (as disc_game.c splits it), whether it is UxROM (16 KB banks at $8000, last
 * bank fixed at $C000), and an optional map of known instruction starts (one byte per PRG byte, from
 * earlier play: see nes_set_learn). Code is found by tracing from the RESET/NMI/IRQ vectors and from that
 * map. Output: one self-contained C file (no #include) defining
 *     int game_native(void);   the native hook (nes_cpu.h contract: identical to the interpreter)
 *     int game_layout(void);   RECOMP_LAYOUT as seen by the generated code (struct layout check)
 * Compiled at run time by TinyCC (recomp_rt.c). Code it does not cover runs on the decode cache.
 */
#ifndef RECOMP_H
#define RECOMP_H
#include <stddef.h>
#include <stdint.h>
#include "nes_cpu.h"

/* what game_layout() must return: catches a generated file made for another cpu6502_t layout */
#define RECOMP_LAYOUT ((int)sizeof(cpu6502_t) * 256 + (int)offsetof(cpu6502_t, native_instr))

/* returns a malloc'd NUL-terminated C source, or NULL (unsupported layout / out of memory).
 * *ninstr = number of 6502 instructions translated. cover may be NULL. */
char *recomp_generate(const uint8_t *prg, size_t prg_size, int banked,
                      const uint8_t *cover, size_t cover_size, int *ninstr);

#endif
