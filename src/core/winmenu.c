#include <stdio.h>
/* winmenu.c - a native Win32 menu bar on the SDL window. Menu clicks arrive as WM_COMMAND, which
 * SDL passes on as SDL_SYSWMEVENT (enabled in winmenu_attach). */
#include <SDL.h>
#include <SDL_syswm.h>
#include <windows.h>
#include "winmenu.h"
#include "filters.h"
#include "about.h"
#include <commctrl.h>
#include <shellapi.h>

static HWND g_hwnd;
static HMENU g_bar;
static int g_last_in_game = -1, g_last_filter = -1, g_last_rumble = -1, g_last_full = -1;
static int g_shown = 1;

int winmenu_attach(SDL_Window *win) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(win, &info) || info.subsystem != SDL_SYSWM_WINDOWS) return -1;
    g_hwnd = info.info.win.window;

    HMENU game = CreatePopupMenu();
    AppendMenuA(game, MF_STRING, CMD_HOME, "&Home (back to the game menu)\tSelect + B");
    AppendMenuA(game, MF_STRING, CMD_RESET, "&Reset game\tStart + Select");
    AppendMenuA(game, MF_SEPARATOR, 0, NULL);
#ifdef BYOD
    AppendMenuA(game, MF_STRING, CMD_DISC, "&Disc... (your imported disc, import log)");
    AppendMenuA(game, MF_SEPARATOR, 0, NULL);
#endif
    AppendMenuA(game, MF_STRING, CMD_EXIT, "E&xit\tEsc");

    HMENU shader = CreatePopupMenu();
    for (int i = 0; i < FILTER_COUNT; i++) AppendMenuA(shader, MF_STRING, CMD_FILTER0 + i, filter_name(i));
    HMENU video = CreatePopupMenu();
    AppendMenuA(video, MF_STRING, CMD_FULLSCREEN, "&Fullscreen (windowed)\tF11 or Alt+Enter");
    AppendMenuA(video, MF_SEPARATOR, 0, NULL);
    AppendMenuA(video, MF_POPUP, (UINT_PTR)shader, "&Shader (pixel smoothing)");

    HMENU controls = CreatePopupMenu();
    AppendMenuA(controls, MF_STRING, CMD_PADS, "&Check for controllers...");
    AppendMenuA(controls, MF_STRING, CMD_RUMBLE, "&Rumble");
    AppendMenuA(controls, MF_SEPARATOR, 0, NULL);
    AppendMenuA(controls, MF_STRING, CMD_SHOW_CONTROLS, "&Show controls...");

    g_bar = CreateMenu();
    AppendMenuA(g_bar, MF_POPUP, (UINT_PTR)game, "&Game");
    AppendMenuA(g_bar, MF_POPUP, (UINT_PTR)video, "&View");
    AppendMenuA(g_bar, MF_POPUP, (UINT_PTR)controls, "&Controls");
    HMENU help = CreatePopupMenu();
    AppendMenuA(help, MF_STRING, CMD_ABOUT, "&About SGVCD300...");
    AppendMenuA(g_bar, MF_POPUP, (UINT_PTR)help, "&Help");
    if (!SetMenu(g_hwnd, g_bar)) return -1;

    /* the menu bar takes its height from the picture; set the size again so the picture stays whole
     * (SDL counts the menu bar when it sizes a window that has one) */
    int w, h;
    SDL_GetWindowSize(win, &w, &h);
    SDL_SetWindowSize(win, w, h);
    SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_EventState(SDL_SYSWMEVENT, SDL_ENABLE);
    return 0;
}

void *winmenu_hwnd(void) { return g_hwnd; }

int winmenu_command(const SDL_Event *e) {
    if (e->type != SDL_SYSWMEVENT || !e->syswm.msg || e->syswm.msg->subsystem != SDL_SYSWM_WINDOWS) return CMD_NONE;
    if (e->syswm.msg->msg.win.msg != WM_COMMAND || HIWORD(e->syswm.msg->msg.win.wParam) != 0) return CMD_NONE;
    return LOWORD(e->syswm.msg->msg.win.wParam);
}

void winmenu_show(int show) {
    if (!g_bar || show == g_shown) return;
    SetMenu(g_hwnd, show ? g_bar : NULL);
    g_shown = show;
}

