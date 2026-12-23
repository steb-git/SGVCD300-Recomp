/*
 * menu_viewer.c - the GAME MENU still from the disc (SEGMENT/ITEM0001-0030, E2 stream), with game
 * selection. Choosing a game loads its overlay NEWROM\G###.BIN from the disc folder, takes the NES
 * image out of it, and runs it with the NES core (nes.c), using the disc's own palette.
 *
 * Keyboard (menu):  Arrow keys = D-pad, Z = A, X = B, Enter = Start, Right Shift = Select,
 *                   Left/Right = previous/next page, mouse move = highlight, left click = choose
 * Keyboard (game):  Arrows = D-pad, Z = A, X = B, Enter = Start.
 *                   Right Shift = Select (passed to the game, as on a NES pad),
 *                   Enter + Right Shift = reset the game, Right Shift + X = close the game, back to the menu
 * Pad (game):       D-pad / left stick, A, B, Start. Back = Select. Start + Back = reset, Back + B = close.
 * Esc quits.
 *
 * Build: build.cmd in this folder (x86, SDL2 2.32.10).
 * Run:   menu_viewer.exe   (needs pages\ and SDL2.dll in this folder; the overlays are read from
 *        ..\..\NEWROM\ or NEWROM\)
 *
 * --headless: no window (SDL dummy video driver).  --test: headless, plus a scripted key sequence;
 * the window title after each step is appended to menu_test_log.txt, and the frame is saved to
 * menu_test_frame.bmp.
 * --shot N FRAMES OUT.bmp: headless, run game N for FRAMES frames (Start pressed at frames 90-95
 * and 150-155), save the NES picture to OUT.bmp, and print what happened.
 * --mirror h|v: override the mirroring for testing.
 * --filter N: picture filter (filters.h) for this run; with --shot the saved picture is filtered.
 *
 * Window menu bar (winmenu.c): Game (Home, Reset game, Exit), View (Fullscreen, Shader), Controls (Check for
 * controllers, Rumble, Show controls). The window can be resized; the picture keeps its shape.
 * Shader, rumble and fullscreen choices are kept in settings.ini.
 */
#define SDL_MAIN_HANDLED   /* keep our main(); SDL would otherwise rename it to SDL_main */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nes.h"
#include "disc_game.h"
#include "native_hook.h"
#include "recomp_rt.h"
#include "pacing.h"
#ifdef BYOD
/* Classic Recompiled edition: no games or pictures inside; the player's own imported disc (byod\) */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "byod_core.h"
#include "byod_win.h"
static wchar_t g_library[600];                 /* --library, or %LOCALAPPDATA%\SGVCD300\BYOD\disc.pak */
static int g_drawn_pages;                       /* the open disc has no menu pictures (.iso): pages drawn */
static int g_row_right_drawn[30][10];
static uint32_t g_drawn_px[BYOD_MW * BYOD_MH];
#endif
#include "filters.h"
#include "winmenu.h"
#include "game_names.h"
#include "pack.h"
#ifdef MODERN_UI
#include "modern_ui.h"   /* ..\..\modern\: Windows 11 look (rounded corners, dark/light title and menu bar) */
#endif

#define W 704
#define H 576
#include "rows.h"        /* ROW_TOPS[page-1]: y of the first title row on each page */
#include "rows_right.h"  /* ROW_RIGHT[page-1][row]: right edge of each row's text, for the underline */
#define ROW_PITCH 31  /* distance between rows (same on every page) */
#define ROW_H 28      /* row height for mouse hit-testing */
#define ROW_X0 90
#define ROW_X1 330
#define NROWS 10
#define NGAMES 300
#define NPAGES 30     /* pages/page01.bmp .. page30.bmp; page 31 (disc notice) is not used */

/* arrow: a right-pointing triangle, ARROW_H tall and ARROW_W wide, yellow, with a black outline */
#define ARROW_X 72          /* left edge of the arrow at rest (left of the numbers) */
#define ARROW_DY 4          /* vertical offset from the row's top */
#define ARROW_H 16
#define ARROW_W 12
#define ARROW_BOUNCE_PX 6   /* how far it moves right on the second step */
#define ARROW_STEP_MS 350   /* time per step */
#define UNDERLINE_DY 21     /* underline position below the row's top (text sits in the top 18 px) */
#define STICK_DEADZONE 16000   /* same threshold the pad probe used */

/* game state */
static int g_in_game = 0;      /* 1 while a game screen is up */
static int g_game_no = 0;      /* 1..300 */
static int g_resets = 0;       /* resets since this game started */
static int g_select_held = 0;  /* Right Shift (or pad Back) is held */
static int g_start_held = 0;   /* Enter (or pad Start) is held */
static int g_suppress = 0;     /* after Start + Select or Select + B: keep Start, Select and B from the game until released */
static int g_b_held = 0;       /* B (X key or pad B) is held */

static SDL_GameController *g_pad = NULL;
static int g_headless = 0;             /* --headless / --test / --shot / --autoplay: no window, no real pad */
static void stop_rumble(void);

/* the running NES game */
static disc_game_t g_game;
static int g_game_ok = 0;              /* 1 if the overlay loaded and the core accepted it */
static int g_mirror_override = -1;     /* --mirror */
static int g_start_game = 0;           /* --start N: open straight into game N */
static int g_autoplay_sec = 0;         /* --autoplay S: headless real-time run with scripted buttons */
static uint8_t g_test_buttons = 0;     /* buttons pressed by the --autoplay script (fed in directly, not via Windows) */
static int g_game_frames = 0;          /* NES frames run since the game started */
static SDL_AudioDeviceID g_audio_dev = 0;
static pace_t g_pace;                  /* frame timing and sound queue (pacing.h) */

/* picture filter ("shader") and saved settings */
static int g_filter = FILTER_SHARP;
static int g_rumble_setting = 1;       /* the saved menu choice (--no-rumble overrides it for one run) */
static int g_fullscreen = 0;           /* windowed fullscreen (borderless, desktop size, no menu bar) */
static int g_fullscreen_setting = 0;   /* from settings.ini: start in fullscreen */
static int g_win_w = W, g_win_h = H;   /* window size to go back to when leaving fullscreen */
static uint32_t g_filtered[FILTER_MAX_PIXELS];

static void settings_path(char *out, size_t n) {
    char *base = SDL_GetBasePath();
    snprintf(out, n, "%ssettings.ini", base ? base : "");
    SDL_free(base);
}
static void settings_load(void) {
    char path[512]; settings_path(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[128]; int v;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "shader=%d", &v) == 1 && v >= 0 && v < FILTER_COUNT) g_filter = v;
        if (sscanf(line, "rumble=%d", &v) == 1) g_rumble_setting = v != 0;
        if (sscanf(line, "fullscreen=%d", &v) == 1) g_fullscreen_setting = v != 0;
    }
    fclose(f);
}
static void settings_save(void) {
    if (g_headless) return;   /* test runs do not change the user's settings */
    char path[512]; settings_path(path, sizeof path);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "shader=%d\nrumble=%d\nfullscreen=%d\n", g_filter, g_rumble_setting, g_fullscreen);
    fclose(f);
}

static int start_overlay(void) {
    if (g_mirror_override >= 0) g_game.mirroring = g_mirror_override;
    if (nes_load(g_game.prg, g_game.prg_size, g_game.chr, g_game.chr_size, g_game.mapper, g_game.mirroring) != 0) {
        snprintf(g_game.note, sizeof g_game.note, "mapper %d not supported yet", g_game.mapper);
        return -1;
    }
    nes_set_palette(g_game.palette);
    return 0;
}

/* recompiled code for the game just loaded (recomp_rt.c): objects and learned maps in
 * %LOCALAPPDATA%\SGVCD300\native (NES_NATIVE_DIR for tests); off with --interp, --no-recomp or coverage runs */
