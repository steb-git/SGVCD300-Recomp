/*
 * engine.c - SGVCD300 engine DLL for the WinUI 3 app (winui\SGVCD300.WinUI).
 *
 * Holds everything except the window: the disc's game menu (page pictures, arrow, underline, page and
 * row choice), the NES core (sdk-test\menu\nes.c, shared with the SDL builds), shaders (filters.c),
 * sound and controllers through SDL (audio + game controller only, no SDL window), rumble, and the
 * project's button rules (Start + Select = reset, Select + B = back to the menu).
 *
 * The app calls eng_tick() once per screen refresh with the keyboard state; the engine runs as many
 * NES frames as the sound card needs (same pacing as the SDL build) and the app draws eng_screen().
 */
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nes.h"
#include "disc_game.h"
#include "native_hook.h"
#include "filters.h"
#include "rows.h"
#include "rows_right.h"
#include "game_names.h"
#include "pack.h"
#include "about.h"
#include "recomp_rt.h"
#include "pacing.h"
#ifdef BYOD
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "disc_import.h"
#include "byod_core.h"
#endif

#define EXPORT __declspec(dllexport)

/* menu screen geometry (same numbers as menu_viewer.c) */
#define MW 704
#define MH 576
#define ROW_PITCH 31
#define ROW_H 28
#define ROW_X0 90
#define ROW_X1 330
#define NROWS 10
#define NPAGES 30
#define NGAMES 300
#define ARROW_X 72
#define ARROW_DY 4
#define ARROW_H 16
#define ARROW_W 12
#define ARROW_BOUNCE_PX 6
#define ARROW_STEP_MS 350
#define UNDERLINE_DY 21
#define STICK_DEADZONE 16000
#define RUMBLE_MIN 6

/* init flags */
#define ENG_AUDIO 1
#define ENG_PAD 2
#define ENG_NO_RECOMP 4   /* tests: decode cache only */
/* eng_tick events */
#define EV_STARTED 1
#define EV_CLOSED 2
#define EV_RESET 4
#define EV_STATUS 8

static char g_base[512];
static int g_flags;
static SDL_AudioDeviceID g_audio;
static SDL_GameController *g_pad;

static int g_page = 1, g_sel = 0;
static uint32_t g_page_px[MW * MH];
static uint32_t g_menu_px[MW * MH];
static int g_page_loaded = 0;

static int g_in_game, g_game_no, g_game_ok, g_resets;
static disc_game_t g_game;
static uint8_t g_prev;          /* buttons last tick (for presses) */
static int g_suppress;          /* after a combination: keep Start, Select, A, B from the game until released */
static int g_filter = FILTER_SHARP, g_rumble_on = 1;
static uint32_t g_filtered[FILTER_MAX_PIXELS];
static int g_scr_w, g_scr_h;
static pace_t g_pace;   /* frame timing and sound queue (pacing.h) */
static char g_status[256];
static int g_events;
/* recompiled games: objects and learned maps (recomp_rt.c); BYOD: next to the imported disc */
static wchar_t g_native_dir[600];
static int g_recomp_on;
static char g_recomp_note[256];

static void set_status(const char *s) { snprintf(g_status, sizeof g_status, "%s", s); g_events |= EV_STATUS; }

/* ---------- menu pages ---------- */
static int g_row_right[NPAGES][NROWS];   /* underline end per row (disc table, or measured on drawn pages) */
static int g_drawn_pages;                 /* 1: the open disc has no menu pictures (.iso), pages are drawn */
static int row_right(int page, int row) { return g_drawn_pages ? g_row_right[page - 1][row] : ROW_RIGHT[page - 1][row]; }

#ifdef BYOD
/* a disc imported from an .iso has no menu pictures: the app draws its own (byod_core.c) */
static int draw_page(int page) {
    if (byod_draw_page(page, g_page_px, g_row_right[page - 1]) != 0) return -1;
    g_page_loaded = 1;
    return 0;
}
#endif

