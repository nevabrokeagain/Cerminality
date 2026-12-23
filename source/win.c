/* Cerminality, an unofficial Windows port of kitty (https://github.com/kovidgoyal/kitty)
 * Copyright (C) 2026 the Cerminality authors
 * Based on kitty, Copyright (C) Kovid Goyal <kovid at kovidgoyal.net>
 * SPDX-License-Identifier: GPL-3.0-only */
/* Cerminality: Win32 frontend. ConPTY, tabs, kitty.conf, input, and an OpenGL 1.1
 * renderer with a GDI rasterized glyph atlas. GPL-3.0. */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION 0x0A000006
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <imm.h>
#include <shellapi.h>
#include <GL/gl.h>
#include <process.h>
#include "term.h"
#include "kitty/charsets.h"
#include "kitty/keys.h"

#ifndef PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE
#define PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE 0x00020016
#endif
#define WM_APP_DATA (WM_APP + 1)
#define WM_APP_EXIT (WM_APP + 2)
#define TIMER_BLINK 1
#define TIMER_RENDER 2
#define ATLAS 2048
#define MAX_TABS 64
#define MAX_PENDING (4u << 20)
#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* ================================ utilities ================================ */
static void
die(const wchar_t *what) {
    wchar_t b[512];
    wsprintfW(b, L"%s\n(error %lu)", what, GetLastError());
    MessageBoxW(NULL, b, L"Cerminality", MB_ICONERROR);
    ExitProcess(1);
}

static void *
xalloc(size_t n) {
    void *p = calloc(1, n ? n : 1);
    if (!p) die(L"Out of memory");
    return p;
}

static wchar_t *
wide(const char *s, int n) {
    const int k = MultiByteToWideChar(CP_UTF8, 0, s, n, NULL, 0);
    wchar_t *w = xalloc(((size_t)k + 1) * sizeof *w);
    MultiByteToWideChar(CP_UTF8, 0, s, n, w, k);
    return w;
}

static char *
narrow(const wchar_t *w, int n) {
    const int k = WideCharToMultiByte(CP_UTF8, 0, w, n, NULL, 0, NULL, NULL);
    char *s = xalloc((size_t)k + 1);
    WideCharToMultiByte(CP_UTF8, 0, w, n, s, k, NULL, NULL);
    return s;
}

/* ================================= config ================================== */
typedef enum {
    ACT_NONE, ACT_COPY, ACT_PASTE, ACT_LINE_UP, ACT_LINE_DOWN, ACT_PAGE_UP, ACT_PAGE_DOWN, ACT_HOME, ACT_END, ACT_PROMPT, ACT_NEW_TAB, ACT_CLOSE_TAB,
    ACT_NEXT_TAB, ACT_PREV_TAB, ACT_TAB_FWD, ACT_TAB_BACK, ACT_GOTO_TAB, ACT_FONT, ACT_FULLSCREEN, ACT_MAXIMIZE, ACT_NEW_WINDOW, ACT_EDIT_CONF, ACT_RELOAD,
    ACT_RESET, ACT_QUIT
} Action;
typedef struct {
    uint32_t key;
    int mods;
    Action act;
    float arg;
} Binding;

static struct {
    TermConfig t;
    char font[LF_FACESIZE * 4], shell[1024], term[64];
    float font_size, opacity, padding, wheel, blink, blink_stop;
    int width, height, tab_min;
    bool width_cells, height_cells, copy_on_select, tab_top;
    uint32_t sel_fg, sel_bg, tab_afg, tab_abg, tab_ifg, tab_ibg;
    int kitty_mod;
    Binding *map;
    int nmap;
} C;
static wchar_t conf_path[MAX_PATH * 2];

static const struct {
    const char *name;
    uint32_t key;
} key_names[] = {
    {"enter", GLFW_FKEY_ENTER}, {"return", GLFW_FKEY_ENTER}, {"escape", GLFW_FKEY_ESCAPE}, {"esc", GLFW_FKEY_ESCAPE}, {"tab", GLFW_FKEY_TAB},
    {"backspace", GLFW_FKEY_BACKSPACE}, {"insert", GLFW_FKEY_INSERT}, {"delete", GLFW_FKEY_DELETE}, {"left", GLFW_FKEY_LEFT}, {"right", GLFW_FKEY_RIGHT},
    {"up", GLFW_FKEY_UP}, {"down", GLFW_FKEY_DOWN}, {"page_up", GLFW_FKEY_PAGE_UP}, {"page_down", GLFW_FKEY_PAGE_DOWN}, {"home", GLFW_FKEY_HOME},
    {"end", GLFW_FKEY_END}, {"space", ' '}, {"plus", '+'}, {"minus", '-'}, {"equal", '='}, {"comma", ','}, {"period", '.'}, {"slash", '/'},
    {"kp_add", GLFW_FKEY_KP_ADD}, {"kp_subtract", GLFW_FKEY_KP_SUBTRACT}, {"kp_enter", GLFW_FKEY_KP_ENTER},
};

static const struct {
    const char *name;
    Action act;
} act_names[] = {
    {"no_op", ACT_NONE}, {"copy_to_clipboard", ACT_COPY}, {"paste_from_clipboard", ACT_PASTE}, {"paste_from_selection", ACT_PASTE},
    {"scroll_line_up", ACT_LINE_UP}, {"scroll_line_down", ACT_LINE_DOWN}, {"scroll_page_up", ACT_PAGE_UP}, {"scroll_page_down", ACT_PAGE_DOWN},
    {"scroll_home", ACT_HOME}, {"scroll_end", ACT_END}, {"scroll_to_prompt", ACT_PROMPT}, {"new_tab", ACT_NEW_TAB}, {"close_tab", ACT_CLOSE_TAB},
    {"close_window", ACT_CLOSE_TAB}, {"next_tab", ACT_NEXT_TAB}, {"previous_tab", ACT_PREV_TAB}, {"move_tab_forward", ACT_TAB_FWD},
    {"move_tab_backward", ACT_TAB_BACK}, {"goto_tab", ACT_GOTO_TAB}, {"change_font_size", ACT_FONT}, {"toggle_fullscreen", ACT_FULLSCREEN},
    {"toggle_maximized", ACT_MAXIMIZE}, {"new_os_window", ACT_NEW_WINDOW}, {"edit_config_file", ACT_EDIT_CONF}, {"load_config_file", ACT_RELOAD},
    {"clear_terminal", ACT_RESET}, {"quit", ACT_QUIT},
};

static bool
parse_keys(char *s, uint32_t *key, int *mods) {
    *mods = 0;
    for (;;) {
        char *plus = strchr(s + (*s == '+'), '+');
        if (!plus) break;
        *plus = 0;
        if (!strcmp(s, "ctrl") || !strcmp(s, "control")) *mods |= GLFW_MOD_CONTROL;
        else if (!strcmp(s, "shift")) *mods |= GLFW_MOD_SHIFT;
        else if (!strcmp(s, "alt") || !strcmp(s, "opt")) *mods |= GLFW_MOD_ALT;
        else if (!strcmp(s, "super") || !strcmp(s, "cmd")) *mods |= GLFW_MOD_SUPER;
        else if (!strcmp(s, "kitty_mod")) *mods |= C.kitty_mod;
        else return false;
        s = plus + 1;
    }
    for (int i = 0; i < COUNT(key_names); i++)
        if (!strcmp(s, key_names[i].name)) return *key = key_names[i].key, true;
    int f = 0;
    if (s[0] == 'f' && s[1] && (f = atoi(s + 1)) >= 1 && f <= 24) return *key = GLFW_FKEY_F1 + (uint32_t)f - 1, true;
    if (!s[0] || s[1]) return false;
    *key = (uint32_t)(s[0] >= 'A' && s[0] <= 'Z' ? s[0] + 32 : s[0]);
    return true;
}

static void
add_map(const char *spec) {
    char keys[128], name[64], a1[32] = "", a2[32] = "";
    if (sscanf(spec, "%127s %63s %31s %31s", keys, name, a1, a2) < 2) return;
    Binding b = {0};
    if (!parse_keys(keys, &b.key, &b.mods)) return;
    int i = 0;
    while (i < COUNT(act_names) && strcmp(name, act_names[i].name)) i++;
    if (i == COUNT(act_names)) return; /* an action this port does not have */
    b.act = act_names[i].act;
    b.arg = (float)atof(b.act == ACT_FONT ? a2 : a1);
    if (b.act == ACT_FONT && (a2[0] == '+' || a2[0] == '-')) b.mods |= 1 << 16; /* relative */
    for (i = 0; i < C.nmap; i++)
        if (C.map[i].key == b.key && (C.map[i].mods & 0xffff) == (b.mods & 0xffff)) break;
    if (i == C.nmap) {
        Binding *p = realloc(C.map, sizeof(Binding) * (size_t)(C.nmap + 1));
        if (!p) return;
        C.map = p;
        C.nmap++;
    }
    C.map[i] = b;
}

static void
conf_defaults(void) {
    static const uint32_t base[16] = {0x000000, 0xcc0403, 0x19cb00, 0xcecb00, 0x0d73cc, 0xcb1ed1, 0x0dcdcd, 0xdddddd,
                                      0x767676, 0xf2201f, 0x23fd00, 0xfffd00, 0x1a8fff, 0xfd28ff, 0x14ffff, 0xffffff};
    static const char *const maps[] = {
        "kitty_mod+c copy_to_clipboard", "kitty_mod+v paste_from_clipboard", "kitty_mod+s paste_from_selection", "shift+insert paste_from_selection",
        "kitty_mod+up scroll_line_up", "kitty_mod+k scroll_line_up", "kitty_mod+down scroll_line_down", "kitty_mod+j scroll_line_down",
        "kitty_mod+page_up scroll_page_up", "kitty_mod+page_down scroll_page_down", "kitty_mod+home scroll_home", "kitty_mod+end scroll_end",
        "kitty_mod+z scroll_to_prompt -1", "kitty_mod+x scroll_to_prompt 1", "kitty_mod+t new_tab", "kitty_mod+q close_tab", "kitty_mod+w close_window",
        "kitty_mod+right next_tab", "ctrl+tab next_tab", "kitty_mod+left previous_tab", "ctrl+shift+tab previous_tab", "kitty_mod+. move_tab_forward",
        "kitty_mod+, move_tab_backward", "kitty_mod+equal change_font_size all +2.0", "kitty_mod+plus change_font_size all +2.0",
        "kitty_mod+kp_add change_font_size all +2.0", "kitty_mod+minus change_font_size all -2.0", "kitty_mod+kp_subtract change_font_size all -2.0",
        "kitty_mod+backspace change_font_size all 0", "kitty_mod+f11 toggle_fullscreen", "kitty_mod+f10 toggle_maximized", "kitty_mod+n new_os_window",
        "kitty_mod+f2 edit_config_file", "kitty_mod+f5 load_config_file", "kitty_mod+delete clear_terminal reset active",
    };
    free(C.map);
    memset(&C, 0, sizeof C);
    memcpy(C.t.palette, base, sizeof base);
    for (int i = 0; i < 216; i++) {
        const int r = i / 36, g = i / 6 % 6, b = i % 6;
        C.t.palette[16 + i] = (uint32_t)((r ? r * 40 + 55 : 0) << 16 | (g ? g * 40 + 55 : 0) << 8 | (b ? b * 40 + 55 : 0));
    }
    for (int i = 0; i < 24; i++) C.t.palette[232 + i] = (uint32_t)(8 + i * 10) * 0x010101u;
    C.t.fg = 0xdddddd, C.t.bg = 0x000000, C.t.cursor = 0xcccccc, C.t.cursor_text = 0x111111;
    C.t.cursor_shape = CUR_BLOCK, C.t.scrollback = 2000, C.t.cursor_blink = true;
    C.sel_fg = 0x000000, C.sel_bg = 0xfffacd;
    C.tab_afg = 0x000000, C.tab_abg = 0xeeeeee, C.tab_ifg = 0x444444, C.tab_ibg = 0x999999;
    strcpy(C.font, "monospace"), strcpy(C.shell, "."), strcpy(C.term, "xterm-256color");
    C.font_size = 11, C.opacity = 1, C.wheel = 5, C.blink = -1, C.blink_stop = 15;
    C.width = 640, C.height = 400, C.tab_min = 2;
    C.kitty_mod = GLFW_MOD_CONTROL | GLFW_MOD_SHIFT;
    for (int i = 0; i < COUNT(maps); i++) add_map(maps[i]);
}

