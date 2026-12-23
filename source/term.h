/* Cerminality, an unofficial Windows port of kitty (https://github.com/kovidgoyal/kitty)
 * Copyright (C) 2026 the Cerminality authors
 * Based on kitty, Copyright (C) Kovid Goyal <kovid at kovidgoyal.net>
 * SPDX-License-Identifier: GPL-3.0-only */
/* Cerminality: platform independent terminal core. GPL-3.0. */
#pragma once
#include "kitty/data-types.h"
#include "kitty/char-props.h"

/* colors: 0 = default, COL_IDX|n = palette, COL_RGB|0xrrggbb = direct */
#define COL_IDX 0x01000000u
#define COL_RGB 0x02000000u

enum { A_BOLD = 1, A_DIM = 2, A_ITALIC = 4, A_BLINK = 8, A_REVERSE = 16, A_STRIKE = 32, A_HIDDEN = 64, A_UL_SHIFT = 8, A_UL_MASK = 7 << 8 };
enum { CUR_BLOCK = 1, CUR_UNDERLINE = 2, CUR_BEAM = 3 };
#define MAX_CC 5

typedef struct {
    uint32_t ch, cc[MAX_CC], fg, bg, ul;
    uint16_t attrs, link;
    uint8_t width; /* 1, 2, or 0 for the right half of a wide char */
} Cell;

typedef struct {
    Cell *c;
    int n;
    bool wrapped, prompt;
} Line;

typedef struct {
    int x, y;
    uint32_t fg, bg, ul;
    uint16_t attrs, link;
    uint8_t g[2], gl;
    bool origin;
} Cursor;

typedef struct {
    uint32_t id, number;
    int w, h;
    uint8_t *rgba;   /* premultiplied */
    unsigned tex;    /* owned by the frontend */
    bool auto_id;
    uint64_t used;
} Image;

typedef struct {
    uint32_t img, pid;
    int x, y, cols, rows; /* cells covered; y is relative to the screen top, negative in history */
    int sx, sy, sw, sh, xoff, yoff, z;
    bool scaled, alt;
} Placement;

typedef struct {
    void *ud;
    void (*write)(void *ud, const char *data, size_t n);
    void (*title)(void *ud, const char *utf8);
    void (*bell)(void *ud);
    void (*set_clipboard)(void *ud, const char *utf8, size_t n);
    uint8_t *(*read_file)(void *ud, const char *utf8_path, bool is_temp, size_t *n); /* malloc()ed */
    void (*free_texture)(void *ud, unsigned tex);
} Host;

typedef struct {
    uint32_t palette[256], fg, bg, cursor, cursor_text; /* 0xrrggbb */
    int cursor_shape, scrollback;
    bool cursor_blink;
} TermConfig;

typedef struct Term {
    Host host;
    TermConfig cfg, col; /* col: live colors, changed by escape codes */
    int cols, rows, cell_w, cell_h;
    Line *scr[2]; /* main, alternate */
    int alt;
    Line *hist;
    int hist_cap, hist_start, hist_count, view; /* view: lines scrolled back */
    Cursor cur, saved[2];
    int top, bot;
    bool *tabs;
    int last_x, last_y;
    uint32_t last_ch;
    GraphemeSegmentationResult seg;
    /* modes */
    bool m_app_cursor, m_app_keypad, m_wrap, m_visible, m_insert, m_newline, m_focus, m_paste, m_sync, m_sgr_mouse, m_pixel_mouse, m_x10, m_btn, m_drag, m_any,
        m_resize, m_false;
    int cursor_shape;
    bool cursor_blink;
    uint8_t kb[2][16];
    int kbn[2];
    /* parser */
    int state, nparam;
    uint32_t param[32];
    bool sub[32], param_seen;
    char priv, inter;
    uint32_t u8, u8min;
    int u8left;
    char *str;
    size_t strn, strcap;
    char strkind;
    /* graphics */
    Image *img;
    int nimg;
    Placement *plc;
    int nplc;
    uint32_t next_auto;
    uint64_t clock;
    struct GCmd *load;
    uint8_t *loadbuf;
    size_t loadn, loadcap;
    /* hyperlinks */
    char **links;
    int nlinks;
    /* selection, y like Placement.y */
    bool sel;
    int sx, sy, ex, ey;
    int mouse_x, mouse_y;
    bool dirty;
} Term;

Term *term_new(int cols, int rows, int cell_w, int cell_h, const TermConfig *cfg, const Host *host);
void term_free(Term *t);
void term_config(Term *t, const TermConfig *cfg);
void term_feed(Term *t, const char *data, size_t n);
void term_resize(Term *t, int cols, int rows, int cell_w, int cell_h);
void term_reset(Term *t);
Line *term_line(Term *t, int y); /* y < 0 is history */
void term_scroll_view(Term *t, int lines);
bool term_scroll_to_prompt(Term *t, int dir);
unsigned term_key_flags(const Term *t);
bool term_mouse_grabbed(const Term *t);
/* button: 0-2 left/middle/right, 3 none, 64/65 wheel. action: 0 press, 1 release, 2 move */
bool term_mouse(Term *t, int button, int action, int cx, int cy, int px, int py, int mods);
void term_focus(Term *t, bool in);
void term_paste(Term *t, const char *utf8, size_t n);
void term_select_word(Term *t, int x, int y);
void term_select_line(Term *t, int y);
bool term_selected(const Term *t, int x, int y);
char *term_selection_text(Term *t);
char *term_url_at(Term *t, int x, int y);
bool parse_color(const char *s, uint32_t *rgb);

/* graphics.c */
void graphics_command(Term *t, const char *s, size_t n);
void graphics_scroll(Term *t, int top, int bot, int n, bool into_history);
void graphics_clear(Term *t, bool alt_only);
void graphics_free(Term *t);
Image *graphics_image(Term *t, uint32_t id);
size_t b64_decode(const char *s, size_t n, uint8_t *out);
size_t b64_encode(const uint8_t *s, size_t n, char *out);
void term_index(Term *t);
void term_write(Term *t, const char *fmt, ...);