static int load_page(int page) {
    char path[600];
    SDL_Surface *s;
    uint8_t *d; size_t dn;
    snprintf(path, sizeof path, "pages/page%02d.bmp", page);
    if (pack_read(path, &d, &dn) == 0) {   /* single-file build: inside engine.dll; BYOD: the imported disc */
        s = SDL_LoadBMP_RW(SDL_RWFromConstMem(d, (int)dn), 1);
        free(d);
    } else {
#ifdef BYOD
        s = NULL;                            /* only the player's own disc, never files lying around */
        g_drawn_pages = 0;
        if (pack_read("disc/info.txt", &d, &dn) == 0) {   /* a disc is open but has no pictures (.iso import) */
            free(d);
            g_drawn_pages = 1;
            return draw_page(page);
        }
#else
        snprintf(path, sizeof path, "%spages\\page%02d.bmp", g_base, page);
        s = SDL_LoadBMP(path);
#endif
    }
    if (!s) { memset(g_page_px, 0, sizeof g_page_px); return -1; }
    SDL_Surface *c = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ARGB8888, 0);
    SDL_FreeSurface(s);
    if (!c) return -1;
    memset(g_page_px, 0, sizeof g_page_px);
    for (int y = 0; y < MH && y < c->h; y++)
        memcpy(g_page_px + y * MW, (uint8_t *)c->pixels + y * c->pitch, (size_t)(c->w < MW ? c->w : MW) * 4);
    SDL_FreeSurface(c);
    g_page_loaded = 1;
    return 0;
}

static void go_page(int p) {
    if (p < 1) p = NPAGES;
    if (p > NPAGES) p = 1;
    g_page = p;
    load_page(p);
    char m[64]; snprintf(m, sizeof m, "Page %d of %d", p, NPAGES); set_status(m);
}

static int row_top(int row) { return ROW_TOPS[g_page - 1] + ROW_PITCH * row; }

static void hline(int x0, int x1, int y, uint32_t c) {
    if (y < 0 || y >= MH) return;
    if (x0 < 0) x0 = 0;
    if (x1 >= MW) x1 = MW - 1;
    for (int x = x0; x <= x1; x++) g_menu_px[y * MW + x] = c;
}
static void fill_arrow(int x, int y, uint32_t c) {
    for (int i = 0; i < ARROW_H; i++) {
        int half = ARROW_H / 2 - (i < ARROW_H / 2 ? ARROW_H / 2 - i : i - ARROW_H / 2 + 1);
        hline(x, x + (half * ARROW_W) / (ARROW_H / 2), y + i, c);
    }
}
static void compose_menu(void) {
    memcpy(g_menu_px, g_page_px, sizeof g_menu_px);
    int y = row_top(g_sel) + UNDERLINE_DY, x0 = ROW_X0 + 6, x1 = row_right(g_page, g_sel) + 2;
    for (int k = -1; k <= 1; k++) hline(x0, x1, y + k, 0xFF000000);
    hline(x0, x1, y, 0xFFFFFF00);
    int ax = ARROW_X + (int)((SDL_GetTicks() / ARROW_STEP_MS) % 2) * ARROW_BOUNCE_PX, ay = row_top(g_sel) + ARROW_DY;
    fill_arrow(ax - 1, ay, 0xFF000000); fill_arrow(ax + 1, ay, 0xFF000000);
    fill_arrow(ax, ay - 1, 0xFF000000); fill_arrow(ax, ay + 1, 0xFF000000);
    fill_arrow(ax, ay, 0xFFFFFF00);
}

/* ---------- games ---------- */
static int find_overlay(int n, char *path, size_t size) {
    /* NEWROM next to the app, or in a folder above it (the app may sit a few levels inside the project) */
    char dir[600]; snprintf(dir, sizeof dir, "%s", g_base);
    for (int up = 0; up < 6; up++) {
        snprintf(path, size, "%sNEWROM\\G%03d.BIN", dir, n);
        FILE *f = fopen(path, "rb");
        if (f) { fclose(f); return 0; }
        size_t len = strlen(dir);
        if (len < 2) break;
        dir[len - 1] = 0;                       /* drop the trailing backslash, then the last folder */
        char *slash = strrchr(dir, '\\');
        if (!slash) break;
        slash[1] = 0;
    }
    return -1;
}

static void stop_rumble(void) { if (g_pad) SDL_GameControllerRumble(g_pad, 0, 0, 0); }