void winmenu_sync(int in_game, int filter, int rumble, int fullscreen) {
    if (!g_bar) return;
    if (in_game == g_last_in_game && filter == g_last_filter && rumble == g_last_rumble && fullscreen == g_last_full) return;
    g_last_in_game = in_game; g_last_filter = filter; g_last_rumble = rumble; g_last_full = fullscreen;
    CheckMenuItem(g_bar, CMD_FULLSCREEN, MF_BYCOMMAND | (fullscreen ? MF_CHECKED : MF_UNCHECKED));
    UINT state = MF_BYCOMMAND | (in_game ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(g_bar, CMD_HOME, state);
    EnableMenuItem(g_bar, CMD_RESET, state);
    CheckMenuRadioItem(g_bar, CMD_FILTER0, CMD_FILTER0 + FILTER_COUNT - 1, CMD_FILTER0 + filter, MF_BYCOMMAND);
    CheckMenuItem(g_bar, CMD_RUMBLE, MF_BYCOMMAND | (rumble ? MF_CHECKED : MF_UNCHECKED));
    if (g_shown) DrawMenuBar(g_hwnd);
}


/* The program is a window program (no console window opens). When it is started from a command prompt
 * for a test run (--shot, --test, --autoplay ...), print to that prompt: use the parent's console if the
 * output is not already redirected to a file or pipe. */
void winmenu_attach_console(void) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN) return;   /* redirected: fine */
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;
    FILE *f;
    freopen_s(&f, "CONOUT$", "w", stdout);
    freopen_s(&f, "CONOUT$", "w", stderr);
}

/* ---------- Help > About ---------- */
const char *winmenu_about_text(const char *edition) {
    static char t[1024];
    snprintf(t, sizeof t, "%s %s, %s edition\n%s\n\nBy %s\nProject page: %s\n%s. %s.\nUses SDL2 (zlib license) and TinyCC (GNU LGPL 2.1, recompiles the games on this PC; see THIRD_PARTY_NOTICES.txt).\n%s",
             SGV_NAME, SGV_VERSION, edition, SGV_SUMMARY, SGV_AUTHOR, SGV_REPO_URL, SGV_LICENSE, SGV_COPYRIGHT, SGV_DISCLAIMER);
    return t;
}

static HRESULT CALLBACK about_cb(HWND h, UINT msg, WPARAM wp, LPARAM lp, LONG_PTR ref) {
    (void)h; (void)wp; (void)ref;
    if (msg == TDN_HYPERLINK_CLICKED) ShellExecuteW(NULL, L"open", (LPCWSTR)lp, NULL, NULL, SW_SHOWNORMAL);
    return S_OK;
}

typedef HRESULT (WINAPI *task_dialog_fn)(const TASKDIALOGCONFIG *, int *, int *, BOOL *);

void winmenu_about(const char *edition) {
    /* the task dialog needs common controls 6 (in both programs' manifests); otherwise a plain box */
    HMODULE cc = GetModuleHandleW(L"comctl32.dll");
    if (!cc) cc = LoadLibraryW(L"comctl32.dll");
    task_dialog_fn td = cc ? (task_dialog_fn)(void *)GetProcAddress(cc, "TaskDialogIndirect") : NULL;
    HWND parent = g_hwnd;
    if (!td) { MessageBoxA(parent, winmenu_about_text(edition), "About SGVCD300", MB_OK | MB_ICONINFORMATION); return; }
    wchar_t title[128], content[768], footer[256], expanded[512], ed[64];
    MultiByteToWideChar(CP_UTF8, 0, edition, -1, ed, 64);
    _snwprintf_s(title, 128, _TRUNCATE, L"%hs %hs", SGV_NAME, SGV_VERSION);
    _snwprintf_s(content, 768, _TRUNCATE, L"%s edition\n%hs\n\nBy %hs\nProject page: <a href=\"%hs\">%hs</a>",
                 ed, SGV_SUMMARY, SGV_AUTHOR, SGV_REPO_URL, SGV_REPO_URL);
    _snwprintf_s(footer, 256, _TRUNCATE, L"%hs. %hs.", SGV_LICENSE, SGV_COPYRIGHT);
    _snwprintf_s(expanded, 512, _TRUNCATE, L"Uses SDL2 (zlib license) and TinyCC (GNU LGPL 2.1, recompiles the games on this PC; see THIRD_PARTY_NOTICES.txt).\n%hs", SGV_DISCLAIMER);
    TASKDIALOGCONFIG cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.cbSize = sizeof cfg;
    cfg.hwndParent = parent;
    cfg.hInstance = GetModuleHandleW(NULL);
    cfg.dwFlags = TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    cfg.dwCommonButtons = TDCBF_OK_BUTTON;
    cfg.pszWindowTitle = L"About SGVCD300";
    HICON icon = LoadIconW(cfg.hInstance, MAKEINTRESOURCEW(1));
    if (icon) { cfg.dwFlags |= TDF_USE_HICON_MAIN; cfg.hMainIcon = icon; }
    else cfg.pszMainIcon = TD_INFORMATION_ICON;
    cfg.pszMainInstruction = title;
    cfg.pszContent = content;
    cfg.pszExpandedInformation = expanded;
    cfg.pszExpandedControlText = L"Hide credits";
    cfg.pszCollapsedControlText = L"Credits";
    cfg.pszFooter = footer;
    cfg.pfCallback = about_cb;
    if (FAILED(td(&cfg, NULL, NULL, NULL)))
        MessageBoxA(parent, winmenu_about_text(edition), "About SGVCD300", MB_OK | MB_ICONINFORMATION);
}