static int g_no_recomp, g_recomp_on;
static char g_recomp_note[200];
static void start_native(int game_no) {
    native_hook_select(game_no);
    g_recomp_on = 0; g_recomp_note[0] = 0;
    if (g_no_recomp || getenv("NES_COVER") || getenv("NES_TRAP") || getenv("NES_RING")) return;
    wchar_t dir[600]; const wchar_t *over = _wgetenv(L"NES_NATIVE_DIR"), *la = _wgetenv(L"LOCALAPPDATA");
    if (over) _snwprintf(dir, 600, L"%s", over);
#ifdef BYOD
    else if (g_library[0]) byod_native_dir(g_library, dir, 600);   /* next to the imported disc (made at import) */
#endif
    else if (la) _snwprintf(dir, 600, L"%s\\SGVCD300\\native", la);
    else return;
    g_recomp_on = rrt_game_start(dir, g_game.prg, g_game.prg_size, g_game.mapper == 2, g_recomp_note, sizeof g_recomp_note);
}
static void stop_native(void) { rrt_game_stop(); g_recomp_on = 0; }

static int load_overlay(int game_no) {
    const char *dirs[] = { "..\\..\\NEWROM\\", "NEWROM\\", "..\\NEWROM\\" };
    char path[260];
    {   /* portable build: the overlay is in the built-in pack */
        uint8_t *d; size_t n;
        snprintf(path, sizeof path, "NEWROM/G%03d.BIN", game_no);
        if (pack_read(path, &d, &n) == 0) {
            int r = disc_game_load_mem(&g_game, d, n);
            free(d);
            if (r != 0 || start_overlay() != 0) return -1;
            start_native(game_no);
            return 0;
        }
    }
#ifdef BYOD
    (void)dirs;   /* only the player's own imported disc, never files lying around */
    snprintf(g_game.note, sizeof g_game.note, "G%03d.BIN is not in the imported disc", game_no);
    return -1;
#endif
    for (int i = 0; i < 3; i++) {
        snprintf(path, sizeof path, "%sG%03d.BIN", dirs[i], game_no);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        fclose(f);
        if (disc_game_load(&g_game, path) != 0) return -1;
        if (g_mirror_override >= 0) g_game.mirroring = g_mirror_override;
        if (nes_load(g_game.prg, g_game.prg_size, g_game.chr, g_game.chr_size,
                     g_game.mapper, g_game.mirroring) != 0) {
            snprintf(g_game.note, sizeof g_game.note, "mapper %d not supported yet", g_game.mapper);
            return -1;
        }
        nes_set_palette(g_game.palette);
        start_native(game_no);
        return 0;
    }
    snprintf(g_game.note, sizeof g_game.note, "G%03d.BIN not found (looked in ..\\..\\NEWROM, NEWROM)", game_no);
    return -1;
}

static void fill_arrow(SDL_Renderer *ren, int x, int y, Uint8 r, Uint8 g, Uint8 b) {
    SDL_SetRenderDrawColor(ren, r, g, b, 255);
    for (int i = 0; i < ARROW_H; i++) {
        /* half-width at this row: widest in the middle, a point at the top and bottom */
        int half = ARROW_H / 2 - (i < ARROW_H / 2 ? ARROW_H / 2 - i : i - ARROW_H / 2 + 1);
        int w = (half * ARROW_W) / (ARROW_H / 2);
        SDL_RenderDrawLine(ren, x, y + i, x + w, y + i);
    }
}

/* black outline (the yellow arrow drawn 1 px in each direction in black), then the yellow arrow */
static void draw_arrow(SDL_Renderer *ren, int x, int y) {
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
    fill_arrow(ren, x - 1, y, 0, 0, 0);
    fill_arrow(ren, x + 1, y, 0, 0, 0);
    fill_arrow(ren, x, y - 1, 0, 0, 0);
    fill_arrow(ren, x, y + 1, 0, 0, 0);
    fill_arrow(ren, x, y, 255, 255, 0);
}

static int row_top(int page, int row) {
    return ROW_TOPS[page - 1] + ROW_PITCH * row;
}

/* underline for the selected row: black 3 px line with a 1 px yellow centre, so it shows on light and dark */
static void draw_underline(SDL_Renderer *ren, int page, int row) {
    int y = row_top(page, row) + UNDERLINE_DY;
#ifdef BYOD
    int x0 = ROW_X0 + 6, x1 = (g_drawn_pages ? g_row_right_drawn[page - 1][row] : ROW_RIGHT[page - 1][row]) + 2;
#else
    int x0 = ROW_X0 + 6, x1 = ROW_RIGHT[page - 1][row] + 2;
#endif
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    for (int k = -1; k <= 1; k++) SDL_RenderDrawLine(ren, x0, y + k, x1, y + k);
    SDL_SetRenderDrawColor(ren, 255, 255, 0, 255);
    SDL_RenderDrawLine(ren, x0, y, x1, y);
}

static int row_at(int page, int x, int y) {
    if (x < ROW_X0 || x > ROW_X1) return -1;
    for (int i = 0; i < NROWS; i++) {
        int top = row_top(page, i);
        if (y >= top && y < top + ROW_H) return i;
    }
    return -1;
}

static void open_pad(int index) {
    if (g_autoplay_sec || g_headless) return;   /* tests must not take over (or rumble) the user's controller */
    if (g_pad || !SDL_IsGameController(index)) return;
    g_pad = SDL_GameControllerOpen(index);
}

static void set_status(SDL_Window *win, const char *what) {
    char title[256];
    snprintf(title, sizeof title, "GAME MENU - %s", what);
    SDL_SetWindowTitle(win, title);
}

static void show_game_status(SDL_Window *win) {
    char msg[320];
    if (g_game_ok)
        snprintf(msg, sizeof msg, "%d. %s (G%03d.BIN, %s%s), resets %d. Enter + Right Shift = reset, Right Shift + X = menu",
                 g_game_no, GAME_NAMES[g_game_no - 1], g_game_no, g_game.note, g_recomp_on ? ", recompiled" : native_hook_active() ? ", decode cache" : "", g_resets);
    else
        snprintf(msg, sizeof msg, "%d. %s (G%03d.BIN) cannot run: %s. Right Shift + X = menu",
                 g_game_no, GAME_NAMES[g_game_no - 1], g_game_no, g_game.note);
    set_status(win, msg);
}

/* Game numbers run 1..300 across the 30 pages (10 per page), as on the disc.
 * Game N = NEWROM_G{N:03}.BIN; the NES image inside it is run by the NES core. */
static void start_game(SDL_Window *win, int page, int sel) {
    g_game_no = (page - 1) * NROWS + sel + 1;
    g_in_game = 1;
    g_resets = 0;
    g_suppress = 1;   /* the Start / A that chose the game is not passed on as the first press */
    stop_native();   /* keeps what the last game learned, before its ROM is freed */
    disc_game_free(&g_game);
    g_game_ok = load_overlay(g_game_no) == 0;
    g_game_frames = 0;
    pace_reset(&g_pace);
    nes_set_audio_ratio(1.0);
    if (g_audio_dev) {   /* start with the sound queue at its target, so the first frames do not run dry */
        static const int16_t quiet[PACE_AUDIO_TARGET];
        SDL_ClearQueuedAudio(g_audio_dev);
        SDL_QueueAudio(g_audio_dev, quiet, sizeof quiet);
        SDL_PauseAudioDevice(g_audio_dev, 0);
    }
    show_game_status(win);
}

static void reset_game(SDL_Window *win) {
    g_resets++;
    if (g_game_ok) nes_reset();
    stop_rumble();
    show_game_status(win);
}

static void close_game(SDL_Window *win, int page, int sel) {
    g_in_game = 0;
    g_game_ok = 0;
    stop_native();
    disc_game_free(&g_game);
    stop_rumble();
    if (g_audio_dev) { SDL_PauseAudioDevice(g_audio_dev, 1); SDL_ClearQueuedAudio(g_audio_dev); }
    char msg[160];
    snprintf(msg, sizeof msg, "back to menu, page %d of %d, row %d (game %d)",
             page, NPAGES, sel + 1, (page - 1) * NROWS + sel + 1);
    set_status(win, msg);
}