static void show_game_status(void) {
    char m[256];
    if (g_game_ok) snprintf(m, sizeof m, "%d. %s (G%03d.BIN)%s, resets %d", g_game_no, GAME_NAMES[g_game_no - 1], g_game_no,
                            g_recomp_on ? ", recompiled" : native_hook_active() ? ", decode cache" : "", g_resets);
    else snprintf(m, sizeof m, "%d. %s (G%03d.BIN) cannot run: %s", g_game_no, GAME_NAMES[g_game_no - 1], g_game_no, g_game.note);
    set_status(m);
}

EXPORT int eng_start_game(int n) {
    if (n < 1 || n > NGAMES) return -1;
    g_game_no = n; g_in_game = 1; g_resets = 0; g_suppress = 1;
    g_page = (n - 1) / NROWS + 1; g_sel = (n - 1) % NROWS; load_page(g_page);
    rrt_game_stop(); g_recomp_on = 0;   /* keeps what the last game learned; before its ROM is freed */
    disc_game_free(&g_game);
    char path[700];
    g_game_ok = 0;
    uint8_t *d; size_t dn; int loaded;
    snprintf(path, sizeof path, "NEWROM/G%03d.BIN", n);
    if (pack_read(path, &d, &dn) == 0) {   /* single-file build: the games are inside engine.dll */
        loaded = disc_game_load_mem(&g_game, d, dn) == 0;
        free(d);
    }
#ifdef BYOD
    else { snprintf(g_game.note, sizeof g_game.note, "G%03d.BIN is not in the imported disc", n); loaded = 0; }
#else
    else if (find_overlay(n, path, sizeof path) != 0) {
        snprintf(g_game.note, sizeof g_game.note, "G%03d.BIN not found", n); loaded = 0;
    } else loaded = disc_game_load(&g_game, path) == 0;
#endif
    if (loaded) {
        if (nes_load(g_game.prg, g_game.prg_size, g_game.chr, g_game.chr_size, g_game.mapper, g_game.mirroring) == 0) {
            nes_set_palette(g_game.palette);
            native_hook_select(n);
            g_recomp_note[0] = 0;
            if (!(g_flags & ENG_NO_RECOMP) && g_native_dir[0])
                g_recomp_on = rrt_game_start(g_native_dir, g_game.prg, g_game.prg_size, g_game.mapper == 2, g_recomp_note, sizeof g_recomp_note);
            g_game_ok = 1;
        } else snprintf(g_game.note, sizeof g_game.note, "mapper %d not supported", g_game.mapper);
    }
    pace_reset(&g_pace); nes_set_audio_ratio(1.0);
    if (g_audio) {   /* start with the sound queue at its target, so the first frames do not run dry */
        static const int16_t quiet[PACE_AUDIO_TARGET];
        SDL_ClearQueuedAudio(g_audio); SDL_QueueAudio(g_audio, quiet, sizeof quiet); SDL_PauseAudioDevice(g_audio, 0);
    }
    g_events |= EV_STARTED;
    show_game_status();
    return g_game_ok ? 0 : -1;
}

EXPORT void eng_home(void) {
    if (!g_in_game) return;
    g_in_game = 0; g_game_ok = 0; g_suppress = 1;
    rrt_game_stop(); g_recomp_on = 0;
    disc_game_free(&g_game);
    stop_rumble();
    if (g_audio) { SDL_PauseAudioDevice(g_audio, 1); SDL_ClearQueuedAudio(g_audio); }
    g_events |= EV_CLOSED;
    char m[96]; snprintf(m, sizeof m, "Game menu, page %d of %d", g_page, NPAGES); set_status(m);
}

EXPORT void eng_reset(void) {
    if (!g_in_game) return;
    g_resets++;
    if (g_game_ok) nes_reset();
    stop_rumble();
    g_events |= EV_RESET;
    show_game_status();
}

static void apply_rumble(int level) {
    if (level < RUMBLE_MIN || !g_rumble_on || !g_pad) return;
    SDL_GameControllerRumble(g_pad, (Uint16)(0xFFFF * level / 15), (Uint16)(0x7FFF * level / 15), 50);
}

