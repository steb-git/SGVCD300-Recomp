/*
 * nes_cpu.h - the 6502 state and bus, shared by the interpreter (nes.c) and statically recompiled
 * game code (generated native\g###_native.c files, see analysis\nes_recomp.py).
 *
 * Contract for native code, so that a hybrid run is cycle-for-cycle identical to the interpreter:
 *   - each instruction: before = cycles; cycles += base cycles; do the work (same bus calls, same
 *     extra cycles for page crossings and branches); nes_tick_from(before) to clock the APU;
 *   - after each instruction, return to the interpreter loop if nes_must_yield() (end of the
 *     scanline's cycle budget, a pending NMI/IRQ, or an OAM DMA stall).
 */
#ifndef NES_CPU_H
#define NES_CPU_H
#include <stdint.h>

enum { FC = 0x01, FZ = 0x02, FI = 0x04, FD = 0x08, FB = 0x10, FU = 0x20, FV = 0x40, FN = 0x80 };

typedef struct {
    uint8_t a, x, y, s, p;
    uint16_t pc;
    uint64_t cycles;     /* CPU cycles since power-on */
    uint64_t budget;     /* run until cycles reaches this (end of the current scanline) */
    uint64_t native_instr;
} cpu6502_t;

/* NES_DATA: empty in normal builds; code compiled at run time by TinyCC defines it as
 * __attribute__((dllimport)), because TinyCC binds shared data that way (tcc_add_symbol). */
#ifndef NES_DATA
#define NES_DATA
#endif
extern NES_DATA cpu6502_t g_cpu;
extern NES_DATA uint8_t g_ram[0x800];
extern NES_DATA int g_nmi_pending;
extern NES_DATA uint8_t frame_irq;
extern NES_DATA uint32_t g_dma_stall;

uint8_t nes_read(uint16_t a);
void nes_write(uint16_t a, uint8_t v);
void nes_tick_from(uint64_t before);   /* clock the APU for the cycles since 'before' */
/* end of one native instruction: clock the APU since 'before', count it, set pc = next; returns 1 if
 * native code must return to the interpreter loop (nes_must_yield). One call keeps generated code small. */
#if defined(_M_IX86)
#define NES_FASTCALL __fastcall   /* x86: arguments in registers (smaller code at every call site) */
#else
#define NES_FASTCALL
#endif
int NES_FASTCALL nes_native_step(uint32_t before, uint32_t next);   /* before: low 32 bits of cycles */
/* the same for an instruction that touches only RAM and registers: advances cycles by c here */
int NES_FASTCALL nes_native_step_c(uint32_t c, uint32_t next);

static inline int nes_must_yield(void) {
    return g_cpu.cycles >= g_cpu.budget || g_nmi_pending || g_dma_stall || (frame_irq && !(g_cpu.p & FI));
}

/* PRG byte offset mapped at an 8 KB slot (0..3 = $8000, $A000, $C000, $E000). Native code checks
 * this, so it only runs for the banks it was translated from. */
uint32_t nes_prg_slot_offset(int slot);

/* Native hook: called before each interpreted instruction. Returns 1 if it ran at least one
 * instruction natively (g_cpu.pc then holds the next PC), 0 to let the interpreter run one. */
typedef int (*nes_native_fn)(void);
void nes_set_native(nes_native_fn fn);

#endif
