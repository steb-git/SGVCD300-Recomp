/* recomp_rt.c - see recomp_rt.h */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp_rt.h"
#include "recomp.h"
#include "nes.h"
#include "nes_cpu.h"
#include "pack.h"

#define RRT_VERSION 1   /* bump when recomp.c's output changes: old objects are rebuilt */
#if defined(_M_IX86)
#define RRT_ARCH "x86"
#elif defined(_M_ARM64)
#define RRT_ARCH "arm64"
#else
#define RRT_ARCH "x64"
#endif

/* ---- libtcc.dll, loaded by hand so a missing DLL only means "no recompiled code" */
typedef struct TCCState TCCState;
typedef void TCCErrorFunc(void *opaque, const char *msg);
static struct {
    TCCState *(*new_)(void);
    void (*del)(TCCState *);
    void (*set_error_func)(TCCState *, void *, TCCErrorFunc *);
    int (*set_options)(TCCState *, const char *);
    int (*set_output_type)(TCCState *, int);
    int (*compile_string)(TCCState *, const char *);
    int (*add_file)(TCCState *, const char *);
    int (*add_symbol)(TCCState *, const char *, const void *);
    int (*output_file)(TCCState *, const char *);
    int (*relocate)(TCCState *);
    void *(*get_symbol)(TCCState *, const char *);
    void (*set_lib_path)(TCCState *, const char *);
} T;
enum { TCC_OUTPUT_MEMORY = 1, TCC_OUTPUT_OBJ = 3 };   /* values from libtcc.h */
static int g_tried, g_ok;
static char g_err[512];
static char g_libdir[MAX_PATH * 2];

static void on_error(void *o, const char *msg) { (void)o; snprintf(g_err, sizeof g_err, "%s", msg); }
const char *rrt_last_error(void) { return g_err; }

static wchar_t g_tcc_dir[MAX_PATH * 2];
void rrt_set_tcc_dir(const wchar_t *dir) { _snwprintf(g_tcc_dir, MAX_PATH * 2, L"%s\\", dir); }

int rrt_available(void) {
    if (g_tried) return g_ok;
    g_tried = 1;
    wchar_t path[MAX_PATH * 2], probe[MAX_PATH * 2]; HMODULE self = NULL;
    /* next to the program (or engine.dll) first: a TinyCC put there replaces any built-in copy (LGPL) */
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)(void *)rrt_available, &self);
    DWORD n = GetModuleFileNameW(self, path, MAX_PATH * 2);
    wchar_t *slash = n ? wcsrchr(path, L'\\') : NULL;
    if (!slash) { snprintf(g_err, sizeof g_err, "program folder not found"); return 0; }
    slash[1] = 0;
    {   /* the .exe's own folder wins (a .NET single file runs engine.dll from where it unpacked itself) */
        wchar_t exe[MAX_PATH * 2];
        DWORD m = GetModuleFileNameW(NULL, exe, MAX_PATH * 2);
        wchar_t *es = m ? wcsrchr(exe, L'\\') : NULL;
        if (es) {
            es[1] = 0;
            _snwprintf(probe, MAX_PATH * 2, L"%slibtcc.dll", exe);
            if (GetFileAttributesW(probe) != INVALID_FILE_ATTRIBUTES) wcscpy_s(path, MAX_PATH * 2, exe);
        }
    }
    _snwprintf(probe, MAX_PATH * 2, L"%slibtcc.dll", path);
    if (GetFileAttributesW(probe) == INVALID_FILE_ATTRIBUTES && g_tcc_dir[0]) wcscpy_s(path, MAX_PATH * 2, g_tcc_dir);
    {   /* TinyCC finds include\ and lib\ through this; it opens files with the ANSI API */
        wchar_t sh[MAX_PATH * 2];
        if (GetShortPathNameW(path, sh, MAX_PATH * 2)) WideCharToMultiByte(CP_ACP, 0, sh, -1, g_libdir, sizeof g_libdir, NULL, NULL);
        else WideCharToMultiByte(CP_ACP, 0, path, -1, g_libdir, sizeof g_libdir, NULL, NULL);
        g_libdir[sizeof g_libdir - 1] = 0;
    }
    wcscat_s(path, MAX_PATH * 2, L"libtcc.dll");
    HMODULE h = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!h) { snprintf(g_err, sizeof g_err, "libtcc.dll not found next to the program"); return 0; }
