/*
 * recomp_rt.h - recompiling games on the player's PC (all editions that ship libtcc.dll).
 *
 * For each game (identified by the SHA-256 of its PRG ROM, so the disc's duplicate entries share one):
 *   <dir>\<id>-<arch>.o    the game's 6502 code translated to C (recomp.c) and compiled by TinyCC
 *   <dir>\<id>.map         code the game was seen running (one byte per PRG byte), learned while playing
 * rrt_build() makes the object (at import, or when missing); rrt_game_start() links it into memory and
 * turns it on (nes_set_native) with the decode cache behind it for anything not translated, and starts
 * learning; rrt_game_stop() saves what was learned and rebuilds the object when the game used code the
 * object did not have. TinyCC (LGPL 2.1, unmodified libtcc.dll next to the program) is loaded on first use;
 * without it every game runs on the decode cache alone.
 */
#ifndef RECOMP_RT_H
#define RECOMP_RT_H
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

int rrt_available(void);              /* 1 if libtcc.dll could be loaded */
/* where libtcc.dll, include\ and lib\ are, if not next to the program (portable builds: pack_prepare_tcc).
 * Call before the first rrt_ call. */
void rrt_set_tcc_dir(const wchar_t *dir);
const char *rrt_last_error(void);     /* last TinyCC or file error ("" if none) */

/* translate + compile one game's object into dir (made if missing). Returns instructions translated
 * (> 0), or -1 on error. */
int rrt_build(const wchar_t *dir, const uint8_t *prg, size_t prg_size, int banked);
/* after rrt_build: the object's file name (without folder) and size, and the generated C's size */
void rrt_last_build(char *name, size_t name_size, size_t *obj_bytes, size_t *c_bytes);

/* after nes_load: build if needed, link, turn native code on. Returns 1 if recompiled code is active
 * (note says what happened). */
int rrt_game_start(const wchar_t *dir, const uint8_t *prg, size_t prg_size, int banked, char *note, size_t note_size);
/* the game is closing: keep what was learned (and rebuild if needed); native code off */
void rrt_game_stop(void);
/* instructions in the running game's recompiled code (0 if none) */
int rrt_game_instructions(void);

#endif
