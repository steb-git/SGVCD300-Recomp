/* byod_win.h - the Classic Recompiled edition's "Your disc" window (Win32): add the player's own dump,
 * watch the import and recompiling with its log (Simple / Detailed, black console look), see the disc's
 * details, import another dump or remove it. Same steps and messages as the Modern (WinUI) edition. */
#ifndef BYOD_WIN_H
#define BYOD_WIN_H
#include <wchar.h>

enum { BYODWIN_NONE = 0,     /* no disc on this PC (closed without importing, or removed): the program ends */
       BYODWIN_KEEP,         /* the disc that was open is unchanged */
       BYODWIN_CHANGED };    /* a disc was imported: open it again */

/* has_disc: a disc is already imported (Game > Disc...), else the first-start screen. Modal over parent.
 * The caller closes its pack before and opens the library again afterwards. */
int byodwin_run(void *parent_hwnd, const wchar_t *library, int has_disc);

/* tests: the same window, never shown, imports source by itself; writes the log (both views) and the
 * result to out_txt. Returns 0 if the import worked. */
int byodwin_test(const wchar_t *library, const wchar_t *source, const char *out_txt);

#endif