#define GET(f, name) *(FARPROC *)&T.f = GetProcAddress(h, name); if (!T.f) { snprintf(g_err, sizeof g_err, "libtcc.dll lacks %s", name); return 0; }
    GET(new_, "tcc_new") GET(del, "tcc_delete") GET(set_error_func, "tcc_set_error_func")
    GET(set_options, "tcc_set_options") GET(set_output_type, "tcc_set_output_type")
    GET(compile_string, "tcc_compile_string") GET(add_file, "tcc_add_file") GET(add_symbol, "tcc_add_symbol")
    GET(output_file, "tcc_output_file") GET(relocate, "tcc_relocate") GET(get_symbol, "tcc_get_symbol")
    GET(set_lib_path, "tcc_set_lib_path")
    g_ok = 1;
    return 1;
}

/* TinyCC opens files with the ANSI API: use the 8.3 form of the folder if the name has other characters */
static int ansi_path(const wchar_t *w, char *out, size_t n) {
    wchar_t sh[MAX_PATH * 2];
    BOOL lossy = FALSE;
    if (WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, w, -1, out, (int)n, NULL, &lossy) && !lossy) return 0;
    if (!GetShortPathNameW(w, sh, MAX_PATH * 2)) return -1;
    lossy = FALSE;
    if (!WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, sh, -1, out, (int)n, NULL, &lossy) || lossy) return -1;
    return 0;
}

static TCCState *tcc_start(int type) {
    TCCState *s = T.new_();
    if (!s) return NULL;
    T.set_error_func(s, NULL, on_error);
    T.set_lib_path(s, g_libdir);
    if (type == TCC_OUTPUT_OBJ) T.set_options(s, "-nostdlib");   /* linking in memory uses lib\libtcc1.a */
    T.set_output_type(s, type);
    return s;
}

/* ---- files of a game */
static void game_id(const uint8_t *prg, size_t n, char out[17]) {
    uint8_t h[32]; pack_sha256(prg, n, h);
    for (int i = 0; i < 8; i++) sprintf(out + i * 2, "%02x", h[i]);
}
static void make_dir(const wchar_t *dir) {
    wchar_t d[MAX_PATH * 2];
    _snwprintf(d, MAX_PATH * 2, L"%s", dir);
    for (wchar_t *p = d + 3; *p; p++) if (*p == L'\\' || *p == L'/') { wchar_t c = *p; *p = 0; CreateDirectoryW(d, NULL); *p = c; }
    CreateDirectoryW(d, NULL);
}
static void file_name(wchar_t *out, const wchar_t *dir, const char *id, const char *ext) {
    _snwprintf(out, MAX_PATH * 2, L"%s\\%hs%hs", dir, id, ext);
}
static uint8_t *read_all(const wchar_t *path, size_t want) {
    FILE *f = _wfopen(path, L"rb");
    uint8_t *b = (uint8_t *)calloc(want ? want : 1, 1);
    if (f && b) { fread(b, 1, want, f); }
    if (f) fclose(f);
    return b;
}
static int write_all(const wchar_t *path, const uint8_t *d, size_t n) {
    wchar_t tmp[MAX_PATH * 2 + 8]; _snwprintf(tmp, MAX_PATH * 2 + 8, L"%s.tmp", path);
    FILE *f = _wfopen(tmp, L"wb");
    if (!f) return -1;
    size_t w = fwrite(d, 1, n, f);
    if (fclose(f) != 0 || w != n) { DeleteFileW(tmp); return -1; }
    return MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
}