static void run_one_frame(uint8_t buttons) {
    nes_set_buttons(buttons);
    nes_run_frame();
    int16_t buf[4096];
    int n = nes_audio_read(buf, 4096);
    /* a queue far above the target (the sound card stalled): drop this frame's sound instead of lagging */
    if (g_audio && n > 0 && SDL_GetQueuedAudioSize(g_audio) < 4u * PACE_AUDIO_TARGET * sizeof(int16_t))
        SDL_QueueAudio(g_audio, buf, (Uint32)(n * sizeof(int16_t)));
    apply_rumble(nes_rumble_level());
}

/* ---------- input ---------- */
static void open_pad(void) {
    if (!(g_flags & ENG_PAD) || g_pad) return;
    for (int i = 0; i < SDL_NumJoysticks() && !g_pad; i++)
        if (SDL_IsGameController(i)) g_pad = SDL_GameControllerOpen(i);
}

static uint8_t pad_bits(int *lb, int *rb) {
    *lb = *rb = 0;
    if (!g_pad) return 0;
    if (!SDL_GameControllerGetAttached(g_pad)) { SDL_GameControllerClose(g_pad); g_pad = NULL; set_status("Controller disconnected"); return 0; }
    uint8_t b = 0;
    SDL_GameController *p = g_pad;
    if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_A)) b |= NES_A;
    if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_B)) b |= NES_B;
    if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_START)) b |= NES_START;
    if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_BACK)) b |= NES_SELECT;
    if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_UP)) b |= NES_UP;
    if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) b |= NES_DOWN;
    if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) b |= NES_LEFT;
    if (SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) b |= NES_RIGHT;
    int lx = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTX), ly = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTY);
    if (lx < -STICK_DEADZONE) b |= NES_LEFT;
    if (lx > STICK_DEADZONE) b |= NES_RIGHT;
    if (ly < -STICK_DEADZONE) b |= NES_UP;
    if (ly > STICK_DEADZONE) b |= NES_DOWN;
    *lb = SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
    *rb = SDL_GameControllerGetButton(p, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
    return b;
}

/* ---------- API ---------- */
EXPORT int eng_init(const char *base_dir, int flags) {
    snprintf(g_base, sizeof g_base, "%s", base_dir ? base_dir : "");
    size_t n = strlen(g_base);
    if (n && g_base[n - 1] != '\\' && n + 1 < sizeof g_base) { g_base[n] = '\\'; g_base[n + 1] = 0; }
    g_flags = flags;
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");   /* no SDL window: the app says when it has focus */
    if (SDL_Init(SDL_INIT_TIMER | SDL_INIT_GAMECONTROLLER | ((flags & ENG_AUDIO) ? SDL_INIT_AUDIO : 0)) != 0) return -1;
    if (flags & ENG_AUDIO) {
        SDL_AudioSpec want, have; SDL_zero(want);
        want.freq = NES_AUDIO_RATE; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = PACE_AUDIO_DEVICE;
        g_audio = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    }
    open_pad();
#ifndef BYOD
    {   /* personal editions: %LOCALAPPDATA%\SGVCD300\native */
        const wchar_t *la = _wgetenv(L"LOCALAPPDATA"), *over = _wgetenv(L"NES_NATIVE_DIR");   /* tests */
        if (over) _snwprintf(g_native_dir, 600, L"%s", over);
        else if (la) _snwprintf(g_native_dir, 600, L"%s\\SGVCD300\\native", la);
    }
#endif
    go_page(1);
    return g_page_loaded ? 0 : 1;   /* 1: running, but the menu pictures were not found */
}

EXPORT void eng_shutdown(void) {
    stop_rumble();
    if (g_pad) SDL_GameControllerClose(g_pad);
    if (g_audio) SDL_CloseAudioDevice(g_audio);
    rrt_game_stop(); g_recomp_on = 0;
    disc_game_free(&g_game);
    SDL_Quit();
}

