/* Cerminality, an unofficial Windows port of kitty (https://github.com/kovidgoyal/kitty)
 * Copyright (C) 2026 the Cerminality authors
 * Based on kitty, Copyright (C) Kovid Goyal <kovid at kovidgoyal.net>
 * SPDX-License-Identifier: GPL-3.0-only */
/* Core tests, no Windows needed: make test */
#include "term.h"
#include "kitty/keys.h"
static char out[1 << 16], title[256], clip[256];
static size_t on;
static int fails, checks;
static void w(void *u, const char *d, size_t n) { (void)u; if (on + n < sizeof out) memcpy(out + on, d, n), on += n, out[on] = 0; }
static void ti(void *u, const char *s) { (void)u; snprintf(title, sizeof title, "%s", s); }
static void be(void *u) { (void)u; }
static void cl(void *u, const char *s, size_t n) { (void)u; snprintf(clip, sizeof clip, "%.*s", (int)n, s); }
static uint8_t *rf(void *u, const char *p, bool t, size_t *n) { (void)u; (void)p; (void)t; (void)n; return NULL; }
static void ft(void *u, unsigned t) { (void)u; (void)t; }
static const Host host = {0, w, ti, be, cl, rf, ft};
static Term *T;
static void feed(const char *s) { on = 0; out[0] = 0; term_feed(T, s, strlen(s)); }
static void fresh(int c, int r) { term_free(T); TermConfig k = {.fg = 0xdddddd, .cursor_shape = 1, .scrollback = 5}; T = term_new(c, r, 10, 20, &k, &host); on = 0; out[0] = 0; }
static const char *row(int y) {
    static char b[4096]; size_t n = 0; Line *l = term_line(T, y);
    if (!l) return "<none>";
    for (int x = 0; x < l->n; x++) { if (!l->c[x].width) continue; char q[4]; unsigned k = 0;
        uint32_t c = l->c[x].ch ? l->c[x].ch : ' '; extern unsigned encode_utf8(uint32_t, char *); k = encode_utf8(c, q); memcpy(b + n, q, k); n += k; }
    while (n && b[n - 1] == ' ') n--;
    b[n] = 0; return b;
}
static void eq(int line, const char *got, const char *want) { checks++; if (strcmp(got, want)) { fails++; printf("line %d:\n  got  ", line); for (; *got; got++) printf(*got < 32 ? "\\x%02x" : "%c", *got); printf("\n  want "); for (; *want; want++) printf(*want < 32 ? "\\x%02x" : "%c", *want); puts(""); } }
#define EQ(a, b) eq(__LINE__, a, b)
#define OK(x) do { checks++; if (!(x)) fails++, printf("line %d: %s\n", __LINE__, #x); } while (0)
static const char *key(uint32_t k, uint32_t sh, int mods, int action, const char *text, bool app, unsigned fl) {
    static char b[KEY_BUFFER_SIZE + 1]; GLFWkeyevent e = {.key = k, .shifted_key = sh, .mods = mods, .action = action, .text = text};
    int n = encode_glfw_key_event(&e, app, fl, NULL, b); if (n == SEND_TEXT_TO_CHILD) return "TEXT"; b[n > 0 ? n : 0] = 0; return b;
}
static void fuzz(unsigned seed, int iters) {
    static const char *bits[] = {"\x1b[", "\x1b]", "\x1b_G", "\x1bP", "\x1b\\", "\a", ";", ":", "?", ">", "<", "1", "9", "4096", "0", "h", "l", "m", "H", "J", "K", "P", "@", "L", "M", "S", "T", "r", "u", "b", "X", "\n", "\r", "\t", "\b", "\x1bM", "\x1b" "D", "\x1b[?1049h", "\x1b[?1049l", "\x1b[4h", "\x1b[?6h", "漢", "é", "👨‍👩‍👧", "☁️", "abc", "\xff", "\xe2\x82", "a=T,f=24,s=2,v=2;AAAAAAAAAAAAAAAA", "a=d,d=A", "8;;http://x", "a=p,i=1,c=3,r=9", "a=T,i=1,f=32,s=1,v=3;////////////////", "\x1b[3J", "\x1b[22J", "\x1b" "8", "\x1b" "7", "\x1b#8", "\x1b" "c"};
    srand(seed); fresh(12, 6);
    for (int i = 0; i < iters; i++) {
        const char *s = bits[(size_t)rand() % arraysz(bits)]; term_feed(T, s, strlen(s));
        if (T->state >= 5 && rand() % 6 == 0) term_feed(T, "\x1b\\", 2); /* do not idle inside strings */
        int r = rand() % 400;
        if (r == 0) term_resize(T, 1 + rand() % 40, 1 + rand() % 20, 10, 20);
        if (r == 1) { term_select_word(T, rand() % T->cols, rand() % T->rows); free(term_selection_text(T)); }
        if (r == 2) { term_select_line(T, rand() % T->rows - T->hist_count); T->ey = rand() % T->rows; free(term_selection_text(T)); }
        if (r == 3) term_scroll_view(T, rand() % 9 - 4), free(term_url_at(T, rand() % T->cols, rand() % T->rows));
        if (r == 4) term_mouse(T, 0, 0, 1, 1, 1, 1, 0), term_scroll_to_prompt(T, -1);
        for (int y = 0; y < T->rows; y++) if (T->scr[T->alt][y].n != T->cols) { printf("bad width\n"); exit(1); }
        if (T->cur.x < 0 || T->cur.x > T->cols || T->cur.y < 0 || T->cur.y >= T->rows) { printf("bad cursor\n"); exit(1); }
        on = 0;
    }
}
int main(int argc, char **argv) {
    fresh(10, 3);
    feed("hello\r\nworld"); EQ(row(0), "hello"); EQ(row(1), "world");
    feed("\r\n3\r\n4"); EQ(row(0), "world"); EQ(row(-1), "hello"); OK(T->hist_count == 1);
    fresh(5, 3); feed("abcdefg"); EQ(row(0), "abcde"); EQ(row(1), "fg"); OK(term_line(T, 0)->wrapped);
    T->sel = true; T->sx = 3; T->sy = 0; T->ex = 1; T->ey = 1; { char *s = term_selection_text(T); EQ(s, "defg"); free(s); }
    fresh(10, 3); feed("a漢b"); EQ(row(0), "a漢b"); OK(T->cur.x == 4);
    feed("\r\x1b[2CX"); EQ(row(0), "a Xb");
    fresh(10, 3); feed("👨‍👩‍👧x"); OK(T->cur.x == 3); feed("\re\xcc\x81"); OK(term_line(T, 0)->c[0].cc[0] == 0x301);
    fresh(10, 3); feed("abcdef\x1b[3G\x1b[2P"); EQ(row(0), "abef"); feed("\x1b[2@"); EQ(row(0), "ab  ef"); feed("\x1b[K"); EQ(row(0), "ab");
    fresh(10, 4); feed("1\r\n2\r\n3\r\n4\x1b[2;3r\x1b[2;1H\x1b[M"); EQ(row(0), "1"); EQ(row(1), "3"); EQ(row(2), ""); EQ(row(3), "4"); OK(!T->hist_count);
    feed("\x1b[L"); EQ(row(2), "3");
    fresh(10, 3); feed("main\x1b[?1049hALT"); EQ(row(0), "    ALT"); feed("\x1b[?1049l"); EQ(row(0), "main"); OK(T->cur.x == 4);
    fresh(20, 3); feed("\x1b[1;38;5;9;48:2::1:2:3;4:3mX"); { Cell *c = &term_line(T, 0)->c[0]; OK(c->fg == (COL_IDX | 9)); OK(c->bg == (COL_RGB | 0x010203)); OK(c->attrs == (A_BOLD | 3 << A_UL_SHIFT)); }
    feed("\x1b[38;2;1;2;3;7mY"); OK(term_line(T, 0)->c[1].fg == (COL_RGB | 0x010203)); OK(term_line(T, 0)->c[1].attrs & A_REVERSE);
    feed("\x1b[6n"); EQ(out, "\x1b[1;3R"); feed("\x1b[c"); EQ(out, "\x1b[?62;52c"); feed("\x1b[?2026$p"); EQ(out, "\x1b[?2026;2$y"); feed("\x1b[16t"); EQ(out, "\x1b[6;20;10t");
    feed("\x1b]0;hi\a"); EQ(title, "hi"); feed("\x1b]52;c;aGVsbG8=\x1b\\"); EQ(clip, "hello"); feed("\x1b]10;?\x1b\\"); EQ(out, "\x1b]10;rgb:dddd/dddd/dddd\x1b\\");
    feed("\x1b]11;#102030\a\x1b]11;?\a"); EQ(out, "\x1b]11;rgb:1010/2020/3030\a");
    feed("\x1b(0qx\x1b(B"); EQ(row(0), "XY─│");
    /* keyboard */
    feed("\x1b[?u"); EQ(out, "\x1b[?0u"); feed("\x1b[>1u\x1b[>5u\x1b[?u"); EQ(out, "\x1b[?5u"); feed("\x1b[<u\x1b[?u"); EQ(out, "\x1b[?1u"); feed("\x1b[=2;2u\x1b[?u"); EQ(out, "\x1b[?3u"); feed("\x1b[<9u\x1b[?u"); EQ(out, "\x1b[?0u");
    EQ(key('a', 'A', 0, 1, "a", false, 0), "TEXT"); EQ(key('c', 'C', 4, 1, NULL, false, 0), "\x03"); EQ(key('c', 'C', 4, 1, NULL, false, 1), "\x1b[99;5u");
    EQ(key('x', 'X', 2, 1, NULL, false, 0), "\x1bx"); EQ(key(GLFW_FKEY_UP, 0, 0, 1, NULL, false, 0), "\x1b[A"); EQ(key(GLFW_FKEY_UP, 0, 0, 1, NULL, true, 0), "\x1bOA");
    EQ(key(GLFW_FKEY_LEFT, 0, 4, 1, NULL, false, 0), "\x1b[1;5D"); EQ(key(GLFW_FKEY_ENTER, 0, 0, 1, NULL, false, 0), "\r"); EQ(key('i', 'I', 4, 0, NULL, false, 3), "\x1b[105;5:3u"); EQ(key('a', 'A', 1, 1, "A", false, 29), "\x1b[97:65;2;65u");
    /* mouse, paste */
    feed("\x1b[?1000;1006h"); on = 0; term_mouse(T, 0, 0, 4, 1, 0, 0, 0); EQ(out, "\x1b[<0;5;2M"); on = 0; term_mouse(T, 0, 1, 4, 1, 0, 0, 0); EQ(out, "\x1b[<0;5;2m");
    feed("\x1b[?2004h"); term_paste(T, "a\r\nb\x1b[201~c", 11); EQ(out, "\x1b[200~a\rb[201~c\x1b[201~");
    fresh(40, 2); feed("see https://a.b/c?d=1. ok"); { char *u = term_url_at(T, 8, 0); EQ(u ? u : "", "https://a.b/c?d=1"); free(u); OK(!term_url_at(T, 1, 0)); }
    /* graphics */
    fresh(10, 4); feed("\x1b_Gi=31,s=1,v=1,a=q,t=d,f=24;AAAA\x1b\\"); EQ(out, "\x1b_Gi=31;OK\x1b\\"); OK(!T->nimg);
    feed("\x1b_Ga=T,i=1,f=32,s=1,v=1,c=3,r=2;/wAA\x1b\\"); EQ(out, "\x1b_Gi=1;ENODATA:insufficient image data\x1b\\");
    feed("\x1b_Ga=T,i=1,f=32,s=1,v=1,c=3,r=2,m=1;/wAA\x1b\\\x1b_Gm=0;gA==\x1b\\"); EQ(out, "\x1b_Gi=1;OK\x1b\\"); OK(T->nplc == 1 && T->cur.x == 3 && T->cur.y == 1); OK(T->img[0].rgba[0] == 128 && T->img[0].rgba[3] == 128);
    feed("\r\n\n\n\n"); OK(T->plc[0].y == -2); feed("\x1b_Ga=d,d=I,i=1\x1b\\"); OK(!T->nplc && !T->nimg);
    for (int i = 1; i < argc; i++) { /* png files, with expected top left pixel r,g,b,a and size */
        char *q = strchr(argv[i], '='); int W, H, p[4]; if (!q) continue; *q = 0; sscanf(q + 1, "%d,%d,%d,%d,%d,%d", &W, &H, p, p + 1, p + 2, p + 3);
        FILE *f = fopen(argv[i], "rb"); static uint8_t d[1 << 20]; static char b[3 << 20]; size_t n = fread(d, 1, sizeof d, f); fclose(f);
        int k = sprintf(b, "\x1b_Ga=T,f=100,i=7;"); k += (int)b64_encode(d, n, b + k); strcpy(b + k, "\x1b\\"); feed(b); EQ(out, "\x1b_Gi=7;OK\x1b\\");
        Image *im = graphics_image(T, 7); OK(im && im->w == W && im->h == H);
        if (im) for (int c = 0; c < 4; c++) { int want = c < 3 ? p[c] * p[3] / 255 : p[3]; if (abs(im->rgba[c] - want) > 1) printf("%s ch %d: %d want %d\n", argv[i], c, im->rgba[c], want), fails++; }
        for (int z = 0; z < 300; z++) { /* corrupt it */ srand((unsigned)z); static uint8_t e[1 << 20]; memcpy(e, d, n); for (int m = 0; m < 4; m++) e[33 + (size_t)rand() % (n - 33)] = (uint8_t)rand(); k = sprintf(b, "\x1b_Ga=T,f=100,i=7;"); k += (int)b64_encode(e, n, b + k); strcpy(b + k, "\x1b\\"); feed(b); }
    }
    for (unsigned s = 0; s < 60; s++) fuzz(s, 50000);
    term_free(T);
    printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