/* Select (Right Shift or pad Back) is a normal NES button in a game (menus, 1 or 2 players, weapon
 * switch...). Two combinations are taken by this program, in either order:
 *   Start + Select = reset the game, Select + B = close the game and go back to the menu. */
static void select_down(SDL_Window *win, int page, int sel) {
    g_select_held = 1;
    if (!g_in_game) return;
    if (g_b_held) { g_suppress = 1; close_game(win, page, sel); }
    else if (g_start_held) { g_suppress = 1; reset_game(win); }
}

static void select_up(void) { g_select_held = 0; }

/* Start (Enter or pad Start): starts the chosen game in the menu; with Select held in a game, reset */
static void start_down(SDL_Window *win, int page, int sel) {
    g_start_held = 1;
    if (!g_in_game) start_game(win, page, sel);
    else if (g_select_held) { g_suppress = 1; reset_game(win); }
}

static void start_up(void) { g_start_held = 0; }

/* B (X key or pad B) pressed. If Select is already held, this is Select + B: close the game. */
static void b_down(SDL_Window *win, int page, int sel) {
    g_b_held = 1;
    if (g_in_game && g_select_held) { g_suppress = 1; close_game(win, page, sel); }
    else if (!g_in_game) set_status(win, "B: no action in the menu");
}

static void b_up(void) { g_b_held = 0; }

static SDL_Texture *load_page(SDL_Renderer *ren, int page) {
    char path[64];
    SDL_Surface *surf = NULL;
    uint8_t *d; size_t n;
    snprintf(path, sizeof path, "pages/page%02d.bmp", page);
    if (pack_read(path, &d, &n) == 0) {   /* portable build */
        surf = SDL_LoadBMP_RW(SDL_RWFromConstMem(d, (int)n), 1);
        free(d);
    } else {
#ifdef BYOD
        /* only the player's own disc; a disc from an .iso has no pictures, so the page is drawn */
        uint8_t *di; size_t dn;
        g_drawn_pages = 0;
        if (pack_read("disc/info.txt", &di, &dn) == 0) {
            free(di);
            if (byod_draw_page(page, g_drawn_px, g_row_right_drawn[page - 1]) == 0) {
                g_drawn_pages = 1;
                surf = SDL_CreateRGBSurfaceWithFormatFrom(g_drawn_px, BYOD_MW, BYOD_MH, 32, BYOD_MW * 4, SDL_PIXELFORMAT_ARGB8888);
            }
        }
#else
        snprintf(path, sizeof path, "pages\\page%02d.bmp", page);
        surf = SDL_LoadBMP(path);
#endif
    }
    if (!surf) { fprintf(stderr, "cannot load %s: %s\n", path, SDL_GetError()); return NULL; }
    SDL_Texture *t = SDL_CreateTextureFromSurface(ren, surf);
    SDL_FreeSurface(surf);
    return t;
}

static void go_page(SDL_Renderer *ren, SDL_Window *win, SDL_Texture **tex, int *page, int newpage) {
    if (newpage < 1) newpage = NPAGES;
    if (newpage > NPAGES) newpage = 1;
    SDL_Texture *t = load_page(ren, newpage);
    if (!t) return;
    SDL_DestroyTexture(*tex);
    *tex = t;
    *page = newpage;
    char msg[80];
    snprintf(msg, sizeof msg, "page %d of %d", newpage, NPAGES);
    set_status(win, msg);
}

/* NES pad state from the keyboard and the game controller. Select (Right Shift / Back) is passed to the
 * game; Start + Select and Select + B are taken for reset / close (see select_down). */
static uint8_t g_dbg_kb, g_dbg_pad; static int g_dbg_lx, g_dbg_ly;
static uint8_t game_buttons(void) {
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    uint8_t b = 0, kb;
    if (k[SDL_SCANCODE_Z]) b |= NES_A;
    if (k[SDL_SCANCODE_X]) b |= NES_B;
    if (k[SDL_SCANCODE_RETURN]) b |= NES_START;
    if (k[SDL_SCANCODE_RSHIFT]) b |= NES_SELECT;
    if (k[SDL_SCANCODE_UP]) b |= NES_UP;
    if (k[SDL_SCANCODE_DOWN]) b |= NES_DOWN;
    if (k[SDL_SCANCODE_LEFT]) b |= NES_LEFT;
    if (k[SDL_SCANCODE_RIGHT]) b |= NES_RIGHT;
    kb = b; g_dbg_kb |= kb;
    if (g_pad) {
        if (SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_A)) b |= NES_A;
        if (SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_B)) b |= NES_B;
        if (SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_START)) b |= NES_START;
        if (SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_BACK)) b |= NES_SELECT;
        if (SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_DPAD_UP)) b |= NES_UP;
        if (SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) b |= NES_DOWN;
        if (SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) b |= NES_LEFT;
        if (SDL_GameControllerGetButton(g_pad, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) b |= NES_RIGHT;
        int lx = SDL_GameControllerGetAxis(g_pad, SDL_CONTROLLER_AXIS_LEFTX);
        int ly = SDL_GameControllerGetAxis(g_pad, SDL_CONTROLLER_AXIS_LEFTY);
        if (lx < -STICK_DEADZONE) b |= NES_LEFT;
        if (lx > STICK_DEADZONE) b |= NES_RIGHT;
        if (ly < -STICK_DEADZONE) b |= NES_UP;
        if (ly > STICK_DEADZONE) b |= NES_DOWN;
        g_dbg_pad |= (uint8_t)(b & ~kb);
        if (abs(lx) > abs(g_dbg_lx)) g_dbg_lx = lx;
        if (abs(ly) > abs(g_dbg_ly)) g_dbg_ly = ly;
    }
    if (g_suppress) {   /* a combination was just used: hold its buttons back until all are released */
        if (!(b & (NES_START | NES_SELECT | NES_B | NES_A))) g_suppress = 0;
        else b &= (uint8_t)~(NES_START | NES_SELECT | NES_B | NES_A);
    }
    b |= g_test_buttons;
    if ((b & NES_LEFT) && (b & NES_RIGHT)) b &= ~(NES_LEFT | NES_RIGHT);   /* impossible on a real pad */
    if ((b & NES_UP) && (b & NES_DOWN)) b &= ~(NES_UP | NES_DOWN);
    return b;
}

/* Rumble: NES games have no rumble, so it is derived from the sound chip. Explosions and hits use
 * the noise channel at a low pitch; nes_rumble_level() reports its loudness (0..15) each frame.
 * Levels below RUMBLE_MIN (quiet drums in music) are ignored. */
#define RUMBLE_MIN 6
static int g_rumble_on = 1;            /* --no-rumble or the Controls menu turns it off */
static int g_rumble_frames = 0;        /* frames with rumble since the game started (for the log) */

static void apply_rumble(int level) {
    if (level < RUMBLE_MIN) return;    /* the previous request runs out by itself (duration below) */
    g_rumble_frames++;
    if (!g_rumble_on || !g_pad) return;
    Uint16 low = (Uint16)(0xFFFF * level / 15);          /* heavy motor: the boom */
    Uint16 high = (Uint16)(0x7FFF * level / 15);         /* light motor: the crackle */
    SDL_GameControllerRumble(g_pad, low, high, 50);      /* 50 ms, renewed every frame while it lasts */
}

static void stop_rumble(void) { if (g_pad) SDL_GameControllerRumble(g_pad, 0, 0, 0); }