EXPORT void eng_set_filter(int f) { if (f >= 0 && f < FILTER_COUNT) g_filter = f; }
/* size in screen pixels the game picture is shown at (the CRT filters draw at that size) */
EXPORT void eng_set_target(int w, int h) { filter_set_target(w, h); }
EXPORT void eng_set_rumble(int on) { g_rumble_on = on; if (!on) stop_rumble(); }
EXPORT int eng_filter_count(void) { return FILTER_COUNT; }
/* project link for Help > About (about.h, shared with the Classic and Modern editions) */
EXPORT const char *eng_repo_url(void) { return SGV_REPO_URL; }
EXPORT const char *eng_filter_name(int f) { return filter_name(f); }
EXPORT int eng_filter_linear(int f) { return filter_linear(f); }
EXPORT const char *eng_status(void) { return g_status; }
/* how the running game's code runs: "recompiled, N learned starts", or why it is not recompiled */
EXPORT const char *eng_recomp_note(void) { return g_recomp_note; }
EXPORT int eng_in_game(void) { return g_in_game; }
EXPORT int eng_game_no(void) { return g_game_no; }
/* name as printed on the disc menu (1..300), and the highlighted row in the game menu */
EXPORT const char *eng_game_name(int n) { return (n >= 1 && n <= NGAMES) ? GAME_NAMES[n - 1] : ""; }
EXPORT int eng_selected_game(void) { return (g_page - 1) * NROWS + g_sel + 1; }
EXPORT void eng_pause_audio(int pause) { if (g_audio) { SDL_PauseAudioDevice(g_audio, pause || !g_in_game); if (pause) SDL_ClearQueuedAudio(g_audio); } }

/* mouse in menu coordinates (0..703, 0..575): moves the highlight; click = start that game */
EXPORT void eng_pointer(int x, int y, int click) {
    if (g_in_game || x < ROW_X0 || x > ROW_X1) return;
    for (int i = 0; i < NROWS; i++) {
        int top = row_top(i);
        if (y >= top && y < top + ROW_H) {
            g_sel = i;
            if (click) eng_start_game((g_page - 1) * NROWS + i + 1);
            return;
        }
    }
}

/* once per screen refresh. kb: NES_* bits from the keyboard; focused: the app window is active
 * (controller input is ignored otherwise). Returns the events since the last call (EV_*). */
EXPORT int eng_tick(int kb, int focused) {
    SDL_GameControllerUpdate();
    if (!g_pad) open_pad();
    int lb, rb;
    uint8_t padb = focused ? pad_bits(&lb, &rb) : (uint8_t)(lb = rb = 0);
    uint8_t b = (uint8_t)kb | padb;
    if ((b & NES_LEFT) && (b & NES_RIGHT)) b &= ~(NES_LEFT | NES_RIGHT);
    if ((b & NES_UP) && (b & NES_DOWN)) b &= ~(NES_UP | NES_DOWN);
    uint8_t pressed = b & ~g_prev;
    static int prev_lb, prev_rb;
    int lb_press = lb && !prev_lb, rb_press = rb && !prev_rb;
    prev_lb = lb; prev_rb = rb;
    g_prev = b;

    if (!g_in_game) {
        if (g_suppress) { if (!b) g_suppress = 0; }
        else {
            if (pressed & NES_UP) g_sel = (g_sel + NROWS - 1) % NROWS;
            if (pressed & NES_DOWN) g_sel = (g_sel + 1) % NROWS;
            if ((pressed & NES_LEFT) || lb_press) go_page(g_page - 1);
            if ((pressed & NES_RIGHT) || rb_press) go_page(g_page + 1);
            if (pressed & (NES_A | NES_START)) eng_start_game((g_page - 1) * NROWS + g_sel + 1);
        }
    } else {
        /* the combinations, in either order: the second button's press completes them */
        if ((b & NES_SELECT) && (b & NES_B) && (pressed & (NES_SELECT | NES_B))) eng_home();
        else if ((b & NES_SELECT) && (b & NES_START) && (pressed & (NES_SELECT | NES_START))) { g_suppress = 1; eng_reset(); }
    }

    if (g_in_game && g_game_ok) {
        uint8_t gb = b;
        if (g_suppress) {
            if (!(b & (NES_START | NES_SELECT | NES_B | NES_A))) g_suppress = 0;
            else gb &= (uint8_t)~(NES_START | NES_SELECT | NES_B | NES_A);
        }
        /* frames follow the screen and the clock; the sound queue is held near 40 ms (pacing.h) */
        int ran = pace_frames(&g_pace, SDL_GetPerformanceCounter(), SDL_GetPerformanceFrequency());
        for (int i = 0; i < ran; i++) run_one_frame(gb);
        if (g_audio) {
            unsigned q = SDL_GetQueuedAudioSize(g_audio) / 2u;
            if (q < PACE_AUDIO_TARGET / 4 && ran < 4) { run_one_frame(gb); q = SDL_GetQueuedAudioSize(g_audio) / 2u; }   /* about to run dry */
            nes_set_audio_ratio(pace_audio_ratio(&g_pace, q));
        }
    }
    int ev = g_events; g_events = 0;
    return ev;
}

