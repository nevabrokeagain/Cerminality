/* Cerminality, an unofficial Windows port of kitty (https://github.com/kovidgoyal/kitty)
 * Copyright (C) 2026 the Cerminality authors
 * Based on kitty, Copyright (C) Kovid Goyal <kovid at kovidgoyal.net>
 * SPDX-License-Identifier: GPL-3.0-only */
/* Cerminality: escape code parser and screen model. GPL-3.0.
 * Widths and grapheme clustering use kitty's own tables (kitty/char-props*). */
#include "term.h"
#include "kitty/charsets.h"
#include "kitty/keys.h"
#include <stdarg.h>

enum { S_GROUND, S_ESC, S_ESC_INTER, S_CSI, S_CSI_IGNORE, S_STR, S_STR_ESC };
#define MAX_STR (16u << 20)
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define L(y) (&t->scr[t->alt][y])

/* ---- utf-8 ---- */
uint32_t
decode_utf8(uint32_t *state, uint32_t *cp, uint8_t b) {
    if (*state == UTF8_ACCEPT) {
        if (b < 0x80) *cp = b;
        else if ((b & 0xe0) == 0xc0) *cp = b & 0x1f, *state = 2;
        else if ((b & 0xf0) == 0xe0) *cp = b & 0x0f, *state = 3;
        else if ((b & 0xf8) == 0xf0) *cp = b & 0x07, *state = 4;
        else *state = UTF8_REJECT;
    } else if (*state >= 2 && (b & 0xc0) == 0x80) {
        *cp = *cp << 6 | (b & 0x3f);
        *state = *state == 2 ? UTF8_ACCEPT : *state - 1;
    } else *state = UTF8_REJECT;
    return *state;
}

unsigned int
encode_utf8(uint32_t c, char *d) {
    if (c < 0x80) return d[0] = (char)c, 1;
    if (c < 0x800) return d[0] = (char)(c >> 6 | 0xc0), d[1] = (char)((c & 63) | 0x80), 2;
    if (c < 0x10000) return d[0] = (char)(c >> 12 | 0xe0), d[1] = (char)((c >> 6 & 63) | 0x80), d[2] = (char)((c & 63) | 0x80), 3;
    if (c < 0x110000)
        return d[0] = (char)(c >> 18 | 0xf0), d[1] = (char)((c >> 12 & 63) | 0x80), d[2] = (char)((c >> 6 & 63) | 0x80), d[3] = (char)((c & 63) | 0x80), 4;
    return 0;
}

/* ---- lines ---- */
static Cell
blank(const Term *t) {
    return (Cell){.bg = t->cur.bg, .width = 1};
}

static void
line_clear(Term *t, Line *l, int a, int b) {
    if (a < 0) a = 0;
    if (b > l->n) b = l->n;
    if (a >= b) return;
    if (l->c[a].width == 0 && a > 0) l->c[a - 1] = (Cell){.bg = l->c[a - 1].bg, .width = 1};
    if (b < l->n && l->c[b].width == 0) l->c[b] = (Cell){.bg = l->c[b].bg, .width = 1};
    const Cell e = blank(t);
    for (int i = a; i < b; i++) l->c[i] = e;
    if (b == l->n) l->wrapped = false;
}

static void
line_init(Term *t, Line *l, int n) {
    if (l->n != n || !l->c) {
        l->c = realloc(l->c, sizeof(Cell) * (size_t)n);
        if (!l->c) abort();
        l->n = n;
    }
    const Cell e = blank(t);
    for (int i = 0; i < n; i++) l->c[i] = e;
    l->wrapped = l->prompt = false;
}

static void
line_resize(Line *l, int n) {
    const int old = l->n;
    if (old == n) return;
    l->c = realloc(l->c, sizeof(Cell) * (size_t)n);
    if (!l->c) abort();
    for (int i = old; i < n; i++) l->c[i] = (Cell){.width = 1};
    if (n < old && l->c[n - 1].width == 2) l->c[n - 1] = (Cell){.width = 1};
    if (n > old) l->wrapped = false;
    l->n = n;
}

Line *
term_line(Term *t, int y) {
    if (y >= 0) return y < t->rows ? L(y) : NULL;
    if (-y > t->hist_count) return NULL;
    return &t->hist[(t->hist_start + t->hist_count + y) % t->hist_cap];
}

/* takes ownership of l's cells and leaves recycled ones (or none) in their place */
static void
hist_push(Term *t, Line *l) {
    if (!t->hist_cap) return;
    int slot;
    if (t->hist_count < t->hist_cap) slot = (t->hist_start + t->hist_count++) % t->hist_cap;
    else {
        slot = t->hist_start;
        t->hist_start = (t->hist_start + 1) % t->hist_cap;
    }
    const Line old = t->hist[slot];
    t->hist[slot] = *l;
    *l = old;
}

static void
sel_scroll(Term *t, int top, int bot, int n, bool into_history) {
    if (!t->sel) return;
    const int lo = t->sy < t->ey ? t->sy : t->ey, hi = t->sy < t->ey ? t->ey : t->sy;
    if (hi < top && !into_history) return;
    if (lo > bot) return;
    if (!into_history && (lo - n < top || hi - n > bot)) t->sel = false;
    if (into_history && hi > bot) t->sel = false;
    t->sy -= n;
    t->ey -= n;
    if (into_history && (t->sy < -t->hist_count || t->ey < -t->hist_count)) t->sel = false;
}

static void
scroll_up(Term *t, int top, int bot, int n) {
    n = CLAMP(n, 0, bot - top + 1);
    if (!n) return;
    const bool keep = top == 0 && !t->alt && t->hist_cap;
    Line *s = t->scr[t->alt];
    for (int k = 0; k < n; k++) {
        Line l = s[top];
        if (keep) hist_push(t, &l);
        memmove(s + top, s + top + 1, sizeof(Line) * (size_t)(bot - top));
        line_init(t, &l, t->cols);
        s[bot] = l;
    }
    if (keep && t->view) t->view = CLAMP(t->view + n, 0, t->hist_count);
    sel_scroll(t, top, bot, n, keep);
    graphics_scroll(t, top, bot, n, keep);
}

static void
scroll_down(Term *t, int top, int bot, int n) {
    n = CLAMP(n, 0, bot - top + 1);
    if (!n) return;
    Line *s = t->scr[t->alt];
    for (int k = 0; k < n; k++) {
        Line l = s[bot];
        memmove(s + top + 1, s + top, sizeof(Line) * (size_t)(bot - top));
        line_init(t, &l, t->cols);
        s[top] = l;
    }
    sel_scroll(t, top, bot, -n, false);
    graphics_scroll(t, top, bot, -n, false);
}

