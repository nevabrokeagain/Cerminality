/* Cerminality, an unofficial Windows port of kitty (https://github.com/kovidgoyal/kitty)
 * Copyright (C) 2026 the Cerminality authors
 * Based on kitty, Copyright (C) Kovid Goyal <kovid at kovidgoyal.net>
 * SPDX-License-Identifier: GPL-3.0-only */
/* Cerminality: the kitty graphics protocol (static images). GPL-3.0.
 * Supports direct, file and temp file transmission; RGB, RGBA and PNG; zlib;
 * chunking; source rectangles, scaling, z-index and deletion.
 * Not supported: animation, unicode placeholders, shared memory. */
#include "term.h"

#define MAX_DIM 10000
#define MAX_DATA (400u << 20)
#define QUOTA (320u << 20) /* same as kitty */

typedef struct GCmd {
    char a, t, o, d;
    uint32_t f, s, v, S, O, i, I, p, q, m, x, y, w, h, X, Y, c, r, C, U;
    int32_t z;
} GCmd;

/* ---- base64 ---- */
size_t
b64_decode(const char *s, size_t n, uint8_t *out) {
    uint32_t acc = 0;
    int bits = 0;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        const char c = s[i];
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+' || c == '-') v = 62;
        else if (c == '/' || c == '_') v = 63;
        else if (c == '=') {
            acc = 0, bits = 0; /* tolerate concatenated padded chunks */
            continue;
        } else continue;
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) out[k++] = (uint8_t)(acc >> (bits -= 8));
    }
    return k;
}

/* ---- inflate (RFC 1950/1951) ---- */
typedef struct {
    const uint8_t *in;
    size_t n, pos;
    uint32_t acc;
    int bits;
    uint8_t *out;
    size_t on, ocap, omax;
    bool err;
} Inf;
typedef struct {
    uint16_t count[16], sym[288];
} Huff;

static uint32_t
bits(Inf *z, int n) {
    while (z->bits < n) {
        if (z->pos >= z->n) return z->err = true, 0;
        z->acc |= (uint32_t)z->in[z->pos++] << z->bits;
        z->bits += 8;
    }
    const uint32_t v = z->acc & ((1u << n) - 1);
    z->acc >>= n;
    z->bits -= n;
    return v;
}

/* false for over-subscribed codes, which would make sym() index out of bounds */
static bool
huff(Huff *h, const uint8_t *len, int n) {
    uint16_t off[16];
    memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0;
    off[1] = 0;
    for (int i = 1; i < 15; i++) off[i + 1] = (uint16_t)(off[i] + h->count[i]);
    for (int i = 0; i < n; i++)
        if (len[i]) h->sym[off[len[i]]++] = (uint16_t)i;
    int left = 1;
    for (int i = 1; i <= 15; i++)
        if ((left = left * 2 - h->count[i]) < 0) return false;
    return true;
}

static int
sym(Inf *z, const Huff *h) {
    int code = 0, first = 0, index = 0;
    for (int l = 1; l <= 15; l++) {
        code |= (int)bits(z, 1);
        if (z->err) return -1;
        const int c = h->count[l];
        if (code - c < first) return h->sym[index + code - first];
        index += c;
        first = (first + c) << 1;
        code <<= 1;
    }
    z->err = true;
    return -1;
}

static bool
emit(Inf *z, uint8_t b) {
    if (z->on == z->ocap) {
        if (z->ocap >= z->omax) return z->err = true, false;
        size_t cap = z->ocap ? z->ocap * 2 : 65536;
        if (cap > z->omax) cap = z->omax;
        uint8_t *p = realloc(z->out, cap);
        if (!p) return z->err = true, false;
        z->out = p;
        z->ocap = cap;
    }
    z->out[z->on++] = b;
    return true;
}