/* one NES frame: input, emulation, sound, rumble */
static void run_one_frame(void) {
    g_game_frames++;
    if (g_autoplay_sec) {   /* script: Start twice, then fire and steer */
        int fr = g_game_frames; uint8_t t = 0;
        if ((fr >= 120 && fr < 127) || (fr >= 240 && fr < 247)) t = NES_START;
        if (fr >= 400 && (fr / 10) % 2) t |= NES_A;
        if (fr >= 400) t |= ((fr / 60) % 2) ? NES_LEFT : NES_RIGHT;
        g_test_buttons = t;
    }
    uint8_t btn = game_buttons();
    nes_set_buttons(btn);
    nes_run_frame();
    int16_t buf[4096];
    int n = nes_audio_read(buf, 4096);
    /* a queue far above the target (the sound card stalled): drop this frame's sound instead of lagging */
    if (g_audio_dev && n > 0 && SDL_GetQueuedAudioSize(g_audio_dev) < 4u * PACE_AUDIO_TARGET * sizeof(int16_t))
        SDL_QueueAudio(g_audio_dev, buf, n * sizeof(int16_t));
    int rumble = nes_rumble_level();
    apply_rumble(rumble);
    {   /* NES_DEBUG=file: once a second, log frames, buttons, audio and rumble state */
        static int frames = 0; static uint8_t seen = 0; static int peak = 0, rpeak = 0;
        frames++; seen |= btn; if (rumble > rpeak) rpeak = rumble;
        for (int i = 0; i < n; i++) { int v = buf[i] < 0 ? -buf[i] : buf[i]; if (v > peak) peak = v; }
        const char *dbg = getenv("NES_DEBUG");
        if (dbg && frames % 60 == 0) {
            FILE *f = fopen(dbg, "a");
            if (f) {
                fprintf(f, "kb %02X pad %02X maxstick %d,%d | frames %d buttons %02X samples/frame %d peak %d queued %u bytes, "
                           "audio status %d, pad %s, rumble peak %d (frames with rumble %d)\n",
                        g_dbg_kb, g_dbg_pad, g_dbg_lx, g_dbg_ly, frames, seen, n, peak,
                        g_audio_dev ? SDL_GetQueuedAudioSize(g_audio_dev) : 0,
                        g_audio_dev ? (int)SDL_GetAudioDeviceStatus(g_audio_dev) : -1, g_pad ? "open" : "none",
                        rpeak, g_rumble_frames);
                fclose(f);
            }
            seen = 0; peak = 0; rpeak = 0; g_dbg_kb = g_dbg_pad = 0; g_dbg_lx = g_dbg_ly = 0;
        }
    }
}

/* Pacing (pacing.h): one frame per refresh on a ~60 Hz screen, otherwise by the clock; the sound queue is
 * held near 40 ms by trimming the sample rate up to 0.5%, so the card neither runs dry nor lags behind. */
/* NES_PACELOG=file (headless tests): the main loop waits for a simulated 60 Hz screen, and each screen
 * refresh logs: milliseconds, NES frames run, samples queued for the sound card */
static FILE *g_pacelog;
static void game_tick(void) {
    /* frames follow the screen and the clock; the sound queue is held near 40 ms (pacing.h) */
    int ran = pace_frames(&g_pace, SDL_GetPerformanceCounter(), SDL_GetPerformanceFrequency());
    for (int i = 0; i < ran; i++) run_one_frame();
    if (g_audio_dev) {
        unsigned q = SDL_GetQueuedAudioSize(g_audio_dev) / 2u;
        if (q < PACE_AUDIO_TARGET / 4 && ran < 4) { run_one_frame(); ran++; q = SDL_GetQueuedAudioSize(g_audio_dev) / 2u; }   /* about to run dry */
        nes_set_audio_ratio(pace_audio_ratio(&g_pace, q));
    }
    if (g_pacelog)
        fprintf(g_pacelog, "%.2f %d %u\n", (double)SDL_GetPerformanceCounter() * 1000.0 / (double)SDL_GetPerformanceFrequency(),
                ran, g_audio_dev ? SDL_GetQueuedAudioSize(g_audio_dev) / 2u : 0u);
}
/* simulated 60 Hz screen for NES_PACELOG runs */
static void wait_screen_sim(void) {
    static Uint64 next;
    Uint64 f = SDL_GetPerformanceFrequency(), now = SDL_GetPerformanceCounter();
    if (!next || now > next + f / 10) next = now;
    next += f / 60;
    while ((now = SDL_GetPerformanceCounter()) < next) { if (next - now > f / 500) SDL_Delay(1); }
}
static int save_nes_bmp(const char *path) {
    int ow, oh;
    filter_apply(g_filter, nes_framebuffer(), NES_W, NES_H, g_filtered, &ow, &oh);
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom((void *)g_filtered, ow, oh, 32, ow * 4, SDL_PIXELFORMAT_ARGB8888);
    if (!s) return -1;
    int r = SDL_SaveBMP(s, path);
    SDL_FreeSurface(s);
    return r;
}

/* --shot N FRAMES OUT.bmp */
static int run_shot(int game_no, int frames, const char *out) {
    if (load_overlay(game_no) != 0) { printf("game %d: %s\n", game_no, g_game.note); return 1; }
    printf("game %d: %s%s\n", game_no, g_game.note, native_hook_active() ? ", decode cache on" : "");
    if (g_recomp_note[0]) printf("recompiler: %s\n", g_recomp_note);
    const char *cover = getenv("NES_COVER"), *hashes = getenv("NES_HASH");
    FILE *hf = hashes ? fopen(hashes, "w") : NULL;
    if (cover) nes_coverage_enable();
    Uint64 t0 = SDL_GetPerformanceCounter();
    for (int f = 0; f < frames; f++) {
        /* scripted input: Start twice, then a fixed pseudo-random mix of all buttons (repeatable) */
        uint8_t b = 0;
        if ((f >= 90 && f < 96) || (f >= 150 && f < 156)) b = NES_START;
        if (f >= 200 && (f / 30) % 2) b |= NES_A;   /* fire now and then once playing */
        if (f >= 200) b |= ((f / 60) % 2) ? NES_LEFT : NES_RIGHT;
        if (f >= 200 && getenv("NES_FUZZ")) {
            /* NES_SEED: another repeatable sequence (equivalence tests on input the coverage runs never saw) */
            uint32_t r = (uint32_t)(f / 8 + (getenv("NES_SEED") ? (uint32_t)atoi(getenv("NES_SEED")) * 7919u : 0u)) * 2654435761u;
            b = (uint8_t)((r >> 24) & ~NES_SELECT);
            if ((b & NES_LEFT) && (b & NES_RIGHT)) b &= ~NES_LEFT;
            if ((b & NES_UP) && (b & NES_DOWN)) b &= ~NES_UP;
            b &= ~NES_START;   /* no Start during play: it pauses most games */
            if (getenv("NES_STARTS") && f % 120 < 6) b = NES_START;   /* menus that need Start (or A) again */
            if (getenv("NES_STARTS") && f % 120 >= 60 && f % 120 < 66) b = NES_A;
        }
        nes_set_buttons(b);
        nes_run_frame();
        int16_t buf[4096]; nes_audio_read(buf, 4096);
        {   /* rumble timeline: count frames and print where each burst starts */
            static int prev = 0, bursts = 0, total = 0;
            int r = nes_rumble_level() >= RUMBLE_MIN;
            total += r;
            if (r && !prev && ++bursts <= 12) printf("rumble burst at frame %d\n", f);
            prev = r;
            if (f == frames - 1) printf("rumble: %d frames in %d bursts\n", total, bursts);
        }
        if (getenv("NES_TRACE") && f % 30 == 0) nes_debug_print(f);
        if (hf) {   /* FNV-1a of the picture and audio, one line per frame, for interpreter/native comparison */
            const uint32_t *fb = nes_framebuffer(); uint32_t h = 2166136261u;
            for (int i = 0; i < NES_W * NES_H; i++) { h ^= fb[i]; h *= 16777619u; }
            fprintf(hf, "%d %08X\n", f, h);
        }
    }
    if (hf) fclose(hf);
    if (getenv("NES_RING")) nes_dump_ring();
    if (cover) printf("coverage %s\n", nes_coverage_save(cover) == 0 ? "saved" : "not saved");
    double sec = (double)(SDL_GetPerformanceCounter() - t0) / (double)SDL_GetPerformanceFrequency();
    nes_stats_t st; nes_get_stats(&st);
    printf("ran %d frames in %.3f s (%.0f fps); instructions interpreted %llu, native %llu in %llu blocks\n",
           frames, sec, frames / (sec > 0 ? sec : 1), (unsigned long long)st.interp_instr,
           (unsigned long long)st.native_instr, (unsigned long long)st.native_blocks);
    {   uint32_t nb, ni, by; nes_decode_cache_info(&nb, &ni, &by);
        printf("decode cache: %u blocks, %u instructions, %u KB allocated\n", nb, ni, (by + 1023) / 1024); }
    {   uint64_t all = st.interp_instr + st.native_instr;
        printf("recompiled code ran %.1f%% of instructions\n",
               all ? 100.0 * (double)(st.native_instr - st.cache_instr) / (double)all : 0.0); }
    stop_native();
    if (save_nes_bmp(out) != 0) { printf("could not save %s\n", out); return 1; }
    printf("saved %s\n", out);
    return 0;
}

