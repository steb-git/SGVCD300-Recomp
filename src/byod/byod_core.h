/* byod_core.h - the parts of the Recompiled (bring-your-own-disc) editions shared by both front ends:
 * engine.dll (Modern, WinUI) and the Classic program (SDL, menu_viewer.c with BYOD defined).
 *
 *   byod_library_path   where the imported disc is kept (%LOCALAPPDATA%\SGVCD300\BYOD\disc.pak), so both
 *                       editions use the same import; the recompiled games are in its native\ folder
 *   byod_import         copy + check the player's dump (disc_import.c), recompile every game for this PC
 *                       (recomp_rt.c, TinyCC), keep the log as import.log next to the library
 *   byod_draw_page      the app's own menu page, for a disc imported from an .iso (no menu pictures)
 */
#ifndef BYOD_CORE_H
#define BYOD_CORE_H
#include <stdint.h>
#include <wchar.h>
#include "disc_import.h"

#define BYOD_MW 704
#define BYOD_MH 576

void byod_library_path(wchar_t *out, size_t n);                        /* the default library file */
void byod_sibling(const wchar_t *library, const wchar_t *name, wchar_t *out, size_t n);   /* a file or folder next to it */
void byod_native_dir(const wchar_t *library, wchar_t *out, size_t n);  /* <library folder>\native */

/* blocking (run it on a worker thread). done counts up to BYOD_IMPORT_STEPS. 0 = library written. */
#define BYOD_IMPORT_STEPS (IMPORT_GAMES + IMPORT_PAGES + IMPORT_GAMES)
int byod_import(const wchar_t *source, const wchar_t *library, import_report_t *rep, volatile long *done,
                int *recompiled, int *recomp_failed);

/* draws page (1..30) into px (BYOD_MW x BYOD_MH, 0xAARRGGBB); row_right[r]: where row r's underline ends */
int byod_draw_page(int page, uint32_t *px, int row_right[10]);

#endif