/* the picture to show. kind: 0 = menu (704x576, show at 704x576), 1 = game (filtered NES picture,
 * show at 4:3), 2 = game that could not be loaded (show the status text instead) */
EXPORT const uint32_t *eng_screen(int *w, int *h, int *kind) {
    if (!g_in_game) { compose_menu(); *w = MW; *h = MH; *kind = 0; return g_menu_px; }
    if (!g_game_ok) { *w = 0; *h = 0; *kind = 2; return NULL; }
    filter_apply(g_filter, nes_framebuffer(), NES_W, NES_H, g_filtered, &g_scr_w, &g_scr_h);
    *w = g_scr_w; *h = g_scr_h; *kind = 1;
    return g_filtered;
}

/* Controls > Check for controllers: text for a dialog; gives the pad a short test rumble */
EXPORT int eng_pads_report(char *out, int size) {
    SDL_GameControllerUpdate();
    open_pad();
    int n = 0, count = SDL_NumJoysticks();
    n += snprintf(out + n, size - n, "%d controller(s) found.\n\n", count);
    for (int i = 0; i < count && n < size - 160; i++) {
        const char *name = SDL_IsGameController(i) ? SDL_GameControllerNameForIndex(i) : SDL_JoystickNameForIndex(i);
        n += snprintf(out + n, size - n, "%d. %s%s\n", i + 1, name ? name : "(no name)",
                      SDL_IsGameController(i) ? "" : "  (not a recognised gamepad layout)");
    }
    if (g_pad && n < size - 200) {
        int rumble = SDL_GameControllerHasRumble(g_pad);
        n += snprintf(out + n, size - n, "\nIn use: %s\nRumble: %s, %s.%s", SDL_GameControllerName(g_pad),
                      rumble ? "supported" : "not supported by this pad or connection", g_rumble_on ? "on" : "off",
                      rumble && g_rumble_on ? "\nYou should feel a short test rumble now." : "");
        if (rumble && g_rumble_on) SDL_GameControllerRumble(g_pad, 0xC000, 0x6000, 300);
    } else if (!g_pad && n < size - 120) {
        n += snprintf(out + n, size - n, "\nNo gamepad in use. Connect one (USB or Bluetooth) and check again; the keyboard always works.");
    }
    return n;
}

#ifdef BYOD
/* ---------- bring-your-own-disc: importing the player's dump, and the imported library ---------- */
static import_report_t g_rep;
static volatile long g_imp_done;
static int g_imp_total = BYOD_IMPORT_STEPS;
static char g_info[1200];
static int g_recompiled, g_recomp_failed;

static void native_dir_for(const wchar_t *library) { byod_native_dir(library, g_native_dir, 600); }

/* blocking: the app runs it on a background thread and polls eng_import_progress. Copies and checks the dump,
 * then recompiles every game for this PC (byod_core.c) */
EXPORT int eng_import(const wchar_t *source, const wchar_t *library) {
    g_recompiled = g_recomp_failed = 0;
    return byod_import(source, library, &g_rep, &g_imp_done, &g_recompiled, &g_recomp_failed);
}

/* the import log (detail lines indented), UTF-8. Returns the bytes needed with the terminating 0;
 * copies when buf is big enough */
EXPORT int eng_import_log(char *buf, int size) {
    char *t = import_log_text();
    if (!t) return 0;
    int n = (int)strlen(t) + 1;
    if (buf && size >= n) memcpy(buf, t, n);
    free(t);
    return n;
}
/* games recompiled at the last import (unique ones), failures, and why the last one failed */
EXPORT int eng_import_recompiled(int *failed) { if (failed) *failed = g_recomp_failed; return g_recompiled; }
EXPORT const char *eng_recomp_error(void) { return rrt_last_error(); }
EXPORT void eng_import_progress(int *done, int *total) { *done = (int)g_imp_done; *total = g_imp_total; }
/* out[8]: games found, match, playable, pages found, match, decoded, have reference, standard .iso */
EXPORT void eng_import_counts(int *out) {
    out[0] = g_rep.games_found; out[1] = g_rep.games_match; out[2] = g_rep.games_playable;
    out[3] = g_rep.pages_found; out[4] = g_rep.pages_match; out[5] = g_rep.pages_decoded; out[6] = g_rep.have_reference;
    out[7] = g_rep.iso_image;
}
EXPORT const char *eng_import_error(void) { return g_rep.error; }
EXPORT const char *eng_import_differ(void) { return g_rep.differ; }
EXPORT const char *eng_import_hashes(void) { return disc_import_hash_list(); }