/* --test script: one step every 5 frames. kind 0 = keyboard key, 1 = pad button. up=1 is a release.
 * key = 0 ends the script. */
typedef struct { int kind; int up; int key; } step_t;
#define KEY(up, k)  { 0, (up), (k) }
#define PAD(up, b)  { 1, (up), (b) }
static const step_t script[] = {
    KEY(0, SDLK_RIGHT), KEY(0, SDLK_DOWN), KEY(0, SDLK_DOWN),   /* page 2, row 3 */
    KEY(0, SDLK_z),                                             /* A: start game 13 */
    KEY(0, SDLK_RETURN), KEY(0, SDLK_RSHIFT), KEY(1, SDLK_RSHIFT), KEY(1, SDLK_RETURN),   /* Start + Select: reset */
    KEY(0, SDLK_RSHIFT), KEY(0, SDLK_x), KEY(1, SDLK_x), KEY(1, SDLK_RSHIFT),   /* Select then B: close */
    KEY(0, SDLK_z),                                             /* start game 13 again */
    KEY(0, SDLK_x), KEY(0, SDLK_RSHIFT), KEY(1, SDLK_RSHIFT), KEY(1, SDLK_x),   /* B then Select: close */
    KEY(0, SDLK_z),                                             /* start game 13 again */
    PAD(0, SDL_CONTROLLER_BUTTON_B), PAD(0, SDL_CONTROLLER_BUTTON_BACK),        /* pad: B then Back */
    PAD(1, SDL_CONTROLLER_BUTTON_BACK), PAD(1, SDL_CONTROLLER_BUTTON_B),        /* (close, no reset) */
    PAD(0, SDL_CONTROLLER_BUTTON_A),                            /* pad A: start game 13 again */
    PAD(0, SDL_CONTROLLER_BUTTON_BACK), PAD(1, SDL_CONTROLLER_BUTTON_BACK),     /* pad Select tap: no reset */
    PAD(0, SDL_CONTROLLER_BUTTON_BACK), PAD(0, SDL_CONTROLLER_BUTTON_START),    /* pad Select then Start: reset */
    PAD(1, SDL_CONTROLLER_BUTTON_START), PAD(1, SDL_CONTROLLER_BUTTON_BACK),
    PAD(0, SDL_CONTROLLER_BUTTON_BACK), PAD(0, SDL_CONTROLLER_BUTTON_B),        /* pad Select then B: close */
    PAD(1, SDL_CONTROLLER_BUTTON_B), PAD(1, SDL_CONTROLLER_BUTTON_BACK),
    { 0, 0, 0 }
};

/* the script ends at an entry with kind 0 and key 0 (pad button 0 is A, so kind matters) */
static int script_end(int i) { return script[i].kind == 0 && script[i].key == 0; }

static void push_step(const step_t *s) {
    SDL_Event k;
    memset(&k, 0, sizeof k);
    if (s->kind == 0) {
        k.type = s->up ? SDL_KEYUP : SDL_KEYDOWN;
        k.key.state = s->up ? SDL_RELEASED : SDL_PRESSED;
        k.key.keysym.sym = (SDL_Keycode)s->key;
    } else {
        k.type = s->up ? SDL_CONTROLLERBUTTONUP : SDL_CONTROLLERBUTTONDOWN;
        k.cbutton.state = s->up ? SDL_RELEASED : SDL_PRESSED;
        k.cbutton.button = (Uint8)s->key;
    }
    SDL_PushEvent(&k);
}

/* message box, or stdout in headless runs (a message box would open a real window) */
static void show_message(SDL_Window *win, const char *title, const char *text) {
    if (g_headless) { printf("[%s]\n%s\n", title, text); return; }
    if (g_audio_dev) SDL_PauseAudioDevice(g_audio_dev, 1);   /* the game stops while the box is up */
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, title, text, win);
    if (g_audio_dev) { SDL_ClearQueuedAudio(g_audio_dev); SDL_PauseAudioDevice(g_audio_dev, g_in_game ? 0 : 1); }
}

/* Controls > Check for controllers: look again for pads, open the first one if none is in use,
 * list what Windows reports, and give the active pad a short test rumble */
static void check_pads(SDL_Window *win) {
    SDL_GameControllerUpdate();
    for (int i = 0; i < SDL_NumJoysticks() && !g_pad; i++) open_pad(i);
    char text[1024]; int n = 0;
    int count = SDL_NumJoysticks();
    n += snprintf(text + n, sizeof text - n, "%d controller(s) found.\n\n", count);
    for (int i = 0; i < count && n < (int)sizeof text - 128; i++) {
        const char *name = SDL_IsGameController(i) ? SDL_GameControllerNameForIndex(i) : SDL_JoystickNameForIndex(i);
        n += snprintf(text + n, sizeof text - n, "%d. %s%s\n", i + 1, name ? name : "(no name)",
                      SDL_IsGameController(i) ? "" : "  (not a recognised gamepad layout)");
    }
    if (g_pad) {
        int rumble = SDL_GameControllerHasRumble(g_pad);
        n += snprintf(text + n, sizeof text - n, "\nIn use: %s\nRumble: %s, %s.%s",
                      SDL_GameControllerName(g_pad),
                      rumble ? "supported" : "not supported by this pad or connection",
                      g_rumble_on ? "on" : "off (Controls > Rumble)",
                      rumble && g_rumble_on ? "\nYou should feel a short test rumble now." : "");
        if (rumble && g_rumble_on) SDL_GameControllerRumble(g_pad, 0xC000, 0x6000, 300);
    } else {
        n += snprintf(text + n, sizeof text - n, "\nNo gamepad in use. Connect one (USB or Bluetooth) and check again;\n"
                                                 "the keyboard always works.");
    }
    show_message(win, "Controllers", text);
}

static const char CONTROLS_TEXT[] =
    "GAME              Keyboard            Pad\n"
    "D-pad             Arrows              D-pad / left stick\n"
    "A / B             Z / X               A / B\n"
    "Start             Enter               Start\n"
    "Select            Right Shift         Back\n"
    "Reset game        Enter + Right Shift Start + Back\n"
    "Back to menu      Right Shift + X     Back + B\n"
    "Fullscreen        F11 or Alt+Enter (Esc leaves it)\n"
    "Quit              Esc\n\n"
    "MENU: arrows or D-pad move, Left/Right change page, Z / Enter / A start a game, mouse click works too.\n"
    "Full list: CONTROLS.txt";

