/*
 * nes.c - NES core for the SGVCD300 preservation project. See nes.h.
 *
 * Sources for the hardware behaviour: the NESdev wiki (CPU, PPU registers, loopy scrolling, APU,
 * mappers). Written from those descriptions; no code copied from other emulators.
 *
 * Accuracy level: instruction-level CPU timing, scanline-level PPU (each visible line is drawn at
 * its start from the current scroll state; sprite 0 hit is set when that line is drawn), APU
 * channels clocked per CPU cycle. Good enough for NROM/CNROM/UxROM/AxROM/MMC1 games that do not
 * rely on mid-line tricks.
 */
#include "nes.h"
#include "nes_cpu.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

cpu6502_t g_cpu;

/* ---------------------------------------------------------------- cartridge / mapper */
static const uint8_t *g_prg; static uint32_t g_prg_size;
static const uint8_t *g_chr_rom; static uint32_t g_chr_size;
static uint8_t g_chr_ram[0x2000];
static int g_chr_is_ram;
static uint8_t g_prg_ram[0x2000];
static int g_mapper, g_mirror;
static int g_cur_line;   /* scanline being run (debug output) */
static uint32_t g_prg_slot[4];   /* byte offset into PRG for $8000/$A000/$C000/$E000 */
static uint32_t g_map_gen;       /* changes whenever g_prg_slot changes (the decode cache checks it) */
static uint32_t g_chr_slot[8];   /* byte offset into CHR for each 1 KB of $0000-$1FFF */
/* MMC1 */
static uint8_t m1_sr, m1_ctrl, m1_chr0, m1_chr1, m1_prg;

static void set_prg16(int half, uint32_t bank) {   /* half 0 = $8000, 1 = $C000 */
    uint32_t n = g_prg_size / 0x4000; if (!n) n = 1;
    uint32_t off = (bank % n) * 0x4000;
    if (g_prg_slot[half * 2] != off) g_map_gen++;
    g_prg_slot[half * 2] = off; g_prg_slot[half * 2 + 1] = off + 0x2000;
}
static void set_prg32(uint32_t bank) {
    uint32_t n = g_prg_size / 0x8000; if (!n) { set_prg16(0, 0); set_prg16(1, 0); return; }
    uint32_t off = (bank % n) * 0x8000;
    g_map_gen++;
    for (int i = 0; i < 4; i++) g_prg_slot[i] = off + i * 0x2000;
}
static void set_chr4(int half, uint32_t bank) {
    uint32_t size = g_chr_is_ram ? 0x2000 : g_chr_size;
    uint32_t n = size / 0x1000; if (!n) n = 1;
    uint32_t off = (bank % n) * 0x1000;
    for (int i = 0; i < 4; i++) g_chr_slot[half * 4 + i] = off + i * 0x400;
}
static void set_chr8(uint32_t bank) { set_chr4(0, bank * 2); set_chr4(1, bank * 2 + 1); }
static void set_prg8(int slot, uint32_t bank) {
    uint32_t n = g_prg_size / 0x2000; if (!n) n = 1;
    if (g_prg_slot[slot] != (bank % n) * 0x2000) g_map_gen++;
    g_prg_slot[slot] = (bank % n) * 0x2000;
}
static void set_chr1(int slot, uint32_t bank) {
    uint32_t size = g_chr_is_ram ? 0x2000 : g_chr_size;
    uint32_t n = size / 0x400; if (!n) n = 1;
    g_chr_slot[slot] = (bank % n) * 0x400;
}

/* MMC3 (mapper 4): 8 bank registers, PRG/CHR layout modes, scanline counter IRQ (G060) */
static uint8_t m4_sel, m4_reg[8], m4_latch, m4_count, m4_reload, m4_irq_on;
static void mmc3_update(void) {
    uint32_t last = g_prg_size / 0x2000 - 1;
    if (m4_sel & 0x40) { set_prg8(0, last - 1); set_prg8(2, m4_reg[6]); }
    else { set_prg8(0, m4_reg[6]); set_prg8(2, last - 1); }
    set_prg8(1, m4_reg[7]); set_prg8(3, last);
    int inv = (m4_sel & 0x80) ? 4 : 0;   /* CHR A12 inversion: swap the 2 KB and 1 KB halves */
    set_chr1(0 ^ inv, m4_reg[0] & 0xFE); set_chr1(1 ^ inv, m4_reg[0] | 1);
    set_chr1(2 ^ inv, m4_reg[1] & 0xFE); set_chr1(3 ^ inv, m4_reg[1] | 1);
    set_chr1(4 ^ inv, m4_reg[2]); set_chr1(5 ^ inv, m4_reg[3]);
    set_chr1(6 ^ inv, m4_reg[4]); set_chr1(7 ^ inv, m4_reg[5]);
}
/* clocked once per rendered scanline (the PPU's A12 rise at about dot 260) */
static void mmc3_scanline(void) {
    if (m4_count == 0 || m4_reload) { m4_count = m4_latch; m4_reload = 0; }
    else m4_count--;
    if (m4_count == 0 && m4_irq_on) frame_irq = 1;   /* frame_irq is the CPU's IRQ line (APU never raises it) */
}

static void mmc1_update(void) {
    switch (m1_ctrl & 3) {
    case 0: g_mirror = NES_MIRROR_SINGLE0; break;
    case 1: g_mirror = NES_MIRROR_SINGLE1; break;
    case 2: g_mirror = NES_MIRROR_VERTICAL; break;
    case 3: g_mirror = NES_MIRROR_HORIZONTAL; break;
    }
    switch ((m1_ctrl >> 2) & 3) {
    case 0: case 1: set_prg32((m1_prg & 0x0F) >> 1); break;
    case 2: set_prg16(0, 0); set_prg16(1, m1_prg & 0x0F); break;
    case 3: set_prg16(0, m1_prg & 0x0F); set_prg16(1, 0xFFFF); /* last bank */ break;
    }
    if (m1_ctrl & 0x10) { set_chr4(0, m1_chr0); set_chr4(1, m1_chr1); }
    else set_chr8(m1_chr0 >> 1);
}

static void mapper_reset(void) {
    for (int i = 0; i < 8; i++) g_chr_slot[i] = i * 0x400;
    switch (g_mapper) {
    case 0: case 3: case 101: set_prg16(0, 0); set_prg16(1, g_prg_size > 0x4000 ? 1 : 0); set_chr8(0); break;
    case 2: set_prg16(0, 0); set_prg16(1, g_prg_size / 0x4000 - 1); set_chr8(0); break;
    case 7: set_prg32(0); set_chr8(0); g_mirror = NES_MIRROR_SINGLE0; break;
    case 1: m1_sr = 0x10; m1_ctrl = 0x0C; m1_chr0 = m1_chr1 = m1_prg = 0; mmc1_update(); break;
    case 4:
        m4_sel = 0; memset(m4_reg, 0, sizeof m4_reg); m4_reg[7] = 1; m4_reg[1] = 2; m4_reg[2] = 4;
        m4_reg[3] = 5; m4_reg[4] = 6; m4_reg[5] = 7;
        m4_latch = m4_count = m4_reload = m4_irq_on = 0; mmc3_update(); break;
    }
    /* last-bank fix for mapper 2 with the generic helper (set_prg16 wraps) */
    if (g_mapper == 2) set_prg16(1, g_prg_size / 0x4000 - 1);
}

static void mapper_write(uint16_t a, uint8_t v) {
    switch (g_mapper) {
    case 2: set_prg16(0, v); break;
    case 3: set_chr8(v & 3); break;
    case 7: set_prg32(v & 7); g_mirror = (v & 0x10) ? NES_MIRROR_SINGLE1 : NES_MIRROR_SINGLE0; break;
    case 4:
        switch (a & 0xE001) {
        case 0x8000: m4_sel = v; mmc3_update(); break;
        case 0x8001: m4_reg[m4_sel & 7] = v; mmc3_update(); break;
        case 0xA000: g_mirror = (v & 1) ? NES_MIRROR_HORIZONTAL : NES_MIRROR_VERTICAL; break;
        case 0xA001: break;   /* PRG RAM protect: ignored */
        case 0xC000: m4_latch = v; break;
        case 0xC001: m4_count = 0; m4_reload = 1; break;
        case 0xE000: m4_irq_on = 0; frame_irq = 0; break;
        case 0xE001: m4_irq_on = 1; break;
        }
        break;
    case 1:
        if (v & 0x80) { m1_sr = 0x10; m1_ctrl |= 0x0C; mmc1_update(); break; }
        {
            int done = m1_sr & 1;
            m1_sr = (uint8_t)((m1_sr >> 1) | ((v & 1) << 4));
            if (done) {
                switch ((a >> 13) & 3) {
                case 0: m1_ctrl = m1_sr; break;
                case 1: m1_chr0 = m1_sr; break;
                case 2: m1_chr1 = m1_sr; break;
                case 3: m1_prg = m1_sr; break;
                }
                m1_sr = 0x10;
                mmc1_update();
            }
        }
        break;
    default: break;
    }
}