static UINT
blink_ms(void) {
    if (C.blink == 0) return 0;
    const UINT ms = C.blink > 0 ? (UINT)(C.blink * 1000) : GetCaretBlinkTime();
    return ms == INFINITE || !ms ? 0 : ms;
}

static bool
yes(const char *v) {
    return !strcmp(v, "yes") || !strcmp(v, "y") || !strcmp(v, "true") || !strcmp(v, "clipboard");
}

static void conf_file(const wchar_t *path, int depth);

static void
conf_line(char *s, const wchar_t *path, int depth) {
    while (*s == ' ' || *s == '\t') s++;
    if (!*s || *s == '#') return;
    char *v = s + strcspn(s, " \t");
    if (*v) *v++ = 0;
    v += strspn(v, " \t");
    for (size_t n = strlen(v); n && (v[n - 1] == ' ' || v[n - 1] == '\t'); n--) v[n - 1] = 0;
#define S(k) (!strcmp(s, k))
    int idx;
    if (sscanf(s, "color%d", &idx) == 1 && idx >= 0 && idx < 256) parse_color(v, &C.t.palette[idx]);
    else if S("foreground") parse_color(v, &C.t.fg);
    else if S("background") parse_color(v, &C.t.bg);
    else if S("cursor") parse_color(v, &C.t.cursor);
    else if S("cursor_text_color") parse_color(v, &C.t.cursor_text);
    else if S("selection_foreground") parse_color(v, &C.sel_fg);
    else if S("selection_background") parse_color(v, &C.sel_bg);
    else if S("active_tab_foreground") parse_color(v, &C.tab_afg);
    else if S("active_tab_background") parse_color(v, &C.tab_abg);
    else if S("inactive_tab_foreground") parse_color(v, &C.tab_ifg);
    else if S("inactive_tab_background") parse_color(v, &C.tab_ibg);
    else if S("cursor_shape") C.t.cursor_shape = !strcmp(v, "beam") ? CUR_BEAM : !strcmp(v, "underline") ? CUR_UNDERLINE : CUR_BLOCK;
    else if S("cursor_blink_interval") C.blink = (float)atof(v), C.t.cursor_blink = C.blink != 0;
    else if S("cursor_stop_blinking_after") C.blink_stop = (float)atof(v);
    else if S("scrollback_lines") C.t.scrollback = atoi(v) < 0 ? 100000 : atoi(v);
    else if S("font_family") {
        /* accept both "Name" and family="Name" */
        char *q = strstr(v, "family=");
        if (q) v = q + 7;
        if (*v == '"') v++, v[strcspn(v, "\"")] = 0;
        snprintf(C.font, sizeof C.font, "%s", strcmp(v, "auto") ? v : "monospace");
    } else if S("font_size") C.font_size = (float)atof(v);
    else if S("background_opacity") C.opacity = (float)atof(v);
    else if S("window_padding_width") C.padding = (float)atof(v);
    else if S("wheel_scroll_multiplier") C.wheel = (float)atof(v);
    else if S("copy_on_select") C.copy_on_select = yes(v);
    else if S("tab_bar_edge") C.tab_top = !strcmp(v, "top");
    else if S("tab_bar_min_tabs") C.tab_min = atoi(v);
    else if S("initial_window_width") C.width = atoi(v), C.width_cells = strchr(v, 'c') != NULL;
    else if S("initial_window_height") C.height = atoi(v), C.height_cells = strchr(v, 'c') != NULL;
    else if S("shell") snprintf(C.shell, sizeof C.shell, "%s", v);
    else if S("term") snprintf(C.term, sizeof C.term, "%s", v);
    else if S("clear_all_shortcuts") {
        if (yes(v)) C.nmap = 0;
    } else if S("kitty_mod") {
        char b[128];
        uint32_t k;
        const int old = C.kitty_mod;
        snprintf(b, sizeof b, "%s+a", v);
        if (parse_keys(b, &k, &C.kitty_mod))
            for (int i = 0; i < C.nmap; i++)
                if ((C.map[i].mods & 0xffff) == old) C.map[i].mods = (C.map[i].mods & ~0xffff) | C.kitty_mod;
    } else if S("map") add_map(v);
    else if (S("include") && depth < 8) {
        wchar_t p[MAX_PATH * 2], *rel = wide(v, -1), *slash;
        lstrcpynW(p, path, COUNT(p));
        const bool absolute = rel[0] == '\\' || rel[0] == '/' || (rel[0] && rel[1] == ':');
        slash = wcsrchr(p, L'\\');
        if (absolute) lstrcpynW(p, rel, COUNT(p));
        else if (slash) lstrcpynW(slash + 1, rel, (int)(COUNT(p) - (slash + 1 - p)));
        conf_file(p, depth + 1);
        free(rel);
    }
#undef S
}

static void
conf_file(const wchar_t *path, int depth) {
    FILE *f = _wfopen(path, L"rb");
    if (!f) return;
    char b[4096];
    bool first = true;
    while (fgets(b, sizeof b, f)) {
        b[strcspn(b, "\r\n")] = 0;
        conf_line(first && !strncmp(b, "\xef\xbb\xbf", 3) ? b + 3 : b, path, depth);
        first = false;
    }
    fclose(f);
}

static void
conf_load(void) {
    conf_defaults();
    if (!conf_path[0]) {
        static const wchar_t *const cand[] = {L"%KITTY_CONFIG_DIRECTORY%\\kitty.conf", L"%USERPROFILE%\\.config\\kitty\\kitty.conf", L"%APPDATA%\\kitty\\kitty.conf"};
        for (int i = 0; i < COUNT(cand); i++) {
            ExpandEnvironmentStringsW(cand[i], conf_path, COUNT(conf_path));
            if (GetFileAttributesW(conf_path) != INVALID_FILE_ATTRIBUTES) break;
        }
    }
    conf_file(conf_path, 0);
    if (!(C.font_size >= 4 && C.font_size <= 200)) C.font_size = 11;
    if (!(C.opacity >= 0 && C.opacity <= 1)) C.opacity = 1;
    if (!(C.padding >= 0 && C.padding < 500)) C.padding = 0;
}

/* ================================= conpty ================================== */
typedef struct {
    char *p;
    size_t n, cap;
} Buf;
typedef struct Tab {
    int id;
    Term *term;
    HPCON pc;
    HANDLE in, out, proc, wait, reader, writer;
    CRITICAL_SECTION lock;
    CONDITION_VARIABLE rcv, wcv;
    Buf rx, tx;
    bool posted, closing, exited;
    char title[256];
    ULONGLONG sync_since;
} Tab;

static HWND hwnd;
static Tab *tabs[MAX_TABS];
static int ntabs, active;
static bool hold;
static wchar_t *start_cmd, start_dir[MAX_PATH];

static HRESULT(WINAPI *pc_create)(COORD, HANDLE, HANDLE, DWORD, HPCON *);
static HRESULT(WINAPI *pc_resize)(HPCON, COORD);
static void(WINAPI *pc_close)(HPCON);

/* A conpty.dll + OpenConsole.exe next to cerminality.exe are preferred over the ones
 * in Windows, which on older versions drop the escape codes they do not know,
 * such as kitty graphics. */