void
term_index(Term *t) {
    if (t->cur.y == t->bot) scroll_up(t, t->top, t->bot, 1);
    else if (t->cur.y < t->rows - 1) t->cur.y++;
}

static void
reverse_index(Term *t) {
    if (t->cur.y == t->top) scroll_down(t, t->top, t->bot, 1);
    else if (t->cur.y > 0) t->cur.y--;
}

static void
touch(Term *t, int y) {
    if (!t->sel) return;
    const int lo = t->sy < t->ey ? t->sy : t->ey, hi = t->sy < t->ey ? t->ey : t->sy;
    if (y >= lo && y <= hi) t->sel = false;
}

/* ---- output ---- */
void
term_write(Term *t, const char *fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) t->host.write(t->host.ud, b, (size_t)n < sizeof b ? (size_t)n : sizeof b - 1);
}

static uint32_t
dec_graphics(uint32_t c) {
    static const uint16_t m[] = {0x25c6, 0x2592, 0x2409, 0x240c, 0x240d, 0x240a, 0xb0,   0xb1,   0x2424, 0x240b, 0x2518, 0x2510, 0x250c, 0x2514, 0x253c, 0x23ba,
                                 0x23bb, 0x2500, 0x23bc, 0x23bd, 0x251c, 0x2524, 0x2534, 0x252c, 0x2502, 0x2264, 0x2265, 0x3c0,  0x2260, 0xa3,   0xb7};
    return c >= 0x60 && c <= 0x7e ? m[c - 0x60] : c;
}

static void
print(Term *t, uint32_t ch) {
    if (t->cur.g[t->cur.gl]) ch = dec_graphics(ch);
    const CharProps p = char_props_for(ch);
    if (p.is_invalid) return;
    int w = wcwidth_std(p);
    if (w < 0) w = 1;
    if (w > 2) w = 2;
    if (t->last_x < 0) grapheme_segmentation_reset(&t->seg);
    t->seg = grapheme_segmentation_step(t->seg, p);
    if (w == 0 || (t->seg.add_to_current_cell && t->last_x >= 0)) {
        if (t->last_x < 0) return;
        Line *l = L(t->last_y);
        Cell *c = &l->c[t->last_x];
        for (int i = 0; i < MAX_CC; i++)
            if (!c->cc[i]) {
                c->cc[i] = ch;
                break;
            }
        if (ch == 0xfe0f && c->width == 1 && char_props_for(c->ch).is_emoji_presentation_base && t->last_x + 1 < t->cols) {
            line_clear(t, l, t->last_x + 1, t->last_x + 2);
            c->width = 2;
            c[1].width = 0;
            if (t->cur.x == t->last_x + 1) t->cur.x++;
        }
        return;
    }
    if (t->cur.x + w > t->cols) {
        if (t->m_wrap) {
            L(t->cur.y)->wrapped = true;
            t->cur.x = 0;
            term_index(t);
        } else t->cur.x = t->cols - w;
        if (t->cur.x < 0) return;
    }
    touch(t, t->cur.y);
    Line *l = L(t->cur.y);
    const int x = t->cur.x;
    if (t->m_insert && x + w < t->cols) {
        line_clear(t, l, t->cols - w, t->cols);
        memmove(l->c + x + w, l->c + x, sizeof(Cell) * (size_t)(t->cols - x - w));
    }
    if (l->c[x].width == 0 && x > 0) l->c[x - 1] = (Cell){.bg = l->c[x - 1].bg, .width = 1};
    if (x + w < t->cols && l->c[x + w].width == 0) l->c[x + w] = (Cell){.bg = l->c[x + w].bg, .width = 1};
    l->c[x] = (Cell){.ch = ch, .fg = t->cur.fg, .bg = t->cur.bg, .ul = t->cur.ul, .attrs = t->cur.attrs, .link = t->cur.link, .width = (uint8_t)w};
    if (w == 2) {
        l->c[x + 1] = l->c[x];
        l->c[x + 1].ch = 0;
        l->c[x + 1].width = 0;
    }
    t->last_x = x;
    t->last_y = t->cur.y;
    t->last_ch = ch;
    t->cur.x = x + w;
}

/* ---- modes ---- */
static bool *
mode_ptr(Term *t, int m, bool priv) {
    if (!priv) return m == 4 ? &t->m_insert : m == 20 ? &t->m_newline : NULL;
    switch (m) {
        case 1: return &t->m_app_cursor;
        case 6: return &t->cur.origin;
        case 7: return &t->m_wrap;
        case 9: return &t->m_x10;
        case 12: return &t->cursor_blink;
        case 25: return &t->m_visible;
        case 1000: return &t->m_btn;
        case 1002: return &t->m_drag;
        case 1003: return &t->m_any;
        case 1004: return &t->m_focus;
        case 1006: return &t->m_sgr_mouse;
        case 1016: return &t->m_pixel_mouse;
        case 2004: return &t->m_paste;
        case 2026: return &t->m_sync;
        case 2048: return &t->m_resize;
    }
    return NULL;
}

static void
report_size(Term *t) {
    if (t->m_resize) term_write(t, "\x1b[48;%d;%d;%d;%dt", t->rows, t->cols, t->rows * t->cell_h, t->cols * t->cell_w);
}

static void
save_cursor(Term *t) {
    t->saved[t->alt] = t->cur;
}

static void
restore_cursor(Term *t) {
    t->cur = t->saved[t->alt];
    t->cur.x = CLAMP(t->cur.x, 0, t->cols);
    t->cur.y = CLAMP(t->cur.y, 0, t->rows - 1);
}

static void
set_alt(Term *t, bool on, bool save, bool clear) {
    if (on == !!t->alt) return;
    if (on && save) save_cursor(t);
    t->sel = false;
    t->view = 0;
    const Cursor c = t->cur;
    t->alt = on;
    t->cur = c;
    if (on && clear) {
        graphics_clear(t, true);
        for (int y = 0; y < t->rows; y++) line_init(t, L(y), t->cols);
    }
    if (!on) {
        graphics_clear(t, true);
        if (save) restore_cursor(t);
    }
}

static void
set_mode(Term *t, int m, bool priv, bool on) {
    if (priv) switch (m) {
            case 47:
            case 1047: set_alt(t, on, false, true); return;
            case 1048: on ? save_cursor(t) : restore_cursor(t); return;
            case 1049: set_alt(t, on, true, true); return;
        }
    bool *p = mode_ptr(t, m, priv);
    if (!p) return;
    *p = on;
    if (priv && m == 6) t->cur.x = 0, t->cur.y = on ? t->top : 0;
    if (priv && m == 2048 && on) report_size(t);
}