static char g_last_name[64]; static size_t g_last_obj, g_last_c;
void rrt_last_build(char *name, size_t name_size, size_t *obj_bytes, size_t *c_bytes) {
    if (name && name_size) snprintf(name, name_size, "%s", g_last_name);
    if (obj_bytes) *obj_bytes = g_last_obj;
    if (c_bytes) *c_bytes = g_last_c;
}

static int build_obj(const wchar_t *obj, const uint8_t *prg, size_t size, int banked, const uint8_t *map) {
    int n = 0;
    g_last_name[0] = 0; g_last_obj = g_last_c = 0;
    {   const wchar_t *b = wcsrchr(obj, L'\\'); b = b ? b + 1 : obj;
        WideCharToMultiByte(CP_UTF8, 0, b, -1, g_last_name, sizeof g_last_name, NULL, NULL); }
    char *src = recomp_generate(prg, size, banked, map, size, &n);
    if (!src) { snprintf(g_err, sizeof g_err, "this game's layout cannot be translated"); return -1; }
    g_last_c = strlen(src);
    wchar_t tmpw[MAX_PATH * 2 + 8]; _snwprintf(tmpw, MAX_PATH * 2 + 8, L"%s.tmp", obj);
    char tmpa[MAX_PATH * 2];
    int rc = -1;
    TCCState *s = NULL;
    if (ansi_path(obj, tmpa, sizeof tmpa) != 0) {   /* the file may not exist yet: convert its folder */
        wchar_t d[MAX_PATH * 2]; _snwprintf(d, MAX_PATH * 2, L"%s", obj);
        wchar_t *sl = wcsrchr(d, L'\\'); if (!sl) goto out;
        *sl = 0;
        char da[MAX_PATH * 2]; if (ansi_path(d, da, sizeof da) != 0) { snprintf(g_err, sizeof g_err, "folder name not usable"); goto out; }
        char fa[64]; WideCharToMultiByte(CP_ACP, 0, sl + 1, -1, fa, sizeof fa, NULL, NULL);
        snprintf(tmpa, sizeof tmpa, "%s\\%s", da, fa);
    }
    strcat_s(tmpa, sizeof tmpa, ".tmp");
    s = tcc_start(TCC_OUTPUT_OBJ);
    if (!s) goto out;
    if (T.compile_string(s, src) != 0) goto out;
    if (T.output_file(s, tmpa) != 0) goto out;
    T.del(s); s = NULL;
    if (!MoveFileExW(tmpw, obj, MOVEFILE_REPLACE_EXISTING)) { snprintf(g_err, sizeof g_err, "could not save the compiled game"); goto out; }
    {   WIN32_FILE_ATTRIBUTE_DATA fa;
        if (GetFileAttributesExW(obj, GetFileExInfoStandard, &fa)) g_last_obj = fa.nFileSizeLow; }
    rc = n;
out:
    if (s) T.del(s);
    if (rc < 0) DeleteFileW(tmpw);
    free(src);
    return rc;
}

int rrt_build(const wchar_t *dir, const uint8_t *prg, size_t prg_size, int banked) {
    if (!rrt_available()) return -1;
    char id[17]; game_id(prg, prg_size, id);
    wchar_t obj[MAX_PATH * 2], mapf[MAX_PATH * 2];
    char ext[32]; snprintf(ext, sizeof ext, "-%s-v%d.o", RRT_ARCH, RRT_VERSION);
    make_dir(dir);
    file_name(obj, dir, id, ext); file_name(mapf, dir, id, ".map");
    uint8_t *map = read_all(mapf, prg_size);   /* zeros if there is none yet */
    int n = build_obj(obj, prg, prg_size, banked, map);
    free(map);
    return n;
}

/* ---- the running game */
static TCCState *g_state;
static uint8_t *g_map; static size_t g_map_size;
static wchar_t g_dir[MAX_PATH * 2], g_mapf[MAX_PATH * 2], g_obj[MAX_PATH * 2];
static const uint8_t *g_prg; static size_t g_prg_size; static int g_banked, g_instr;