static void
conpty_init(void) {
    wchar_t p[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(NULL, p, MAX_PATH);
    HMODULE m = NULL;
    wchar_t *slash = n ? wcsrchr(p, L'\\') : NULL;
    if (slash) {
        lstrcpyW(slash + 1, L"conpty.dll");
        m = LoadLibraryExW(p, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    }
    for (int pass = m ? 0 : 1; pass < 2 && !pc_create; pass++) {
        const HMODULE lib = pass ? GetModuleHandleW(L"kernel32.dll") : m;
#define GET(var, name)                                                     \
    do {                                                                   \
        FARPROC f = GetProcAddress(lib, "Conpty" name);                    \
        if (!f) f = GetProcAddress(lib, name);                             \
        memcpy(&var, &f, sizeof f);                                        \
    } while (0)
        GET(pc_create, "CreatePseudoConsole");
        GET(pc_resize, "ResizePseudoConsole");
        GET(pc_close, "ClosePseudoConsole");
#undef GET
        if (!pc_resize || !pc_close) pc_create = NULL;
    }
    if (!pc_create) die(L"This version of Windows has no ConPTY. Windows 10 1809 or newer is needed.");
}

static bool
buf_add(Buf *b, const char *s, size_t n) {
    if (b->n + n > b->cap) {
        const size_t cap = (b->n + n) * 2;
        char *p = realloc(b->p, cap);
        if (!p) return false;
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    return true;
}

static unsigned __stdcall
reader_thread(void *arg) {
    Tab *t = arg;
    static const DWORD chunk = 65536;
    char *b = malloc(chunk);
    DWORD n;
    while (b && ReadFile(t->out, b, chunk, &n, NULL) && n) {
        EnterCriticalSection(&t->lock);
        while (t->rx.n > MAX_PENDING && !t->closing) SleepConditionVariableCS(&t->rcv, &t->lock, INFINITE);
        if (!t->closing) {
            buf_add(&t->rx, b, n);
            if (!t->posted) t->posted = true, PostMessageW(hwnd, WM_APP_DATA, (WPARAM)t->id, 0);
        }
        LeaveCriticalSection(&t->lock); /* once closing, drain and discard: ClosePseudoConsole may wait for it */
    }
    free(b);
    return 0;
}

static unsigned __stdcall
writer_thread(void *arg) {
    Tab *t = arg;
    Buf b = {0};
    for (;;) {
        EnterCriticalSection(&t->lock);
        while (!t->tx.n && !t->closing) SleepConditionVariableCS(&t->wcv, &t->lock, INFINITE);
        const bool stop = t->closing;
        const Buf s = b;
        b = t->tx;
        t->tx = s;
        t->tx.n = 0;
        LeaveCriticalSection(&t->lock);
        if (stop) break;
        for (size_t o = 0; o < b.n;) {
            DWORD n = 0;
            if (!WriteFile(t->in, b.p + o, (DWORD)(b.n - o), &n, NULL) || !n) goto out;
            o += n;
        }
    }
out:
    free(b.p);
    return 0;
}

static void CALLBACK
on_exit_cb(void *arg, BOOLEAN timeout) {
    (void)timeout;
    PostMessageW(hwnd, WM_APP_EXIT, (WPARAM)((Tab *)arg)->id, 0);
}

static LONG reaping;
/* closing a pseudo console can block, so it does not happen on the UI thread */
static unsigned __stdcall
reaper_thread(void *arg) {
    Tab *t = arg;
    if (t->wait) UnregisterWaitEx(t->wait, INVALID_HANDLE_VALUE);
    if (t->pc) pc_close(t->pc);
    CloseHandle(t->in);
    if (WaitForSingleObject(t->reader, 5000) != WAIT_OBJECT_0) CancelSynchronousIo(t->reader), WaitForSingleObject(t->reader, INFINITE);
    if (WaitForSingleObject(t->writer, 1000) != WAIT_OBJECT_0) CancelSynchronousIo(t->writer), WaitForSingleObject(t->writer, INFINITE);
    CloseHandle(t->reader), CloseHandle(t->writer), CloseHandle(t->out), CloseHandle(t->proc);
    DeleteCriticalSection(&t->lock);
    free(t->rx.p), free(t->tx.p), free(t);
    InterlockedDecrement(&reaping);
    return 0;
}

static void
tab_write(void *ud, const char *s, size_t n) {
    Tab *t = ud;
    if (t->exited) return;
    EnterCriticalSection(&t->lock);
    buf_add(&t->tx, s, n);
    LeaveCriticalSection(&t->lock);
    WakeConditionVariable(&t->wcv);
}

static const wchar_t *
shell_command(void) {
    static wchar_t cmd[2048];
    if (start_cmd) return start_cmd;
    if (strcmp(C.shell, ".")) {
        wchar_t *w = wide(C.shell, -1);
        ExpandEnvironmentStringsW(w, cmd, COUNT(cmd));
        free(w);
        return cmd;
    }
    static const wchar_t *const cand[] = {L"pwsh.exe", L"powershell.exe", L"cmd.exe"};
    for (int i = 0; i < COUNT(cand); i++) {
        wchar_t p[MAX_PATH];
        const DWORD n = SearchPathW(NULL, cand[i], NULL, MAX_PATH, p, NULL);
        if (n && n < MAX_PATH) {
            wsprintfW(cmd, L"\"%s\"", p);
            return cmd;
        }
    }
    return L"cmd.exe";
}

static bool
tab_spawn(Tab *t) {
    HANDLE cin = NULL, cout = NULL;
    if (!CreatePipe(&cin, &t->in, NULL, 0) || !CreatePipe(&t->out, &cout, NULL, 0)) return false;
    const HRESULT hr = pc_create((COORD){(SHORT)t->term->cols, (SHORT)t->term->rows}, cin, cout, 0, &t->pc);
    CloseHandle(cin), CloseHandle(cout);
    if (FAILED(hr)) return SetLastError((DWORD)hr), false;
    SIZE_T sz = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &sz);
    STARTUPINFOEXW si = {.StartupInfo.cb = sizeof si};
    si.lpAttributeList = xalloc(sz);
    /* explicitly no std handles, or the child gets ours when we were started with redirection */
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    bool ok = InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &sz) &&
        UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, t->pc, sizeof t->pc, NULL, NULL);
    wchar_t *cmd = _wcsdup(shell_command()), *term = wide(C.term, -1), id[16];
    wsprintfW(id, L"%d", t->id);
    SetEnvironmentVariableW(L"TERM", term);
    SetEnvironmentVariableW(L"COLORTERM", L"truecolor");
    SetEnvironmentVariableW(L"KITTY_WINDOW_ID", id);
    PROCESS_INFORMATION pi = {0};
    if (ok)
        ok = CreateProcessW(NULL, cmd, NULL, NULL, FALSE, EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, NULL, start_dir[0] ? start_dir : NULL,
                            &si.StartupInfo, &pi);
    const DWORD err = GetLastError();
    free(cmd), free(term), free(si.lpAttributeList);
    if (ok) {
        CloseHandle(pi.hThread);
        t->proc = pi.hProcess;
    }
    return SetLastError(err), ok;
}

/* ================================= renderer ================================ */
typedef struct {
    float x, y, u, v;
    uint8_t c[4];
} Vtx;
typedef struct {
    Vtx *v;
    int n, cap;
} Batch;
typedef struct {
    uint32_t cp[1 + MAX_CC];
    uint8_t style, cells, used;
    uint16_t slot;
} Glyph;

static HDC wdc, mdc;
static HGLRC glrc;
static GLuint atlas;
static HBITMAP dib;
static uint32_t *dibpx;
static HFONT fonts[4], fallback[8];
static wchar_t face[LF_FACESIZE];
static int cw, ch, ascent, dpi = 96, pad, slots_x, slots_y, next_slot;
static float font_size;
static Glyph glyphs[8192];
static Batch bg, fg;
static bool focused = true, blink_on = true, atlas_full;
static ULONGLONG last_input, last_render;
static int cols = 80, rows = 24;

/* sprites made at startup, in this order from slot 0 */
enum { SPR_SOLID, SPR_UL1, SPR_UL2, SPR_CURLY, SPR_DOTTED, SPR_DASHED, SPR_STRIKE, SPR_COUNT };
static const wchar_t *const fallback_names[] = {L"Segoe UI Emoji", L"Segoe UI Symbol", L"Symbols Nerd Font Mono", L"Yu Gothic UI", L"Microsoft YaHei UI",
                                                L"Malgun Gothic", L"Segoe UI", L"SimSun-ExtB"};

static HFONT
make_font(const wchar_t *name, int px, bool bold, bool italic) {
    return CreateFontW(-px, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, italic, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                       FF_DONTCARE, name);
}

static bool
font_exists(const wchar_t *name) {
    wchar_t got[LF_FACESIZE] = L"";
    const HFONT f = make_font(name, 16, false, false);
    const HGDIOBJ old = SelectObject(mdc, f);
    GetTextFaceW(mdc, LF_FACESIZE, got);
    SelectObject(mdc, old);
    DeleteObject(f);
    return !lstrcmpiW(got, name);
}

static void
upload_slot(int slot, int from_x) {
    static uint8_t *b;
    static int cap;
    if (cw * ch > cap) b = realloc(b, (size_t)(cap = cw * ch));
    if (!b) die(L"Out of memory");
    for (int y = 0; y < ch; y++)
        for (int x = 0; x < cw; x++) b[y * cw + x] = (uint8_t)(dibpx[y * cw * 2 + from_x + x] >> 8);
    glBindTexture(GL_TEXTURE_2D, atlas);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, slot % slots_x * cw, slot / slots_x * ch, cw, ch, GL_LUMINANCE, GL_UNSIGNED_BYTE, b);
}

static void
px_fill(int x0, int y0, int x1, int y1, int v) {
    GdiFlush();
    for (int y = y0 < 0 ? 0 : y0; y < y1 && y < ch; y++)
        for (int x = x0 < 0 ? 0 : x0; x < x1 && x < cw * 2; x++) dibpx[y * cw * 2 + x] = (uint32_t)v * 0x010101u;
}

static void
atlas_reset(void) {
    memset(glyphs, 0, sizeof glyphs);
    atlas_full = false;
    const int th = ch / 16 > 0 ? ch / 16 : 1, base = ascent + th + 1 + th <= ch ? ascent + th : ch - th * 2;
    for (next_slot = 0; next_slot < SPR_COUNT; next_slot++) {
        px_fill(0, 0, cw * 2, ch, 0);
        switch (next_slot) {
            case SPR_SOLID: px_fill(0, 0, cw, ch, 255); break;
            case SPR_UL1: px_fill(0, base, cw, base + th, 255); break;
            case SPR_UL2: px_fill(0, ch - th, cw, ch, 255), px_fill(0, ch - th * 3, cw, ch - th * 2, 255); break;
            case SPR_CURLY: {
                const int amp = ch - ascent > 6 ? (ch - ascent) / 4 : 1, mid = ch - amp - th;
                for (int x = 0; x < cw; x++) {
                    /* a parabola pair approximates one sine period per cell */
                    const float p = 2.f * (float)x / (float)cw, q = p < 1 ? 4 * p * (1 - p) : -4 * (p - 1) * (2 - p);
                    const int y = mid - (int)(q * (float)amp + (q < 0 ? -.5f : .5f));
                    px_fill(x, y, x + 1, y + th, 255);
                }
                break;
            }
            case SPR_DOTTED:
                for (int x = 0; x < cw; x += th * 2) px_fill(x, base, x + th, base + th, 255);
                break;
            case SPR_DASHED: px_fill(0, base, cw / 3 + 1, base + th, 255), px_fill(cw - cw / 3, base, cw, base + th, 255); break;
            case SPR_STRIKE: px_fill(0, ascent * 2 / 3, cw, ascent * 2 / 3 + th, 255); break;
        }
        upload_slot(next_slot, 0);
    }
}

static void
fonts_init(void) {
    static const wchar_t *const mono[] = {L"Cascadia Mono", L"Consolas", L"Courier New"};
    for (int i = 0; i < 4; i++)
        if (fonts[i]) DeleteObject(fonts[i]);
    for (int i = 0; i < COUNT(fallback); i++)
        if (fallback[i]) DeleteObject(fallback[i]);
    if (!mdc) {
        mdc = CreateCompatibleDC(NULL);
        SetTextColor(mdc, RGB(255, 255, 255));
        SetBkMode(mdc, TRANSPARENT);
        SetTextAlign(mdc, TA_BASELINE | TA_LEFT);
    }
    wchar_t *want = wide(C.font, -1);
    lstrcpynW(face, want, LF_FACESIZE);
    free(want);
    if (!lstrcmpiW(face, L"monospace") || !font_exists(face))
        for (int i = 0; i < COUNT(mono); i++) {
            lstrcpynW(face, mono[i], LF_FACESIZE);
            if (font_exists(face)) break;
        }
    const int px = (int)(font_size * (float)dpi / 72.f + .5f);
    for (int i = 0; i < 4; i++) fonts[i] = make_font(face, px, i & 1, i & 2);
    for (int i = 0; i < COUNT(fallback); i++) fallback[i] = font_exists(fallback_names[i]) ? make_font(fallback_names[i], px, false, false) : NULL;
    SelectObject(mdc, fonts[0]);
    TEXTMETRICW tm;
    SIZE sz;
    GetTextMetricsW(mdc, &tm);
    GetTextExtentPoint32W(mdc, L"MMMMMMMMMM", 10, &sz);
    cw = (int)((sz.cx + 5) / 10), ch = (int)tm.tmHeight, ascent = (int)tm.tmAscent;
    if (cw < 2) cw = 2;
    if (ch < 4) ch = 4;
    pad = (int)(C.padding * (float)dpi / 72.f + .5f);
    if (dib) SelectObject(mdc, GetStockObject(DEFAULT_GUI_FONT)), DeleteObject(dib);
    BITMAPINFO bi = {.bmiHeader = {sizeof bi.bmiHeader, cw * 2, -ch, 1, 32, BI_RGB, 0, 0, 0, 0, 0}};
    dib = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, (void **)&dibpx, NULL, 0);
    if (!dib) die(L"Failed to create the glyph bitmap");
    const HGDIOBJ prev = SelectObject(mdc, dib);
    (void)prev;
    slots_x = ATLAS / cw, slots_y = ATLAS / ch;
    atlas_reset();
}

