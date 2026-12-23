/* winmenu.h - the Windows menu bar (Game / View / Controls) on the SDL window */
#ifndef WINMENU_H
#define WINMENU_H
#include <SDL.h>

enum {
    CMD_NONE = 0,
    CMD_HOME = 100,        /* back to the game menu (same as Select + B) */
    CMD_RESET,             /* reset the game (same as Start + Select) */
    CMD_EXIT,
    CMD_PADS,              /* check for controllers */
    CMD_RUMBLE,            /* rumble on/off */
    CMD_SHOW_CONTROLS,
    CMD_FULLSCREEN,        /* windowed fullscreen on/off (F11, Alt+Enter; Esc leaves it) */
    CMD_ABOUT,             /* Help > About SGVCD300 */
    CMD_DISC,              /* Game > Disc... (Recompiled edition: the player's imported disc) */
    CMD_FILTER0 = 200      /* CMD_FILTER0 + filter mode (filters.h) */
};

int winmenu_attach(SDL_Window *win);                    /* adds the menu bar; 0 if done */
int winmenu_command(const SDL_Event *e);                /* menu command in this event, or CMD_NONE */
void winmenu_sync(int in_game, int filter, int rumble, int fullscreen); /* checkmarks and greyed items */
void winmenu_show(int show);                            /* hide the menu bar (fullscreen) or show it again */

/* Help > About: a Windows task dialog with the project link (falls back to a plain message box).
 * edition: "Classic", "Modern", ... */
void winmenu_about(const char *edition);
const char *winmenu_about_text(const char *edition);   /* the same as plain text (headless runs) */

void winmenu_attach_console(void);   /* test runs started from a prompt print there */
void *winmenu_hwnd(void);            /* the program window (HWND), for dialogs over it; NULL headless */

#endif