uint32_t nes_prg_slot_offset(int slot) { return g_prg_slot[slot & 3]; }

static inline uint8_t chr_read(uint16_t a) {
    uint32_t off = g_chr_slot[(a >> 10) & 7] + (a & 0x3FF);
    return g_chr_is_ram ? g_chr_ram[off & 0x1FFF] : g_chr_rom[off % g_chr_size];
}
static inline void chr_write(uint16_t a, uint8_t v) {
    if (g_chr_is_ram) g_chr_ram[(g_chr_slot[(a >> 10) & 7] + (a & 0x3FF)) & 0x1FFF] = v;
}

/* ---------------------------------------------------------------- PPU */
static uint8_t ppu_ctrl, ppu_mask, ppu_status, oam_addr, ppu_buf, ppu_open;
static uint16_t ppu_v, ppu_t; static uint8_t ppu_x, ppu_w;
static uint8_t g_vram[0x800], g_pal[32], g_oam[256];
static uint32_t g_fb[NES_W * NES_H];
static uint32_t g_rgb[64];
int g_nmi_pending;          /* shared with native code (nes_cpu.h) */

static inline uint16_t nt_addr(uint16_t a) {
    int t = (a >> 10) & 3, page;
    switch (g_mirror) {
    case NES_MIRROR_HORIZONTAL: page = t >> 1; break;
    case NES_MIRROR_VERTICAL:   page = t & 1; break;
    case NES_MIRROR_SINGLE0:    page = 0; break;
    default:                    page = 1; break;
    }
    return (uint16_t)(page * 0x400 + (a & 0x3FF));
}
static inline int pal_index(uint16_t a) {
    int i = a & 0x1F;
    if ((i & 0x13) == 0x10) i &= 0x0F;   /* $3F10/14/18/1C mirror $3F00/04/08/0C */
    return i;
}
static uint8_t ppu_mem_read(uint16_t a) {
    a &= 0x3FFF;
    if (a < 0x2000) return chr_read(a);
    if (a < 0x3F00) return g_vram[nt_addr(a)];
    return g_pal[pal_index(a)];
}
static void ppu_mem_write(uint16_t a, uint8_t v) {
    a &= 0x3FFF;
    if (a < 0x2000) chr_write(a, v);
    else if (a < 0x3F00) g_vram[nt_addr(a)] = v;
    else g_pal[pal_index(a)] = v & 0x3F;
}

/* Vertical blank starts at a set CPU cycle (g_vbl_at). A $2002 read on or after that cycle, before the
 * flag has been raised between instructions, sees the flag and cancels that frame's NMI: the real NES race
 * that games polling $2002 with NMI on rely on (otherwise their NMI handler always clears the flag first). */
static uint64_t g_vbl_at; static int g_vbl_done = 1;
static void vbl_raise(int allow_nmi) {
    g_vbl_done = 1;
    ppu_status |= 0x80;
    if (allow_nmi && (ppu_ctrl & 0x80)) g_nmi_pending = 1;
}

static uint8_t ppu_reg_read(int r) {
    switch (r) {
    case 2: {
        /* the read (last cycle of the instruction) lands after vblank began: it sees the flag; NMI still
         * follows unless the read was right on the starting cycle (hardware: within about 2 PPU dots) */
        if (!g_vbl_done && g_cpu.cycles - 1 >= g_vbl_at) vbl_raise(g_cpu.cycles - 1 > g_vbl_at);
        /* Disc behaviour: the disc's emulator decides sprite 0 hit by scanline, not by pixel overlap, and some
         * of its games depend on that: G048's sprite 0 never touches the background (x 96-103 vs 105), G048 and
         * G110 also park sprite 0 below the screen (Y=$F4/$F0). Real pixel hits still come first (they set
         * the flag while the line is drawn); this fallback only raises the flag, when $2002 is read, after
         * sprite 0's rows have all passed with no hit. */
        if (!(ppu_status & 0x40) && (ppu_mask & 0x18) == 0x18 && g_cur_line < 261) {
            int y0 = g_oam[0], h = (ppu_ctrl & 0x20) ? 16 : 8;
            if (y0 >= 0xEF ? g_cur_line > y0 : g_cur_line > y0 + h) ppu_status |= 0x40;
        }
        uint8_t v = (ppu_status & 0xE0) | (ppu_open & 0x1F);
        ppu_status &= 0x7F; ppu_w = 0; ppu_open = v; return v;
    }
    case 4: ppu_open = g_oam[oam_addr]; return ppu_open;
    case 7: {
        uint16_t a = ppu_v & 0x3FFF; uint8_t v;
        if (a >= 0x3F00) { v = ppu_mem_read(a); ppu_buf = g_vram[nt_addr(a)]; }
        else { v = ppu_buf; ppu_buf = ppu_mem_read(a); }
        ppu_v += (ppu_ctrl & 4) ? 32 : 1;
        ppu_open = v; return v;
    }
    default: return ppu_open;
    }
}
static void ppu_reg_write(int r, uint8_t v) {
    ppu_open = v;
    switch (r) {
    case 0:
        /* enabling NMI during vblank raises it, but the CPU only sees it after the next instruction (the write
         * is the instruction's last cycle). G091: LDA #$90; STA $2000; STA $FC - its handler copies $FC back
         * into $2000, so taking the NMI before STA $FC switched NMI off for good. */
        if ((v & 0x80) && !(ppu_ctrl & 0x80) && (ppu_status & 0x80) && !g_nmi_pending) g_nmi_pending = 2;
        ppu_ctrl = v; ppu_t = (ppu_t & 0xF3FF) | ((v & 3) << 10); break;
    case 1: ppu_mask = v; break;
    case 3: oam_addr = v; break;
    case 4: g_oam[oam_addr++] = v; break;
    case 5:
        if (!ppu_w) { ppu_t = (ppu_t & 0xFFE0) | (v >> 3); ppu_x = v & 7; }
        else ppu_t = (ppu_t & 0x8C1F) | ((v & 7) << 12) | ((v & 0xF8) << 2);
        ppu_w ^= 1; break;
    case 6:
        if (!ppu_w) ppu_t = (ppu_t & 0x00FF) | ((v & 0x3F) << 8);
        else { ppu_t = (ppu_t & 0xFF00) | v; ppu_v = ppu_t; }
        ppu_w ^= 1; break;
    case 7:
        ppu_mem_write(ppu_v, v);
        ppu_v += (ppu_ctrl & 4) ? 32 : 1; break;
    }
}

static int rendering(void) { return (ppu_mask & 0x18) != 0; }

/* draw one visible scanline from the current v / fine x */
static void ppu_draw_line(int y) {
    uint8_t bgpix[NES_W + 16];   /* 2-bit colour | palette<<2 ; 0 = transparent */
    uint32_t *row = &g_fb[y * NES_W];
    uint32_t backdrop = g_rgb[g_pal[0] & 0x3F];
    memset(bgpix, 0, sizeof bgpix);

    if (ppu_mask & 0x08) {
        uint16_t v = ppu_v;
        int fine_y = (v >> 12) & 7;
        uint16_t pt = (ppu_ctrl & 0x10) ? 0x1000 : 0;
        for (int tile = 0; tile < 33; tile++) {
            uint16_t nta = 0x2000 | (v & 0x0FFF);
            uint8_t idx = g_vram[nt_addr(nta)];
            uint16_t ata = 0x23C0 | (v & 0x0C00) | ((v >> 4) & 0x38) | ((v >> 2) & 0x07);
            uint8_t at = g_vram[nt_addr(ata)];
            int shift = ((v >> 4) & 4) | (v & 2);
            int palv = (at >> shift) & 3;
            uint8_t lo = chr_read(pt + idx * 16 + fine_y);
            uint8_t hi = chr_read(pt + idx * 16 + fine_y + 8);
            for (int b = 0; b < 8; b++) {
                int px = tile * 8 + b - ppu_x;
                if (px < 0 || px >= NES_W) continue;
                int c = ((lo >> (7 - b)) & 1) | (((hi >> (7 - b)) & 1) << 1);
                bgpix[px] = c ? (uint8_t)(c | (palv << 2)) : 0;
            }
            /* coarse x increment with horizontal nametable switch */
            if ((v & 0x1F) == 31) { v &= ~0x1F; v ^= 0x0400; } else v++;
        }
        if (!(ppu_mask & 0x02)) memset(bgpix, 0, 8);
    }
    for (int x = 0; x < NES_W; x++)
        row[x] = bgpix[x] ? g_rgb[g_pal[bgpix[x]] & 0x3F] : backdrop;

    if (ppu_mask & 0x10) {
        int h = (ppu_ctrl & 0x20) ? 16 : 8, count = 0;
        uint8_t done[NES_W]; memset(done, 0, sizeof done);
        for (int i = 0; i < 64; i++) {
            const uint8_t *s = &g_oam[i * 4];
            int row_in = y - (s[0] + 1);
            if (row_in < 0 || row_in >= h) continue;
            if (++count > 8) { ppu_status |= 0x20; break; }
            uint8_t attr = s[2];
            if (attr & 0x80) row_in = h - 1 - row_in;
            uint16_t addr;
            if (h == 16) {
                uint8_t t = s[1];
                addr = (uint16_t)(((t & 1) ? 0x1000 : 0) + (t & 0xFE) * 16 + (row_in >= 8 ? 16 : 0) + (row_in & 7));
            } else {
                addr = (uint16_t)(((ppu_ctrl & 0x08) ? 0x1000 : 0) + s[1] * 16 + row_in);
            }
            uint8_t lo = chr_read(addr), hi = chr_read(addr + 8);
            if (i == 0 && getenv("NES_S0DBG")) {   /* debug: sprite 0 row vs background around it */
                static int n = 0;
                if (n++ < 40) {
                    printf("s0 line %3d x=%3d spr=", y, s[3]);
                    for (int b = 0; b < 8; b++) putchar(((lo | hi) >> ((attr & 0x40) ? b : 7 - b)) & 1 ? '#' : '.');
                    printf(" bg=");
                    for (int px = s[3] - 4; px < s[3] + 12; px++) putchar(px >= 0 && px < NES_W && bgpix[px] ? '#' : '.');
                    printf(" mask=%02X\n", ppu_mask);
                }
            }
            for (int b = 0; b < 8; b++) {
                int bit = (attr & 0x40) ? b : 7 - b;
                int c = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
                int px = s[3] + b;
                if (!c || px >= NES_W) continue;
                if (px < 8 && !(ppu_mask & 0x04)) continue;
                if (i == 0 && bgpix[px] && px != 255 && (ppu_mask & 0x08)) ppu_status |= 0x40;
                if (done[px]) continue;   /* a lower OAM index already owns this pixel */
                done[px] = 1;
                if ((attr & 0x20) && bgpix[px]) continue;   /* behind the background */
                row[px] = g_rgb[g_pal[0x10 | ((attr & 3) << 2) | c] & 0x3F];
            }
        }
    }
}