/* glyphs drawn here so that they fill the cell exactly, whatever the font */
static bool
draw_builtin(uint32_t c) {
    if (c >= 0x2580 && c <= 0x259f) {
        const int hx = cw / 2, hy = ch / 2;
        if (c == 0x2580) px_fill(0, 0, cw, hy, 255);
        else if (c <= 0x2588) px_fill(0, ch - (ch * (int)(c - 0x2580) + 4) / 8, cw, ch, 255);
        else if (c <= 0x258f) px_fill(0, 0, (cw * (int)(0x2590 - c) + 4) / 8, ch, 255);
        else if (c == 0x2590) px_fill(hx, 0, cw, ch, 255);
        else if (c <= 0x2593) px_fill(0, 0, cw, ch, (int)(c - 0x2590) * 64);
        else if (c == 0x2594) px_fill(0, 0, cw, (ch + 4) / 8, 255);
        else if (c == 0x2595) px_fill(cw - (cw + 4) / 8, 0, cw, ch, 255);
        else {
            /* quadrants; bits: upper left, upper right, lower left, lower right */
            static const uint8_t q[] = {4, 8, 1, 13, 9, 7, 11, 2, 6, 14};
            const int m = q[c - 0x2596];
            if (m & 1) px_fill(0, 0, hx, hy, 255);
            if (m & 2) px_fill(hx, 0, cw, hy, 255);
            if (m & 4) px_fill(0, hy, hx, ch, 255);
            if (m & 8) px_fill(hx, hy, cw, ch, 255);
        }
        return true;
    }
    if (c >= 0x2800 && c <= 0x28ff) {
        static const uint8_t pos[8][2] = {{0, 0}, {0, 1}, {0, 2}, {1, 0}, {1, 1}, {1, 2}, {0, 3}, {1, 3}};
        const int d = cw / 4 > 1 ? cw / 4 : 1;
        for (int i = 0; i < 8; i++)
            if ((c - 0x2800) >> i & 1) {
                const int x = cw * (2 * pos[i][0] + 1) / 4 - d / 2, y = ch * (2 * pos[i][1] + 1) / 8 - d / 2;
                px_fill(x, y, x + d, y + d, 255);
            }
        return true;
    }
    if (c == 0xe0b0 || c == 0xe0b2) { /* powerline triangles, 4x4 supersampled */
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) {
                int n = 0;
                for (int s = 0; s < 16; s++) {
                    const float fx = ((float)x + ((float)(s % 4) + .5f) / 4) / (float)cw, fy = ((float)y + ((float)(s / 4) + .5f) / 4) / (float)ch;
                    const float edge = 1 - (fy < .5f ? 1 - 2 * fy : 2 * fy - 1);
                    n += (c == 0xe0b0 ? fx : 1 - fx) < edge;
                }
                px_fill(x, y, x + 1, y + 1, n * 255 / 16);
            }
        return true;
    }
    return false;
}

static bool
has_glyph(HFONT f, wchar_t c) {
    WORD gi = 0xffff;
    SelectObject(mdc, f);
    return GetGlyphIndicesW(mdc, &c, 1, &gi, GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR && gi != 0xffff;
}

static int
choose_font(uint32_t c, int style, int cells) {
    const CharProps p = char_props_for(c);
    if (fallback[0] && p.is_emoji && (c >= 0x10000 || cells == 2)) return 4;
    if (c >= 0x10000) {
        if (is_private_use(p)) return fallback[2] ? 6 : style;
        return c >= 0x20000 ? (fallback[7] ? 11 : style) : fallback[1] ? 5 : style;
    }
    if (has_glyph(fonts[style], (wchar_t)c)) return style;
    for (int i = 1; i < COUNT(fallback); i++)
        if (fallback[i] && has_glyph(fallback[i], (wchar_t)c)) return 4 + i;
    return fallback[0] && has_glyph(fallback[0], (wchar_t)c) ? 4 : style;
}

static void
rasterize(const Glyph *g) {
    px_fill(0, 0, cw * 2, ch, 0);
    if (!g->cp[1] && draw_builtin(g->cp[0])) return;
    wchar_t s[(1 + MAX_CC) * 2];
    int n = 0;
    for (int i = 0; i < 1 + MAX_CC && g->cp[i]; i++) {
        uint32_t c = g->cp[i];
        if (c == 0xfe0e || c == 0xfe0f) continue;
        if (c >= 0x10000) c -= 0x10000, s[n++] = (wchar_t)(0xd800 | c >> 10), s[n++] = (wchar_t)(0xdc00 | (c & 0x3ff));
        else s[n++] = (wchar_t)c;
    }
    const int f = choose_font(g->cp[0], g->style, g->cells), room = cw * g->cells;
    HFONT font = f < 4 ? fonts[f] : fallback[f - 4], tmp = NULL;
    SelectObject(mdc, font);
    SIZE sz = {0};
    GetTextExtentPoint32W(mdc, s, n, &sz);
    if (f >= 4 && sz.cx > room) { /* shrink fallback glyphs to fit, like kitty */
        LOGFONTW lf;
        GetObjectW(font, sizeof lf, &lf);
        lf.lfHeight = (LONG)((float)lf.lfHeight * (float)room / (float)sz.cx);
        if (lf.lfHeight && (tmp = CreateFontIndirectW(&lf))) SelectObject(mdc, tmp), GetTextExtentPoint32W(mdc, s, n, &sz);
    }
    const RECT clip = {0, 0, room, ch};
    const int x = f >= 4 && sz.cx < room ? (int)(room - sz.cx) / 2 : 0;
    ExtTextOutW(mdc, x, ascent - (tmp ? (ch - (int)sz.cy) / 4 : 0), ETO_CLIPPED, &clip, s, (UINT)n, NULL);
    GdiFlush();
    SelectObject(mdc, fonts[0]);
    if (tmp) DeleteObject(tmp);
}

static int
glyph_slot(const Cell *c, int style, int cells) {
    Glyph k = {.style = (uint8_t)style, .cells = (uint8_t)cells};
    k.cp[0] = c->ch;
    memcpy(k.cp + 1, c->cc, sizeof c->cc);
    uint32_t h = 2166136261u;
    for (int i = 0; i < 1 + MAX_CC; i++) h = (h ^ k.cp[i]) * 16777619u;
    h = (h ^ (uint32_t)(style | cells << 4)) * 16777619u;
    h ^= h >> 15;
    for (int probe = 0; probe < COUNT(glyphs); probe++) {
        Glyph *g = &glyphs[(h + (uint32_t)probe) % (uint32_t)COUNT(glyphs)];
        if (g->used) {
            if (g->style == k.style && g->cells == k.cells && !memcmp(g->cp, k.cp, sizeof k.cp)) return g->slot;
            continue;
        }
        if (next_slot % slots_x + cells > slots_x) next_slot += slots_x - next_slot % slots_x; /* keep wide glyphs in one row */
        if (next_slot + cells > slots_x * slots_y || probe > 64) break;
        rasterize(&k);
        for (int i = 0; i < cells; i++) upload_slot(next_slot + i, i * cw);
        k.slot = (uint16_t)next_slot, k.used = 1;
        next_slot += cells;
        *g = k;
        return k.slot;
    }
    atlas_full = true; /* start over and redraw the frame */
    return -1;
}

static void
quad(Batch *b, float x, float y, float w, float h, float u0, float v0, float u1, float v1, uint32_t rgb, float a) {
    if (b->n + 4 > b->cap) {
        b->cap = b->cap ? b->cap * 2 : 16384;
        if (!(b->v = realloc(b->v, sizeof(Vtx) * (size_t)b->cap))) die(L"Out of memory");
    }
    const uint8_t c[4] = {(uint8_t)((float)(rgb >> 16 & 255) * a), (uint8_t)((float)(rgb >> 8 & 255) * a), (uint8_t)((float)(rgb & 255) * a), (uint8_t)(255 * a)};
    const Vtx v[4] = {{x, y, u0, v0, {0}}, {x + w, y, u1, v0, {0}}, {x + w, y + h, u1, v1, {0}}, {x, y + h, u0, v1, {0}}};
    for (int i = 0; i < 4; i++) {
        b->v[b->n] = v[i];
        memcpy(b->v[b->n++].c, c, 4);
    }
}

static void
sprite(Batch *b, int slot, int x, int y, int cells, uint32_t rgb, float a) {
    const float s = 1.f / ATLAS, u = (float)(slot % slots_x * cw) * s, v = (float)(slot / slots_x * ch) * s;
    quad(b, (float)x, (float)y, (float)(cw * cells), (float)ch, u, v, u + (float)(cw * cells) * s, v + (float)ch * s, rgb, a);
}

static void
rect(Batch *b, int x, int y, int w, int h, uint32_t rgb, float a) {
    const float c = .5f * (float)cw / ATLAS, d = .5f * (float)ch / ATLAS; /* the middle of the solid sprite */
    quad(b, (float)x, (float)y, (float)w, (float)h, c, d, c, d, rgb, a);
}

static void
flush(Batch *b, GLuint tex) {
    if (!b->n) return;
    glBindTexture(GL_TEXTURE_2D, tex);
    glVertexPointer(2, GL_FLOAT, sizeof(Vtx), &b->v->x);
    glTexCoordPointer(2, GL_FLOAT, sizeof(Vtx), &b->v->u);
    glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vtx), b->v->c);
    glDrawArrays(GL_QUADS, 0, b->n);
    b->n = 0;
}

static GLuint
make_texture(int filter) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F /* GL_CLAMP_TO_EDGE */);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
    return t;
}

static void
gl_init(void) {
    PIXELFORMATDESCRIPTOR pfd = {.nSize = sizeof pfd,
                                 .nVersion = 1,
                                 .dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER | PFD_SUPPORT_COMPOSITION,
                                 .iPixelType = PFD_TYPE_RGBA,
                                 .cColorBits = 24,
                                 .cAlphaBits = 8};
    wdc = GetDC(hwnd);
    const int f = ChoosePixelFormat(wdc, &pfd);
    if (!f || !SetPixelFormat(wdc, f, &pfd) || !(glrc = wglCreateContext(wdc)) || !wglMakeCurrent(wdc, glrc)) die(L"Failed to initialize OpenGL");
    atlas = make_texture(GL_NEAREST);
    void *zero = xalloc(ATLAS * ATLAS);
    /* INTENSITY gives premultiplied coverage for all four channels */
    glTexImage2D(GL_TEXTURE_2D, 0, GL_INTENSITY8, ATLAS, ATLAS, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, zero);
    free(zero);
    if (glGetError()) die(L"OpenGL cannot create the glyph texture");
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
}

