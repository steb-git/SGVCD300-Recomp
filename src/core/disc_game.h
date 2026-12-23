/*
 * disc_game.h - load an NES game from the disc's own overlay file (NEWROM\G###.BIN).
 * Layout (CONTEXT.md "BREAKTHROUGH"): MIPS emulator code, the string "Need:%x\0", the headerless
 * NES image (PRG then CHR), then the emulator's palette block (4 header bytes, 64 x RGB0).
 */
#ifndef DISC_GAME_H
#define DISC_GAME_H
#include <stdint.h>
#include <stddef.h>

typedef struct {
    uint8_t *file; size_t file_size;     /* whole overlay, owned */
    const uint8_t *prg; size_t prg_size;
    const uint8_t *chr; size_t chr_size; /* 0 = CHR RAM */
    int mapper, mirroring;
    int mirror_flag;                     /* the overlay's gp+0x1C7 byte: 0, 1, or -1 if not found */
    uint8_t palette[64 * 3];
    char note[160];                      /* how the layout was decided, or why loading failed */
} disc_game_t;

/* returns 0 on success; on failure g->note says why */
int disc_game_load(disc_game_t *g, const char *path);
int disc_game_load_mem(disc_game_t *g, const uint8_t *data, size_t size);   /* from memory (data is copied) */
void disc_game_free(disc_game_t *g);

#endif