unsigned
term_key_flags(const Term *t) {
    return t->kbn[t->alt] ? t->kb[t->alt][t->kbn[t->alt] - 1] : 0;
}

/* CSI ... u, the kitty keyboard protocol */
static void
kitty_keyboard(Term *t, unsigned a, unsigned b, int n) {
    uint8_t *s = t->kb[t->alt];
    int *c = &t->kbn[t->alt];
    a &= 0x1f;
    switch (t->priv) {
        case '?': term_write(t, "\x1b[?%uu", term_key_flags(t)); break;
        case '=':
            if (!*c) s[(*c)++] = 0;
            if (n < 2 || b <= 1) s[*c - 1] = (uint8_t)a;
            else if (b == 2) s[*c - 1] |= (uint8_t)a;
            else if (b == 3) s[*c - 1] &= (uint8_t)~a;
            break;
        case '>':
            if (*c == 16) memmove(s, s + 1, 15), (*c)--;
            s[(*c)++] = (uint8_t)a;
            break;
    }
}

/* ---- SGR ---- */
static int
sgr_color(Term *t, int i, uint32_t *out) {
    const int n = t->nparam;
    if (i + 1 >= n) return n;
    const uint32_t *p = t->param;
    int e = i + 1;
    if (t->sub[i + 1]) {
        while (e < n && t->sub[e]) e++;
        const int cnt = e - i - 1;
        if (p[i + 1] == 5 && cnt >= 2) *out = COL_IDX | (p[i + 2] & 255);
        else if (p[i + 1] == 2 && cnt >= 4) {
            const int o = cnt >= 5 ? i + 3 : i + 2; /* 38:2:<colorspace>:r:g:b */
            *out = COL_RGB | (p[o] & 255) << 16 | (p[o + 1] & 255) << 8 | (p[o + 2] & 255);
        }
        return e;
    }
    if (p[i + 1] == 5 && i + 2 < n) return *out = COL_IDX | (p[i + 2] & 255), i + 3;
    if (p[i + 1] == 2 && i + 4 < n) return *out = COL_RGB | (p[i + 2] & 255) << 16 | (p[i + 3] & 255) << 8 | (p[i + 4] & 255), i + 5;
    return n;
}

static void
sgr(Term *t) {
    Cursor *c = &t->cur;
    if (!t->nparam) t->nparam = 1, t->param[0] = 0;
    for (int i = 0; i < t->nparam;) {
        const uint32_t p = t->param[i];
        if (p == 38 || p == 48 || p == 58) {
            i = sgr_color(t, i, p == 38 ? &c->fg : p == 48 ? &c->bg : &c->ul);
            continue;
        }
#define UL(n) c->attrs = (uint16_t)((c->attrs & ~A_UL_MASK) | (n) << A_UL_SHIFT)
        switch (p) {
            case 0: c->fg = c->bg = c->ul = 0, c->attrs = 0; break;
            case 1: c->attrs |= A_BOLD; break;
            case 2: c->attrs |= A_DIM; break;
            case 3: c->attrs |= A_ITALIC; break;
            case 4: UL(i + 1 < t->nparam && t->sub[i + 1] ? (t->param[i + 1] <= 5 ? t->param[i + 1] : 1) : 1); break;
            case 5:
            case 6: c->attrs |= A_BLINK; break;
            case 7: c->attrs |= A_REVERSE; break;
            case 8: c->attrs |= A_HIDDEN; break;
            case 9: c->attrs |= A_STRIKE; break;
            case 21: UL(2); break;
            case 22: c->attrs &= (uint16_t)~(A_BOLD | A_DIM); break;
            case 23: c->attrs &= (uint16_t)~A_ITALIC; break;
            case 24: UL(0); break;
            case 25: c->attrs &= (uint16_t)~A_BLINK; break;
            case 27: c->attrs &= (uint16_t)~A_REVERSE; break;
            case 28: c->attrs &= (uint16_t)~A_HIDDEN; break;
            case 29: c->attrs &= (uint16_t)~A_STRIKE; break;
            case 39: c->fg = 0; break;
            case 49: c->bg = 0; break;
            case 59: c->ul = 0; break;
            default:
                if (p >= 30 && p <= 37) c->fg = COL_IDX | (p - 30);
                else if (p >= 40 && p <= 47) c->bg = COL_IDX | (p - 40);
                else if (p >= 90 && p <= 97) c->fg = COL_IDX | (p - 82);
                else if (p >= 100 && p <= 107) c->bg = COL_IDX | (p - 92);
        }
#undef UL
        for (i++; i < t->nparam && t->sub[i]; i++) {}
    }
}

/* ---- CSI ---- */
static void
move_to(Term *t, int x, int y) {
    const int lo = t->cur.origin ? t->top : 0, hi = t->cur.origin ? t->bot : t->rows - 1;
    t->cur.x = CLAMP(x, 0, t->cols - 1);
    t->cur.y = CLAMP(y + lo, lo, hi);
}

static void
move_tabs(Term *t, int n) {
    int x = t->cur.x;
    for (; n > 0 && x < t->cols - 1; n--)
        do x++;
        while (x < t->cols - 1 && !t->tabs[x]);
    for (; n < 0 && x > 0; n++)
        do x--;
        while (x > 0 && (x >= t->cols || !t->tabs[x]));
    t->cur.x = x;
}