static void ppu_inc_y(void) {
    if ((ppu_v & 0x7000) != 0x7000) { ppu_v += 0x1000; return; }
    ppu_v &= ~0x7000;
    int cy = (ppu_v & 0x03E0) >> 5;
    if (cy == 29) { cy = 0; ppu_v ^= 0x0800; }
    else if (cy == 31) cy = 0;
    else cy++;
    ppu_v = (ppu_v & ~0x03E0) | (cy << 5);
}

/* ---------------------------------------------------------------- APU */
static const uint8_t LEN[32] = {10,254,20,2,40,4,80,6,160,8,60,10,14,12,26,14,12,16,24,18,48,20,96,22,192,24,72,26,16,28,32,30};
static const uint8_t DUTY[4][8] = {{0,1,0,0,0,0,0,0},{0,1,1,0,0,0,0,0},{0,1,1,1,1,0,0,0},{1,0,0,1,1,1,1,1}};
static const uint16_t NOISE_P[16] = {4,8,16,32,64,96,128,160,202,254,380,508,762,1016,2034,4068};
static const uint8_t TRI[32] = {15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};

typedef struct {
    uint8_t enabled, duty, halt, constvol, vol, len, seq;
    uint8_t env_start, env_div, env_decay;
    uint8_t sw_en, sw_period, sw_neg, sw_shift, sw_reload, sw_div;
    uint16_t period, timer;
} pulse_t;
static pulse_t sq[2];
static struct { uint8_t enabled, control, lin_load, lin, lin_reload, len, seq; uint16_t period, timer; } tri;
static struct { uint8_t enabled, halt, constvol, vol, len, mode, env_start, env_div, env_decay, pidx;
                uint16_t period, timer, shift; } noi;
static int g_rumble_peak;   /* strongest low-pitched noise this frame, 0..15 (see nes_rumble_level) */
static uint8_t dmc_level;
static uint8_t frame_mode, frame_irq_inhibit;
uint8_t frame_irq;   /* the CPU's IRQ line, shared with native code: raised by the MMC3 counter only (the APU's frame
                      * interrupt is not delivered, see frame_irq_status) */
/* The APU frame interrupt is shown in $4015 but never delivered to the CPU. The disc's own emulator does not
 * deliver it: several of its games never switch it off and have a bare RTI as IRQ handler (G107 hung). */
static uint8_t frame_irq_status;
static uint32_t frame_cycle;

static int16_t g_audio[8192]; static int g_audio_n;
static double g_audio_acc, g_audio_sum; static int g_audio_cnt;
static double g_audio_rate = NES_AUDIO_RATE;   /* samples made per second of NES time (pacing.h trims it) */
void nes_set_audio_ratio(double r) { g_audio_rate = NES_AUDIO_RATE * (r < 0.98 ? 0.98 : r > 1.02 ? 1.02 : r); }
static double g_hp_prev_in, g_hp_prev_out;
#define CPU_HZ 1789773.0

static void env_clock(uint8_t *start, uint8_t *div, uint8_t *decay, uint8_t vol, uint8_t loop) {
    if (*start) { *start = 0; *decay = 15; *div = vol; return; }
    if (*div) { (*div)--; return; }
    *div = vol;
    if (*decay) (*decay)--; else if (loop) *decay = 15;
}
static uint16_t sweep_target(int i) {
    pulse_t *p = &sq[i];
    uint16_t c = p->period >> p->sw_shift;
    if (p->sw_neg) return (uint16_t)(p->period - c - (i == 0 ? 1 : 0));
    return (uint16_t)(p->period + c);
}
static void quarter_frame(void) {
    for (int i = 0; i < 2; i++) env_clock(&sq[i].env_start, &sq[i].env_div, &sq[i].env_decay, sq[i].vol, sq[i].halt);
    env_clock(&noi.env_start, &noi.env_div, &noi.env_decay, noi.vol, noi.halt);
    if (tri.lin_reload) tri.lin = tri.lin_load; else if (tri.lin) tri.lin--;
    if (!tri.control) tri.lin_reload = 0;
}
static void half_frame(void) {
    for (int i = 0; i < 2; i++) {
        pulse_t *p = &sq[i];
        if (p->len && !p->halt) p->len--;
        uint16_t t = sweep_target(i);
        if (p->sw_div == 0 && p->sw_en && p->sw_shift && p->period >= 8 && t <= 0x7FF) p->period = t;
        if (p->sw_div == 0 || p->sw_reload) { p->sw_div = p->sw_period; p->sw_reload = 0; } else p->sw_div--;
    }
    if (tri.len && !tri.control) tri.len--;
    if (noi.len && !noi.halt) noi.len--;
}

static void apu_write(uint16_t a, uint8_t v) {
    if (a <= 0x4007) {
        pulse_t *p = &sq[(a >> 2) & 1];
        switch (a & 3) {
        case 0: p->duty = v >> 6; p->halt = (v >> 5) & 1; p->constvol = (v >> 4) & 1; p->vol = v & 15; break;
        case 1: p->sw_en = v >> 7; p->sw_period = (v >> 4) & 7; p->sw_neg = (v >> 3) & 1; p->sw_shift = v & 7; p->sw_reload = 1; break;
        case 2: p->period = (p->period & 0x700) | v; break;
        case 3: p->period = (p->period & 0xFF) | ((v & 7) << 8);
                if (p->enabled) p->len = LEN[v >> 3];
                p->seq = 0; p->env_start = 1; break;
        }
        return;
    }
    switch (a) {
    case 0x4008: tri.control = v >> 7; tri.lin_load = v & 0x7F; break;
    case 0x400A: tri.period = (tri.period & 0x700) | v; break;
    case 0x400B: tri.period = (tri.period & 0xFF) | ((v & 7) << 8);
                 if (tri.enabled) tri.len = LEN[v >> 3];
                 tri.lin_reload = 1; break;
    case 0x400C: noi.halt = (v >> 5) & 1; noi.constvol = (v >> 4) & 1; noi.vol = v & 15; break;
    case 0x400E: noi.mode = v >> 7; noi.period = NOISE_P[v & 15]; noi.pidx = v & 15; break;
    case 0x400F: if (noi.enabled) noi.len = LEN[v >> 3]; noi.env_start = 1; break;
    case 0x4011: dmc_level = v & 0x7F; break;
    case 0x4015:
        sq[0].enabled = v & 1; if (!sq[0].enabled) sq[0].len = 0;
        sq[1].enabled = (v >> 1) & 1; if (!sq[1].enabled) sq[1].len = 0;
        tri.enabled = (v >> 2) & 1; if (!tri.enabled) tri.len = 0;
        noi.enabled = (v >> 3) & 1; if (!noi.enabled) noi.len = 0;
        break;
    case 0x4017:
        frame_mode = v >> 7; frame_irq_inhibit = (v >> 6) & 1;
        if (frame_irq_inhibit) frame_irq_status = 0;
        frame_cycle = 0;
        if (frame_mode) { quarter_frame(); half_frame(); }
        break;
    default: break;
    }
}
static uint8_t apu_status(void) {
    uint8_t v = (sq[0].len ? 1 : 0) | (sq[1].len ? 2 : 0) | (tri.len ? 4 : 0) | (noi.len ? 8 : 0) | (frame_irq_status ? 0x40 : 0);
    frame_irq_status = 0;
    return v;
}