/* opens an imported disc (a pack file); 0 = ok and the menu shows page 1 */
EXPORT int eng_open_library(const wchar_t *path) {
    eng_home();
    g_page_loaded = 0;
    native_dir_for(path);
    if (pack_use_file(path) != 0) { go_page(1); return -1; }
    go_page(1);
    if (!g_page_loaded) { pack_close_file(); return -1; }
    return 0;
}
EXPORT void eng_close_library(void) { eng_home(); pack_close_file(); g_page_loaded = 0; go_page(1); }
/* disc/info.txt of the open library ("" if none) */
EXPORT const char *eng_library_info(void) {
    uint8_t *d; size_t n;
    g_info[0] = 0;
    if (pack_read("disc/info.txt", &d, &n) == 0) {
        if (n >= sizeof g_info) n = sizeof g_info - 1;
        memcpy(g_info, d, n); g_info[n] = 0; free(d);
    }
    return g_info;
}
#endif

/* ---------- controller details for the app's Controllers dialog ---------- */
EXPORT int eng_pad_rescan(void) { SDL_GameControllerUpdate(); open_pad(); return SDL_NumJoysticks(); }

/* device i (0..count-1): name, kind (SDL_GameControllerType, 0 = unknown, -1 = not a gamepad layout),
 * in_use (it is the controller the games read), rumble (-1 unknown: only known for the one in use),
 * battery (-1 unknown, 0 empty, 1 low, 2 medium, 3 full, 4 wired) */
EXPORT int eng_pad_info(int i, char *name, int size, int *kind, int *in_use, int *rumble, int *battery) {
    if (i < 0 || i >= SDL_NumJoysticks()) return -1;
    int gc = SDL_IsGameController(i);
    const char *n = gc ? SDL_GameControllerNameForIndex(i) : SDL_JoystickNameForIndex(i);
    snprintf(name, size, "%s", n ? n : "Unnamed controller");
    *kind = gc ? (int)SDL_GameControllerTypeForIndex(i) : -1;
    *in_use = 0; *rumble = -1; *battery = -1;
    if (g_pad) {
        SDL_Joystick *j = SDL_GameControllerGetJoystick(g_pad);
        if (j && SDL_JoystickGetDeviceInstanceID(i) == SDL_JoystickInstanceID(j)) {
            *in_use = 1;
            *rumble = SDL_GameControllerHasRumble(g_pad) ? 1 : 0;
            switch (SDL_JoystickCurrentPowerLevel(j)) {
            case SDL_JOYSTICK_POWER_EMPTY: *battery = 0; break;
            case SDL_JOYSTICK_POWER_LOW: *battery = 1; break;
            case SDL_JOYSTICK_POWER_MEDIUM: *battery = 2; break;
            case SDL_JOYSTICK_POWER_FULL: case SDL_JOYSTICK_POWER_MAX: *battery = 3; break;
            case SDL_JOYSTICK_POWER_WIRED: *battery = 4; break;
            default: break;
            }
        }
    }
    return 0;
}

/* a short rumble on the controller in use (Check for controllers > Test rumble); 1 if sent */
EXPORT int eng_pad_test_rumble(void) {
    if (!g_pad || !g_rumble_on || !SDL_GameControllerHasRumble(g_pad)) return 0;
    return SDL_GameControllerRumble(g_pad, 0xC000, 0x6000, 350) == 0;
}

/* ---------- tests ---------- */
/* one NES frame with these buttons, no pacing (for the test program) */
EXPORT void eng_test_frame(int buttons) { if (g_in_game && g_game_ok) run_one_frame((uint8_t)buttons); }
EXPORT const uint32_t *eng_test_nes_picture(void) { return nes_framebuffer(); }