static void
csi(Term *t, char f) {
    const int p0 = t->nparam > 0 ? (int)t->param[0] : 0, p1 = t->nparam > 1 ? (int)t->param[1] : 0;
    const int n = p0 ? p0 : 1;
    Cursor *c = &t->cur;
    Line *l = L(c->y);
    const int x = c->x < t->cols ? c->x : t->cols - 1;
    if (t->inter) {
        if (t->inter == ' ' && f == 'q') {
            t->cursor_shape = p0 == 0 ? t->cfg.cursor_shape : p0 <= 2 ? CUR_BLOCK : p0 <= 4 ? CUR_UNDERLINE : CUR_BEAM;
            t->cursor_blink = p0 == 0 ? t->cfg.cursor_blink : p0 & 1;
        } else if (t->inter == '$' && f == 'p') {
            const bool priv = t->priv == '?';
            const bool *m = mode_ptr(t, p0, priv);
            int v = m ? (*m ? 1 : 2) : 0;
            if (priv && (p0 == 1049 || p0 == 1047 || p0 == 47)) v = t->alt ? 1 : 2;
            term_write(t, "\x1b[%s%d;%d$y", priv ? "?" : "", p0, v);
        } else if (t->inter == '!' && f == 'p') term_reset(t);
        return;
    }
    if (t->priv) {
        if (f == 'u') {
            if (t->priv == '<') {
                int *k = &t->kbn[t->alt];
                *k = n >= *k ? 0 : *k - n;
            } else kitty_keyboard(t, (unsigned)p0, (unsigned)p1, t->nparam);
        } else if (t->priv == '?' && (f == 'h' || f == 'l'))
            for (int i = 0; i < t->nparam; i++) set_mode(t, (int)t->param[i], true, f == 'h');
        else if (t->priv == '?' && f == 'n' && p0 == 6) term_write(t, "\x1b[?%d;%dR", c->y + 1 - (c->origin ? t->top : 0), x + 1);
        else if (t->priv == '>' && f == 'c') term_write(t, "\x1b[>1;4000;0c");
        else if (t->priv == '>' && f == 'q') term_write(t, "\x1bP>|Cerminality(0.1.0)\x1b\\");
        else if (t->priv == '?' && f == 'J') goto erase_display;
        else if (t->priv == '?' && f == 'K') goto erase_line;
        return;
    }
    switch (f) {
        case 'A': c->y = CLAMP(c->y - n, c->y >= t->top ? t->top : 0, t->rows - 1), c->x = x; break;
        case 'e':
        case 'B': c->y = CLAMP(c->y + n, 0, c->y <= t->bot ? t->bot : t->rows - 1), c->x = x; break;
        case 'a':
        case 'C': c->x = CLAMP(x + n, 0, t->cols - 1); break;
        case 'D': c->x = CLAMP(x - n, 0, t->cols - 1); break;
        case 'E': c->y = CLAMP(c->y + n, 0, c->y <= t->bot ? t->bot : t->rows - 1), c->x = 0; break;
        case 'F': c->y = CLAMP(c->y - n, c->y >= t->top ? t->top : 0, t->rows - 1), c->x = 0; break;
        case '`':
        case 'G': c->x = CLAMP(n - 1, 0, t->cols - 1); break;
        case 'd': move_to(t, x, n - 1); break;
        case 'f':
        case 'H': move_to(t, (p1 ? p1 : 1) - 1, n - 1); break;
        case 'I': move_tabs(t, n > t->cols ? t->cols : n); break;
        case 'Z': move_tabs(t, -(n > t->cols ? t->cols : n)); break;
        case 'J':
        erase_display:
            if (p0 == 0) {
                line_clear(t, l, x, t->cols);
                for (int y = c->y; y < t->rows; y++) {
                    touch(t, y);
                    if (y > c->y) line_init(t, L(y), t->cols);
                }
            } else if (p0 == 1) {
                line_clear(t, l, 0, x + 1);
                for (int y = 0; y <= c->y; y++) {
                    touch(t, y);
                    if (y < c->y) line_init(t, L(y), t->cols);
                }
            } else if (p0 == 2 || p0 == 3 || p0 == 22) {
                if (p0 == 22 && !t->alt) scroll_up(t, 0, t->rows - 1, t->rows);
                if (p0 == 3) {
                    t->hist_count = t->hist_start = t->view = 0;
                    t->sel = false;
                } else {
                    for (int y = 0; y < t->rows; y++) line_init(t, L(y), t->cols), touch(t, y);
                }
                graphics_clear(t, false);
            }
            break;
        case 'K':
        erase_line:
            touch(t, c->y);
            if (p0 == 0) line_clear(t, l, x, t->cols);
            else if (p0 == 1) line_clear(t, l, 0, x + 1);
            else if (p0 == 2) line_clear(t, l, 0, t->cols);
            break;
        case 'X': touch(t, c->y), line_clear(t, l, x, n > t->cols - x ? t->cols : x + n); break;
        case 'P':
        case '@': {
            const int k = CLAMP(n, 0, t->cols - x), rest = t->cols - x - k;
            touch(t, c->y);
            /* blank wide chars that would be split at the edit points */
            if (l->c[x].width == 0 && x > 0) l->c[x - 1] = l->c[x] = blank(t);
            if (f == 'P') {
                if (x + k < t->cols && l->c[x + k].width == 0) l->c[x + k] = blank(t);
                memmove(l->c + x, l->c + x + k, sizeof(Cell) * (size_t)rest);
                line_clear(t, l, t->cols - k, t->cols);
            } else {
                line_clear(t, l, t->cols - k, t->cols);
                memmove(l->c + x + k, l->c + x, sizeof(Cell) * (size_t)rest);
                for (int i = 0; i < k; i++) l->c[x + i] = blank(t);
            }
            break;
        }
        case 'L':
            if (c->y >= t->top && c->y <= t->bot) scroll_down(t, c->y, t->bot, n), c->x = 0;
            break;
        case 'M':
            if (c->y >= t->top && c->y <= t->bot) {
                /* deleted lines never go to the scrollback */
                const int cap = t->hist_cap;
                t->hist_cap = 0;
                scroll_up(t, c->y, t->bot, n);
                t->hist_cap = cap;
                c->x = 0;
            }
            break;
        case 'S': scroll_up(t, t->top, t->bot, n); break;
        case 'T':
            if (t->nparam <= 1) scroll_down(t, t->top, t->bot, n);
            break;
        case 'b':
            if (t->last_ch)
                for (int i = 0, k = CLAMP(n, 0, t->cols * t->rows); i < k; i++) print(t, t->last_ch);
            return; /* keep last_x */
        case 'm': sgr(t); break;
        case 'g':
            if (p0 == 0) t->tabs[x] = false;
            else if (p0 == 3) memset(t->tabs, 0, (size_t)t->cols * sizeof(bool));
            break;
        case 'h':
        case 'l':
            for (int i = 0; i < t->nparam; i++) set_mode(t, (int)t->param[i], false, f == 'h');
            break;
        case 'n':
            if (p0 == 5) term_write(t, "\x1b[0n");
            else if (p0 == 6) term_write(t, "\x1b[%d;%dR", c->y + 1 - (c->origin ? t->top : 0), x + 1);
            break;
        case 'c':
            if (p0 == 0) term_write(t, "\x1b[?62;52c");
            break;
        case 'r': {
            const int a = p0 ? p0 : 1, b = p1 && p1 <= t->rows ? p1 : t->rows;
            if (a < b) {
                t->top = a - 1;
                t->bot = b - 1;
                move_to(t, 0, 0);
            }
            break;
        }
        case 's': save_cursor(t); break;
        case 'u': restore_cursor(t); break;
        case 't':
            if (p0 == 14) term_write(t, "\x1b[4;%d;%dt", t->rows * t->cell_h, t->cols * t->cell_w);
            else if (p0 == 16) term_write(t, "\x1b[6;%d;%dt", t->cell_h, t->cell_w);
            else if (p0 == 18) term_write(t, "\x1b[8;%d;%dt", t->rows, t->cols);
            break;
    }
}