static void apu_tick(void) {   /* one CPU cycle */
    /* frame sequencer */
    frame_cycle++;
    if (!frame_mode) {
        if (frame_cycle == 7457 || frame_cycle == 22371) quarter_frame();
        else if (frame_cycle == 14913) { quarter_frame(); half_frame(); }
        else if (frame_cycle == 29829) { quarter_frame(); half_frame(); if (!frame_irq_inhibit) frame_irq_status = 1; }
        else if (frame_cycle >= 29830) frame_cycle = 0;
    } else {
        if (frame_cycle == 7457 || frame_cycle == 22371) quarter_frame();
        else if (frame_cycle == 14913 || frame_cycle == 37281) { quarter_frame(); half_frame(); }
        else if (frame_cycle >= 37282) frame_cycle = 0;
    }
    /* triangle: every CPU cycle */
    if (tri.timer == 0) {
        tri.timer = tri.period;
        if (tri.len && tri.lin && tri.period >= 2) tri.seq = (tri.seq + 1) & 31;
    } else tri.timer--;
    /* pulse and noise: every other CPU cycle */
    if (g_cpu.cycles & 1) {
        for (int i = 0; i < 2; i++) {
            if (sq[i].timer == 0) { sq[i].timer = sq[i].period; sq[i].seq = (sq[i].seq + 1) & 7; }
            else sq[i].timer--;
        }
        if (noi.timer == 0) {
            noi.timer = noi.period;
            uint16_t fb = (noi.shift & 1) ^ ((noi.shift >> (noi.mode ? 6 : 1)) & 1);
            noi.shift = (uint16_t)((noi.shift >> 1) | (fb << 14));
        } else noi.timer--;
    }
    /* mix */
    int p[2];
    for (int i = 0; i < 2; i++) {
        pulse_t *q = &sq[i];
        int on = q->len && q->period >= 8 && sweep_target(i) <= 0x7FF && DUTY[q->duty][q->seq];
        p[i] = on ? (q->constvol ? q->vol : q->env_decay) : 0;
    }
    /* rumble hint: explosions and hits use the noise channel at low pitch (period index 8-15);
     * hi-hats in music are high-pitched (low index) and are ignored */
    if (noi.len && noi.pidx >= 8 && !(g_cpu.cycles & 255)) {
        int v = noi.constvol ? noi.vol : noi.env_decay;
        if (v > g_rumble_peak) g_rumble_peak = v;
    }
    int t = TRI[tri.seq];
    int n = (noi.len && !(noi.shift & 1)) ? (noi.constvol ? noi.vol : noi.env_decay) : 0;
    double pulse_out = (p[0] + p[1]) ? 95.88 / (8128.0 / (p[0] + p[1]) + 100.0) : 0.0;
    double tnd_in = t / 8227.0 + n / 12241.0 + dmc_level / 22638.0;
    double tnd_out = tnd_in > 0 ? 159.79 / (1.0 / tnd_in + 100.0) : 0.0;
    g_audio_sum += pulse_out + tnd_out; g_audio_cnt++;
    g_audio_acc += g_audio_rate;
    if (g_audio_acc >= CPU_HZ) {
        g_audio_acc -= CPU_HZ;
        double s = g_audio_sum / g_audio_cnt; g_audio_sum = 0; g_audio_cnt = 0;
        /* high-pass to remove the DC offset */
        double out = s - g_hp_prev_in + 0.996 * g_hp_prev_out;
        g_hp_prev_in = s; g_hp_prev_out = out;
        int v = (int)(out * 64000.0);   /* +4 dB over the first version (peaks were -10 dB); +6 dB clipped in Twin Bee */
        if (v > 32767) v = 32767; if (v < -32768) v = -32768;
        if (g_audio_n < (int)(sizeof g_audio / sizeof g_audio[0])) g_audio[g_audio_n++] = (int16_t)v;
    }
}

int nes_rumble_level(void) { int v = g_rumble_peak; g_rumble_peak = 0; return v; }

int nes_audio_read(int16_t *out, int max) {
    int n = g_audio_n < max ? g_audio_n : max;
    memcpy(out, g_audio, n * sizeof(int16_t));
    memmove(g_audio, g_audio + n, (g_audio_n - n) * sizeof(int16_t));
    g_audio_n -= n;
    return n;
}

/* ---------------------------------------------------------------- bus */
uint8_t g_ram[0x800];      /* shared with native code: zero page and stack are accessed directly */
static uint8_t g_pad_state, g_pad_shift, g_pad_strobe;
uint32_t g_dma_stall;      /* shared with native code */

uint8_t nes_read(uint16_t a) {
    if (a < 0x2000) return g_ram[a & 0x7FF];
    if (a < 0x4000) return ppu_reg_read(a & 7);
    if (a == 0x4015) return apu_status();
    if (a == 0x4016) {
        uint8_t v;
        if (g_pad_strobe) v = g_pad_state & 1;
        else { v = g_pad_shift & 1; g_pad_shift = (uint8_t)((g_pad_shift >> 1) | 0x80); }
        return v | 0x40;
    }
    if (a == 0x4017) return 0x40;
    if (a < 0x6000) return 0;
    if (a < 0x8000) return g_prg_ram[a & 0x1FFF];
    return g_prg[(g_prg_slot[(a >> 13) & 3] + (a & 0x1FFF)) % g_prg_size];
}

void nes_write(uint16_t a, uint8_t v) {
    if (a < 0x2000) { g_ram[a & 0x7FF] = v; return; }
    if (a < 0x4000) {
        {   /* debug: NES_PPULOG=N prints the first N writes to $2000 */
            static int left = -1;
            if (left == -1) { const char *e = getenv("NES_PPULOG"); left = e ? atoi(e) : 0; }
            if (left > 0 && (a & 7) == 0) { left--; printf("  ppu $2000=%02X pc=%04X line %d\n", v, g_cpu.pc, g_cur_line); }
        }
        ppu_reg_write(a & 7, v); return;
    }
    if (a == 0x4014) {
        uint16_t base = (uint16_t)(v << 8);
        for (int i = 0; i < 256; i++) g_oam[(oam_addr + i) & 0xFF] = nes_read((uint16_t)(base + i));
        g_dma_stall += 513 + (g_cpu.cycles & 1);
        return;
    }
    if (a == 0x4016) {
        g_pad_strobe = v & 1;
        if (g_pad_strobe) g_pad_shift = g_pad_state;
        return;
    }
    if (a < 0x4018) { apu_write(a, v); return; }
    {   /* debug: NES_MAPLOG=N prints the first N writes to $4020-$FFFF (mapper registers, SRAM) */
        static int left = -1;
        if (left == -1) { const char *e = getenv("NES_MAPLOG"); left = e ? atoi(e) : 0; }
        if (left > 0) { left--; printf("  write %04X=%02X  pc=%04X\n", a, v, g_cpu.pc); }
    }
    if (a < 0x6000) return;
    if (a < 0x8000) {
        /* The disc's CNROM takes the CHR bank from writes to $6000-$7FFF as well as $8000-$FFFF: of the 29
         * CHR-banked games, 8 write only $6802 (G003 G012 G020 G023 G056 G067 G094 G129), 21 only $8000+,
         * none both, and none uses $6000-$7FFF as RAM (NES_MAPLOG survey, CONTEXT.md). */
        if (g_mapper == 3 || g_mapper == 101) { set_chr8(v & 3); return; }
        g_prg_ram[a & 0x1FFF] = v; return;
    }
    mapper_write(a, v);
}

void nes_set_buttons(uint8_t pad1) {
    g_pad_state = pad1;
    if (g_pad_strobe) g_pad_shift = pad1;
}

/* ---------------------------------------------------------------- CPU (6502 interpreter) */
static nes_native_fn g_native;
static nes_stats_t g_stats;
void nes_set_native(nes_native_fn fn) { g_native = fn; }
void nes_get_stats(nes_stats_t *s) { *s = g_stats; s->native_instr = g_cpu.native_instr; }
void nes_clear_stats(void) { memset(&g_stats, 0, sizeof g_stats); g_cpu.native_instr = 0; }
int nes_irq_pending(void) { return g_nmi_pending || (frame_irq && !(g_cpu.p & FI)); }

#define RD(a) nes_read((uint16_t)(a))
#define WR(a, v) nes_write((uint16_t)(a), (uint8_t)(v))
static inline void push(uint8_t v) { WR(0x100 | g_cpu.s, v); g_cpu.s--; }
static inline uint8_t pull(void) { g_cpu.s++; return RD(0x100 | g_cpu.s); }
static inline void setzn(uint8_t v) { g_cpu.p = (g_cpu.p & ~(FZ | FN)) | (v ? 0 : FZ) | (v & FN); }

static void interrupt(uint16_t vec, int brk) {
    push(g_cpu.pc >> 8); push(g_cpu.pc & 0xFF);
    push((g_cpu.p | FU | (brk ? FB : 0)) & (brk ? 0xFF : ~FB));
    g_cpu.p |= FI;
    g_cpu.pc = RD(vec) | (RD(vec + 1) << 8);
    g_cpu.cycles += 7;
}