static uint32_t
color(const Term *t, uint32_t c, uint32_t def) {
    return c & COL_RGB ? c & 0xffffff : c & COL_IDX ? t->col.palette[c & 255] : def;
}

static uint32_t
mix(uint32_t a, uint32_t b, int pct) {
    uint32_t r = 0;
    for (int s = 0; s < 24; s += 8) r |= (((a >> s & 255) * (uint32_t)(100 - pct) + (b >> s & 255) * (uint32_t)pct) / 100) << s;
    return r;
}

static bool
tab_bar_shown(void) {
    return ntabs >= C.tab_min && ntabs > 0;
}

static int
grid_y(void) {
    return pad + (C.tab_top && tab_bar_shown() ? ch : 0);
}

static void
draw_images(Term *t, bool below, int ox, int oy) {
    for (int pass = 0, last = INT_MIN; pass < t->nplc; pass++) {
        /* ascending z, stable; few placements, so selection is fine */
        int next = INT_MAX;
        for (int i = 0; i < t->nplc; i++)
            if (t->plc[i].z > last || !pass)
                if (t->plc[i].z < next) next = t->plc[i].z;
        for (int i = 0; i < t->nplc; i++) {
            const Placement *p = &t->plc[i];
            if (p->z != next || (p->z < 0) != below || p->alt != !!t->alt) continue;
            Image *im = graphics_image(t, p->img);
            if (!im || p->y + p->rows + t->view <= 0 || p->y + t->view >= t->rows) continue;
            if (!im->tex) {
                GLint max = 0;
                glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max);
                if (im->w > max || im->h > max) continue;
                im->tex = make_texture(GL_LINEAR);
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, im->w, im->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, im->rgba);
            }
            const float w = (float)(p->scaled ? p->cols * cw : p->sw), h = (float)(p->scaled ? p->rows * ch : p->sh);
            const float iw = (float)im->w, ih = (float)im->h;
            quad(&bg, (float)(ox + p->x * cw + p->xoff), (float)(oy + (p->y + t->view) * ch + p->yoff), w, h, (float)p->sx / iw, (float)p->sy / ih,
                 (float)(p->sx + p->sw) / iw, (float)(p->sy + p->sh) / ih, 0xffffff, 1);
            flush(&bg, im->tex);
        }
        if (next == INT_MAX || next == last) break;
        last = next;
    }
}

static void
draw_cells(Term *t, int ox, int oy) {
    const Cursor *cu = &t->cur;
    const int cx = cu->x < t->cols ? cu->x : t->cols - 1, cy = cu->y + t->view;
    const bool cur_on = t->m_visible && cy < t->rows && (blink_on || !t->cursor_blink || !focused);
    for (int y = 0; y < t->rows; y++) {
        const Line *l = term_line(t, y - t->view);
        if (!l) continue;
        for (int x = 0; x < t->cols && x < l->n; x++) {
            const Cell *c = &l->c[x];
            if (!c->width) continue;
            const int w = c->width, px = ox + x * cw, py = oy + y * ch;
            uint32_t f = color(t, c->fg, t->col.fg), b = color(t, c->bg, t->col.bg);
            bool paint = c->bg != 0;
            if (c->attrs & A_REVERSE) {
                const uint32_t s = f;
                f = b, b = s, paint = true;
            }
            if (c->attrs & A_DIM) f = mix(f, b, 40);
            if (term_selected(t, x, y - t->view)) f = C.sel_fg, b = C.sel_bg, paint = true;
            const bool here = cur_on && y == cy && (x == cx || (w == 2 && x + 1 == cx));
            if (here && focused && t->cursor_shape == CUR_BLOCK) f = t->col.cursor_text, b = t->col.cursor, paint = true;
            if (paint) rect(&bg, px, py, cw * w, ch, b, 1);
            if (c->ch && c->ch != ' ' && !(c->attrs & A_HIDDEN)) {
                const int style = (c->attrs & A_BOLD ? 1 : 0) | (c->attrs & A_ITALIC ? 2 : 0), slot = glyph_slot(c, style, w);
                if (slot < 0) return;
                sprite(&fg, slot, px, py, w, f, 1);
            }
            const int ul = (c->attrs & A_UL_MASK) >> A_UL_SHIFT;
            for (int i = 0; i < w; i++) {
                if (ul) sprite(&fg, SPR_UL1 + ul - 1, px + i * cw, py, 1, c->ul ? color(t, c->ul, f) : f, 1);
                if (c->attrs & A_STRIKE) sprite(&fg, SPR_STRIKE, px + i * cw, py, 1, f, 1);
            }
            if (!here) continue;
            const int th = MulDiv(3, dpi, 144) > 0 ? MulDiv(3, dpi, 144) : 1;
            const uint32_t cc = t->col.cursor;
            if (!focused) {
                rect(&fg, px, py, cw * w, 1, cc, 1), rect(&fg, px, py + ch - 1, cw * w, 1, cc, 1);
                rect(&fg, px, py, 1, ch, cc, 1), rect(&fg, px + cw * w - 1, py, 1, ch, cc, 1);
            } else if (t->cursor_shape == CUR_BEAM) rect(&fg, px, py, th, ch, cc, 1);
            else if (t->cursor_shape == CUR_UNDERLINE) rect(&fg, px, py + ch - th, cw * w, th, cc, 1);
        }
    }
}

static int
tab_width(int client_w) {
    const int w = client_w / (ntabs ? ntabs : 1), max = cw * 28;
    return w > max ? max : w;
}

static void
draw_tab_bar(int w, int h) {
    const int y = C.tab_top ? 0 : h - ch, tw = tab_width(w);
    for (int i = 0; i < ntabs; i++) {
        const bool a = i == active;
        rect(&bg, i * tw, y, tw - 1, ch, a ? C.tab_abg : C.tab_ibg, 1);
        char s[300];
        snprintf(s, sizeof s, " %d: %s", i + 1, tabs[i]->title[0] ? tabs[i]->title : "Cerminality");
        uint32_t st = UTF8_ACCEPT, cp = 0;
        int x = i * tw;
        for (const char *p = s; *p; p++) {
            if (decode_utf8(&st, &cp, (uint8_t)*p) == UTF8_REJECT) {
                st = UTF8_ACCEPT;
                continue;
            }
            if (st != UTF8_ACCEPT || cp < 32) continue;
            const int cells = wcwidth_std(char_props_for(cp)) == 2 ? 2 : 1;
            if (x + cells * cw > (i + 1) * tw - cw) break;
            const Cell c = {.ch = cp};
            const int slot = cp == ' ' ? -2 : glyph_slot(&c, a ? 1 : 0, cells);
            if (slot == -1) return;
            if (slot >= 0) sprite(&fg, slot, x, y, cells, a ? C.tab_afg : C.tab_ifg, 1);
            x += cells * cw;
        }
    }
}

static void
render(void) {
    if (!ntabs || !glrc || IsIconic(hwnd)) return;
    Term *t = tabs[active]->term;
    if (t->m_sync) { /* synchronized update: wait for it to finish, but not forever */
        const ULONGLONG now = GetTickCount64();
        if (!tabs[active]->sync_since) tabs[active]->sync_since = now;
        if (now - tabs[active]->sync_since < 1000) {
            SetTimer(hwnd, TIMER_RENDER, 50, NULL);
            return;
        }
        t->m_sync = false;
    }
    tabs[active]->sync_since = 0;
    RECT r;
    GetClientRect(hwnd, &r);
    if (r.right <= 0 || r.bottom <= 0) return;
    glViewport(0, 0, r.right, r.bottom);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, r.right, r.bottom, 0, -1, 1);
    const uint32_t b = t->col.bg;
    const float a = C.opacity / 255.f;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (atlas_full) atlas_reset();
        bg.n = fg.n = 0;
        glClearColor((float)(b >> 16 & 255) * a, (float)(b >> 8 & 255) * a, (float)(b & 255) * a, C.opacity);
        glClear(GL_COLOR_BUFFER_BIT);
        const int ox = pad, oy = grid_y();
        draw_cells(t, ox, oy);
        if (tab_bar_shown() && !atlas_full) draw_tab_bar(r.right, r.bottom);
        if (!atlas_full) break;
    }
    /* cell backgrounds, images with z < 0, text, other images */
    flush(&bg, atlas);
    draw_images(t, true, pad, grid_y());
    flush(&fg, atlas);
    draw_images(t, false, pad, grid_y());
    SwapBuffers(wdc);
    t->dirty = false;
    last_render = GetTickCount64();
}

/* redraw now if a frame has passed, otherwise soon */
static void
redraw(void) {
    if (GetTickCount64() - last_render >= 15) render();
    else SetTimer(hwnd, TIMER_RENDER, 10, NULL);
}

/* =================================== tabs ================================== */
static void
set_title(void) {
    if (!ntabs) return;
    wchar_t *w = wide(tabs[active]->title[0] ? tabs[active]->title : "Cerminality", -1);
    SetWindowTextW(hwnd, w);
    free(w);
}

static void
layout(void) {
    RECT r;
    GetClientRect(hwnd, &r);
    if (r.right <= 0 || r.bottom <= 0) return; /* minimized */
    cols = (r.right - 2 * pad) / cw;
    rows = (r.bottom - 2 * pad - (tab_bar_shown() ? ch : 0)) / ch;
    cols = cols < 2 ? 2 : cols > 2000 ? 2000 : cols;
    rows = rows < 1 ? 1 : rows > 2000 ? 2000 : rows;
    for (int i = 0; i < ntabs; i++) {
        Term *t = tabs[i]->term;
        const bool changed = t->cols != cols || t->rows != rows;
        term_resize(t, cols, rows, cw, ch);
        if (changed && tabs[i]->pc) pc_resize(tabs[i]->pc, (COORD){(SHORT)cols, (SHORT)rows});
    }
}

static void
on_title(void *ud, const char *s) {
    Tab *t = ud;
    size_t n = strlen(s);
    if (n >= sizeof t->title) {
        n = sizeof t->title - 1;
        while (n && ((uint8_t)s[n] & 0xc0) == 0x80) n--;
    }
    memcpy(t->title, s, n);
    t->title[n] = 0;
    if (ntabs && t == tabs[active]) set_title();
}

static void
on_bell(void *ud) {
    (void)ud;
    MessageBeep(MB_OK);
    if (!focused) FlashWindow(hwnd, TRUE);
}