static nes_native_fn link_obj(const wchar_t *obj) {
    char a[MAX_PATH * 2];
    if (ansi_path(obj, a, sizeof a) != 0) { snprintf(g_err, sizeof g_err, "folder name not usable"); return NULL; }
    TCCState *s = tcc_start(TCC_OUTPUT_MEMORY);
    if (!s) return NULL;
    if (T.add_file(s, a) != 0) { T.del(s); return NULL; }
    T.add_symbol(s, "g_cpu", &g_cpu); T.add_symbol(s, "g_ram", g_ram);
    T.add_symbol(s, "nes_read", (const void *)nes_read); T.add_symbol(s, "nes_write", (const void *)nes_write);
    T.add_symbol(s, "nes_native_step", (const void *)nes_native_step);
    T.add_symbol(s, "nes_native_step_c", (const void *)nes_native_step_c);
    T.add_symbol(s, "nes_prg_slot_offset", (const void *)nes_prg_slot_offset);
    if (T.relocate(s) < 0) { T.del(s); return NULL; }
    int (*layout)(void) = (int (*)(void))T.get_symbol(s, "game_layout");
    nes_native_fn fn = (nes_native_fn)T.get_symbol(s, "game_native");
    if (!layout || !fn || layout() != RECOMP_LAYOUT) {
        snprintf(g_err, sizeof g_err, "compiled game does not match this program");
        T.del(s); return NULL;
    }
    g_state = s;
    return fn;
}

static int count_map(void) { int c = 0; for (size_t i = 0; i < g_map_size; i++) c += g_map[i] != 0; return c; }

int rrt_game_start(const wchar_t *dir, const uint8_t *prg, size_t prg_size, int banked, char *note, size_t note_size) {
    rrt_game_stop();
    g_err[0] = 0;
    if (note && note_size) note[0] = 0;
    if (!rrt_available()) { if (note) snprintf(note, note_size, "no recompiler (%s)", g_err); return 0; }
    char id[17]; game_id(prg, prg_size, id);
    char ext[32]; snprintf(ext, sizeof ext, "-%s-v%d.o", RRT_ARCH, RRT_VERSION);
    _snwprintf(g_dir, MAX_PATH * 2, L"%s", dir);
    file_name(g_obj, dir, id, ext); file_name(g_mapf, dir, id, ".map");
    g_prg = prg; g_prg_size = prg_size; g_banked = banked;
    g_map = read_all(g_mapf, prg_size); g_map_size = g_map ? prg_size : 0;
    int built = 0;
    if (GetFileAttributesW(g_obj) == INVALID_FILE_ATTRIBUTES) {
        make_dir(dir);
        if (build_obj(g_obj, prg, prg_size, banked, g_map) < 0) {
            if (note) snprintf(note, note_size, "not recompiled (%s)", g_err);
            nes_set_learn(g_map, (uint32_t)g_map_size);
            return 0;
        }
        built = 1;
    }
    nes_native_fn fn = link_obj(g_obj);
    if (!fn && !built) {   /* an old or damaged object: make it again once */
        if (build_obj(g_obj, prg, prg_size, banked, g_map) >= 0) fn = link_obj(g_obj);
    }
    nes_set_learn(g_map, (uint32_t)g_map_size);
    if (!fn) { if (note) snprintf(note, note_size, "not recompiled (%s)", g_err); return 0; }
    nes_set_native(fn);
    nes_set_decode_cache(1);
    g_instr = -1;
    if (note) snprintf(note, note_size, "recompiled%s, %d learned starts", built ? " now" : "", count_map());
    return 1;
}

int rrt_game_instructions(void) { return g_state ? 1 : 0; }

void rrt_game_stop(void) {
    nes_set_native(NULL);
    uint32_t learned = nes_learn_new();
    nes_set_learn(NULL, 0);
    if (g_state) { T.del(g_state); g_state = NULL; }
    if (g_map && learned) {   /* the game ran code the object lacked: keep it and recompile for next time */
        if (write_all(g_mapf, g_map, g_map_size) == 0)
            build_obj(g_obj, g_prg, g_prg_size, g_banked, g_map);
    }
    free(g_map); g_map = NULL; g_map_size = 0;
    g_prg = NULL;
}