/* windowed fullscreen: borderless at the desktop size, menu bar hidden, mouse pointer hidden in a game */
static void update_cursor(void) { SDL_ShowCursor(g_fullscreen && g_in_game ? SDL_DISABLE : SDL_ENABLE); }
static void set_fullscreen(SDL_Window *win, int on) {
    if (on == g_fullscreen) return;
    if (on) {
        SDL_GetWindowSize(win, &g_win_w, &g_win_h);
        winmenu_show(0);
        if (SDL_SetWindowFullscreen(win, SDL_WINDOW_FULLSCREEN_DESKTOP) != 0) { winmenu_show(1); return; }
    } else {
        SDL_SetWindowFullscreen(win, 0);
        winmenu_show(1);
        SDL_SetWindowSize(win, g_win_w, g_win_h);   /* the menu bar took its height from the picture */
    }
    g_fullscreen = on;
    update_cursor();
    settings_save();
    if (g_headless) printf("fullscreen %s\n", on ? "on" : "off");
}

/* a command from the menu bar (or the --autoplay test script); returns 0 to quit */
static int do_command(int cmd, SDL_Window *win, int page, int sel) {
    if (cmd >= CMD_FILTER0 && cmd < CMD_FILTER0 + FILTER_COUNT) {
        g_filter = cmd - CMD_FILTER0;
        settings_save();
        char msg[96]; snprintf(msg, sizeof msg, "shader: %s", filter_name(g_filter));
        if (g_in_game) show_game_status(win); else set_status(win, msg);
        if (g_headless) printf("%s\n", msg);
        return 1;
    }
    switch (cmd) {
    case CMD_HOME:  if (g_in_game) close_game(win, page, sel); break;
    case CMD_RESET: if (g_in_game) reset_game(win); break;
    case CMD_EXIT:  return 0;
    case CMD_PADS:  check_pads(win); break;
    case CMD_RUMBLE:
        g_rumble_on = g_rumble_setting = !g_rumble_on;
        if (!g_rumble_on) stop_rumble();
        settings_save();
        set_status(win, g_rumble_on ? "rumble on" : "rumble off");
        if (g_headless) printf("rumble %s\n", g_rumble_on ? "on" : "off");
        break;
    case CMD_SHOW_CONTROLS: show_message(win, "Controls", CONTROLS_TEXT); break;
    case CMD_FULLSCREEN: set_fullscreen(win, !g_fullscreen); break;
    case CMD_ABOUT: {
#if defined(BYOD)
        const char *ed = "Recompiled (Classic)";
#elif defined(MODERN_UI)
        const char *ed = pack_present() ? "Modern (portable)" : "Modern";
#else
        const char *ed = pack_present() ? "Classic (portable)" : "Classic";
#endif
        if (g_headless) { printf("[About]\n%s\n", winmenu_about_text(ed)); break; }
        if (g_audio_dev) SDL_PauseAudioDevice(g_audio_dev, 1);
        winmenu_about(ed);
        if (g_audio_dev) { SDL_ClearQueuedAudio(g_audio_dev); SDL_PauseAudioDevice(g_audio_dev, g_in_game ? 0 : 1); }
        break;
    }
    default: break;
    }
    return 1;
}

int main(int argc, char **argv) {
    pack_prepare_sdl();   /* portable build: SDL2.dll comes out of the built-in pack before any SDL call */
    {   /* portable build: TinyCC too, for recompiling the games (recomp_rt.c) */
        wchar_t tcc[600];
        if (pack_prepare_tcc(tcc, 600) == 0) rrt_set_tcc_dir(tcc);
    }
    for (int i = 1; i < argc; i++)   /* window program: test runs print to the prompt they were started from */
        if (!strncmp(argv[i], "--", 2)) { winmenu_attach_console(); break; }
    int headless = 0, testing = 0, rumble_arg_off = 0, filter_arg = -1;
    const char *ui_check = NULL;   /* --ui-check OUT.bmp (modern build): hidden window, report its styling */
    int shot_game = 0, shot_frames = 0; const char *shot_out = NULL;
#ifdef BYOD
    const char *import_src = NULL, *import_ui_src = NULL, *import_ui_out = NULL;   /* tests */
#endif
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--headless")) headless = 1;
        if (!strcmp(argv[i], "--test")) { testing = 1; headless = 1; }
        if (!strcmp(argv[i], "--shot") && i + 3 < argc) {
            shot_game = atoi(argv[i + 1]); shot_frames = atoi(argv[i + 2]); shot_out = argv[i + 3];
            headless = 1; i += 3;
        }
        if (!strcmp(argv[i], "--mirror") && i + 1 < argc) {
            g_mirror_override = argv[i + 1][0] == 'v' ? NES_MIRROR_VERTICAL : NES_MIRROR_HORIZONTAL; i++;
        }
        if (!strcmp(argv[i], "--interp")) { native_hook_disable(); g_no_recomp = 1; }
        if (!strcmp(argv[i], "--no-recomp")) g_no_recomp = 1;
#ifdef BYOD
        if (!strcmp(argv[i], "--library") && i + 1 < argc) { MultiByteToWideChar(CP_ACP, 0, argv[i + 1], -1, g_library, 600); i++; }
        if (!strcmp(argv[i], "--import") && i + 1 < argc) { import_src = argv[i + 1]; i++; }
        if (!strcmp(argv[i], "--import-ui") && i + 2 < argc) { import_ui_src = argv[i + 1]; import_ui_out = argv[i + 2]; i += 2; }
#endif
        if (!strcmp(argv[i], "--no-rumble")) rumble_arg_off = 1;
        if (!strcmp(argv[i], "--filter") && i + 1 < argc) { filter_arg = atoi(argv[i + 1]); i++; }
        if (!strcmp(argv[i], "--ui-check") && i + 1 < argc) { ui_check = argv[i + 1]; i++; }
        if (!strcmp(argv[i], "--start") && i + 1 < argc) { g_start_game = atoi(argv[i + 1]); i++; }
        if (!strcmp(argv[i], "--autoplay") && i + 1 < argc) {
            g_autoplay_sec = atoi(argv[i + 1]); headless = 1; i++;
            if (getenv("NES_PACELOG")) g_pacelog = fopen(getenv("NES_PACELOG"), "w");
        }
    }
    /* --autoplay: no window, and SDL's disk audio driver plays at real speed into a file
     * (NES_AUDIO_RAW, default autoplay_audio.raw: 44.1 kHz, signed 16-bit, mono) */
    if (g_autoplay_sec) {
        const char *raw = getenv("NES_AUDIO_RAW");
        SDL_setenv("SDL_AUDIODRIVER", "disk", 1);
        SDL_setenv("SDL_DISKAUDIOFILE", raw ? raw : "autoplay_audio.raw", 1);
    }
    if (headless) SDL_SetHint(SDL_HINT_VIDEODRIVER, "dummy");
    g_headless = headless || ui_check;   /* --ui-check: real window driver, but hidden, no pad, no sound */
    if (!headless) settings_load();
    g_rumble_on = g_rumble_setting && !rumble_arg_off;
    if (filter_arg >= 0 && filter_arg < FILTER_COUNT) g_filter = filter_arg;
    int want_audio = (!headless && !ui_check) || g_autoplay_sec;
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | (want_audio ? SDL_INIT_AUDIO : 0)) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
#ifdef BYOD
    if (!g_library[0]) byod_library_path(g_library, 600);
    if (import_ui_src) {   /* test of the "Your disc" window (never shown): import, write its log and result */
        wchar_t src[600]; MultiByteToWideChar(CP_ACP, 0, import_ui_src, -1, src, 600);
        int r = byodwin_test(g_library, src, import_ui_out);
        printf("import window test: %s (details in %s)\n", r == 0 ? "ok" : "FAILED", import_ui_out);
        SDL_Quit(); return r == 0 ? 0 : 1;
    }
    if (import_src) {      /* headless import, as the window does it */
        wchar_t src[600]; MultiByteToWideChar(CP_ACP, 0, import_src, -1, src, 600);
        import_report_t rep; volatile long done = 0; int rec = 0, fail = 0;
        int r = byod_import(src, g_library, &rep, &done, &rec, &fail);
        printf("import %s: games %d/%d/%d, pages %d/%d/%d, iso %d, recompiled %d, failed %d, error \"%s\"\n", r == 0 ? "ok" : "FAILED",
               rep.games_found, rep.games_match, rep.games_playable, rep.pages_found, rep.pages_match, rep.pages_decoded,
               rep.iso_image, rec, fail, rep.error);
        if (r != 0) { SDL_Quit(); return 1; }
    }
    if (shot_game && pack_use_file(g_library) != 0) { printf("no imported disc\n"); SDL_Quit(); return 1; }
