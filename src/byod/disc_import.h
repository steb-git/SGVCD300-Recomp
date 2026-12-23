/* disc_import.h - reading the player's own dump of the Super Game VCD 300 disc (bring-your-own-disc edition).
 *
 * Input: the .cue or the .bin of a raw dump (2,352-byte sectors, the usual BIN/CUE), or an .iso.
 * A file named .iso that really holds raw 2,352-byte sectors is read like a .bin (complete). A standard
 * .iso keeps only 2,048 bytes of each sector: the games (NEWROM, data sectors) are all there, but the menu
 * pictures are in the other kind of sector (Mode 2 Form 2, 2,324 bytes) and cannot be in an .iso. Such an
 * import has iso_image = 1 and no pages; the engine then draws its own menu pages from the game names.
 *
 * Output: a library pack (pack.h format) with
 *   NEWROM/G001.BIN .. G300.BIN   the game overlays, as on the disc
 *   pages/page01.bmp .. page30.bmp the 30 menu pages, decoded from SEGMENT/ITEM0001..0030.DAT
 *   disc/info.txt                  what was imported and how it compared with the reference disc
 * Every file is checked against the SHA-256 list of a known-good disc (ref_disc.h).
 */
#ifndef DISC_IMPORT_H
#define DISC_IMPORT_H
#include <stdint.h>
#include <wchar.h>

#define IMPORT_GAMES 300
#define IMPORT_PAGES 30

typedef struct {
    int games_found;      /* NEWROM/G###.BIN present on the disc */
    int games_match;      /* ... and equal to the reference disc */
    int games_playable;   /* ... and the NES game inside could be found */
    int pages_found;      /* SEGMENT/ITEM00##.DAT present */
    int pages_match;      /* ... with the same picture data as the reference disc */
    int pages_decoded;    /* ... and decoded into a picture */
    int have_reference;   /* 0 if this build has no reference list (then nothing "matches") */
    int iso_image;        /* 1: a standard 2,048-byte .iso, so not a complete rip (no menu pictures) */
    char error[256];      /* why the import stopped (empty when it did not) */
    char differ[512];     /* the files that differ from the reference or are missing, e.g. "G013, page 4" */
} import_report_t;

/* Imports source (.cue or .bin) into the library pack file. progress_done counts up to progress_total
 * (330 steps) and may be read from another thread. Returns 0 when a library was written. */
int disc_import(const wchar_t *source, const wchar_t *library, import_report_t *rep,
                volatile long *progress_done, int *progress_total);

/* After an import: one line per file, "G001 <sha256>" / "P01 <sha256>" (used to make ref_disc.h). */
const char *disc_import_hash_list(void);

/* The import log, readable while the import runs (from any thread).
 * Each line: "[  12.34 s] text"; detail lines (the detailed view only) are indented by two more spaces:
 * "[  12.34 s]   text". The engine adds the recompiling steps and saves it as import.log by the library. */
void import_log_reset(void);
void import_log(int detail, const char *fmt, ...);
char *import_log_text(void);   /* a copy (free() it) */

#endif