static const uint8_t CYC[256] = {
7,6,2,8,3,3,5,5,3,2,2,2,4,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
6,6,2,8,3,3,5,5,4,2,2,2,4,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
6,6,2,8,3,3,5,5,3,2,2,2,3,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
6,6,2,8,3,3,5,5,4,2,2,2,5,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
2,6,2,6,3,3,3,3,2,2,2,2,4,4,4,4, 2,6,2,6,4,4,4,4,2,5,2,5,5,5,5,5,
2,6,2,6,3,3,3,3,2,2,2,2,4,4,4,4, 2,5,2,5,4,4,4,4,2,4,2,4,4,4,4,4,
2,6,2,8,3,3,5,5,2,2,2,2,4,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7,
2,6,2,8,3,3,5,5,2,2,2,2,4,4,6,6, 2,5,2,8,4,4,6,6,2,4,2,7,4,4,7,7 };

enum { IMP, IMM, ZP, ZPX, ZPY, ABS, ABX, ABY, IND, IZX, IZY, REL, ACC };
static const uint8_t MODE[256] = {
IMP,IZX,IMP,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,ACC,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
ABS,IZX,IMP,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,ACC,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
IMP,IZX,IMP,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,ACC,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
IMP,IZX,IMP,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,ACC,IMM,IND,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
IMM,IZX,IMM,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,IMP,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPY,ZPY,IMP,ABY,IMP,ABY,ABX,ABX,ABY,ABY,
IMM,IZX,IMM,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,IMP,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPY,ZPY,IMP,ABY,IMP,ABY,ABX,ABX,ABY,ABY,
IMM,IZX,IMM,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,IMP,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX,
IMM,IZX,IMM,IZX,ZP ,ZP ,ZP ,ZP ,IMP,IMM,IMP,IMM,ABS,ABS,ABS,ABS, REL,IZY,IMP,IZY,ZPX,ZPX,ZPX,ZPX,IMP,ABY,IMP,ABY,ABX,ABX,ABX,ABX };

/* Operand bytes after each opcode (from MODE; the disc's idle-loop markers are 2-byte branches or
 * 3-byte jumps, see exec_op). Filled by len_init. */
static uint8_t OPLEN[256];
static void len_init(void) {
    static const uint8_t ML[] = { 0, 1, 1, 1, 1, 2, 2, 2, 2, 1, 1, 1, 0 };   /* by MODE enum */
    for (int i = 0; i < 256; i++) OPLEN[i] = ML[MODE[i]];
    OPLEN[0xEF] = OPLEN[0xF2] = OPLEN[0xF3] = OPLEN[0xF4] = OPLEN[0xFA] = OPLEN[0xFB] = OPLEN[0xFC] = 1;
    OPLEN[0xF7] = OPLEN[0xFF] = 2;
}

/* Effective address from the operand o (the instruction's operand bytes, already fetched; g_cpu.pc
 * already points after the instruction). Same reads, in the same order, as fetching them one by one. */
static int g_cross;
static uint16_t ea(int mode, uint16_t o) {
    uint16_t a;
    g_cross = 0;
    switch (mode) {
    case IMM: return (uint16_t)(g_cpu.pc - 1);
    case ZP:  return o & 0xFF;
    case ZPX: return (uint8_t)(o + g_cpu.x);
    case ZPY: return (uint8_t)(o + g_cpu.y);
    case ABS: return o;
    case ABX: a = (uint16_t)(o + g_cpu.x); g_cross = (a ^ o) >> 8 != 0; return a;
    case ABY: a = (uint16_t)(o + g_cpu.y); g_cross = (a ^ o) >> 8 != 0; return a;
    case IND: return RD(o) | (RD((o & 0xFF00) | ((o + 1) & 0xFF)) << 8);   /* page-wrap bug */
    case IZX: { uint8_t z = (uint8_t)(o + g_cpu.x); return RD(z) | (RD((uint8_t)(z + 1)) << 8); }
    case IZY: { uint8_t z = (uint8_t)o; uint16_t b = RD(z) | (RD((uint8_t)(z + 1)) << 8);
                a = (uint16_t)(b + g_cpu.y); g_cross = (a ^ b) >> 8 != 0; return a; }
    default: return 0;
    }
}

static void adc(uint8_t m) {
    unsigned s = g_cpu.a + m + (g_cpu.p & FC);
    g_cpu.p &= ~(FC | FV);
    if (s > 0xFF) g_cpu.p |= FC;
    if (~(g_cpu.a ^ m) & (g_cpu.a ^ s) & 0x80) g_cpu.p |= FV;
    g_cpu.a = (uint8_t)s; setzn(g_cpu.a);
}
static void cmp(uint8_t r, uint8_t m) {
    g_cpu.p = (g_cpu.p & ~FC) | (r >= m ? FC : 0); setzn((uint8_t)(r - m));
}
static uint8_t asl(uint8_t v) { g_cpu.p = (g_cpu.p & ~FC) | (v >> 7); v <<= 1; setzn(v); return v; }
static uint8_t lsr(uint8_t v) { g_cpu.p = (g_cpu.p & ~FC) | (v & 1); v >>= 1; setzn(v); return v; }
static uint8_t rol(uint8_t v) { uint8_t c = g_cpu.p & FC; g_cpu.p = (g_cpu.p & ~FC) | (v >> 7); v = (uint8_t)((v << 1) | c); setzn(v); return v; }
static uint8_t ror(uint8_t v) { uint8_t c = g_cpu.p & FC; g_cpu.p = (g_cpu.p & ~FC) | (v & 1); v = (uint8_t)((v >> 1) | (c << 7)); setzn(v); return v; }

static void branch(int cond, uint16_t o) {
    int8_t off = (int8_t)o;
    if (cond) {
        uint16_t t = (uint16_t)(g_cpu.pc + off);
        g_cpu.cycles += ((t ^ g_cpu.pc) & 0xFF00) ? 2 : 1;
        g_cpu.pc = t;
    }
}

/* debug: ring of recent PCs; NES_TRAP=hexaddr prints them when execution first reaches that address */
static uint16_t g_ring[8192]; static uint8_t g_ring_ops[8192]; static uint8_t g_ring_s[8192]; static unsigned g_ring_i; static int g_trap = -2, g_trap_hi = -1;
#include <stdio.h>
#include <stdlib.h>
static void trap_check(void) {
    if (g_trap == -2) {   /* NES_TRAP=addr, or lo-hi for the first PC inside a range */
        const char *e = getenv("NES_TRAP"); char *end = NULL;
        g_trap = e ? (int)strtol(e, &end, 16) : -1;
        if (e && !strcmp(e, "BRK")) g_trap = -3;
        if (e && !strcmp(e, "STACK")) g_trap = -4;
        if (e && !strcmp(e, "UNDER")) g_trap = -5;
        g_trap_hi = (end && *end == '-') ? (int)strtol(end + 1, NULL, 16) : g_trap;
    }
    if (g_trap == -3) { if (RD(g_cpu.pc) != 0x00) return; }   /* NES_TRAP=BRK: first BRK executed */
    else if (g_trap == -4) { if (g_cpu.s >= 0x20) return; }    /* NES_TRAP=STACK: stack pointer below $20 */
    else if (g_trap == -5) {   /* NES_TRAP=UNDER: RTS/RTI/PLA/PLP with an empty stack */
        uint8_t o = RD(g_cpu.pc);
        if (g_cpu.s < 0xFE || (o != 0x60 && o != 0x40 && o != 0x68 && o != 0x28)) return;
    }
    else if (g_trap < 0 || g_cpu.pc < g_trap || g_cpu.pc > g_trap_hi) return;
    printf("TRAP at %04X on scanline %d (bank slots %05X %05X %05X %05X), last instructions:\n", g_cpu.pc, g_cur_line,
           g_prg_slot[0], g_prg_slot[1], g_prg_slot[2], g_prg_slot[3]);
    for (unsigned i = 0; i < 8192; i++) {
        unsigned k = (g_ring_i + i) & 8191;
        printf("  %04X %02X s=%02X\n", g_ring[k], g_ring_ops[k], g_ring_s[k]);
    }
    printf("  a=%02X x=%02X y=%02X s=%02X p=%02X\n", g_cpu.a, g_cpu.x, g_cpu.y, g_cpu.s, g_cpu.p);
    g_trap = -1;
}

void nes_dump_ring(void) {   /* debug: the last 64 instructions (NES_RING with --shot) */
    printf("last instructions (bank slots %05X %05X %05X %05X):\n", g_prg_slot[0], g_prg_slot[1], g_prg_slot[2], g_prg_slot[3]);
    for (unsigned i = 8192 - 64; i < 8192; i++) { unsigned k = (g_ring_i + i) & 8191; printf(" %04X:%02X", g_ring[k], g_ring_ops[k]); }
    printf("\n  a=%02X x=%02X y=%02X s=%02X p=%02X\n", g_cpu.a, g_cpu.x, g_cpu.y, g_cpu.s, g_cpu.p);
}