#endif
    if (shot_game) { int r = run_shot(shot_game, shot_frames, shot_out); SDL_Quit(); return r; }
    if (want_audio) {
        SDL_AudioSpec want, have;
        SDL_zero(want);
        want.freq = NES_AUDIO_RATE; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = PACE_AUDIO_DEVICE;
        g_audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (!g_audio_dev) fprintf(stderr, "audio: %s (continuing without sound)\n", SDL_GetError());
    }
#ifdef MODERN_UI
    if (!headless) modern_ui_init();
#endif
    SDL_Window *win = SDL_CreateWindow("GAME MENU", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                       W, H, ui_check ? SDL_WINDOW_HIDDEN : SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!win) { fprintf(stderr, "window: %s\n", SDL_GetError()); return 1; }
    if (!headless && winmenu_attach(win) != 0) fprintf(stderr, "menu bar: not available\n");
    SDL_SetWindowMinimumSize(win, W / 2, H / 2);
#ifdef MODERN_UI
    if (!headless && modern_ui_window(win) != 0) fprintf(stderr, "modern look: not available\n");
    if (ui_check) {
        winmenu_sync(0, g_filter, g_rumble_on, 0);
        int r = modern_ui_check(win, ui_check);
        SDL_DestroyWindow(win); SDL_Quit(); return r;
    }
#endif
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) { fprintf(stderr, "renderer: %s\n", SDL_GetError()); return 1; }
    SDL_RenderSetLogicalSize(ren, W, H);   /* mouse coordinates map to the 704x576 still; any window size
                                            * shows the whole picture in its shape, with black bars */
    if (!headless && g_fullscreen_setting) set_fullscreen(win, 1);

    SDL_Texture *nes_tex = NULL;   /* made at the filter's size when a game is drawn */
    int nes_tex_w = 0, nes_tex_h = 0, nes_tex_linear = -1;
    int page = 1;
#ifdef BYOD
    /* the player's own imported disc; on first start (or if it was removed) the "Your disc" window asks for it */
    if (pack_use_file(g_library) != 0) {
        if (headless) { fprintf(stderr, "no imported disc (import one with --import <cue|bin|iso>)\n"); return 1; }
        if (byodwin_run(winmenu_hwnd(), g_library, 0) == BYODWIN_NONE || pack_use_file(g_library) != 0) {
            SDL_DestroyRenderer(ren); SDL_DestroyWindow(win); SDL_Quit(); return 0;
        }
    }