static uint8_t *
zlib_inflate(const uint8_t *in, size_t n, size_t max, size_t *outn) {
    static const uint16_t lb[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t le[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t db[] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                  193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t de[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static const uint8_t order[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    Inf z = {.in = in, .n = n, .pos = 2, .omax = max};
    if (n < 2 || (in[0] & 15) != 8 || (in[1] & 32)) return NULL;
    bool last = false;
    while (!last && !z.err) {
        last = bits(&z, 1);
        const uint32_t type = bits(&z, 2);
        if (type == 0) {
            z.acc = 0, z.bits = 0;
            if (z.pos + 4 > n) break;
            const size_t len = in[z.pos] | (size_t)in[z.pos + 1] << 8;
            z.pos += 4;
            if (z.pos + len > n) {
                z.err = true;
                break;
            }
            for (size_t i = 0; i < len && emit(&z, in[z.pos + i]); i++) {}
            z.pos += len;
        } else if (type < 3) {
            Huff hl, hd;
            uint8_t len[320] = {0};
            if (type == 1) {
                for (int i = 0; i < 288; i++) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
                huff(&hl, len, 288);
                memset(len, 5, 30);
                huff(&hd, len, 30);
            } else {
                const int nl = (int)bits(&z, 5) + 257, nd = (int)bits(&z, 5) + 1, nc = (int)bits(&z, 4) + 4;
                if (nl > 286 || nd > 30) z.err = true;
                for (int i = 0; i < nc; i++) len[order[i]] = (uint8_t)bits(&z, 3);
                if (!huff(&hl, len, 19)) z.err = true;
                memset(len, 0, sizeof len);
                for (int i = 0; i < nl + nd && !z.err;) {
                    const int s = sym(&z, &hl);
                    if (s < 0) break;
                    if (s < 16) len[i++] = (uint8_t)s;
                    else {
                        if (s == 16 && !i) {
                            z.err = true;
                            break;
                        }
                        const uint8_t v = s == 16 ? len[i - 1] : 0;
                        int rep = s == 16 ? 3 + (int)bits(&z, 2) : s == 17 ? 3 + (int)bits(&z, 3) : 11 + (int)bits(&z, 7);
                        while (rep-- && i < nl + nd) len[i++] = v;
                    }
                }
                if (z.err || !huff(&hd, len + nl, nd) || !huff(&hl, len, nl)) z.err = true;
            }
            while (!z.err) {
                int s = sym(&z, &hl);
                if (s < 0 || s == 256) break;
                if (s < 256) {
                    emit(&z, (uint8_t)s);
                    continue;
                }
                if ((s -= 257) >= 29) {
                    z.err = true;
                    break;
                }
                const uint32_t l = lb[s] + bits(&z, le[s]);
                const int ds = sym(&z, &hd);
                if (ds < 0 || ds >= 30) {
                    z.err = true;
                    break;
                }
                const size_t dist = db[ds] + bits(&z, de[ds]);
                if (dist > z.on) {
                    z.err = true;
                    break;
                }
                for (uint32_t i = 0; i < l && emit(&z, z.out[z.on - dist]); i++) {}
            }
        } else z.err = true;
    }
    if (z.err || !last) return free(z.out), NULL;
    *outn = z.on;
    return z.out ? z.out : malloc(1);
}

/* ---- png ---- */
static uint32_t
be32(const uint8_t *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint8_t *
png_decode(const uint8_t *d, size_t n, int *w, int *h) {
    if (n < 33 || memcmp(d, "\x89PNG\r\n\x1a\n", 8) || memcmp(d + 12, "IHDR", 4)) return NULL;
    const uint32_t W = be32(d + 16), H = be32(d + 20);
    const int depth = d[24], type = d[25];
    static const uint8_t chans[] = {1, 0, 3, 1, 2, 0, 4};
    if (!W || !H || W > MAX_DIM || H > MAX_DIM || type > 6 || !chans[type] || d[28] /* interlaced */) return NULL;
    if (!(depth == 8 || (depth == 16 && type != 3) || ((depth == 1 || depth == 2 || depth == 4) && (type == 0 || type == 3)))) return NULL;
    const int ch = chans[type];
    uint8_t pal[256][4], *idat = malloc(n), *raw = NULL, *out = NULL;
    int key[3] = {-1, -1, -1};
    size_t in = 0, rn = 0;
    if (!idat) return NULL;
    for (int i = 0; i < 256; i++) pal[i][0] = pal[i][1] = pal[i][2] = 0, pal[i][3] = 255;
    for (size_t pos = 8; pos + 12 <= n;) {
        const size_t len = be32(d + pos);
        const uint8_t *k = d + pos + 4, *b = d + pos + 8;
        if (len > n - pos - 12) break;
        if (!memcmp(k, "IDAT", 4)) memcpy(idat + in, b, len), in += len;
        else if (!memcmp(k, "PLTE", 4))
            for (size_t i = 0; i < len / 3 && i < 256; i++) memcpy(pal[i], b + i * 3, 3);
        else if (!memcmp(k, "tRNS", 4)) {
            if (type == 3)
                for (size_t i = 0; i < len && i < 256; i++) pal[i][3] = b[i];
            else if (type == 0 && len >= 2) key[0] = b[0] << 8 | b[1];
            else if (type == 2 && len >= 6)
                for (int i = 0; i < 3; i++) key[i] = b[i * 2] << 8 | b[i * 2 + 1];
        } else if (!memcmp(k, "IEND", 4)) break;
        pos += len + 12;
    }
    const size_t stride = ((size_t)W * (size_t)ch * (size_t)depth + 7) / 8, bpp = (size_t)(ch * depth + 7) / 8;
    raw = zlib_inflate(idat, in, (stride + 1) * H, &rn);
    free(idat);
    if (!raw || rn < (stride + 1) * H || !(out = malloc((size_t)W * H * 4))) return free(raw), NULL;
    for (uint32_t y = 0; y < H; y++) {
        uint8_t *r = raw + y * (stride + 1) + 1;
        const uint8_t *up = y ? r - stride - 1 : NULL, ft = r[-1];
        for (size_t x = 0; x < stride; x++) {
            const int a = x >= bpp ? r[x - bpp] : 0, b = up ? up[x] : 0, c = up && x >= bpp ? up[x - bpp] : 0;
            int pr = 0;
            if (ft == 1) pr = a;
            else if (ft == 2) pr = b;
            else if (ft == 3) pr = (a + b) / 2;
            else if (ft == 4) {
                const int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
                pr = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            r[x] = (uint8_t)(r[x] + pr);
        }
        uint8_t *o = out + (size_t)y * W * 4;
        for (uint32_t x = 0; x < W; x++, o += 4) {
            int s[4] = {0};
            for (int k = 0; k < ch; k++) {
                const size_t i = (size_t)x * (size_t)ch + (size_t)k;
                if (depth == 16) s[k] = r[i * 2] << 8 | r[i * 2 + 1];
                else if (depth == 8) s[k] = r[i];
                else s[k] = r[i * (size_t)depth / 8] >> (8 - depth - (int)(i * (size_t)depth % 8)) & ((1 << depth) - 1);
            }
            if (type == 3) {
                memcpy(o, pal[s[0]], 4);
                continue;
            }
            const bool rgb = type == 2 || type == 6, transparent = key[0] >= 0 && s[0] == key[0] && (type == 0 || (s[1] == key[1] && s[2] == key[2]));
            for (int k = 0; k < ch; k++) s[k] = depth == 16 ? s[k] >> 8 : depth == 8 ? s[k] : s[k] * 255 / ((1 << depth) - 1);
            o[0] = (uint8_t)s[0], o[1] = (uint8_t)s[rgb ? 1 : 0], o[2] = (uint8_t)s[rgb ? 2 : 0];
            o[3] = (uint8_t)(type == 4 ? s[1] : type == 6 ? s[3] : transparent ? 0 : 255);
        }
    }
    free(raw);
    *w = (int)W, *h = (int)H;
    return out;
}

/* ---- image store ---- */
Image *
graphics_image(Term *t, uint32_t id) {
    for (int i = 0; i < t->nimg; i++)
        if (t->img[i].id == id) return &t->img[i];
    return NULL;
}

static void
drop_image(Term *t, int i) {
    Image *im = &t->img[i];
    if (im->tex) t->host.free_texture(t->host.ud, im->tex);
    free(im->rgba);
    for (int k = 0; k < t->nplc;)
        if (t->plc[k].img == im->id) t->plc[k] = t->plc[--t->nplc];
        else k++;
    t->img[i] = t->img[--t->nimg];
}

static bool
placed(const Term *t, uint32_t id) {
    for (int i = 0; i < t->nplc; i++)
        if (t->plc[i].img == id) return true;
    return false;
}

/* images sent without an id cannot be referred to again once unplaced */
static void
collect(Term *t) {
    for (int i = 0; i < t->nimg;)
        if (t->img[i].auto_id && !placed(t, t->img[i].id)) drop_image(t, i);
        else i++;
}

void
graphics_free(Term *t) {
    while (t->nimg) drop_image(t, 0);
    free(t->img), free(t->plc), free(t->load), free(t->loadbuf);
    t->img = NULL, t->plc = NULL, t->load = NULL, t->loadbuf = NULL;
    t->nplc = 0, t->loadn = t->loadcap = 0;
}

void
graphics_scroll(Term *t, int top, int bot, int n, bool into_history) {
    bool gone = false;
    for (int i = 0; i < t->nplc;) {
        Placement *p = &t->plc[i];
        const bool inside = p->alt == !!t->alt && p->y <= bot && (into_history || p->y >= top);
        if (inside) p->y -= n;
        if (inside && (into_history ? p->y + p->rows <= -t->hist_count : (p->y + p->rows <= top || p->y > bot))) t->plc[i] = t->plc[--t->nplc], gone = true;
        else i++;
    }
    if (gone) collect(t);
}

/* removes the placements that are visible on the current screen */
void
graphics_clear(Term *t, bool alt_only) {
    for (int i = 0; i < t->nplc;)
        if (alt_only ? t->plc[i].alt : (t->plc[i].alt == !!t->alt && t->plc[i].y + t->plc[i].rows > 0)) t->plc[i] = t->plc[--t->nplc];
        else i++;
    collect(t);
}

static void
respond(Term *t, const GCmd *g, const char *msg) {
    const bool ok = !strcmp(msg, "OK");
    if ((!g->i && !g->I) || g->q >= 2 || (ok && g->q == 1)) return;
    char num[32] = "", pid[32] = "", id[32] = "";
    if (g->i) snprintf(id, sizeof id, "i=%u", g->i);
    if (g->I) snprintf(num, sizeof num, "%sI=%u", g->i ? "," : "", g->I);
    if (g->p) snprintf(pid, sizeof pid, ",p=%u", g->p);
    term_write(t, "\x1b_G%s%s%s;%s\x1b\\", id, num, pid, msg);
}

static const char *
place(Term *t, const GCmd *g, Image *im) {
    if (g->U) return "ENOTSUP:unicode placeholders are not supported";
    Placement p = {.img = im->id, .pid = g->p, .x = t->cur.x < t->cols ? t->cur.x : t->cols - 1, .y = t->cur.y, .z = g->z, .alt = t->alt};
    p.sx = g->x < (uint32_t)im->w ? (int)g->x : im->w - 1;
    p.sy = g->y < (uint32_t)im->h ? (int)g->y : im->h - 1;
    p.sw = g->w && g->w < (uint32_t)(im->w - p.sx) ? (int)g->w : im->w - p.sx;
    p.sh = g->h && g->h < (uint32_t)(im->h - p.sy) ? (int)g->h : im->h - p.sy;
    p.xoff = g->X < (uint32_t)t->cell_w ? (int)g->X : t->cell_w - 1;
    p.yoff = g->Y < (uint32_t)t->cell_h ? (int)g->Y : t->cell_h - 1;
    p.scaled = g->c || g->r;
    const int c = g->c > 10000 ? 10000 : (int)g->c, r = g->r > 10000 ? 10000 : (int)g->r;
    p.cols = c, p.rows = r;
    if (!c && !r) {
        p.cols = (p.sw + p.xoff + t->cell_w - 1) / t->cell_w;
        p.rows = (p.sh + p.yoff + t->cell_h - 1) / t->cell_h;
    } else if (!r) p.rows = (int)(((int64_t)c * t->cell_w * p.sh / p.sw + t->cell_h - 1) / t->cell_h);
    else if (!c) p.cols = (int)(((int64_t)r * t->cell_h * p.sw / p.sh + t->cell_w - 1) / t->cell_w);
    if (p.cols < 1) p.cols = 1;
    if (p.rows < 1) p.rows = 1;
    int at = t->nplc;
    if (p.pid)
        for (int i = 0; i < t->nplc; i++)
            if (t->plc[i].img == p.img && t->plc[i].pid == p.pid) at = i;
    if (at == t->nplc) {
        Placement *n = realloc(t->plc, sizeof(Placement) * (size_t)(t->nplc + 1));
        if (!n) return "ENOMEM:out of memory";
        t->plc = n;
        t->nplc++;
    }
    t->plc[at] = p;
    im->used = ++t->clock;
    if (!g->C) {
        /* may scroll, which moves the placement along with the text */
        for (int i = 1; i < p.rows && i < 10000; i++) term_index(t);
        t->cur.x = p.x + p.cols < t->cols ? p.x + p.cols : t->cols;
    }
    return "OK";
}

static const char *
load(Term *t, GCmd *g, Image **result) {
    uint8_t *data = t->loadbuf, *px = NULL;
    size_t n = t->loadn;
    int w = 0, h = 0;
    const char *err = NULL;
    t->loadbuf = NULL;
    t->loadn = t->loadcap = 0;
    if (g->t && g->t != 'd') {
        char *path = data ? realloc(data, n + 1) : NULL;
        data = NULL;
        if (!path) return "EINVAL:no path";
        path[n] = 0;
        if ((g->t == 'f' || g->t == 't') && strlen(path) == n) data = t->host.read_file(t->host.ud, path, g->t == 't', &n);
        else err = "ENOTSUP:unsupported transmission medium";
        free(path);
        if (!data) return err ? err : "EBADF:failed to read image file";
        if (g->O || g->S) {
            const size_t off = g->O < n ? g->O : n;
            n = g->S && g->S < n - off ? g->S : n - off;
            memmove(data, data + off, n);
        }
    }
    if (!data) return "ENODATA:no image data";
    if (g->o == 'z') {
        size_t un = 0;
        uint8_t *u = zlib_inflate(data, n, MAX_DATA, &un);
        free(data);
        if (!u) return "EINVAL:bad zlib data";
        data = u, n = un;
    }
    if (g->f == 100) {
        if (!(px = png_decode(data, n, &w, &h))) err = "EBADPNG:invalid or unsupported PNG";
    } else if (g->f == 24 || g->f == 32 || !g->f) {
        const size_t b = g->f == 24 ? 3 : 4;
        if (!g->s || !g->v || g->s > MAX_DIM || g->v > MAX_DIM) err = "EINVAL:bad image dimensions";
        else if (n < (size_t)g->s * g->v * b) err = "ENODATA:insufficient image data";
        else if (!(px = malloc((size_t)g->s * g->v * 4))) err = "ENOMEM:out of memory";
        else {
            w = (int)g->s, h = (int)g->v;
            for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
                memcpy(px + i * 4, data + i * b, 3);
                px[i * 4 + 3] = b == 4 ? data[i * b + 3] : 255;
            }
        }
    } else err = "EINVAL:unknown image format";
    free(data);
    if (err) return err;
    if (g->a == 'q') return free(px), "OK";
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++)
        for (int k = 0; k < 3; k++) px[i * 4 + (size_t)k] = (uint8_t)(px[i * 4 + (size_t)k] * px[i * 4 + 3] / 255);
    const bool auto_id = !g->i && !g->I;
    const uint32_t id = g->i ? g->i : t->next_auto++;
    for (int i = 0; i < t->nimg; i++)
        if (t->img[i].id == id) {
            drop_image(t, i);
            break;
        }
    for (;;) { /* evict the least recently used images when over quota */
        size_t total = (size_t)w * (size_t)h * 4;
        int old = 0;
        for (int i = 0; i < t->nimg; i++) {
            total += (size_t)t->img[i].w * (size_t)t->img[i].h * 4;
            if (t->img[i].used < t->img[old].used) old = i;
        }
        if (total <= QUOTA || !t->nimg) break;
        drop_image(t, old);
    }
    Image *a = realloc(t->img, sizeof(Image) * (size_t)(t->nimg + 1));
    if (!a) return free(px), "ENOMEM:out of memory";
    t->img = a;
    t->img[t->nimg] = (Image){.id = id, .number = g->I, .w = w, .h = h, .rgba = px, .auto_id = auto_id, .used = ++t->clock};
    if (!g->i && g->I) g->i = id;
    *result = &t->img[t->nimg++];
    return "OK";
}

static void
delete(Term *t, const GCmd *g) {
    const char d = g->d ? g->d : 'a', lower = (char)(d | 32);
    const int cx = lower == 'c' ? t->cur.x : (int)g->x - 1, cy = lower == 'c' ? t->cur.y : (int)g->y - 1;
    uint32_t id = g->i;
    if (lower == 'n') {
        id = 0;
        for (int i = 0; i < t->nimg; i++)
            if (t->img[i].number == g->I && g->I) id = t->img[i].id;
    }
    for (int i = 0; i < t->nplc;) {
        const Placement *p = &t->plc[i];
        const bool in_x = cx >= p->x && cx < p->x + p->cols, in_y = cy >= p->y && cy < p->y + p->rows;
        bool hit = false;
        if (lower == 'i' || lower == 'n') hit = p->img == id && (!g->p || g->p == p->pid);
        else if (p->alt == !!t->alt) switch (lower) {
                case 'a': hit = p->y + p->rows > 0; break;
                case 'c':
                case 'p': hit = in_x && in_y; break;
                case 'q': hit = in_x && in_y && p->z == g->z; break;
                case 'x': hit = in_x; break;
                case 'y': hit = in_y; break;
                case 'z': hit = p->z == g->z; break;
            }
        if (lower == 'r') hit = p->img >= g->x && p->img <= g->y;
        if (!hit) {
            i++;
            continue;
        }
        const uint32_t img = p->img;
        t->plc[i] = t->plc[--t->nplc];
        if (d != lower && !placed(t, img))
            for (int k = 0; k < t->nimg; k++)
                if (t->img[k].id == img) {
                    drop_image(t, k);
                    i = 0;
                    break;
                }
    }
    if (d == 'I' || d == 'N' || d == 'R')
        for (int k = 0; k < t->nimg;) {
            const uint32_t iid = t->img[k].id;
            if ((d == 'R' ? iid >= g->x && iid <= g->y : iid == id) && !placed(t, iid)) drop_image(t, k);
            else k++;
        }
    collect(t);
}

static bool
parse(GCmd *g, const char *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        const char k = s[i++];
        if (i >= n || s[i++] != '=') return false;
        if (k == 'a' || k == 't' || k == 'o' || k == 'd') {
            if (i >= n) return false;
            *(k == 'a' ? &g->a : k == 't' ? &g->t : k == 'o' ? &g->o : &g->d) = s[i++];
        } else {
            const bool neg = i < n && s[i] == '-';
            uint64_t v = 0;
            for (i += neg; i < n && s[i] >= '0' && s[i] <= '9'; i++)
                if ((v = v * 10 + (uint64_t)(s[i] - '0')) > UINT32_MAX) return false;
            const uint32_t u = (uint32_t)v;
            switch (k) {
#define F(c, f) \
    case c: g->f = u; break
                F('f', f); F('s', s); F('v', v); F('S', S); F('O', O); F('i', i); F('I', I); F('p', p); F('q', q); F('m', m); F('x', x);
                F('y', y); F('w', w); F('h', h); F('X', X); F('Y', Y); F('c', c); F('r', r); F('C', C); F('U', U);
#undef F
                case 'z':
                    if (v > INT32_MAX) return false;
                    g->z = neg ? -(int32_t)v : (int32_t)v;
                    break;
            }
        }
        if (i < n && s[i++] != ',') return false;
    }
    return true;
}

void
graphics_command(Term *t, const char *s, size_t n) {
    const char *semi = memchr(s, ';', n);
    const size_t head = semi ? (size_t)(semi - s) : n;
    GCmd g = {0};
    if (!parse(&g, s, head)) return;
    const char *payload = semi ? semi + 1 : s + n;
    const size_t pn = (size_t)(s + n - payload);
    if (t->load && g.a != 'd') { /* continuation of a chunked transfer */
        const uint32_t m = g.m, q = g.q;
        g = *t->load;
        g.m = m;
        if (q) g.q = q;
    } else if (t->load) { /* a delete aborts the transfer */
        free(t->load), free(t->loadbuf);
        t->load = NULL, t->loadbuf = NULL, t->loadn = t->loadcap = 0;
    }
    if (!g.a) g.a = 't';
    if (g.a == 'd') {
        delete(t, &g);
        return;
    }
    if (g.a == 'p') {
        Image *im = g.i ? graphics_image(t, g.i) : NULL;
        if (!im && g.I)
            for (int i = 0; i < t->nimg; i++)
                if (t->img[i].number == g.I) im = &t->img[i];
        respond(t, &g, im ? place(t, &g, im) : "ENOENT:no such image");
        return;
    }
    if (g.a != 't' && g.a != 'T' && g.a != 'q') {
        respond(t, &g, "ENOTSUP:animation is not supported");
        return;
    }
    const size_t need = t->loadn + pn + 4;
    if (need > MAX_DATA) goto abort_load;
    if (need > t->loadcap) {
        const size_t cap = need * 2;
        uint8_t *p = realloc(t->loadbuf, cap);
        if (!p) goto abort_load;
        t->loadbuf = p;
        t->loadcap = cap;
    }
    t->loadn += b64_decode(payload, pn, t->loadbuf + t->loadn);
    if (g.m) {
        if (!t->load && !(t->load = malloc(sizeof g))) goto abort_load;
        *t->load = g;
        return;
    }
    free(t->load);
    t->load = NULL;
    Image *im = NULL;
    const char *r = load(t, &g, &im);
    if (im && g.a == 'T') r = place(t, &g, im);
    respond(t, &g, r);
    return;
abort_load:
    free(t->load), free(t->loadbuf);
    t->load = NULL, t->loadbuf = NULL, t->loadn = t->loadcap = 0;
    respond(t, &g, "EFBIG:too much data");
}

size_t
b64_encode(const uint8_t *s, size_t n, char *out) {
    static const char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t k = 0;
    for (size_t i = 0; i < n; i += 3) {
        const uint32_t v = (uint32_t)s[i] << 16 | (i + 1 < n ? (uint32_t)s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
        out[k++] = a[v >> 18], out[k++] = a[v >> 12 & 63], out[k++] = i + 1 < n ? a[v >> 6 & 63] : '=', out[k++] = i + 2 < n ? a[v & 63] : '=';
    }
    return out[k] = 0, k;
}