/* coverage: which PRG bytes were executed as an instruction start (for the recompiler) */
static uint8_t *g_cover; static uint32_t g_cover_size;

void nes_tick_from(uint64_t before) {
    uint64_t used = g_cpu.cycles - before;
    g_cpu.cycles = before;
    for (uint64_t i = 0; i < used; i++) { g_cpu.cycles++; apu_tick(); }
}

int NES_FASTCALL nes_native_step(uint32_t before, uint32_t next) {
    uint32_t used = (uint32_t)g_cpu.cycles - before;   /* an instruction uses a few cycles: no wrap issue */
    nes_tick_from(g_cpu.cycles - used);
    g_cpu.native_instr++;
    g_cpu.pc = (uint16_t)next;
    return nes_must_yield();
}

int NES_FASTCALL nes_native_step_c(uint32_t c, uint32_t next) {
    uint64_t before = g_cpu.cycles;
    g_cpu.cycles += c;
    nes_tick_from(before);
    g_cpu.native_instr++;
    g_cpu.pc = (uint16_t)next;
    return nes_must_yield();
}

static void exec_op(uint8_t op, uint16_t o);

static void cpu_step(void) {
    trap_check();
    if (g_cover && g_cpu.pc >= 0x8000) {
        uint32_t off = g_prg_slot[(g_cpu.pc >> 13) & 3] + (g_cpu.pc & 0x1FFF);
        if (off < g_cover_size) g_cover[off] = 1;
    }
    g_ring[g_ring_i & 8191] = g_cpu.pc; g_ring_ops[g_ring_i & 8191] = RD(g_cpu.pc); g_ring_s[g_ring_i & 8191] = g_cpu.s; g_ring_i++;
    uint8_t op = RD(g_cpu.pc++);
    uint16_t o = 0;
    if (OPLEN[op] >= 1) o = RD(g_cpu.pc++);
    if (OPLEN[op] == 2) o |= (uint16_t)(RD(g_cpu.pc++) << 8);
    g_cpu.cycles += CYC[op];
    g_stats.interp_instr++;
    exec_op(op, o);
}

/* One instruction whose opcode and operand bytes were already fetched (g_cpu.pc points after them and
 * CYC[op] is already counted). Shared by the interpreter and the decode cache. */
static void exec_op(uint8_t op, uint16_t o) {
    int mode = MODE[op];
    uint16_t a = 0; uint8_t m;
    if (op == 0x20) {   /* JSR */
        uint16_t ret = (uint16_t)(g_cpu.pc - 1);
        push(ret >> 8); push(ret & 0xFF); g_cpu.pc = o; return;
    }
    /* Disc patch: the console's emulator marks idle loops by replacing the loop's closing branch or jump
     * with an unofficial opcode that has its own handler in the disc's 6502 dispatch table (overlay file
     * offset $35B4, MIPS loaded at $4001A400; read with analysis/mips_dis.py, CONTEXT.md):
     *   $EF = BMI, $F2 = BNE, $F3 = BCC, $F4 = BEQ, $FA = BEQ, $FB = BNE, $FC = BEQ   (2 bytes, 2+ cycles)
     *   $F7 = JMP abs, $FF = JMP abs                                                (3 bytes, 3 cycles)
     * The disc's handlers also fast-forward its cycle counter while idling; that only changes timing.
     * All other unofficial opcodes share one handler in the disc (its illegal-opcode routine). */
    switch (op) {
    case 0xEF: case 0xF2: case 0xF3: case 0xF4: case 0xFA: case 0xFB: case 0xFC: {
        int cond;
        switch (op) {
        case 0xEF: cond = (g_cpu.p & FN) != 0; break;              /* BMI */
        case 0xF3: cond = !(g_cpu.p & FC); break;                  /* BCC */
        case 0xF2: case 0xFB: cond = !(g_cpu.p & FZ); break;       /* BNE */
        default: cond = (g_cpu.p & FZ) != 0; break;                /* BEQ: F4 FA FC */
        }
        g_cpu.cycles = g_cpu.cycles - CYC[op] + 2;
        branch(cond, o);
        return;
    }
    case 0xF7: case 0xFF:   /* JMP abs (G047's main loop fell into its NMI handler when run as ISC) */
        g_cpu.cycles = g_cpu.cycles - CYC[op] + 3;
        g_cpu.pc = o;
        return;
    }
    if (mode != IMP && mode != ACC && mode != REL) a = ea(mode, o);
#define READ_PEN() (g_cpu.cycles += g_cross)
    switch (op) {
    /* loads / stores */
    case 0xA9: case 0xA5: case 0xB5: case 0xAD: case 0xBD: case 0xB9: case 0xA1: case 0xB1:
        g_cpu.a = RD(a); setzn(g_cpu.a); READ_PEN(); break;
    case 0xA2: case 0xA6: case 0xB6: case 0xAE: case 0xBE: g_cpu.x = RD(a); setzn(g_cpu.x); READ_PEN(); break;
    case 0xA0: case 0xA4: case 0xB4: case 0xAC: case 0xBC: g_cpu.y = RD(a); setzn(g_cpu.y); READ_PEN(); break;
    case 0x85: case 0x95: case 0x8D: case 0x9D: case 0x99: case 0x81: case 0x91: WR(a, g_cpu.a); break;
    case 0x86: case 0x96: case 0x8E: WR(a, g_cpu.x); break;
    case 0x84: case 0x94: case 0x8C: WR(a, g_cpu.y); break;
    /* arithmetic / logic */
    case 0x09: case 0x05: case 0x15: case 0x0D: case 0x1D: case 0x19: case 0x01: case 0x11:
        g_cpu.a |= RD(a); setzn(g_cpu.a); READ_PEN(); break;
    case 0x29: case 0x25: case 0x35: case 0x2D: case 0x3D: case 0x39: case 0x21: case 0x31:
        g_cpu.a &= RD(a); setzn(g_cpu.a); READ_PEN(); break;
    case 0x49: case 0x45: case 0x55: case 0x4D: case 0x5D: case 0x59: case 0x41: case 0x51:
        g_cpu.a ^= RD(a); setzn(g_cpu.a); READ_PEN(); break;
    case 0x69: case 0x65: case 0x75: case 0x6D: case 0x7D: case 0x79: case 0x61: case 0x71:
        adc(RD(a)); READ_PEN(); break;
    case 0xE9: case 0xEB: case 0xE5: case 0xF5: case 0xED: case 0xFD: case 0xF9: case 0xE1: case 0xF1:
        adc((uint8_t)~RD(a)); READ_PEN(); break;
    case 0xC9: case 0xC5: case 0xD5: case 0xCD: case 0xDD: case 0xD9: case 0xC1: case 0xD1:
        cmp(g_cpu.a, RD(a)); READ_PEN(); break;
    case 0xE0: case 0xE4: case 0xEC: cmp(g_cpu.x, RD(a)); break;
    case 0xC0: case 0xC4: case 0xCC: cmp(g_cpu.y, RD(a)); break;
    case 0x24: case 0x2C:
        m = RD(a); g_cpu.p = (g_cpu.p & ~(FZ | FV | FN)) | (m & (FV | FN)) | ((g_cpu.a & m) ? 0 : FZ); break;
    /* read-modify-write */
    case 0x0A: g_cpu.a = asl(g_cpu.a); break;
    case 0x4A: g_cpu.a = lsr(g_cpu.a); break;
    case 0x2A: g_cpu.a = rol(g_cpu.a); break;
    case 0x6A: g_cpu.a = ror(g_cpu.a); break;
    case 0x06: case 0x16: case 0x0E: case 0x1E: WR(a, asl(RD(a))); break;
    case 0x46: case 0x56: case 0x4E: case 0x5E: WR(a, lsr(RD(a))); break;
    case 0x26: case 0x36: case 0x2E: case 0x3E: WR(a, rol(RD(a))); break;
    case 0x66: case 0x76: case 0x6E: case 0x7E: WR(a, ror(RD(a))); break;
    case 0xE6: case 0xF6: case 0xEE: case 0xFE: m = (uint8_t)(RD(a) + 1); WR(a, m); setzn(m); break;
    case 0xC6: case 0xD6: case 0xCE: case 0xDE: m = (uint8_t)(RD(a) - 1); WR(a, m); setzn(m); break;
    /* register ops */
    case 0xE8: setzn(++g_cpu.x); break;
    case 0xC8: setzn(++g_cpu.y); break;
    case 0xCA: setzn(--g_cpu.x); break;
    case 0x88: setzn(--g_cpu.y); break;
    case 0xAA: g_cpu.x = g_cpu.a; setzn(g_cpu.x); break;
    case 0xA8: g_cpu.y = g_cpu.a; setzn(g_cpu.y); break;
    case 0x8A: g_cpu.a = g_cpu.x; setzn(g_cpu.a); break;
    case 0x98: g_cpu.a = g_cpu.y; setzn(g_cpu.a); break;
    case 0xBA: g_cpu.x = g_cpu.s; setzn(g_cpu.x); break;
    case 0x9A: g_cpu.s = g_cpu.x; break;
    /* stack */
    case 0x48: push(g_cpu.a); break;
    case 0x68: g_cpu.a = pull(); setzn(g_cpu.a); break;
    case 0x08: push(g_cpu.p | FB | FU); break;
    case 0x28: g_cpu.p = (pull() & ~FB) | FU; break;
    /* flags */
    case 0x18: g_cpu.p &= ~FC; break;  case 0x38: g_cpu.p |= FC; break;
    case 0x58: g_cpu.p &= ~FI; break;  case 0x78: g_cpu.p |= FI; break;
    case 0xB8: g_cpu.p &= ~FV; break;
    case 0xD8: g_cpu.p &= ~FD; break;  case 0xF8: g_cpu.p |= FD; break;
    /* branches */
    case 0x10: branch(!(g_cpu.p & FN), o); break;  case 0x30: branch(g_cpu.p & FN, o); break;
    case 0x50: branch(!(g_cpu.p & FV), o); break;  case 0x70: branch(g_cpu.p & FV, o); break;
    case 0x90: branch(!(g_cpu.p & FC), o); break;  case 0xB0: branch(g_cpu.p & FC, o); break;
    case 0xD0: branch(!(g_cpu.p & FZ), o); break;  case 0xF0: branch(g_cpu.p & FZ, o); break;
    /* jumps */
    case 0x4C: case 0x6C: g_cpu.pc = a; break;
    case 0x60: { uint16_t lo = pull(); uint16_t hi = pull(); g_cpu.pc = (uint16_t)((lo | (hi << 8)) + 1); } break;
    case 0x40: { g_cpu.p = (pull() & ~FB) | FU; uint16_t lo = pull(); uint16_t hi = pull(); g_cpu.pc = (uint16_t)(lo | (hi << 8)); } break;
    case 0x00: g_cpu.pc++; g_cpu.cycles -= 7; interrupt(0xFFFE, 1); break;
    /* common unofficial opcodes */
    case 0xA7: case 0xB7: case 0xAF: case 0xBF: case 0xA3: case 0xB3:   /* LAX */
        g_cpu.a = g_cpu.x = RD(a); setzn(g_cpu.a); READ_PEN(); break;
    case 0x87: case 0x97: case 0x8F: case 0x83: WR(a, g_cpu.a & g_cpu.x); break;   /* SAX */
    case 0xC7: case 0xD7: case 0xCF: case 0xDF: case 0xDB: case 0xC3: case 0xD3:   /* DCP */
        m = (uint8_t)(RD(a) - 1); WR(a, m); cmp(g_cpu.a, m); break;
    case 0xE7: case 0xF7: case 0xEF: case 0xFF: case 0xE3: case 0xF3:   /* ISC */
        m = (uint8_t)(RD(a) + 1); WR(a, m); adc((uint8_t)~m); break;
    case 0x07: case 0x17: case 0x0F: case 0x1F: case 0x1B: case 0x03: case 0x13:   /* SLO */
        m = asl(RD(a)); WR(a, m); g_cpu.a |= m; setzn(g_cpu.a); break;
    case 0x27: case 0x37: case 0x2F: case 0x3F: case 0x3B: case 0x23: case 0x33:   /* RLA */
        m = rol(RD(a)); WR(a, m); g_cpu.a &= m; setzn(g_cpu.a); break;
    case 0x47: case 0x57: case 0x4F: case 0x5F: case 0x5B: case 0x43: case 0x53:   /* SRE */
        m = lsr(RD(a)); WR(a, m); g_cpu.a ^= m; setzn(g_cpu.a); break;
    case 0x67: case 0x77: case 0x6F: case 0x7F: case 0x7B: case 0x63: case 0x73:   /* RRA */
        m = ror(RD(a)); WR(a, m); adc(m); break;
    case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: READ_PEN(); break;   /* NOP abs,X */
    default: break;   /* NOP and the rest: operand bytes already consumed */
    }
}