static void
clipboard_set(void *ud, const char *s, size_t n) {
    (void)ud;
    wchar_t *w = wide(s, (int)n);
    const size_t k = wcslen(w);
    /* \n -> \r\n */
    const HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (k * 2 + 1) * sizeof *w);
    wchar_t *d = g ? GlobalLock(g) : NULL;
    if (d) {
        for (size_t i = 0; i < k; i++) {
            if (w[i] == '\n' && (!i || w[i - 1] != '\r')) *d++ = '\r';
            *d++ = w[i];
        }
        *d = 0;
        GlobalUnlock(g);
        bool ok = false;
        if (OpenClipboard(hwnd)) {
            EmptyClipboard();
            ok = SetClipboardData(CF_UNICODETEXT, g) != NULL;
            CloseClipboard();
        }
        if (!ok) GlobalFree(g);
    }
    free(w);
}

static uint8_t *
read_file(void *ud, const char *path, bool temp, size_t *n) {
    (void)ud;
    /* Only plain local files: opening a UNC path would send the user's
     * credentials to whatever server the escape code names. */
    if ((path[0] == '\\' || path[0] == '/') && (path[1] == '\\' || path[1] == '/')) return NULL;
    wchar_t *w = wide(path, -1);
    uint8_t *b = NULL;
    const HANDLE f = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER sz;
    if (f != INVALID_HANDLE_VALUE) {
        DWORD got = 0;
        if (GetFileType(f) == FILE_TYPE_DISK && GetFileSizeEx(f, &sz) && sz.QuadPart > 0 && sz.QuadPart < (400 << 20) && (b = malloc((size_t)sz.QuadPart))) {
            if (!ReadFile(f, b, (DWORD)sz.QuadPart, &got, NULL) || got != (DWORD)sz.QuadPart) free(b), b = NULL;
            *n = got;
        }
        CloseHandle(f);
        /* kitty's rule for which temp files may be deleted */
        wchar_t tmp[MAX_PATH + 1], full[MAX_PATH * 2];
        const DWORD tn = GetTempPathW(MAX_PATH, tmp), fn = GetFullPathNameW(w, COUNT(full), full, NULL);
        if (temp && b && tn && fn && fn < (DWORD)COUNT(full) && !_wcsnicmp(full, tmp, tn) && wcsstr(full, L"tty-graphics-protocol")) DeleteFileW(full);
    }
    free(w);
    return b;
}

static void
free_texture(void *ud, unsigned tex) {
    (void)ud;
    const GLuint t = tex;
    glDeleteTextures(1, &t);
}

static void
tab_select(int i) {
    if (!ntabs) return;
    active = (i + ntabs) % ntabs;
    set_title();
    render();
}

static bool
tab_new(void) {
    static int next_id;
    if (ntabs >= MAX_TABS) return false;
    Tab *t = xalloc(sizeof *t);
    t->id = ++next_id;
    InitializeCriticalSection(&t->lock);
    InitializeConditionVariable(&t->rcv);
    InitializeConditionVariable(&t->wcv);
    const Host h = {t, tab_write, on_title, on_bell, clipboard_set, read_file, free_texture};
    t->term = term_new(cols, rows, cw, ch, &C.t, &h);
    if (!tab_spawn(t)) {
        wchar_t b[2300];
        wsprintfW(b, L"Failed to start:\n%.2000s\n(error %lu)", shell_command(), GetLastError());
        MessageBoxW(hwnd, b, L"Cerminality", MB_ICONERROR);
        if (t->pc) pc_close(t->pc);
        if (t->in) CloseHandle(t->in);
        if (t->out) CloseHandle(t->out);
        term_free(t->term);
        DeleteCriticalSection(&t->lock);
        free(t);
        return false;
    }
    const int at = ntabs ? active + 1 : 0;
    memmove(tabs + at + 1, tabs + at, sizeof *tabs * (size_t)(ntabs - at));
    tabs[at] = t;
    ntabs++;
    t->reader = (HANDLE)_beginthreadex(NULL, 0, reader_thread, t, 0, NULL);
    t->writer = (HANDLE)_beginthreadex(NULL, 0, writer_thread, t, 0, NULL);
    if (!t->reader || !t->writer) die(L"Failed to start a thread");
    RegisterWaitForSingleObject(&t->wait, t->proc, on_exit_cb, t, INFINITE, WT_EXECUTEONLYONCE);
    layout();
    tab_select(at);
    return true;
}

static void
tab_close(int i) {
    Tab *t = tabs[i];
    term_free(t->term);
    t->term = NULL;
    memmove(tabs + i, tabs + i + 1, sizeof *tabs * (size_t)(ntabs - i - 1));
    ntabs--;
    if (active > i || active >= ntabs) active--;
    EnterCriticalSection(&t->lock);
    t->closing = true;
    LeaveCriticalSection(&t->lock);
    WakeAllConditionVariable(&t->rcv);
    WakeAllConditionVariable(&t->wcv);
    InterlockedIncrement(&reaping);
    const HANDLE th = (HANDLE)_beginthreadex(NULL, 0, reaper_thread, t, 0, NULL);
    if (th) CloseHandle(th);
    else InterlockedDecrement(&reaping);
    if (!ntabs) {
        DestroyWindow(hwnd);
        return;
    }
    layout();
    tab_select(active);
}

static int
tab_by_id(int id) {
    for (int i = 0; i < ntabs; i++)
        if (tabs[i]->id == id) return i;
    return -1;
}

static void
tab_data(int id) {
    const int i = tab_by_id(id);
    if (i < 0) return;
    Tab *t = tabs[i];
    EnterCriticalSection(&t->lock);
    Buf b = t->rx;
    t->rx = (Buf){0};
    t->posted = false;
    LeaveCriticalSection(&t->lock);
    WakeConditionVariable(&t->rcv);
    term_feed(t->term, b.p, b.n);
    free(b.p);
    if (i == active) redraw();
}

/* ================================== actions ================================ */
static void
copy_selection(void) {
    char *s = term_selection_text(tabs[active]->term);
    if (s && *s) clipboard_set(NULL, s, strlen(s));
    free(s);
}

static void
paste(void) {
    if (!OpenClipboard(hwnd)) return;
    const HANDLE h = GetClipboardData(CF_UNICODETEXT);
    const wchar_t *w = h ? GlobalLock(h) : NULL;
    if (w) {
        char *s = narrow(w, -1);
        term_paste(tabs[active]->term, s, strlen(s));
        free(s);
        GlobalUnlock(h);
    }
    CloseClipboard();
}

static void
set_font_size(float s) {
    font_size = s < 4 ? 4 : s > 200 ? 200 : s;
    fonts_init();
    layout();
    render();
}

static void
set_opacity(void) {
    const bool on = C.opacity < 1;
    /* an empty blur region makes DWM honor the alpha channel */
    const HRGN rgn = CreateRectRgn(0, 0, -1, -1);
    const DWM_BLURBEHIND bb = {.dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION, .fEnable = on, .hRgnBlur = rgn};
    DwmEnableBlurBehindWindow(hwnd, &bb);
    DeleteObject(rgn);
}