/* ---- ESC ---- */
static void
esc(Term *t, char f) {
    if (t->inter) {
        if (t->inter == '(' || t->inter == ')') t->cur.g[t->inter == ')'] = f == '0';
        else if (t->inter == '#' && f == '8') {
            t->top = 0, t->bot = t->rows - 1;
            t->cur.x = t->cur.y = 0;
            for (int y = 0; y < t->rows; y++) {
                line_init(t, L(y), t->cols);
                for (int x = 0; x < t->cols; x++) L(y)->c[x].ch = 'E';
            }
        }
        return;
    }
    switch (f) {
        case '7': save_cursor(t); break;
        case '8': restore_cursor(t); break;
        case 'D': term_index(t); break;
        case 'E': t->cur.x = 0, term_index(t); break;
        case 'M': reverse_index(t); break;
        case 'H': t->tabs[t->cur.x < t->cols ? t->cur.x : t->cols - 1] = true; break;
        case 'c': term_reset(t); break;
        case '=': t->m_app_keypad = true; break;
        case '>': t->m_app_keypad = false; break;
    }
}

/* ---- strings: OSC, DCS, APC ---- */
static int
hexv(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

bool
parse_color(const char *s, uint32_t *rgb) {
    uint32_t v[3] = {0};
    if (*s == '#') {
        s++;
        const size_t n = strlen(s);
        if (n % 3 || !n || n > 12) return false;
        const size_t w = n / 3;
        for (size_t i = 0; i < 3; i++) {
            uint32_t a = 0;
            for (size_t k = 0; k < w; k++) {
                const int h = hexv(s[i * w + k]);
                if (h < 0) return false;
                a = a << 4 | (uint32_t)h;
            }
            v[i] = w == 1 ? a * 17 : a >> (4 * (w - 2));
        }
    } else if (!strncmp(s, "rgb:", 4)) {
        s += 4;
        for (int i = 0; i < 3; i++) {
            uint32_t a = 0, max = 0;
            for (; hexv(*s) >= 0 && max < 0xffff; s++) a = a << 4 | (uint32_t)hexv(*s), max = max << 4 | 15;
            if (!max || (i < 2 ? *s++ != '/' : *s != 0)) return false;
            v[i] = a * 255 / max;
        }
    } else return false;
    *rgb = v[0] << 16 | v[1] << 8 | v[2];
    return true;
}

static void
osc_color(Term *t, const char *what, uint32_t *c, const char *arg, bool bel) {
    if (!strcmp(arg, "?")) {
        const unsigned r = *c >> 16 & 255, g = *c >> 8 & 255, b = *c & 255;
        term_write(t, "\x1b]%s;rgb:%02x%02x/%02x%02x/%02x%02x%s", what, r, r, g, g, b, b, bel ? "\a" : "\x1b\\");
    } else parse_color(arg, c);
}

static uint16_t
intern_link(Term *t, const char *url) {
    for (int i = t->nlinks - 1; i >= 0 && i > t->nlinks - 64; i--)
        if (!strcmp(t->links[i], url)) return (uint16_t)(i + 1);
    if (t->nlinks >= 65534 || strlen(url) > 4096) return 0;
    if (!(t->nlinks & (t->nlinks + 1))) {
        char **p = realloc(t->links, sizeof(char *) * (size_t)(t->nlinks + 1) * 2);
        if (!p) return 0;
        t->links = p;
    }
    if (!(t->links[t->nlinks] = strdup(url))) return 0;
    return (uint16_t)++t->nlinks;
}

static void
osc(Term *t, char *s, bool bel) {
    char *arg = strchr(s, ';');
    if (arg) *arg++ = 0;
    const int code = *s >= '0' && *s <= '9' ? atoi(s) : -1;
    if (!arg) arg = s + strlen(s);
    switch (code) {
        case 0:
        case 2: t->host.title(t->host.ud, arg); break;
        case 4:
            while (*arg) {
                char *spec = strchr(arg, ';');
                if (!spec) break;
                *spec++ = 0;
                char *next = strchr(spec, ';');
                if (next) *next++ = 0;
                const int i = atoi(arg);
                if (i >= 0 && i < 256) {
                    char w[16];
                    snprintf(w, sizeof w, "4;%d", i);
                    osc_color(t, w, &t->col.palette[i], spec, bel);
                }
                if (!next) break;
                arg = next;
            }
            break;
        case 104:
            if (!*arg) memcpy(t->col.palette, t->cfg.palette, sizeof t->col.palette);
            for (char *p = arg; *p;) {
                const long i = strtol(p, &p, 10);
                if (i >= 0 && i < 256) t->col.palette[i] = t->cfg.palette[i];
                if (*p != ';') break;
                p++;
            }
            break;
        case 8: {
            char *url = strchr(arg, ';');
            t->cur.link = url && url[1] ? intern_link(t, url + 1) : 0;
            break;
        }
        case 10: osc_color(t, "10", &t->col.fg, arg, bel); break;
        case 11: osc_color(t, "11", &t->col.bg, arg, bel); break;
        case 12: osc_color(t, "12", &t->col.cursor, arg, bel); break;
        case 110: t->col.fg = t->cfg.fg; break;
        case 111: t->col.bg = t->cfg.bg; break;
        case 112: t->col.cursor = t->cfg.cursor; break;
        case 52: {
            /* write only: letting programs read the clipboard is a leak over ssh */
            char *d = strchr(arg, ';');
            if (!d || !strcmp(++d, "?")) break;
            const size_t n = strlen(d);
            uint8_t *b = malloc(n + 1);
            if (b) t->host.set_clipboard(t->host.ud, (char *)b, b64_decode(d, n, b));
            free(b);
            break;
        }
        case 133:
            if (*arg == 'A') L(t->cur.y)->prompt = true;
            break;
    }
}

static void
dcs(Term *t, const char *s) {
    if (!strncmp(s, "$q", 2)) {
        s += 2;
        if (!strcmp(s, "r")) term_write(t, "\x1bP1$r%d;%dr\x1b\\", t->top + 1, t->bot + 1);
        else if (!strcmp(s, " q")) term_write(t, "\x1bP1$r%d q\x1b\\", t->cursor_shape * 2 - (t->cursor_blink ? 1 : 0));
        else term_write(t, "\x1bP0$r\x1b\\");
    } else if (!strncmp(s, "+q", 2)) term_write(t, "\x1bP0+r\x1b\\");
}

static void
string_end(Term *t, bool bel) {
    if (!t->str) return;
    t->str[t->strn] = 0;
    switch (t->strkind) {
        case ']': osc(t, t->str, bel); break;
        case 'P': dcs(t, t->str); break;
        case '_':
            if (t->str[0] == 'G') graphics_command(t, t->str + 1, t->strn - 1);
            break;
    }
}

static void
string_add(Term *t, char c) {
    if (t->strn + 2 > t->strcap) {
        const size_t cap = t->strcap ? t->strcap * 2 : 8192;
        if (cap > MAX_STR) return;
        char *p = realloc(t->str, cap);
        if (!p) return;
        t->str = p;
        t->strcap = cap;
    }
    t->str[t->strn++] = c;
}

/* ---- parser ---- */
static void
control(Term *t, uint8_t b) {
    t->last_x = -1;
    switch (b) {
        case 7: t->host.bell(t->host.ud); break;
        case 8:
            if (t->cur.x >= t->cols) t->cur.x = t->cols - 1;
            if (t->cur.x > 0) t->cur.x--;
            break;
        case 9: move_tabs(t, 1); break;
        case 10:
        case 11:
        case 12:
            if (t->m_newline) t->cur.x = 0;
            term_index(t);
            break;
        case 13: t->cur.x = 0; break;
        case 14: t->cur.gl = 1; break;
        case 15: t->cur.gl = 0; break;
    }
}

void
term_feed(Term *t, const char *data, size_t len) {
    t->dirty = true;
    for (size_t i = 0; i < len; i++) {
        const uint8_t b = (uint8_t)data[i];
        if (t->state == S_STR) {
            if (b == 0x1b) t->state = S_STR_ESC;
            else if (b == 7 && t->strkind == ']') string_end(t, true), t->state = S_GROUND;
            else if (b == 0x18 || b == 0x1a) t->state = S_GROUND;
            else string_add(t, (char)b);
            continue;
        }
        if (t->state == S_STR_ESC) {
            t->last_x = -1;
            t->state = S_ESC;
            t->inter = 0;
            if (b == '\\') {
                string_end(t, false);
                t->state = S_GROUND;
                continue;
            }
        }
        if (b < 0x20 || b == 0x7f) {
            if (t->u8left) t->u8left = 0, print(t, 0xfffd);
            if (b == 0x1b) t->state = S_ESC, t->inter = 0, t->last_x = -1;
            else if (b == 0x18 || b == 0x1a) t->state = S_GROUND;
            else if (b != 0x7f) control(t, b);
            continue;
        }
        switch (t->state) {
            case S_GROUND:
                if (t->u8left) {
                    if ((b & 0xc0) == 0x80) {
                        t->u8 = t->u8 << 6 | (b & 0x3f);
                        if (!--t->u8left) print(t, t->u8 < t->u8min || t->u8 > 0x10ffff || (t->u8 >= 0xd800 && t->u8 < 0xe000) ? 0xfffd : t->u8);
                        break;
                    }
                    t->u8left = 0;
                    print(t, 0xfffd);
                }
                if (b < 0x80) print(t, b);
                else if (b >= 0xc2 && b < 0xe0) t->u8 = b & 0x1f, t->u8left = 1, t->u8min = 0x80;
                else if (b >= 0xe0 && b < 0xf0) t->u8 = b & 0x0f, t->u8left = 2, t->u8min = 0x800;
                else if (b >= 0xf0 && b < 0xf5) t->u8 = b & 0x07, t->u8left = 3, t->u8min = 0x10000;
                else print(t, 0xfffd);
                break;
            case S_ESC:
                if (b == '[') {
                    t->state = S_CSI;
                    t->nparam = 0;
                    t->priv = t->inter = 0;
                    t->param_seen = false;
                } else if (b == ']' || b == 'P' || b == '_' || b == '^' || b == 'X') {
                    t->state = S_STR;
                    t->strkind = (char)b;
                    t->strn = 0;
                    if (!t->str) string_add(t, 0), t->strn = 0;
                } else if (b < 0x30) t->inter = (char)b, t->state = S_ESC_INTER;
                else t->state = S_GROUND, esc(t, (char)b);
                break;
            case S_ESC_INTER:
                if (b >= 0x30) t->state = S_GROUND, esc(t, (char)b);
                break;
            case S_CSI:
                if ((b >= '0' && b <= '9') || b == ';' || b == ':') {
                    if (!t->param_seen) t->param_seen = true, t->nparam = 1, t->param[0] = 0, t->sub[0] = false;
                    if (b >= '0' && b <= '9') {
                        uint32_t *p = &t->param[t->nparam - 1];
                        *p = *p * 10 + (b - '0');
                        if (*p > 0xffffff) *p = 0xffffff;
                    } else if (t->nparam < 32) t->param[t->nparam] = 0, t->sub[t->nparam++] = b == ':';
                    else t->state = S_CSI_IGNORE;
                } else if (b >= 0x3c && b <= 0x3f) {
                    if (t->param_seen || t->priv) t->state = S_CSI_IGNORE;
                    else t->priv = (char)b;
                } else if (b < 0x30) t->inter = (char)b;
                else if (b < 0x7f) t->state = S_GROUND, csi(t, (char)b);
                else t->state = S_GROUND;
                break;
            case S_CSI_IGNORE:
                if (b >= 0x40) t->state = S_GROUND;
                break;
        }
    }
}

/* ---- lifecycle ---- */
void
term_reset(Term *t) {
    t->alt = 0;
    t->cur = (Cursor){0};
    t->saved[0] = t->saved[1] = t->cur;
    t->top = 0;
    t->bot = t->rows - 1;
    t->m_app_cursor = t->m_app_keypad = t->m_insert = t->m_newline = t->m_focus = t->m_paste = t->m_sync = t->m_sgr_mouse = t->m_pixel_mouse = t->m_x10 =
        t->m_btn = t->m_drag = t->m_any = t->m_resize = false;
    t->m_wrap = t->m_visible = true;
    t->kbn[0] = t->kbn[1] = 0;
    t->cursor_shape = t->cfg.cursor_shape;
    t->cursor_blink = t->cfg.cursor_blink;
    t->col = t->cfg;
    t->sel = false;
    t->view = 0;
    t->last_x = -1;
    t->last_ch = 0;
    for (int x = 0; x < t->cols; x++) t->tabs[x] = x % 8 == 0;
    for (int s = 0; s < 2; s++)
        for (int y = 0; y < t->rows; y++) line_init(t, &t->scr[s][y], t->cols);
    graphics_free(t);
    t->dirty = true;
}

void
term_config(Term *t, const TermConfig *cfg) {
    t->cfg = *cfg;
    t->cfg.scrollback = t->hist_cap;
    t->col = t->cfg;
    t->cursor_shape = cfg->cursor_shape;
    t->cursor_blink = cfg->cursor_blink;
    t->dirty = true;
}

Term *
term_new(int cols, int rows, int cw, int ch, const TermConfig *cfg, const Host *host) {
    Term *t = calloc(1, sizeof *t);
    if (!t) abort();
    t->host = *host;
    t->cfg = *cfg;
    t->cols = cols > 1 ? cols : 2;
    t->rows = rows > 0 ? rows : 1;
    t->cell_w = cw;
    t->cell_h = ch;
    t->hist_cap = CLAMP(cfg->scrollback, 0, 1000000);
    t->hist = calloc((size_t)t->hist_cap + 1, sizeof(Line));
    t->tabs = calloc((size_t)t->cols, sizeof(bool));
    t->scr[0] = calloc((size_t)t->rows, sizeof(Line));
    t->scr[1] = calloc((size_t)t->rows, sizeof(Line));
    if (!t->hist || !t->tabs || !t->scr[0] || !t->scr[1]) abort();
    t->next_auto = 0xf0000000u;
    t->mouse_x = t->mouse_y = -1;
    term_reset(t);
    return t;
}

void
term_free(Term *t) {
    if (!t) return;
    graphics_free(t);
    for (int s = 0; s < 2; s++) {
        for (int y = 0; y < t->rows; y++) free(t->scr[s][y].c);
        free(t->scr[s]);
    }
    for (int i = 0; i < t->hist_cap; i++) free(t->hist[i].c);
    for (int i = 0; i < t->nlinks; i++) free(t->links[i]);
    free(t->links);
    free(t->hist);
    free(t->tabs);
    free(t->str);
    free(t);
}

/* No reflow: ConPTY keeps its own copy of the screen and repaints it */
void
term_resize(Term *t, int cols, int rows, int cw, int ch) {
    if (cols < 2) cols = 2;
    if (rows < 1) rows = 1;
    const bool px = cw != t->cell_w || ch != t->cell_h;
    t->cell_w = cw;
    t->cell_h = ch;
    t->dirty = true;
    if (cols == t->cols && rows == t->rows) {
        if (px) report_size(t);
        return;
    }
    for (int s = 0; s < 2; s++) {
        const Cursor *c = s == t->alt ? &t->cur : &t->saved[s];
        const int drop = c->y >= rows ? c->y - rows + 1 : 0;
        Line *n = calloc((size_t)rows, sizeof(Line));
        if (!n) abort();
        for (int y = 0; y < t->rows; y++) {
            Line *l = &t->scr[s][y];
            const int ny = y - drop;
            if (ny >= 0 && ny < rows) {
                n[ny] = *l;
                line_resize(&n[ny], cols);
            } else {
                if (ny < 0 && s == 0) hist_push(t, l);
                free(l->c);
            }
        }
        const uint32_t bg = t->cur.bg;
        t->cur.bg = 0;
        for (int y = 0; y < rows; y++)
            if (!n[y].c) line_init(t, &n[y], cols);
        t->cur.bg = bg;
        free(t->scr[s]);
        t->scr[s] = n;
        if (s == t->alt) t->cur.y -= drop;
        else t->saved[s].y -= drop;
        for (int i = 0; i < t->nplc; i++)
            if (t->plc[i].alt == (s == 1)) t->plc[i].y -= drop;
    }
    bool *tabs = realloc(t->tabs, (size_t)cols * sizeof(bool));
    if (!tabs) abort();
    for (int x = t->cols; x < cols; x++) tabs[x] = x % 8 == 0;
    t->tabs = tabs;
    t->cols = cols;
    t->rows = rows;
    t->top = 0;
    t->bot = rows - 1;
    t->cur.x = CLAMP(t->cur.x, 0, cols);
    t->cur.y = CLAMP(t->cur.y, 0, rows - 1);
    t->last_x = -1;
    t->sel = false;
    t->view = CLAMP(t->view, 0, t->hist_count);
    report_size(t);
}

/* ---- view, mouse, paste, selection ---- */
void
term_scroll_view(Term *t, int n) {
    if (t->alt) return;
    const long v = (long)t->view + n;
    t->view = (int)CLAMP(v, 0, (long)t->hist_count);
    t->dirty = true;
}

bool
term_scroll_to_prompt(Term *t, int dir) {
    if (t->alt) return false;
    for (int y = -t->view + dir; y >= -t->hist_count && y < t->rows; y += dir) {
        if (!term_line(t, y)->prompt) continue;
        t->view = y < 0 ? -y : 0;
        t->dirty = true;
        return true;
    }
    if (dir > 0) t->view = 0, t->dirty = true;
    return false;
}

bool
term_mouse_grabbed(const Term *t) {
    return t->m_x10 || t->m_btn || t->m_drag || t->m_any;
}

bool
term_mouse(Term *t, int button, int action, int cx, int cy, int px, int py, int mods) {
    if (!term_mouse_grabbed(t)) return false;
    if (action == 2) {
        if (!(t->m_any || (t->m_drag && button != 3))) return true;
        if (t->m_pixel_mouse ? (px == t->mouse_x && py == t->mouse_y) : (cx == t->mouse_x && cy == t->mouse_y)) return true;
    }
    t->mouse_x = t->m_pixel_mouse ? px : cx;
    t->mouse_y = t->m_pixel_mouse ? py : cy;
    const bool x10 = t->m_x10 && !t->m_btn && !t->m_drag && !t->m_any;
    if (x10 && action) return true;
    int cb = button + (action == 2 ? 32 : 0);
    if (!x10) cb |= (mods & 1 ? 4 : 0) | (mods & 2 ? 8 : 0) | (mods & 4 ? 16 : 0);
    if (t->m_pixel_mouse) term_write(t, "\x1b[<%d;%d;%d%c", cb, px + 1, py + 1, action == 1 ? 'm' : 'M');
    else if (t->m_sgr_mouse) term_write(t, "\x1b[<%d;%d;%d%c", cb, cx + 1, cy + 1, action == 1 ? 'm' : 'M');
    else if (cx < 223 && cy < 223) {
        if (action == 1) cb = (cb & ~3) | 3;
        const char b[6] = {0x1b, '[', 'M', (char)(cb + 32), (char)(cx + 33), (char)(cy + 33)};
        t->host.write(t->host.ud, b, 6);
    }
    return true;
}

void
term_focus(Term *t, bool in) {
    if (t->m_focus) term_write(t, in ? "\x1b[I" : "\x1b[O");
}

void
term_paste(Term *t, const char *s, size_t n) {
    char *b = malloc(n + 16);
    if (!b) return;
    size_t k = 0;
    if (t->m_paste) memcpy(b, "\x1b[200~", 6), k = 6;
    for (size_t i = 0; i < n; i++) {
        const uint8_t c = (uint8_t)s[i];
        if (c == '\n') {
            if (!i || s[i - 1] != '\r') b[k++] = '\r';
        } else if (c >= 0x20 ? c != 0x7f : c == '\t' || c == '\r') b[k++] = (char)c; /* no ESC: a paste cannot end itself */
    }
    if (t->m_paste) memcpy(b + k, "\x1b[201~", 6), k += 6;
    if (k) t->host.write(t->host.ud, b, k);
    free(b);
}

static void
sel_norm(const Term *t, int *ax, int *ay, int *bx, int *by) {
    const bool fwd = t->sy < t->ey || (t->sy == t->ey && t->sx <= t->ex);
    *ax = fwd ? t->sx : t->ex, *ay = fwd ? t->sy : t->ey;
    *bx = fwd ? t->ex : t->sx, *by = fwd ? t->ey : t->sy;
}

bool
term_selected(const Term *t, int x, int y) {
    if (!t->sel) return false;
    int ax, ay, bx, by;
    sel_norm(t, &ax, &ay, &bx, &by);
    return (y > ay || (y == ay && x >= ax)) && (y < by || (y == by && x <= bx));
}

static bool
is_word(const Cell *c) {
    if (c->width == 0) return true;
    if (!c->ch) return false;
    /* kitty's select_by_word_characters default */
    return char_props_for(c->ch).is_word_char || (c->ch < 128 && strchr("@-./_~?&=%+#", (int)c->ch));
}

void
term_select_word(Term *t, int x, int y) {
    const Line *l = term_line(t, y);
    if (!l || x >= l->n) return;
    int a = x, b = x;
    if (is_word(&l->c[x])) {
        while (a > 0 && is_word(&l->c[a - 1])) a--;
        while (b + 1 < l->n && is_word(&l->c[b + 1])) b++;
    }
    t->sx = a, t->ex = b, t->sy = t->ey = y;
    t->sel = t->dirty = true;
}

void
term_select_line(Term *t, int y) {
    if (!term_line(t, y)) return;
    t->sx = 0, t->ex = t->cols - 1, t->sy = t->ey = y;
    while (t->sy > -t->hist_count && term_line(t, t->sy - 1)->wrapped) t->sy--;
    while (t->ey < t->rows - 1 && term_line(t, t->ey)->wrapped) t->ey++;
    t->sel = t->dirty = true;
}

char *
term_selection_text(Term *t) {
    if (!t->sel) return NULL;
    int ax, ay, bx, by;
    sel_norm(t, &ax, &ay, &bx, &by);
    size_t cap = 256, n = 0;
    char *out = malloc(cap);
    for (int y = ay; out && y <= by; y++) {
        const Line *l = term_line(t, y);
        if (!l) continue;
        const int a = y == ay ? ax : 0;
        int b = y == by ? bx + 1 : l->n;
        if (b > l->n) b = l->n;
        if (!(l->wrapped && b == l->n))
            while (b > a && !l->c[b - 1].ch && l->c[b - 1].width) b--;
        for (int x = a; x < b; x++) {
            if (n + 4 * (MAX_CC + 1) + 4 > cap) {
                char *p = realloc(out, cap *= 2);
                if (!p) return free(out), NULL;
                out = p;
            }
            const Cell *c = &l->c[x];
            if (!c->width) continue;
            n += encode_utf8(c->ch ? c->ch : ' ', out + n);
            for (int k = 0; k < MAX_CC && c->cc[k]; k++) n += encode_utf8(c->cc[k], out + n);
        }
        if (y < by && !l->wrapped) {
            if (n + 32 > cap) {
                char *p = realloc(out, cap *= 2);
                if (!p) return free(out), NULL;
                out = p;
            }
            out[n++] = '\n';
        }
    }
    if (out) out[n] = 0;
    return out;
}

char *
term_url_at(Term *t, int x, int y) {
    const Line *l = term_line(t, y);
    if (!l || x < 0 || x >= l->n) return NULL;
    if (l->c[x].link) return strdup(t->links[l->c[x].link - 1]);
    static const char *const pre[] = {"https://", "http://", "ftp://", "mailto:"};
    for (int a = x; a >= 0; a--)
        for (size_t k = 0; k < arraysz(pre); k++) {
            const int pn = (int)strlen(pre[k]);
            int i = 0;
            while (i < pn && a + i < l->n && l->c[a + i].ch == (uint32_t)pre[k][i]) i++;
            if (i < pn) continue;
            int e = a;
            while (e < l->n && l->c[e].ch > ' ' && l->c[e].ch < 0xfffd && !strchr("<>\"`{}|\\^", (int)(l->c[e].ch < 128 ? l->c[e].ch : 'a'))) e++;
            while (e > a + pn && l->c[e - 1].ch < 128 && strchr(".,;:!?)]'", (int)l->c[e - 1].ch)) e--;
            if (x >= e || e == a + pn) return NULL;
            char *out = malloc((size_t)(e - a) * 4 + 1);
            if (!out) return NULL;
            size_t n = 0;
            for (int j = a; j < e; j++) n += encode_utf8(l->c[j].ch, out + n);
            out[n] = 0;
            return out;
        }
    return NULL;
}

bool
is_modifier_key(const uint32_t key) {
    return (key >= GLFW_FKEY_LEFT_SHIFT && key <= GLFW_FKEY_ISO_LEVEL5_SHIFT) || key == GLFW_FKEY_CAPS_LOCK || key == GLFW_FKEY_NUM_LOCK ||
        key == GLFW_FKEY_SCROLL_LOCK;
}