#endif
    SDL_Texture *tex = load_page(ren, page);
    if (!tex) { fprintf(stderr, "could not load page 1: run from the menu folder\n"); return 1; }

    int sel = 0;
    int running = 1;
    int stick_was_down = 0, stick_was_up = 0;   /* edge detection so a held stick moves once */
    for (int i = 0; i < SDL_NumJoysticks() && !g_pad; i++) open_pad(i);
    set_status(win, g_pad ? "pad connected: D-pad/stick to move, A to choose"
                          : "use arrows, Z to choose, Esc to quit");

    if (g_start_game >= 1 && g_start_game <= NGAMES) {
        int p = (g_start_game - 1) / NROWS + 1;
        go_page(ren, win, &tex, &page, p);
        sel = (g_start_game - 1) % NROWS;
        start_game(win, page, sel);
    }

    if (testing) {
        FILE *f = fopen("menu_test_log.txt", "w");   /* start a fresh log */
        if (f) fclose(f);
    }
    int frame = 0, step = 0;

    while (running) {
        SDL_Event e;
        if (testing) {
            frame++;
            if (frame % 5 == 0) {
                /* log the title after the previous step has been handled */
                char title[256];
                snprintf(title, sizeof title, "%s", SDL_GetWindowTitle(win));
                FILE *f = fopen("menu_test_log.txt", "a");
                if (f) { fprintf(f, "%s\n", title); fclose(f); }
                if (script_end(step)) { running = 0; continue; }
                push_step(&script[step]);
                step++;
            }
        }
        winmenu_sync(g_in_game, g_filter, g_rumble_on, g_fullscreen);
        {   /* in the game menu, the title names the highlighted game */
            static int last_sel = -1, last_page = -1;
            if (g_in_game) last_sel = -1;
            else if (sel != last_sel || page != last_page) {
                last_sel = sel; last_page = page;
                int n = (page - 1) * NROWS + sel + 1;
                char m[200];
                snprintf(m, sizeof m, "page %d of %d: %d. %s (G%03d.BIN)", page, NPAGES, n, GAME_NAMES[n - 1], n);
                set_status(win, m);
            }
        }
        {   static int was_in_game = -1;   /* pointer hidden only in a fullscreen game */
            if (was_in_game != g_in_game) { was_in_game = g_in_game; update_cursor(); } }
        {   /* --autoplay test of the menu commands: NES_CMDS="ms:cmd,ms:cmd,..." (commands from winmenu.h) */
            static const char *cmds = NULL; static int init = 0;
            if (!init) { init = 1; cmds = g_autoplay_sec ? getenv("NES_CMDS") : NULL; }
            int ms, cmd, used;
            if (cmds && *cmds && sscanf(cmds, "%d:%d%n", &ms, &cmd, &used) == 2 && SDL_GetTicks() >= (Uint32)ms) {
                printf("t=%u ms: command %d (game frames %d)\n", SDL_GetTicks(), cmd, g_game_frames);
                if (!do_command(cmd, win, page, sel)) running = 0;
                cmds += used; if (*cmds == ',') cmds++;
            }
        }
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_QUIT:
                running = 0;
                break;

            case SDL_SYSWMEVENT: {
                int cmd = winmenu_command(&e);
#ifdef BYOD
                if (cmd == CMD_DISC) {   /* Game > Disc...: details, log, import another dump, remove */
                    if (g_in_game) close_game(win, page, sel);
                    if (g_audio_dev) SDL_PauseAudioDevice(g_audio_dev, 1);
                    int r = byodwin_run(winmenu_hwnd(), g_library, 1);
                    if (r == BYODWIN_NONE || pack_use_file(g_library) != 0) { running = 0; break; }   /* no disc left */
                    go_page(ren, win, &tex, &page, 1); sel = 0;
                    break;
                }
#endif
                if (cmd != CMD_NONE && !do_command(cmd, win, page, sel)) running = 0;
                break;
            }

            case SDL_CONTROLLERDEVICEADDED:
                open_pad(e.cdevice.which);
                if (g_pad && !g_in_game) {
                    char msg[160];
                    snprintf(msg, sizeof msg, "pad connected: %s, rumble %s", SDL_GameControllerName(g_pad),
                             SDL_GameControllerHasRumble(g_pad) ? "supported" : "NOT supported by this pad/connection");
                    set_status(win, msg);
                }
                break;

            case SDL_CONTROLLERDEVICEREMOVED:
                if (g_pad && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pad)) == e.cdevice.which) {
                    SDL_GameControllerClose(g_pad);
                    g_pad = NULL;
                    set_status(win, "pad disconnected");
                }
                break;

            case SDL_CONTROLLERBUTTONDOWN:
                switch (e.cbutton.button) {
                case SDL_CONTROLLER_BUTTON_BACK:  select_down(win, page, sel); break;
                case SDL_CONTROLLER_BUTTON_B:     b_down(win, page, sel); break;
                case SDL_CONTROLLER_BUTTON_START: start_down(win, page, sel); break;
                case SDL_CONTROLLER_BUTTON_A:
                    if (!g_in_game) start_game(win, page, sel);
                    break;
                default:
                    if (g_in_game) break;   /* menu navigation is off while a game is up */
                    switch (e.cbutton.button) {
                    case SDL_CONTROLLER_BUTTON_DPAD_UP:   sel = (sel + NROWS - 1) % NROWS; break;
                    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: sel = (sel + 1) % NROWS; break;
                    case SDL_CONTROLLER_BUTTON_DPAD_LEFT:  go_page(ren, win, &tex, &page, page - 1); break;
                    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: go_page(ren, win, &tex, &page, page + 1); break;
                    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER:  go_page(ren, win, &tex, &page, page - 1); break;
                    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: go_page(ren, win, &tex, &page, page + 1); break;
                    default: break;
                    }
                    break;
                }
                break;

            case SDL_CONTROLLERBUTTONUP:
                if (e.cbutton.button == SDL_CONTROLLER_BUTTON_BACK) select_up();
                if (e.cbutton.button == SDL_CONTROLLER_BUTTON_START) start_up();
                if (e.cbutton.button == SDL_CONTROLLER_BUTTON_B) b_up();
                break;

            case SDL_CONTROLLERAXISMOTION:
                if (!g_in_game && e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) {
                    int v = e.caxis.value;
                    if (v < -STICK_DEADZONE && !stick_was_up) {
                        sel = (sel + NROWS - 1) % NROWS;
                        stick_was_up = 1;
                    } else if (v > STICK_DEADZONE && !stick_was_down) {
                        sel = (sel + 1) % NROWS;
                        stick_was_down = 1;
                    } else if (v >= -STICK_DEADZONE && v <= STICK_DEADZONE) {
                        stick_was_up = stick_was_down = 0;
                    }
                }
                break;

            case SDL_KEYDOWN:
                if (e.key.keysym.sym == SDLK_ESCAPE) {   /* Esc leaves fullscreen first, then quits */
                    if (g_fullscreen) set_fullscreen(win, 0); else running = 0;
                    break;
                }
                if (e.key.repeat) break;   /* ignore key auto-repeat */
                if (e.key.keysym.sym == SDLK_F11 ||
                    (e.key.keysym.sym == SDLK_RETURN && (e.key.keysym.mod & KMOD_ALT))) {   /* not Start */
                    set_fullscreen(win, !g_fullscreen);
                    break;
                }
                switch (e.key.keysym.sym) {
                case SDLK_RSHIFT: select_down(win, page, sel); break;
                case SDLK_x:      b_down(win, page, sel); break;
                case SDLK_z:      if (!g_in_game) start_game(win, page, sel); break;
                case SDLK_RETURN: start_down(win, page, sel); break;
                default:
                    if (g_in_game) break;   /* menu navigation is off while a game is up */
                    switch (e.key.keysym.sym) {
                    case SDLK_UP:    sel = (sel + NROWS - 1) % NROWS; break;
                    case SDLK_DOWN:  sel = (sel + 1) % NROWS; break;
                    case SDLK_LEFT:  go_page(ren, win, &tex, &page, page - 1); break;
                    case SDLK_RIGHT: go_page(ren, win, &tex, &page, page + 1); break;
                    default: break;
                    }
                    break;
                }
                break;

            case SDL_KEYUP:
                if (e.key.keysym.sym == SDLK_RSHIFT) select_up();
                if (e.key.keysym.sym == SDLK_RETURN) start_up();
                if (e.key.keysym.sym == SDLK_x) b_up();
                break;

            case SDL_MOUSEMOTION:
                if (!g_in_game) {
                    int r = row_at(page, e.motion.x, e.motion.y);
                    if (r >= 0) sel = r;
                }
                break;

            case SDL_MOUSEBUTTONDOWN:
                if (!g_in_game && e.button.button == SDL_BUTTON_LEFT) {
                    int r = row_at(page, e.button.x, e.button.y);
                    if (r >= 0) { sel = r; start_game(win, page, sel); }
                }
                break;

            default:
                break;
            }
        }

        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);

        if (g_in_game && g_game_ok) {
            game_tick();
            /* NES picture at 4:3 within the 704x576 window: 768x576 would be too wide, so fit the width */
            SDL_Rect dst = { 0, (H - W * 3 / 4) / 2, W, W * 3 / 4 };
            {   /* the CRT filters draw at the size the picture really has on screen */
                int ow, oh; float sx, sy;
                SDL_GetRendererOutputSize(ren, &ow, &oh);
                sx = (float)ow / W; sy = (float)oh / H;
                float s = sx < sy ? sx : sy;
                filter_set_target((int)(dst.w * s + 0.5f), (int)(dst.h * s + 0.5f));
            }
            int fw, fh, lin = filter_linear(g_filter);
            filter_apply(g_filter, nes_framebuffer(), NES_W, NES_H, g_filtered, &fw, &fh);
            if (!nes_tex || fw != nes_tex_w || fh != nes_tex_h) {
                if (nes_tex) SDL_DestroyTexture(nes_tex);
                nes_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, fw, fh);
                nes_tex_w = fw; nes_tex_h = fh; nes_tex_linear = -1;
            }
            if (lin != nes_tex_linear) {
                SDL_SetTextureScaleMode(nes_tex, lin ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
                nes_tex_linear = lin;
            }
            SDL_UpdateTexture(nes_tex, NULL, g_filtered, fw * 4);
            SDL_RenderCopy(ren, nes_tex, NULL, &dst);
        } else if (g_in_game) {
            /* the game could not be loaded: grey panel, reason in the title bar */
            SDL_SetRenderDrawColor(ren, 40, 40, 40, 255);
            SDL_Rect frame_rect = { 40, 40, W - 80, H - 80 };
            SDL_RenderFillRect(ren, &frame_rect);
            SDL_SetRenderDrawColor(ren, 255, 255, 0, 255);
            SDL_RenderDrawRect(ren, &frame_rect);
        } else {
            SDL_RenderCopy(ren, tex, NULL, NULL);
            /* selection arrow and underline: arrow bounces between two positions */
            int bounce = (int)((SDL_GetTicks() / ARROW_STEP_MS) % 2) * ARROW_BOUNCE_PX;
            draw_underline(ren, page, sel);
            draw_arrow(ren, ARROW_X + bounce, row_top(page, sel) + ARROW_DY);
        }

        /* --test: save the frame once, when the script is finished, to check the screen */
        if (testing && script_end(step)) {
            static int saved = 0;
            if (!saved) {
                saved = 1;
                SDL_Surface *shot = SDL_CreateRGBSurfaceWithFormat(0, W, H, 32, SDL_PIXELFORMAT_ARGB8888);
                if (shot) {
                    SDL_RenderReadPixels(ren, NULL, shot->format->format, shot->pixels, shot->pitch);
                    SDL_SaveBMP(shot, "menu_test_frame.bmp");
                    SDL_FreeSurface(shot);
                }
            }
        }

        SDL_RenderPresent(ren);
        if (g_autoplay_sec && SDL_GetTicks() >= (Uint32)g_autoplay_sec * 1000) {
            const char *out = getenv("NES_SHOT");
            printf("autoplay: %d s, %d NES frames (expected about %d), audio driver %s, game %d %s\n",
                   g_autoplay_sec, g_game_frames, g_autoplay_sec * 60, SDL_GetCurrentAudioDriver(),
                   g_game_no, g_game_ok ? g_game.note : "(not running)");
            if (g_game_ok) printf("picture %s\n", save_nes_bmp(out ? out : "autoplay_frame.bmp") == 0 ? "saved" : "not saved");
            running = 0;
        }
        if (headless) { if (g_pacelog) wait_screen_sim(); else SDL_Delay(1); }   /* no vsync without a window: do not spin */
    }

    if (g_pad) SDL_GameControllerClose(g_pad);
    if (g_audio_dev) SDL_CloseAudioDevice(g_audio_dev);
    stop_native();
    disc_game_free(&g_game);
    if (nes_tex) SDL_DestroyTexture(nes_tex);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
