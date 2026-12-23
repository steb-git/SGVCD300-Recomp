/* pack.h - the data pack built into the portable (single-file) programs.
 *
 * A resource named SGVPACK (RCDATA) in the program or DLL holds files compressed one by one with the
 * Windows Compression API (LZMS, Cabinet.dll: part of Windows 8 and later), found by name:
 *   "SDL2.dll", "pages/page01.bmp" .. "pages/page30.bmp", "NEWROM/G001.BIN" .. "NEWROM/G300.BIN"
 * Identical files are stored once (G151-G300 are copies of G001-G150).
 * Builds without the resource behave as before: pack_read() fails and the files are read from disk.
 * The pack is made by portable\packtool.exe.
 */
#ifndef PACK_H
#define PACK_H
#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

#define PACK_MAGIC "SGVPACK1"
#define PACK_NAME_LEN 32
typedef struct {
    char name[PACK_NAME_LEN];
    uint32_t offset;      /* of the compressed bytes, from the start of the pack */
    uint32_t csize;       /* compressed size */
    uint32_t size;        /* original size */
} pack_entry_t;
/* layout: magic (8 bytes), uint32 count, count x pack_entry_t, compressed data */

int pack_present(void);                                         /* 1 if this module has a pack */
int pack_read(const char *name, uint8_t **data, size_t *size);  /* 0 = ok; free *data with free() */
/* SDL2.dll from the pack: written once to %LOCALAPPDATA%\SGVCD300\runtime-<size>\ and loaded, so that the
 * program (linked with /DELAYLOAD:SDL2.dll) finds it. Call first thing in main. 0 = loaded or not needed. */
int pack_prepare_sdl(void);
/* TinyCC from the pack ("tcc/libtcc.dll", "tcc/include/tccdefs.h", "tcc/lib/libtcc1.a"): written once to
 * %LOCALAPPDATA%\SGVCD300\tcc-<size>\; dir gets that folder. 0 = ready, -1 = not in the pack or not written. */
int pack_prepare_tcc(wchar_t *dir, size_t dir_len);

/* a pack in a file (the bring-your-own-disc edition keeps the imported disc in one): read into memory and
 * used from then on instead of any built-in pack. 0 = ok. pack_close_file() lets go of it. */
int pack_use_file(const wchar_t *path);
void pack_close_file(void);

/* writing a pack (files are compressed as they are added; identical files are stored once) */
typedef struct pack_writer pack_writer_t;
pack_writer_t *pack_writer_new(void);
int pack_writer_add(pack_writer_t *w, const char *name, const uint8_t *data, size_t size);   /* 0 = ok */
int pack_writer_save(pack_writer_t *w, const wchar_t *path);   /* written to path.tmp, then renamed; 0 = ok */
void pack_writer_free(pack_writer_t *w);
int pack_sha256(const uint8_t *data, size_t size, uint8_t out[32]);   /* 0 = ok (needs bcrypt.lib) */

#endif