/* ---------------------------------------------------------------- decode cache
 * Run-time translation for every edition (nothing from the disc ships with the program): the first time
 * the CPU reaches a PRG ROM address, the straight run of instructions from there (up to the next jump or
 * branch, at most DC_MAX) is decoded once into a block of {opcode, operand} entries. Later visits run the
 * block without fetching, decoding, or the debug bookkeeping. Every instruction still goes through the
 * same exec_op, with the same cycle counts, APU clocking and yield checks as the interpreter, so the
 * result is identical frame for frame.
 *   Key = PRG byte offset (the bank is resolved), so UxROM banks get their own blocks. ROM bytes never
 * change; a block stops as soon as a bank switch moves the window (g_map_gen), and blocks never cross an
 * 8 KB slot. Code in RAM ($0000-$7FFF) is interpreted.
 *   Memory: 4 bytes per decoded instruction plus 12 per block, only for code the running game uses
 * (typically 20-60 KB); freed when another game is loaded. */
typedef struct { uint8_t op, len; uint16_t o; } dc_ins_t;
typedef struct { uint32_t key; uint32_t first; uint32_t n; } dc_blk_t;   /* key = PRG offset + 1; 0 = empty */
enum { DC_MAX = 64 };
static dc_ins_t *g_dc_ins; static uint32_t g_dc_n, g_dc_cap;
static dc_blk_t *g_dc_tab; static uint32_t g_dc_tcap, g_dc_blocks;
static int g_dc_on;
/* learning for the recompiler: PRG offsets where the decode cache had to start a block (code the
 * recompiled version did not cover). One byte per PRG byte; owned by the caller (recomp_rt.c). */
static uint8_t *g_learn; static uint32_t g_learn_size, g_learn_new;
void nes_set_learn(uint8_t *map, uint32_t size) { g_learn = map; g_learn_size = map ? size : 0; g_learn_new = 0; }
uint32_t nes_learn_new(void) { return g_learn_new; }

static void dc_free(void) {
    free(g_dc_ins); free(g_dc_tab);
    g_dc_ins = NULL; g_dc_tab = NULL; g_dc_n = g_dc_cap = g_dc_tcap = g_dc_blocks = 0;
}
static dc_blk_t *dc_slot(uint32_t key) {   /* open addressing, linear probe */
    uint32_t i = (key * 2654435761u) & (g_dc_tcap - 1);
    while (g_dc_tab[i].key && g_dc_tab[i].key != key) i = (i + 1) & (g_dc_tcap - 1);
    return &g_dc_tab[i];
}
static int dc_grow_table(void) {
    uint32_t ncap = g_dc_tcap ? g_dc_tcap * 2 : 1024;
    dc_blk_t *old = g_dc_tab; uint32_t ocap = g_dc_tcap;
    dc_blk_t *t = (dc_blk_t *)calloc(ncap, sizeof *t);
    if (!t) return -1;
    g_dc_tab = t; g_dc_tcap = ncap;
    for (uint32_t i = 0; i < ocap; i++) if (old[i].key) *dc_slot(old[i].key) = old[i];
    free(old);
    return 0;
}
static int dc_ends_block(uint8_t op) {
    switch (op) {
    case 0x10: case 0x30: case 0x50: case 0x70: case 0x90: case 0xB0: case 0xD0: case 0xF0:   /* branches */
    case 0x4C: case 0x6C: case 0x20: case 0x60: case 0x40: case 0x00:                       /* JMP JSR RTS RTI BRK */
    case 0xEF: case 0xF2: case 0xF3: case 0xF4: case 0xFA: case 0xFB: case 0xFC: case 0xF7: case 0xFF:   /* disc markers */
        return 1;
    default: return 0;
    }
}
/* decode the block at pc (PRG offset off); returns NULL if out of memory */
static dc_blk_t *dc_build(uint16_t pc, uint32_t key) {
    if ((g_dc_blocks + 1) * 4 > g_dc_tcap * 3 && dc_grow_table() != 0) return NULL;   /* keep it <= 75% full */
    if (g_dc_n + DC_MAX > g_dc_cap) {
        uint32_t ncap = g_dc_cap ? g_dc_cap * 2 : 4096;
        dc_ins_t *p = (dc_ins_t *)realloc(g_dc_ins, ncap * sizeof *p);
        if (!p) return NULL;
        g_dc_ins = p; g_dc_cap = ncap;
    }
    uint32_t base = g_prg_slot[(pc >> 13) & 3], first = g_dc_n, n = 0;
    uint32_t in = pc & 0x1FFF;   /* position inside the 8 KB slot */
    while (n < DC_MAX) {
        uint8_t op = g_prg[(base + in) % g_prg_size];
        uint32_t len = OPLEN[op];
        if (in + len > 0x1FFF) break;   /* the instruction would run into the next slot */
        uint16_t o = 0;
        if (len >= 1) o = g_prg[(base + in + 1) % g_prg_size];
        if (len == 2) o |= (uint16_t)(g_prg[(base + in + 2) % g_prg_size] << 8);
        dc_ins_t *d = &g_dc_ins[g_dc_n++]; d->op = op; d->len = (uint8_t)len; d->o = o;
        n++; in += 1 + len;
        if (dc_ends_block(op) || in > 0x1FFF) break;
    }
    dc_blk_t *b = dc_slot(key);
    b->key = key; b->first = first; b->n = n;
    g_dc_blocks++;
    if (g_learn && key - 1 < g_learn_size && !g_learn[key - 1]) { g_learn[key - 1] = 1; g_learn_new++; }
    return b;
}
/* run one cached block from g_cpu.pc; returns 0 if there is none (the interpreter runs the instruction) */
static int dc_run(void) {
    int ran = 0;
    for (;;) {   /* block after block, until something needs the main loop (same checks as its top) */
        uint16_t pc = g_cpu.pc;
        if (pc < 0x8000) return ran;
        uint32_t key = g_prg_slot[(pc >> 13) & 3] + (pc & 0x1FFF) + 1;
        dc_blk_t *b = g_dc_tcap ? dc_slot(key) : NULL;
        if (!b || !b->key) b = dc_build(pc, key);
        if (!b || !b->n) return ran;
        uint32_t gen = g_map_gen;
        const dc_ins_t *d = g_dc_ins + b->first, *e = d + b->n;
        ran = 1;
        for (; d < e; d++) {
            uint64_t before = g_cpu.cycles;
            g_cpu.pc = (uint16_t)(g_cpu.pc + 1 + d->len);
            g_cpu.cycles += CYC[d->op];
            exec_op(d->op, d->o);
            nes_tick_from(before);   /* clock the APU for the cycles just used, as run_cpu_until does */
            g_cpu.native_instr++; g_stats.cache_instr++;
            if (nes_must_yield()) return 1;
            if (gen != g_map_gen) break;   /* bank switched: look the next block up again */
        }
    }
}