static void
toggle_fullscreen(void) {
    static WINDOWPLACEMENT prev = {.length = sizeof prev};
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if (style & WS_CAPTION) {
        MONITORINFO mi = {.cbSize = sizeof mi};
        if (!GetWindowPlacement(hwnd, &prev) || !GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) return;
        SetWindowLongPtrW(hwnd, GWL_STYLE, style & ~(LONG_PTR)WS_OVERLAPPEDWINDOW);
        const RECT m = mi.rcMonitor;
        SetWindowPos(hwnd, HWND_TOP, m.left, m.top, m.right - m.left, m.bottom - m.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongPtrW(hwnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(hwnd, &prev);
        SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
}

static void
do_action(const Binding *b) {
    Term *t = tabs[active]->term;
    const int n = (int)b->arg;
    switch (b->act) {
        case ACT_NONE: break;
        case ACT_COPY: copy_selection(); break;
        case ACT_PASTE: paste(); break;
        case ACT_LINE_UP: term_scroll_view(t, 1); break;
        case ACT_LINE_DOWN: term_scroll_view(t, -1); break;
        case ACT_PAGE_UP: term_scroll_view(t, t->rows - 1); break;
        case ACT_PAGE_DOWN: term_scroll_view(t, 1 - t->rows); break;
        case ACT_HOME: term_scroll_view(t, t->hist_count); break;
        case ACT_END: term_scroll_view(t, -t->hist_count); break;
        case ACT_PROMPT: term_scroll_to_prompt(t, n < 0 ? -1 : 1); break;
        case ACT_NEW_TAB: tab_new(); break;
        case ACT_CLOSE_TAB: tab_close(active); return;
        case ACT_NEXT_TAB: tab_select(active + 1); break;
        case ACT_PREV_TAB: tab_select(active - 1); break;
        case ACT_TAB_FWD:
        case ACT_TAB_BACK: {
            const int o = (active + (b->act == ACT_TAB_FWD ? 1 : ntabs - 1)) % ntabs;
            Tab *s = tabs[o];
            tabs[o] = tabs[active], tabs[active] = s;
            tab_select(o);
            break;
        }
        case ACT_GOTO_TAB:
            if (n >= 1) tab_select(n > ntabs ? ntabs - 1 : n - 1);
            break;
        case ACT_FONT: set_font_size(b->mods & 1 << 16 ? font_size + b->arg : b->arg > 0 ? b->arg : C.font_size); break;
        case ACT_FULLSCREEN: toggle_fullscreen(); break;
        case ACT_MAXIMIZE: ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE); break;
        case ACT_NEW_WINDOW: {
            wchar_t p[MAX_PATH];
            if (GetModuleFileNameW(NULL, p, MAX_PATH)) ShellExecuteW(NULL, NULL, p, NULL, start_dir[0] ? start_dir : NULL, SW_SHOWNORMAL);
            break;
        }
        case ACT_EDIT_CONF: {
            wchar_t dir[MAX_PATH * 2], q[MAX_PATH * 2 + 2];
            lstrcpyW(dir, conf_path);
            wchar_t *s = wcsrchr(dir, L'\\');
            if (s) *s = 0, CreateDirectoryW(dir, NULL);
            const HANDLE f = CreateFileW(conf_path, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
            if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
            wsprintfW(q, L"\"%s\"", conf_path);
            ShellExecuteW(hwnd, NULL, L"notepad.exe", q, NULL, SW_SHOWNORMAL);
            break;
        }
        case ACT_RELOAD:
            conf_load();
            for (int i = 0; i < ntabs; i++) term_config(tabs[i]->term, &C.t);
            KillTimer(hwnd, TIMER_BLINK);
            if (blink_ms()) SetTimer(hwnd, TIMER_BLINK, blink_ms(), NULL);
            blink_on = true;
            set_opacity();
            set_font_size(C.font_size);
            return; /* b points into the freed map */
        case ACT_RESET: term_reset(t); break;
        case ACT_QUIT: PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
    }
    if (ntabs) redraw();
}

static void
open_url(const char *url) {
    static const char *const ok[] = {"http://", "https://", "ftp://", "mailto:"};
    /* never hand arbitrary schemes or paths from the terminal to the shell */
    for (int i = 0; i < COUNT(ok); i++)
        if (!_strnicmp(url, ok[i], strlen(ok[i]))) {
            wchar_t *w = wide(url, -1);
            ShellExecuteW(hwnd, L"open", w, NULL, NULL, SW_SHOWNORMAL);
            free(w);
            return;
        }
}

/* ================================= keyboard ================================ */
static bool
down(int vk) {
    return GetKeyState(vk) < 0;
}

static int
get_mods(void) {
    return (down(VK_SHIFT) ? GLFW_MOD_SHIFT : 0) | (down(VK_CONTROL) ? GLFW_MOD_CONTROL : 0) | (down(VK_MENU) ? GLFW_MOD_ALT : 0) |
        (down(VK_LWIN) || down(VK_RWIN) ? GLFW_MOD_SUPER : 0) | (GetKeyState(VK_CAPITAL) & 1 ? GLFW_MOD_CAPS_LOCK : 0) |
        (GetKeyState(VK_NUMLOCK) & 1 ? GLFW_MOD_NUM_LOCK : 0);
}

static uint32_t
functional_key(UINT vk, bool ext, UINT sc) {
    if (vk >= VK_F1 && vk <= VK_F24) return GLFW_FKEY_F1 + (vk - VK_F1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return GLFW_FKEY_KP_0 + (vk - VK_NUMPAD0);
#define NAV(k, g) \
    case k: return ext ? GLFW_FKEY_##g : GLFW_FKEY_KP_##g
    switch (vk) {
        NAV(VK_INSERT, INSERT); NAV(VK_DELETE, DELETE); NAV(VK_LEFT, LEFT); NAV(VK_RIGHT, RIGHT); NAV(VK_UP, UP); NAV(VK_DOWN, DOWN);
        NAV(VK_PRIOR, PAGE_UP); NAV(VK_NEXT, PAGE_DOWN); NAV(VK_HOME, HOME); NAV(VK_END, END);
        case VK_RETURN: return ext ? GLFW_FKEY_KP_ENTER : GLFW_FKEY_ENTER;
        case VK_ESCAPE: return GLFW_FKEY_ESCAPE;
        case VK_TAB: return GLFW_FKEY_TAB;
        case VK_BACK: return GLFW_FKEY_BACKSPACE;
        case VK_CAPITAL: return GLFW_FKEY_CAPS_LOCK;
        case VK_SCROLL: return GLFW_FKEY_SCROLL_LOCK;
        case VK_NUMLOCK: return GLFW_FKEY_NUM_LOCK;
        case VK_SNAPSHOT: return GLFW_FKEY_PRINT_SCREEN;
        case VK_PAUSE: return GLFW_FKEY_PAUSE;
        case VK_APPS: return GLFW_FKEY_MENU;
        case VK_CLEAR: return GLFW_FKEY_KP_BEGIN;
        case VK_DECIMAL: return GLFW_FKEY_KP_DECIMAL;
        case VK_DIVIDE: return GLFW_FKEY_KP_DIVIDE;
        case VK_MULTIPLY: return GLFW_FKEY_KP_MULTIPLY;
        case VK_SUBTRACT: return GLFW_FKEY_KP_SUBTRACT;
        case VK_ADD: return GLFW_FKEY_KP_ADD;
        case VK_SHIFT: return MapVirtualKeyW(sc, MAPVK_VSC_TO_VK_EX) == VK_RSHIFT ? GLFW_FKEY_RIGHT_SHIFT : GLFW_FKEY_LEFT_SHIFT;
        case VK_CONTROL: return ext ? GLFW_FKEY_RIGHT_CONTROL : GLFW_FKEY_LEFT_CONTROL;
        case VK_MENU: return ext ? GLFW_FKEY_RIGHT_ALT : GLFW_FKEY_LEFT_ALT;
        case VK_LWIN: return GLFW_FKEY_LEFT_SUPER;
        case VK_RWIN: return GLFW_FKEY_RIGHT_SUPER;
        case VK_MEDIA_PLAY_PAUSE: return GLFW_FKEY_MEDIA_PLAY_PAUSE;
        case VK_MEDIA_STOP: return GLFW_FKEY_MEDIA_STOP;
        case VK_MEDIA_NEXT_TRACK: return GLFW_FKEY_MEDIA_TRACK_NEXT;
        case VK_MEDIA_PREV_TRACK: return GLFW_FKEY_MEDIA_TRACK_PREVIOUS;
        case VK_VOLUME_DOWN: return GLFW_FKEY_LOWER_VOLUME;
        case VK_VOLUME_UP: return GLFW_FKEY_RAISE_VOLUME;
        case VK_VOLUME_MUTE: return GLFW_FKEY_MUTE_VOLUME;
    }
#undef NAV
    return 0;
}

/* the key on a US layout at this physical position */
static uint32_t
us_key(UINT sc) {
    static const char row[] = "\0\0" "1234567890-=\0\0qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./";
    return sc < sizeof row - 1 ? (uint32_t)(uint8_t)row[sc] : 0;
}

static uint32_t
layout_char(UINT vk, UINT sc, bool shift) {
    BYTE ks[256] = {0};
    wchar_t b[8];
    if (shift) ks[VK_SHIFT] = 0x80;
    /* flag 4: do not disturb dead key state */
    const int n = ToUnicodeEx(vk, sc, ks, b, 8, 4, GetKeyboardLayout(0));
    if (n == 2 && b[0] >= 0xd800 && b[0] < 0xdc00) return 0x10000 + ((uint32_t)(b[0] - 0xd800) << 10) + (uint32_t)(b[1] - 0xdc00);
    return (n == 1 || n < 0) && b[0] >= 32 && b[0] != 127 ? b[0] : 0;
}

static void
user_typed(Term *t) {
    t->view = 0;
    blink_on = true;
    last_input = GetTickCount64();
}

static void
send_text(const wchar_t *w, int n) {
    char *s = narrow(w, n);
    if (*s) {
        user_typed(tabs[active]->term);
        tab_write(tabs[active], s, strlen(s));
    }
    free(s);
}

/* returns false to let Windows handle the key */
static bool
on_key(UINT vk, LPARAM lp, int action) {
    Tab *tab = tabs[active];
    Term *t = tab->term;
    const UINT sc = (UINT)(lp >> 16) & 0xff;
    const bool ext = lp & 1 << 24;
    int mods = get_mods();
    /* TranslateMessage() has already queued the text of this key press */
    wchar_t text[16];
    int n = 0;
    bool dead = false;
    if (action != GLFW_RELEASE) {
        MSG m;
        while (n < 15 && (PeekMessageW(&m, hwnd, WM_CHAR, WM_DEADCHAR, PM_REMOVE) || PeekMessageW(&m, hwnd, WM_SYSCHAR, WM_SYSDEADCHAR, PM_REMOVE))) {
            if (m.message == WM_DEADCHAR || m.message == WM_SYSDEADCHAR) dead = true;
            else text[n++] = (wchar_t)m.wParam;
        }
    }
    text[n] = 0;
    if (vk == VK_PROCESSKEY) return false; /* the IME has it */
    if (tab->exited) {
        if (action == GLFW_PRESS && !(vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU)) tab_close(active);
        return true;
    }
    if (vk == VK_PACKET) return send_text(text, n), true;
    if ((mods & GLFW_MOD_ALT) && !(mods & GLFW_MOD_CONTROL) && (vk == VK_F4 || vk == VK_SPACE)) return false;
    const bool printable = n && text[0] >= 32 && text[0] != 127;
    if (down(VK_RMENU) && down(VK_CONTROL) && (printable || dead)) mods &= ~(GLFW_MOD_ALT | GLFW_MOD_CONTROL); /* AltGr */
    GLFWkeyevent e = {.action = action, .mods = mods};
    if (!(e.key = functional_key(vk, ext, sc))) {
        e.key = layout_char(vk, sc, false);
        if (e.key >= 'A' && e.key <= 'Z') e.key += 32;
        e.shifted_key = layout_char(vk, sc, true);
        if (e.shifted_key == e.key) e.shifted_key = 0;
        e.alternate_key = us_key(sc);
        if (e.alternate_key == e.key) e.alternate_key = 0;
    }
    const int bm = mods & ~GLFW_LOCK_MASK;
    for (int i = 0; i < C.nmap && e.key; i++) {
        const Binding *b = &C.map[i];
        const int want = b->mods & 0xffff;
        /* non-latin layouts fall back to the US key, like kitty's defaults */
        const bool hit = want == bm && (b->key == e.key || (e.key > 127 && e.key < GLFW_FKEY_FIRST && b->key == e.alternate_key) || (b->key == e.shifted_key && bm & GLFW_MOD_SHIFT));
        if (!hit) continue;
        if (action != GLFW_RELEASE) do_action(b);
        return true;
    }
    if (dead) return true;
    char *u = NULL, out[KEY_BUFFER_SIZE + 1];
    if (printable && !(mods & (GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER))) e.text = u = narrow(text, n);
    const int k = encode_glfw_key_event(&e, t->m_app_cursor, term_key_flags(t), NULL, out);
    if (k == SEND_TEXT_TO_CHILD) send_text(text, n);
    else if (k > 0) {
        if (action != GLFW_RELEASE && !is_modifier_key(e.key)) user_typed(t);
        tab_write(tab, out, (size_t)k);
    }
    free(u);
    return true;
}

/* =================================== mouse ================================= */
static struct {
    int button, clicks, x, y;
    bool selecting, reporting;
    ULONGLONG when;
} M = {.button = 3};

static void
on_mouse(int button, int action, LPARAM lp) {
    const int px = GET_X_LPARAM(lp), py = GET_Y_LPARAM(lp);
    Term *t = tabs[active]->term;
    RECT r;
    GetClientRect(hwnd, &r);
    if (action == 0 && tab_bar_shown() && (C.tab_top ? py < ch : py >= r.bottom - ch)) {
        const int i = px / tab_width(r.right);
        if (i < ntabs) button == 1 ? tab_close(i) : tab_select(i);
        return;
    }
    const int gx = px - pad, gy = py - grid_y();
    int cx = gx < 0 ? 0 : gx / cw, cy = gy < 0 ? -1 : gy / ch;
    const int raw_y = cy;
    if (cx >= t->cols) cx = t->cols - 1;
    cy = cy < 0 ? 0 : cy >= t->rows ? t->rows - 1 : cy;
    const int mods = (get_mods() & GLFW_MOD_SHIFT ? 1 : 0) | (get_mods() & GLFW_MOD_ALT ? 2 : 0) | (get_mods() & GLFW_MOD_CONTROL ? 4 : 0);
    const int qx = gx < 0 ? 0 : gx >= t->cols * cw ? t->cols * cw - 1 : gx, qy = gy < 0 ? 0 : gy >= t->rows * ch ? t->rows * ch - 1 : gy;
    if (action == 0) {
        M.button = button;
        SetCapture(hwnd);
        M.reporting = term_mouse_grabbed(t) && !(mods & 1); /* shift overrides, as in kitty */
    } else if (action == 1) {
        M.button = 3;
        ReleaseCapture();
    }
    if (M.reporting || (action == 2 && M.button == 3 && !(mods & 1))) {
        term_mouse(t, button, action, cx, cy, qx, qy, mods);
        if (action == 1) M.reporting = false;
        return;
    }
    const int y = cy - t->view;
    if (action == 0 && button == 0) {
        if ((mods & 5) == 5) { /* ctrl+shift+click */
            char *u = term_url_at(t, cx, y);
            if (u) open_url(u);
            free(u);
            return;
        }
        const ULONGLONG now = GetTickCount64();
        const bool again = now - M.when <= GetDoubleClickTime() && abs(px - M.x) < cw && abs(py - M.y) < ch;
        M.clicks = again ? M.clicks % 3 + 1 : 1;
        M.when = now, M.x = px, M.y = py;
        t->sel = false;
        if (M.clicks == 2) term_select_word(t, cx, y);
        else if (M.clicks == 3) term_select_line(t, y);
        else t->sx = t->ex = cx, t->sy = t->ey = y, M.selecting = true;
        redraw();
    } else if (action == 2 && M.selecting && (t->sel || abs(px - M.x) > cw / 3 || abs(py - M.y) > ch / 3)) {
        if (raw_y < 0) term_scroll_view(t, 1);
        else if (raw_y >= t->rows) term_scroll_view(t, -1);
        t->ex = cx, t->ey = cy - t->view, t->sel = true;
        redraw();
    } else if (action == 1 && button == 0) {
        M.selecting = false;
        if (t->sel && C.copy_on_select) copy_selection();
    } else if (action == 0 && button == 1) paste();
}

static void
on_wheel(int delta, bool horizontal, LPARAM lp) {
    static int acc;
    Term *t = tabs[active]->term;
    POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(hwnd, &p);
    acc += delta;
    const int notches = acc / WHEEL_DELTA;
    if (!notches) return;
    acc -= notches * WHEEL_DELTA;
    const int n = abs(notches), m = get_mods(), mods = (m & GLFW_MOD_SHIFT ? 1 : 0) | (m & GLFW_MOD_ALT ? 2 : 0) | (m & GLFW_MOD_CONTROL ? 4 : 0);
    if (term_mouse_grabbed(t) && !(mods & 1)) {
        const int gx = p.x - pad < 0 ? 0 : p.x - pad, gy = p.y - grid_y() < 0 ? 0 : p.y - grid_y();
        const int b = horizontal ? (notches > 0 ? 67 : 66) : notches > 0 ? 64 : 65;
        const int cx = gx / cw < t->cols ? gx / cw : t->cols - 1, cy = gy / ch < t->rows ? gy / ch : t->rows - 1;
        for (int i = 0; i < n; i++) term_mouse(t, b, 0, cx, cy, gx, gy, mods);
    } else if (horizontal) return;
    else if (t->alt) {
        const char *k = notches > 0 ? (t->m_app_cursor ? "\x1bOA" : "\x1b[A") : t->m_app_cursor ? "\x1bOB" : "\x1b[B";
        for (int i = 0; i < n * (int)(C.wheel + .5f); i++) tab_write(tabs[active], k, 3);
    } else {
        term_scroll_view(t, (int)((float)notches * C.wheel));
        redraw();
    }
}

static void
on_drop(HDROP d) {
    const UINT n = DragQueryFileW(d, 0xffffffff, NULL, 0);
    for (UINT i = 0; i < n; i++) {
        wchar_t p[MAX_PATH * 2], q[MAX_PATH * 2 + 4];
        if (!DragQueryFileW(d, i, p, COUNT(p))) continue;
        wsprintfW(q, wcschr(p, L' ') ? L"\"%s\"%s" : L"%s%s", p, i + 1 < n ? L" " : L"");
        char *s = narrow(q, -1);
        term_paste(tabs[active]->term, s, strlen(s));
        free(s);
    }
    DragFinish(d);
}

/* ================================== window ================================= */
static LRESULT CALLBACK
wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (!ntabs && msg != WM_DESTROY) return DefWindowProcW(h, msg, wp, lp);
    switch (msg) {
        case WM_APP_DATA: tab_data((int)wp); return 0;
        case WM_APP_EXIT: {
            const int i = tab_by_id((int)wp);
            if (i < 0) return 0;
            if (!hold) return tab_close(i), 0;
            tab_data((int)wp);
            tabs[i]->exited = true;
            static const char s[] = "\r\n\x1b[m[process exited, press a key to close]";
            term_feed(tabs[i]->term, s, sizeof s - 1);
            redraw();
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: ValidateRect(h, NULL), render(); return 0;
        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) layout(), render();
            return 0;
        case WM_DPICHANGED: {
            const RECT *r = (const RECT *)lp;
            dpi = HIWORD(wp);
            fonts_init();
            SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            layout(), render();
            return 0;
        }
        case WM_TIMER:
            if (wp == TIMER_RENDER) KillTimer(h, TIMER_RENDER), render();
            else if (wp == TIMER_BLINK) {
                const bool stop = C.blink_stop > 0 && GetTickCount64() - last_input > (ULONGLONG)(C.blink_stop * 1000);
                const bool on = stop || !focused || !blink_on;
                if (on != blink_on) blink_on = on, render();
            }
            return 0;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            focused = msg == WM_SETFOCUS;
            blink_on = true;
            last_input = GetTickCount64();
            term_focus(tabs[active]->term, focused);
            render();
            return 0;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (on_key((UINT)wp, lp, lp & 1 << 30 ? GLFW_REPEAT : GLFW_PRESS)) return ntabs ? redraw() : (void)0, 0;
            break;
        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (on_key((UINT)wp, lp, GLFW_RELEASE)) return 0;
            break;
        case WM_CHAR: { /* text with no key press of its own: IME, on-screen keyboards */
            static wchar_t hi;
            wchar_t w[2] = {hi, (wchar_t)wp};
            if (IS_HIGH_SURROGATE(wp)) return hi = (wchar_t)wp, 0;
            const bool pair = hi && IS_LOW_SURROGATE(wp);
            hi = 0;
            if (!tabs[active]->exited) send_text(pair ? w : w + 1, pair ? 2 : 1);
            return 0;
        }
        case WM_IME_STARTCOMPOSITION: {
            const Term *t = tabs[active]->term;
            const HIMC c = ImmGetContext(h);
            COMPOSITIONFORM f = {.dwStyle = CFS_POINT, .ptCurrentPos = {pad + t->cur.x * cw, grid_y() + t->cur.y * ch}};
            LOGFONTW lf;
            GetObjectW(fonts[0], sizeof lf, &lf);
            ImmSetCompositionWindow(c, &f);
            ImmSetCompositionFontW(c, &lf);
            ImmReleaseContext(h, c);
            break;
        }
        case WM_LBUTTONDOWN: on_mouse(0, 0, lp); return 0;
        case WM_MBUTTONDOWN: on_mouse(1, 0, lp); return 0;
        case WM_RBUTTONDOWN: on_mouse(2, 0, lp); return 0;
        case WM_LBUTTONUP: on_mouse(0, 1, lp); return 0;
        case WM_MBUTTONUP: on_mouse(1, 1, lp); return 0;
        case WM_RBUTTONUP: on_mouse(2, 1, lp); return 0;
        case WM_MOUSEMOVE: on_mouse(M.button, 2, lp); return 0;
        case WM_MOUSEWHEEL: on_wheel(GET_WHEEL_DELTA_WPARAM(wp), false, lp); return 0;
        case WM_MOUSEHWHEEL: on_wheel(GET_WHEEL_DELTA_WPARAM(wp), true, lp); return 0;
        case WM_CAPTURECHANGED: M.button = 3, M.selecting = false; return 0;
        case WM_DROPFILES: on_drop((HDROP)wp); return 0;
        case WM_CLOSE:
            while (ntabs) tab_close(ntabs - 1);
            return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* cerminality [-c conf] [-d dir] [--hold] [[-e] command ...] */
static void
parse_args(void) {
    int n;
    wchar_t **a = CommandLineToArgvW(GetCommandLineW(), &n);
    int i = 1;
    for (; a && i < n; i++) {
        if (i + 1 < n && (!lstrcmpW(a[i], L"-c") || !lstrcmpW(a[i], L"--config"))) GetFullPathNameW(a[++i], COUNT(conf_path), conf_path, NULL);
        else if (i + 1 < n && (!lstrcmpW(a[i], L"-d") || !lstrcmpW(a[i], L"--directory"))) lstrcpynW(start_dir, a[++i], MAX_PATH);
        else if (!lstrcmpW(a[i], L"--hold")) hold = true;
        else {
            if (!lstrcmpW(a[i], L"-e") || !lstrcmpW(a[i], L"--")) i++;
            break;
        }
    }
    if (!a || i >= n) return;
    /* quote the rest again, by the rules CommandLineToArgvW uses */
    size_t len = 1;
    for (int k = i; k < n; k++) len += wcslen(a[k]) * 2 + 4;
    wchar_t *d = start_cmd = xalloc(len * sizeof *d);
    for (; i < n; i++) {
        const bool q = !a[i][0] || wcspbrk(a[i], L" \t\"");
        size_t bs = 0;
        if (d != start_cmd) *d++ = ' ';
        if (q) *d++ = '"';
        for (const wchar_t *s = a[i]; *s; s++) {
            if (*s == '"')
                for (bs++; bs; bs--) *d++ = '\\';
            else bs = *s == '\\' ? bs + 1 : 0;
            *d++ = *s;
        }
        if (q) {
            while (bs--) *d++ = '\\';
            *d++ = '"';
        }
    }
    LocalFree(a);
}

int WINAPI
wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show) {
    (void)prev, (void)cmd;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    init_char_props();
    parse_args();
    conf_load();
    conpty_init();
    font_size = C.font_size;
    const WNDCLASSEXW wc = {.cbSize = sizeof wc,
                            .style = CS_OWNDC,
                            .lpfnWndProc = wndproc,
                            .hInstance = inst,
                            .hIcon = LoadIconW(NULL, IDI_APPLICATION),
                            .hCursor = LoadCursorW(NULL, IDC_IBEAM),
                            .lpszClassName = L"Cerminality"};
    if (!RegisterClassExW(&wc)) die(L"Failed to register the window class");
    hwnd = CreateWindowExW(0, L"Cerminality", L"Cerminality", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 640, 400, NULL, NULL, inst, NULL);
    if (!hwnd) die(L"Failed to create the window");
    dpi = (int)GetDpiForWindow(hwnd);
    if (dpi <= 0) dpi = 96;
    gl_init();
    fonts_init();
    RECT r = {0, 0, C.width_cells ? C.width * cw + 2 * pad : MulDiv(C.width, dpi, 96), C.height_cells ? C.height * ch + 2 * pad : MulDiv(C.height, dpi, 96)};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, (UINT)dpi);
    SetWindowPos(hwnd, NULL, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    set_opacity();
    DragAcceptFiles(hwnd, TRUE);
    layout();
    if (!tab_new()) return 1;
    last_input = GetTickCount64();
    if (blink_ms()) SetTimer(hwnd, TIMER_BLINK, blink_ms(), NULL);
    ShowWindow(hwnd, show);
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    /* let the shells get their close event */
    for (int i = 0; i < 60 && InterlockedCompareExchange(&reaping, 0, 0); i++) Sleep(50);
    ExitProcess(0);
}