void nes_set_decode_cache(int on) {
    g_dc_on = on && !getenv("NES_TRAP") && !getenv("NES_RING");   /* those debug aids need every instruction */
}
int nes_decode_cache_on(void) { return g_dc_on; }
void nes_decode_cache_info(uint32_t *blocks, uint32_t *instrs, uint32_t *bytes) {
    if (blocks) *blocks = g_dc_blocks;
    if (instrs) *instrs = g_dc_n;
    if (bytes) *bytes = g_dc_cap * (uint32_t)sizeof(dc_ins_t) + g_dc_tcap * (uint32_t)sizeof(dc_blk_t);
}

/* ---------------------------------------------------------------- frame loop */
static uint64_t g_line_target;

static void run_cpu_until(uint64_t target) {
    g_cpu.budget = target;
    while (g_cpu.cycles < target) {
        if (g_dma_stall) {   /* OAM DMA: the CPU is halted; the APU keeps running */
            uint32_t n = g_dma_stall; g_dma_stall = 0;
            for (uint32_t i = 0; i < n; i++) { g_cpu.cycles++; apu_tick(); }
            continue;
        }
        uint64_t before = g_cpu.cycles;
        if (g_nmi_pending == 1) { g_nmi_pending = 0; interrupt(0xFFFA, 0); }
        else if (frame_irq && !(g_cpu.p & FI)) interrupt(0xFFFE, 0);
        else if (g_nmi_pending == 2) { g_nmi_pending = 1; cpu_step(); }   /* delayed NMI: one more instruction */
        else if (g_native && g_native()) { g_stats.native_blocks++; continue; }   /* ticks the APU itself */
        else if (g_dc_on && !g_cover && dc_run()) { g_stats.native_blocks++; continue; }   /* decode cache; ticks the APU */
        else cpu_step();
        /* clock the APU for the cycles just used (cycles was advanced by the instruction) */
        uint64_t used = g_cpu.cycles - before;
        g_cpu.cycles = before;
        for (uint64_t i = 0; i < used; i++) { g_cpu.cycles++; apu_tick(); }
    }
}

void nes_run_frame(void) {
    for (int line = 0; line < 262; line++) {
        g_cur_line = line;
        if (g_mapper == 4 && rendering() && (line < 240 || line == 261)) mmc3_scanline();
        if (line < 240) {
            if (rendering()) ppu_draw_line(line);
            else { uint32_t c = g_rgb[g_pal[0] & 0x3F]; for (int x = 0; x < NES_W; x++) g_fb[line * NES_W + x] = c; }
        }
        if (line == 240) {
            g_vbl_at = (g_line_target + 341 + 1 + 2) / 3;   /* dot 1 of line 241, in CPU cycles */
            g_vbl_done = 0;
        } else if (line == 241) {
            if (!g_vbl_done) vbl_raise(1);
        } else if (line == 261) {
            ppu_status &= ~0xE0;
        }
        g_line_target += 341;   /* PPU dots; the CPU runs one cycle per 3 dots */
        run_cpu_until(g_line_target / 3);
        if (rendering() && (line < 240 || line == 261)) {
            if (line < 240) ppu_inc_y();
            ppu_v = (ppu_v & ~0x041F) | (ppu_t & 0x041F);            /* horizontal bits from t */
            if (line == 261) ppu_v = (ppu_v & 0x041F) | (ppu_t & ~0x041F);   /* vertical bits from t */
        }
    }
}

const uint32_t *nes_framebuffer(void) { return g_fb; }

#include <stdlib.h>
void nes_coverage_enable(void) {
    free(g_cover); g_cover_size = g_prg_size; g_cover = (uint8_t *)calloc(g_cover_size, 1);
}
int nes_coverage_save(const char *path) {
    if (!g_cover) return -1;
    FILE *f = fopen(path, "wb"); if (!f) return -1;
    fwrite(g_cover, 1, g_cover_size, f); fclose(f); return 0;
}

#include <stdio.h>
void nes_debug_print(int frame) {
    printf("f%5d pc=%04X a=%02X x=%02X y=%02X s=%02X p=%02X ctrl=%02X mask=%02X stat=%02X v=%04X t=%04X prg=%05X/%05X/%05X/%05X cyc=%llu tgt=%llu stall=%u oam0=%02X,%02X,%02X,%02X ram200=%02X,%02X,%02X,%02X\n",
           frame, g_cpu.pc, g_cpu.a, g_cpu.x, g_cpu.y, g_cpu.s, g_cpu.p, ppu_ctrl, ppu_mask, ppu_status,
           ppu_v, ppu_t, g_prg_slot[0], g_prg_slot[1], g_prg_slot[2], g_prg_slot[3], (unsigned long long)g_cpu.cycles, (unsigned long long)(g_line_target / 3), g_dma_stall, g_oam[0], g_oam[1], g_oam[2], g_oam[3], g_ram[0x200], g_ram[0x201], g_ram[0x202], g_ram[0x203]);
}

void nes_set_palette(const uint8_t *rgb) {
    for (int i = 0; i < 64; i++)
        g_rgb[i] = 0xFF000000u | ((uint32_t)rgb[i * 3] << 16) | ((uint32_t)rgb[i * 3 + 1] << 8) | rgb[i * 3 + 2];
}

void nes_reset(void) {
    memset(g_ram, 0, sizeof g_ram);
    ppu_ctrl = ppu_mask = ppu_status = oam_addr = ppu_buf = 0;
    ppu_v = ppu_t = 0; ppu_x = ppu_w = 0;
    g_nmi_pending = 0;
    memset(sq, 0, sizeof sq); memset(&tri, 0, sizeof tri); memset(&noi, 0, sizeof noi);
    noi.shift = 1; noi.period = NOISE_P[0]; dmc_level = 0;
    frame_mode = frame_irq_inhibit = frame_irq = frame_irq_status = 0; frame_cycle = 0;
    g_audio_n = 0; g_dma_stall = 0;
    mapper_reset();
    g_cpu.a = g_cpu.x = g_cpu.y = 0; g_cpu.s = 0xFD; g_cpu.p = FI | FU;
    g_cpu.pc = nes_read(0xFFFC) | (nes_read(0xFFFD) << 8);
    g_cpu.cycles = 7; g_line_target = 21; g_vbl_done = 1;
}

int nes_load(const uint8_t *prg, size_t prg_size, const uint8_t *chr, size_t chr_size,
             int mapper, int mirroring) {
    if (mapper != 0 && mapper != 1 && mapper != 2 && mapper != 3 && mapper != 4 && mapper != 7 && mapper != 101) return -1;
    if (!prg || prg_size < 0x4000) return -1;
    g_prg = prg; g_prg_size = (uint32_t)prg_size;
    g_chr_rom = chr; g_chr_size = (uint32_t)chr_size;
    g_chr_is_ram = (chr_size == 0);
    memset(g_chr_ram, 0, sizeof g_chr_ram);
    memset(g_prg_ram, 0, sizeof g_prg_ram);
    memset(g_vram, 0, sizeof g_vram); memset(g_pal, 0, sizeof g_pal); memset(g_oam, 0xFF, sizeof g_oam);
    g_mapper = mapper; g_mirror = mirroring;
    if (!OPLEN[0xAD]) len_init();
    dc_free();   /* the cache belongs to the previous game */
    nes_clear_stats();
    nes_reset();
    return 0;
}
