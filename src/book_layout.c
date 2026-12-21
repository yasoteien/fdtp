// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* The book mode's layout (book_layout.h, docs/FDTP_装丁本_設計.md 5).
 *
 * One engine cuts the text into lines for both jobs: book_paginate runs it
 * over the whole book and records where pages begin; book_draw_page runs it
 * again from a page's start and draws the lines it puts until the page's
 * end. A line depends only on where it starts (block, code point), so the
 * two always agree. Widths are counted, never measured: a full-width
 * character advances the font size, half-width Latin half of it, a
 * tate-chu-yoko pair one character; the font is shaped only when drawing.
 *
 * Page numbers: page 0 is the cover, alone. After it the pages pair into
 * spreads (1, 2), (3, 4) ...; the odd page comes first in reading order:
 * the right page of a vertical book, the left page of a horizontal one
 * (book_page_is_right, book_layout.h). */
#include "book_layout.h"
#include "novel_format.h"
#include "book_art.h"
#include "book_md.h"
#include "img_decode.h"
#include "novel_ruby.h"
#include "i18n.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NONE ((size_t)-1)
#define CHAPTER_PX(px) ((px) + 8)      /* the chapter opening: above the headings, below the title */
#define CAPTION_PX(px) ((px) * 3 / 4)  /* picture captions */
#define ASCENT(s) ((s) * 88 / 100)     /* baseline below the em box's top (Noto CJK, Hiragino) */
#define INK_RED 0xC83030               /* CriticMarkup */

/* ---- characters ---------------------------------------------------------- */
/* Not drawn and no width: controls, joiners, the BOM. */
static int control(uint32_t c)
{
    return c < 0x20 || c == 0x7f || (c >= 0x200b && c <= 0x200f) || (c >= 0x2060 && c <= 0x2064) || c == 0xfeff;
}
/* Drawn with the character before them, no width of their own. */
static int combining(uint32_t c)
{
    return (c >= 0x300 && c <= 0x36f) || c == 0x3099 || c == 0x309a || (c >= 0xfe00 && c <= 0xfe0f) ||
           (c >= 0xfe20 && c <= 0xfe2f) || (c >= 0xe0100 && c <= 0xe01ef) || (c >= 0x1f3fb && c <= 0x1f3ff);
}
/* Half-width Latin: turned on its side in vertical text, half an em. */
static int latin(uint32_t c) { return (c > 0x20 && c < 0x7f) || (c >= 0xa1 && c <= 0x24f); }
static int halfkana(uint32_t c) { return (c >= 0xff61 && c <= 0xff9f) || (c >= 0xffe8 && c <= 0xffee); }
static int tcy_char(uint32_t c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '!' || c == '?';
}
/* …… and ―― are never split. */
static int dash(uint32_t c) { return c == 0x2026 || c == 0x2025 || c == 0x2015 || c == 0x2014 || c == 0x2500; }
/* 、。，． may hang below (beside) the line, one character. */
static int hangable(uint32_t c) { return c == 0x3001 || c == 0x3002 || c == 0xff0c || c == 0xff0e; }

/* Not at the start of a line (JIS X 4051 行頭禁則, the strict set). */
static int book_start_ng(uint32_t c)
{
    static const uint32_t set[] = {
        0x3001, 0x3002, 0xff0c, 0xff0e,                                 /* 、。，． */
        0x300d, 0x300f, 0xff09, 0x3011, 0x3009, 0x300b, 0x3015, 0xff3d, /* closing brackets */
        0xff5d, 0x3019, 0x3017, 0x301f, 0x2019, 0x201d, 0x00bb, 0xff63,
        0x30fb, 0x30fc, 0xff0d, 0x2010, 0x30a0, 0x2013, 0x301c, 0xff5e, /* ・ー－‐゠–〜～ */
        0xff01, 0xff1f, 0x203c, 0x2049, 0x2047, 0x2048,                 /* ！？‼⁉⁇⁈ */
        0x2026, 0x2025,                                                 /* …‥ */
        0x3005, 0x303b, 0x309d, 0x309e, 0x30fd, 0x30fe,                 /* 々〻ゝゞヽヾ */
        0xff1a, 0xff1b, 0xff61, 0xff64, 0xff70,                         /* ：；｡､ｰ */
        0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, /* small kana */
        0x3087, 0x308e, 0x3095, 0x3096,
        0x30a1, 0x30a3, 0x30a5, 0x30a7, 0x30a9, 0x30c3, 0x30e3, 0x30e5,
        0x30e7, 0x30ee, 0x30f5, 0x30f6,
        ')', ']', '}', ',', '.', '!', '?', ':', ';',
    };
    if ((c >= 0x31f0 && c <= 0x31ff) || (c >= 0xff67 && c <= 0xff6f)) return 1;
    for (size_t i = 0; i < sizeof set / sizeof set[0]; ++i)
        if (set[i] == c) return 1;
    return 0;
}
/* Not at the end of a line (行末禁則). */
static int book_end_ng(uint32_t c)
{
    static const uint32_t set[] = {
        0x300c, 0x300e, 0xff08, 0x3010, 0x3008, 0x300a, 0x3014, 0xff3b, /* 「『（【〈《〔［ */
        0xff5b, 0x3018, 0x3016, 0x301d, 0x2018, 0x201c, 0x00ab, 0xff62, /* ｛〘〖〝‘“«｢ */
        '(', '[', '{',
    };
    for (size_t i = 0; i < sizeof set / sizeof set[0]; ++i)
        if (set[i] == c) return 1;
    return 0;
}

/* ---- a block's text cut into pieces ---------------------------------------- */
/* A piece is never split across lines: one character (with its combining
 * marks), a run of …… or ――, a tate-chu-yoko, a word of Latin, or a ruby
 * group (base and ruby). Pieces cover the code points without gaps:
 * hidden notation (｜《》, 《《》》) belongs to the piece after it. */
enum { PK_CHAR, PK_TCY, PK_ROT, PK_WORD, PK_SPACE, PK_RUBY };
enum { PF_START_NG = 1, PF_END_NG = 2, PF_HANG = 4 };
enum { V_BODY = 1, V_RUBY = 2, V_DOT = 4, V_ZERO = 8 };

typedef struct {
    size_t ch0, ch1;       /* code points [ch0, ch1) of the text */
    size_t b0, b1, r0, r1; /* PK_RUBY: the base and the ruby */
    int w;                 /* along the line, px */
    int ov_l, ov_r;        /* PK_RUBY: how far the ruby may lie over the neighbours */
    unsigned char kind, flags;
} Piece;

typedef struct {
    uint32_t *cp;
    unsigned char *st, *vis;
    size_t n, cap, lab;   /* lab: code points of a label put before the block's text (footnotes) */
    Piece *p;
    size_t np, pcap;
    NRuby *sp;
    size_t spcap;
    int s, vertical;
} Text;

static void text_free(Text *t)
{
    free(t->cp); free(t->st); free(t->vis); free(t->p); free(t->sp);
    memset(t, 0, sizeof *t);
}
static int text_room(Text *t, size_t n)
{
    if (n <= t->cap) return 0;
    size_t cap = t->cap ? t->cap : 256;
    while (cap < n) cap *= 2;
    uint32_t *cp = realloc(t->cp, cap * sizeof *cp);
    if (cp) t->cp = cp;
    unsigned char *st = realloc(t->st, cap);
    if (st) t->st = st;
    unsigned char *vis = realloc(t->vis, cap);
    if (vis) t->vis = vis;
    if (!cp || !st || !vis) return -1;
    t->cap = cap;
    return 0;
}
/* label (may be NULL) then the block's text. */
static int text_set(Text *t, const uint32_t *label, size_t lab, const uint32_t *a, const uint8_t *style, size_t n)
{
    if (text_room(t, lab + n + 1)) return -1;
    if (lab) memcpy(t->cp, label, lab * sizeof *t->cp);
    if (n) memcpy(t->cp + lab, a, n * sizeof *t->cp);
    memset(t->st, 0, lab + n);
    if (style && n) memcpy(t->st + lab, style, n);
    t->n = lab + n;
    t->lab = lab;
    return 0;
}
static int text_utf8(Text *t, const char *s)
{
    size_t n = 0;
    uint32_t *a = s ? book_utf8_decode(s, strlen(s), &n) : NULL;
    int r = text_set(t, NULL, 0, a, NULL, a ? n : 0);
    free(a);
    return r;
}

static Piece *add_piece(Text *t, unsigned char kind, size_t ch0, size_t ch1, int w)
{
    if (t->np == t->pcap) {
        size_t cap = t->pcap ? t->pcap * 2 : 256;
        Piece *p = realloc(t->p, cap * sizeof *p);
        if (!p) return NULL;
        t->p = p; t->pcap = cap;
    }
    Piece *p = &t->p[t->np++];
    memset(p, 0, sizeof *p);
    p->kind = kind; p->ch0 = ch0; p->ch1 = ch1; p->w = w;
    return p;
}
/* The first / last code point of [a, b) drawn as body text. */
static size_t first_vis(const Text *t, size_t a, size_t b)
{
    for (size_t i = a; i < b; ++i)
        if ((t->vis[i] & V_BODY) && !(t->vis[i] & V_ZERO)) return i;
    return NONE;
}
static size_t last_vis(const Text *t, size_t a, size_t b)
{
    for (size_t i = b; i > a; --i)
        if ((t->vis[i - 1] & V_BODY) && !(t->vis[i - 1] & V_ZERO)) return i - 1;
    return NONE;
}
static void set_flags(Text *t, Piece *p, size_t a, size_t b)
{
    size_t f = first_vis(t, a, b), l = last_vis(t, a, b);
    if (f != NONE && book_start_ng(t->cp[f])) p->flags |= PF_START_NG;
    if (l != NONE && book_end_ng(t->cp[l])) p->flags |= PF_END_NG;
    if (f != NONE && f == l && hangable(t->cp[f])) p->flags |= PF_HANG;
}
/* Width of one base character of a ruby group. */
static int base_width(const Text *t, uint32_t c)
{
    if (t->vertical) return t->s;
    return latin(c) || halfkana(c) ? t->s / 2 : t->s;
}

/* A ruby group from span sp; split in parts when wider than a line. */
static int add_ruby(Text *t, const NRuby *sp, size_t ch0, int cap)
{
    int rpx = BOOK_RUBY_PX(t->s);
    for (size_t i = sp->start; i < sp->end; ++i) t->vis[i] = 0;
    size_t vb[128], nb = 0, nr = 0;
    int bw = 0;
    for (size_t i = sp->base; i < sp->base_end; ++i) {
        t->vis[i] = V_BODY | (t->st[i] & ST_DOT ? V_DOT : 0);
        if (combining(t->cp[i])) { t->vis[i] |= V_ZERO; continue; }
        if (control(t->cp[i])) { t->vis[i] = 0; continue; }
        if (nb == sizeof vb / sizeof vb[0]) { t->vis[i] = 0; continue; }
        vb[nb++] = i;
        bw += base_width(t, t->cp[i]);
    }
    for (size_t i = sp->ruby; i < sp->ruby_end; ++i)
        if (!control(t->cp[i]) && !combining(t->cp[i])) { t->vis[i] = V_RUBY; ++nr; }
    if (nb == 0) {   /* nothing to put the ruby on: plain hidden notation */
        Piece *p = add_piece(t, PK_SPACE, ch0, sp->end, 0);
        if (!p) return -1;
        for (size_t i = sp->ruby; i < sp->ruby_end; ++i) t->vis[i] = 0;
        return 0;
    }
    int widest = bw > (int)nr * rpx ? bw : (int)nr * rpx;
    size_t parts = cap > 0 ? (size_t)((widest + cap - 1) / cap) : 1;
    if (parts < 1) parts = 1;
    if (parts > nb) parts = nb;
    /* ruby code points in order */
    size_t ri = sp->ruby, rdone = 0;
    for (size_t k = 0; k < parts; ++k) {
        size_t bfrom = nb * k / parts, bto = nb * (k + 1) / parts;
        size_t rto = nr * (k + 1) / parts;
        size_t a = k == 0 ? ch0 : vb[bfrom];
        size_t b = k + 1 == parts ? sp->end : vb[bto];
        Piece *p = add_piece(t, PK_RUBY, a, b, 0);
        if (!p) return -1;
        p->b0 = vb[bfrom];
        p->b1 = k + 1 == parts ? sp->base_end : vb[bto];
        p->r0 = ri;
        while (rdone < rto && ri < sp->ruby_end) { if (t->vis[ri] == V_RUBY) ++rdone; ++ri; }
        p->r1 = k + 1 == parts ? sp->ruby_end : ri;
        int w = 0;
        for (size_t q = bfrom; q < bto; ++q) w += base_width(t, t->cp[vb[q]]);
        p->w = w;                 /* the ruby's overhang is decided once the neighbours are known */
        set_flags(t, p, p->b0, p->b1);
    }
    return 0;
}

static int ruby_count(const Text *t, const Piece *p)
{
    int n = 0;
    for (size_t i = p->r0; i < p->r1; ++i) n += t->vis[i] == V_RUBY;
    return n;
}
/* May the ruby lie over this neighbour's character? Kana and punctuation, not kanji. */
static int overhang_ok(const Text *t, const Piece *p, int first)
{
    if (!p || p->kind != PK_CHAR) return 0;
    size_t i = first ? first_vis(t, p->ch0, p->ch1) : last_vis(t, p->ch0, p->ch1);
    return i != NONE && t->cp[i] >= 0x3000 && !novel_is_kanji(t->cp[i]);
}

/* Cuts t into pieces for size s; cap is the line length (long words and
 * ruby groups are split to fit). 0, -1 when out of memory. */
static int text_build(Text *t, int s, int vertical, int cap)
{
    t->s = s; t->vertical = vertical; t->np = 0;
    size_t n = t->n;
    for (size_t i = 0; i < n; ++i) {
        uint32_t c = t->cp[i];
        t->vis[i] = control(c) ? 0 : V_BODY | (combining(c) ? V_ZERO : 0) | (t->st[i] & ST_DOT ? V_DOT : 0);
    }
    /* The label is never ruby notation. */
    size_t ns = novel_ruby_parse(t->cp + t->lab, n - t->lab, &t->sp, &t->spcap);
    if (ns == NONE) return -1;
    for (size_t k = 0; k < ns; ++k) {
        NRuby *sp = &t->sp[k];
        sp->start += t->lab; sp->end += t->lab; sp->base += t->lab; sp->base_end += t->lab;
        sp->ruby += t->lab; sp->ruby_end += t->lab;
        if (sp->kind == NR_ESCAPE) {
            for (size_t i = sp->start; i < sp->end; ++i)
                if (i < sp->base || i >= sp->base_end) t->vis[i] = 0;
        } else if (sp->kind == NR_EMPHASIS) {
            for (size_t i = sp->start; i < sp->end; ++i)
                if (i < sp->base || i >= sp->base_end) t->vis[i] = 0;
                else if (t->vis[i]) t->vis[i] |= V_DOT;
        }
    }
    int half = s / 2;
    size_t next = 0, k = 0;
    size_t i = 0;
    while (i < n) {
        while (k < ns && t->sp[k].end <= i) ++k;
        const NRuby *sp = k < ns ? &t->sp[k] : NULL;
        int ruby = sp && sp->kind != NR_ESCAPE && sp->kind != NR_EMPHASIS;
        if (ruby && sp->start == i) {
            if (add_ruby(t, sp, next, cap)) return -1;
            i = next = sp->end;
            continue;
        }
        size_t limit = ruby && sp->start > i ? sp->start : n;
        uint32_t c = t->cp[i];
        unsigned char v = t->vis[i];
        if (!(v & V_BODY)) { ++i; continue; }
        if (v & V_ZERO) {
            if (t->np) { t->p[t->np - 1].ch1 = i + 1; next = i + 1; }
            ++i;
            continue;
        }
        size_t j = i + 1;
        Piece *p;
        if (vertical && (t->st[i] & ST_TCY)) {
            while (j < limit && (t->st[j] & ST_TCY) && (t->vis[j] & V_BODY)) ++j;
            if (!(p = add_piece(t, PK_TCY, next, j, s))) return -1;
        } else if (latin(c)) {
            int count = 1, all_tcy = tcy_char(c), digits = c >= '0' && c <= '9';
            while (j < limit && (t->vis[j] & V_BODY) && (latin(t->cp[j]) || (t->vis[j] & V_ZERO)) &&
                   !(vertical && (t->st[j] & ST_TCY))) {
                if (!(t->vis[j] & V_ZERO)) {
                    ++count; all_tcy &= tcy_char(t->cp[j]);
                    digits &= t->cp[j] >= '0' && t->cp[j] <= '9';
                }
                ++j;
            }
            if (vertical && count <= 2 && all_tcy) {
                if (!(p = add_piece(t, PK_TCY, next, j, s))) return -1;
            } else if (vertical && digits) {
                /* Three digits or more (a year, 2026): each digit upright in a
                 * square of its own, as Japanese vertical type sets them, not
                 * the run turned on its side (2026-12-17, the user). */
                size_t a = i, from = next;
                while (a < j) {
                    size_t b = a + 1;
                    while (b < j && (t->vis[b] & V_ZERO)) ++b;
                    if (!(p = add_piece(t, PK_TCY, from, b, s))) return -1;
                    set_flags(t, p, a, b);
                    from = a = b;
                }
                i = next = j;
                continue;
            } else {
                /* a word; split when longer than a line */
                int per = half > 0 ? cap / half : count;
                if (per < 1) per = 1;
                size_t a = i, from = next;
                while (a < j) {
                    size_t b = a;
                    int m = 0;
                    while (b < j && (m < per || (t->vis[b] & V_ZERO))) { if (!(t->vis[b] & V_ZERO)) ++m; ++b; }
                    if (!(p = add_piece(t, vertical ? PK_ROT : PK_WORD, from, b, m * half))) return -1;
                    set_flags(t, p, a, b);
                    from = a = b;
                }
                i = next = j;
                continue;
            }
        } else if (c == ' ' || c == 0xa0) {
            if (!(p = add_piece(t, PK_SPACE, next, j, half))) return -1;
        } else if (dash(c)) {
            int count = 1;
            while (j < limit && t->cp[j] == c && t->vis[j] == t->vis[i]) { ++j; ++count; }
            if (!(p = add_piece(t, PK_CHAR, next, j, count * s))) return -1;
        } else {
            if (!(p = add_piece(t, PK_CHAR, next, j, !vertical && halfkana(c) ? half : s))) return -1;
        }
        set_flags(t, p, i, j);
        i = next = j;
    }
    if (t->np) t->p[t->np - 1].ch1 = n;
    /* Ruby wider than its base: over the neighbours a little (a quarter of
     * the body size on each side, kana and punctuation only), then wider. */
    int rpx = BOOK_RUBY_PX(s);
    for (size_t q = 0; q < t->np; ++q) {
        Piece *p = &t->p[q];
        if (p->kind != PK_RUBY) continue;
        int rw = ruby_count(t, p) * rpx;
        if (rw <= p->w) continue;
        p->ov_l = overhang_ok(t, q ? &t->p[q - 1] : NULL, 0) ? rpx / 2 : 0;
        p->ov_r = overhang_ok(t, q + 1 < t->np ? &t->p[q + 1] : NULL, 1) ? rpx / 2 : 0;
        int w = rw - p->ov_l - p->ov_r;
        if (w > p->w) p->w = w;
        if (cap > 0 && p->w > cap) p->w = cap;
    }
    return 0;
}

/* The block's code point where piece k begins (labels count as 0). */
static size_t piece_ch(const Text *t, size_t k)
{
    size_t c = k < t->np ? t->p[k].ch0 : t->n;
    return c > t->lab ? c - t->lab : 0;
}

/* One line from piece from: returns the first piece of the next line.
 * len: the length used (more than cap when a 、。 hangs); hang: 1 then.
 * Kinsoku: a 、。，． that does not fit hangs one character past the line;
 * any other character that may not start a line, or one that may not end
 * it, sends the pieces before it to the next line (追い出し). A line that
 * cannot keep the rules (all of it would move) breaks where it fills. */
static size_t fold(const Text *t, size_t from, int cap, int *len, int *hang)
{
    const Piece *p = t->p;
    size_t np = t->np, k = from;
    int pos = 0;
    *hang = 0;
    while (k < np && pos + p[k].w <= cap) pos += p[k++].w;
    if (k == np) { *len = pos; return np; }
    if (k == from) { *len = p[k].w; return from + 1; }
    if ((p[k].flags & PF_HANG) && p[k].w <= t->s && (k + 1 == np || !(p[k + 1].flags & PF_START_NG))) {
        *len = pos + p[k].w;
        *hang = 1;
        return k + 1;
    }
    size_t b = k;
    while (b > from && ((p[b].flags & PF_START_NG) || (p[b - 1].flags & PF_END_NG))) --b;
    if (b == from) b = k;
    pos = 0;
    for (size_t q = from; q < b; ++q) pos += p[q].w;
    *len = pos;
    return b;
}

/* ---- the flow of lines into pages ------------------------------------------- */
typedef enum { LN_TEXT, LN_BLANK, LN_HEAD, LN_SCENE, LN_IMAGE } LineType;

typedef struct {
    LineType type;
    size_t block;         /* NONE: not from a block (the catch copy, the notes' heading) */
    size_t c0, c1;        /* the block's code points on the line */
    const Text *t;
    size_t k0, k1;        /* its pieces */
    int s, indent, len, cap, hang;
    int used, pitch;      /* across: where the line begins, its size */
    int img_w, img_h;     /* LN_IMAGE: the fitted picture */
} Line;

typedef struct Flow Flow;
struct Flow {
    Book *bk;
    const BookGeometry *g;
    int px, across, along;    /* the text box's used part: L lines, N characters */
    BookPages *out;           /* paginating */
    BookPageKind kind;
    BookPos last_end;
    int open;
    /* drawing */
    int drawing, stopped, overflow;
    BookPos stop;
    void (*emit)(Flow *, const Line *);
    void *ctx;
    int used;
    size_t lines;
    size_t *q, qh, qn, qcap;  /* vertical: pictures waiting for a left page */
    Text t, h;
    int oom;
};

static int pos_lt(BookPos a, BookPos b) { return a.block < b.block || (a.block == b.block && a.ch < b.ch); }
static BookPos at(size_t block, size_t ch) { return (BookPos){block, ch}; }
/* The first page of a spread in reading order (vertical: right, horizontal: left). */
static int first_side(size_t page) { return (int)(page & 1); }

int book_page_is_right(const BookGeometry *g, size_t page)
{
    if (page == 0) return 1;
    return g->vertical ? first_side(page) : !first_side(page);
}

static void flow_init(Flow *F, Book *bk, const BookGeometry *g)
{
    memset(F, 0, sizeof *F);
    F->bk = bk; F->g = g;
    F->px = g->px > 0 ? g->px : 20;
    int pitch = BOOK_LINE_PITCH(F->px);
    int across = g->vertical ? g->box.w : g->box.h, along = g->vertical ? g->box.h : g->box.w;
    int lines = across / pitch, chars = along / F->px;
    F->across = (lines > 0 ? lines : 1) * pitch;
    F->along = (chars > 0 ? chars : 1) * F->px;
}
static void flow_free(Flow *F)
{
    text_free(&F->t); text_free(&F->h);
    free(F->q);
}

static int push_page(Flow *F, BookPageKind kind, BookPos s, BookPos e, size_t block, int side)
{
    BookPages *o = F->out;
    if (o->n == o->cap) {
        size_t cap = o->cap ? o->cap * 2 : 256;
        BookPage *p = realloc(o->p, cap * sizeof *p);
        if (!p) { F->oom = 1; return -1; }
        o->p = p; o->cap = cap;
    }
    o->p[o->n++] = (BookPage){kind, s, e, block, side, 0};
    return 0;
}
static void blank_page(Flow *F) { push_page(F, PG_BLANK, F->last_end, F->last_end, NONE, 0); }
static void close_page(Flow *F, BookPos e)
{
    if (F->drawing || !F->open) return;
    F->out->p[F->out->n - 1].end = e;
    F->last_end = e;
    F->open = 0; F->used = 0; F->lines = 0;
}
static void picture_page(Flow *F)
{
    push_page(F, PG_IMAGE, F->last_end, F->last_end, F->q[F->qh++], 0);
    if (F->qh == F->qn) F->qh = F->qn = 0;
}
/* Vertical: the waiting pictures, each on a left page. */
static void flush_pictures(Flow *F)
{
    while (F->qh < F->qn && !F->oom) {
        if (first_side(F->out->n)) blank_page(F);
        picture_page(F);
    }
}
/* Spread pictures: the first page of a spread, then the second. */
static void spread_pages(Flow *F, size_t block)
{
    if (!first_side(F->out->n)) blank_page(F);
    int v = F->g->vertical;
    push_page(F, PG_SPREAD, F->last_end, F->last_end, block, v ? 1 : 0);
    push_page(F, PG_SPREAD, F->last_end, F->last_end, block, v ? 0 : 1);
}
static void open_page(Flow *F)
{
    if (F->kind == PG_TEXT && F->qh < F->qn && !first_side(F->out->n)) picture_page(F);
    push_page(F, F->kind, F->last_end, F->last_end, NONE, 0);
    F->open = 1; F->used = 0; F->lines = 0;
}

/* Puts a line (or a picture) pitch across. 1: drawing reached the page's end. */
static int put(Flow *F, BookPos p, int pitch, Line *ln)
{
    if (F->drawing) {
        if (ln->block != NONE && !pos_lt(p, F->stop)) { F->stopped = 1; return 1; }
        if (F->used > 0 && F->used + pitch > F->across) { F->overflow = 1; F->stopped = 1; return 1; }
        ln->used = F->used; ln->pitch = pitch;
        if (F->emit) F->emit(F, ln);
        F->used += pitch; ++F->lines;
        return 0;
    }
    if (F->open && F->used + pitch > F->across) close_page(F, p);
    if (!F->open) open_page(F);
    if (F->oom) return 1;
    F->used += pitch; ++F->lines;
    F->out->p[F->out->n - 1].lines = F->lines;
    return 0;
}
/* An empty line; none at the top of a page. */
static int put_blank(Flow *F, BookPos p, size_t block)
{
    int pitch = BOOK_LINE_PITCH(F->px);
    if (F->used == 0) return 0;
    /* It would begin the next page: it is not put there either. */
    if (!F->drawing && F->open && F->used + pitch > F->across) { close_page(F, p); return 0; }
    Line ln = {.type = LN_BLANK, .block = block, .c0 = p.ch, .c1 = p.ch, .s = F->px};
    return put(F, p, pitch, &ln);
}

/* The lines of t (already built) at size s, indent px from the line's start. */
static int put_lines(Flow *F, Text *t, size_t block, size_t from_ch, LineType type, int s, int indent, int cap)
{
    size_t k = 0;
    while (k < t->np) {
        int len, hang;
        size_t e = fold(t, k, cap, &len, &hang);
        size_t c0 = k ? piece_ch(t, k) : 0, c1 = e < t->np ? piece_ch(t, e) : t->n - t->lab;
        if (block == NONE || c0 >= from_ch) {
            Line ln = {.type = type, .block = block, .c0 = c0, .c1 = c1, .t = t, .k0 = k, .k1 = e, .s = s,
                       .indent = indent, .len = len, .cap = cap, .hang = hang};
            if (put(F, at(block == NONE ? 0 : block, c0), BOOK_LINE_PITCH(s), &ln)) return 1;
        }
        k = e;
    }
    return 0;
}

static int line_cap(const Flow *F, int indent)
{
    int cap = F->along - indent;
    return cap < 4 * F->px ? (F->along < 4 * F->px ? F->along : 4 * F->px) : cap;
}

/* A paragraph (BK_PARA, BK_QUOTE, ...). label: put before the text (footnotes). */
static int flow_para(Flow *F, size_t i, size_t from_ch, int indent_chars, const uint32_t *label, size_t lab)
{
    const Block *b = &F->bk->b[i];
    int indent = indent_chars * F->px;
    int cap = line_cap(F, indent);
    indent = F->along - cap;
    if (text_set(&F->t, label, lab, b->text, b->style, b->text ? b->len : 0) ||
        text_build(&F->t, F->px, F->g->vertical, cap)) { F->oom = 1; return 1; }
    if (F->t.np == 0) return put_blank(F, at(i, 0), i);
    return put_lines(F, &F->t, i, from_ch, LN_TEXT, F->px, indent, cap);
}

/* A heading of the body (BK_EPISODE; a diary's day): two empty lines before
 * it (none at the top of a page), one step larger, kept with a line after it. */
static int flow_heading(Flow *F, size_t i)
{
    const Block *b = &F->bk->b[i];
    int hs = BOOK_HEADING_PX(F->px), indent = 2 * F->px, cap = line_cap(F, indent);
    indent = F->along - cap;
    if (text_set(&F->h, NULL, 0, b->text, b->style, b->text ? b->len : 0) ||
        text_build(&F->h, hs, F->g->vertical, cap)) { F->oom = 1; return 1; }
    if (F->h.np == 0) return 0;
    int nl = 0, len, hang;
    for (size_t k = 0; k < F->h.np; ++nl) k = fold(&F->h, k, cap, &len, &hang);
    int pb = BOOK_LINE_PITCH(F->px), ph = BOOK_LINE_PITCH(hs);
    if (!F->drawing && F->open && F->used + 2 * pb + nl * ph + pb > F->across) close_page(F, at(i, 0));
    if (F->used > 0 && (put_blank(F, at(i, 0), i) || put_blank(F, at(i, 0), i))) return 1;
    return put_lines(F, &F->h, i, 0, LN_HEAD, hs, indent, cap);
}

static const uint32_t STARS[] = {0xff0a, 0x3000, 0xff0a, 0x3000, 0xff0a};   /* ＊　＊　＊ */

static int flow_scene(Flow *F, size_t i)
{
    if (text_set(&F->h, NULL, 0, STARS, NULL, 5) || text_build(&F->h, F->px, F->g->vertical, F->along)) {
        F->oom = 1; return 1;
    }
    int len = 0;
    for (size_t k = 0; k < F->h.np; ++k) len += F->h.p[k].w;
    Line ln = {.type = LN_SCENE, .block = i, .c0 = 0, .c1 = F->bk->b[i].len, .t = &F->h, .k0 = 0, .k1 = F->h.np,
               .s = F->px, .indent = (F->along - len) / 2, .len = len, .cap = F->along};
    return put(F, at(i, 0), BOOK_LINE_PITCH(F->px), &ln);
}

/* ---- pictures ------------------------------------------------------------------ */
static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t le32(const unsigned char *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static unsigned be16(const unsigned char *p) { return (unsigned)p[0] << 8 | p[1]; }
static unsigned le16(const unsigned char *p) { return (unsigned)p[1] << 8 | p[0]; }

/* The size of a picture from its head (PNG, JPEG, WebP, GIF, BMP), else
 * by decoding it small. 0 / -1. */
static int picture_size(const char *path, int *w, int *h)
{
    *w = *h = 0;
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f) return -1;
    unsigned char b[64];
    size_t n = fread(b, 1, sizeof b, f);
    long long W = 0, H = 0;
    if (n >= 24 && !memcmp(b, "\x89PNG\r\n\x1a\n", 8)) {
        W = be32(b + 16); H = be32(b + 20);
    } else if (n >= 10 && (!memcmp(b, "GIF87a", 6) || !memcmp(b, "GIF89a", 6))) {
        W = le16(b + 6); H = le16(b + 8);
    } else if (n >= 26 && b[0] == 'B' && b[1] == 'M') {
        W = (int32_t)le32(b + 18); H = (int32_t)le32(b + 22);
        if (H < 0) H = -H;
    } else if (n >= 30 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WEBP", 4)) {
        if (!memcmp(b + 12, "VP8 ", 4)) { W = le16(b + 26) & 0x3fff; H = le16(b + 28) & 0x3fff; }
        else if (!memcmp(b + 12, "VP8L", 4) && b[20] == 0x2f) {
            uint32_t v = le32(b + 21);
            W = (v & 0x3fff) + 1; H = (v >> 14 & 0x3fff) + 1;
        } else if (!memcmp(b + 12, "VP8X", 4)) {
            W = 1 + (b[24] | b[25] << 8 | b[26] << 16); H = 1 + (b[27] | b[28] << 8 | b[29] << 16);
        }
    } else if (n >= 4 && b[0] == 0xff && b[1] == 0xd8) {
        long pos = 2;
        for (int guard = 0; guard < 4096; ++guard) {
            unsigned char m[9];
            if (fseek(f, pos, SEEK_SET) || fread(m, 1, 4, f) != 4 || m[0] != 0xff) break;
            unsigned mk = m[1];
            if (mk == 0xff) { pos += 1; continue; }
            if (mk == 0xd8 || mk == 0x01 || (mk >= 0xd0 && mk <= 0xd7)) { pos += 2; continue; }
            if (mk >= 0xc0 && mk <= 0xcf && mk != 0xc4 && mk != 0xc8 && mk != 0xcc) {
                if (fread(m + 4, 1, 5, f) == 5) { H = be16(m + 5); W = be16(m + 7); }
                break;
            }
            unsigned len = be16(m + 2);
            if (len < 2) break;
            pos += 2 + (long)len;
        }
    }
    fclose(f);
    if (W <= 0 || H <= 0 || W > 100000 || H > 100000) {
        Img im;
        char err[256];
        if (img_load(path, 64, 64, &im, err, sizeof err)) return -1;
        W = im.original_width; H = im.original_height;
        img_free(&im);
        if (W <= 0 || H <= 0) return -1;
    }
    *w = (int)W; *h = (int)H;
    return 0;
}

static int caption_line(const Flow *F, const Block *b)
{
    return b->caption && b->caption[0] ? BOOK_LINE_PITCH(CAPTION_PX(F->px)) : 0;
}
/* Horizontal: a picture where it is written, as wide as the text box at
 * most, never taller than the box; its caption under it. */
static void inline_size(const Flow *F, const Block *b, int *w, int *h, int *pitch)
{
    int iw, ih, room = F->across - F->px - caption_line(F, b);
    if (room < F->px) room = F->px;
    if (picture_size(b->path, &iw, &ih)) { *w = F->along; *h = 3 * BOOK_LINE_PITCH(F->px); if (*h > room) *h = room; }
    else img_size(iw, ih, F->along, room, w, h);
    *pitch = *h + F->px + caption_line(F, b);
}

static int flow_picture(Flow *F, size_t i)
{
    const Block *b = &F->bk->b[i];
    if (b->role == IMG_SPREAD) {
        if (F->drawing) { if (F->used > 0) { F->stopped = 1; return 1; } return 0; }
        close_page(F, at(i, 0));
        if (F->g->vertical) flush_pictures(F);
        spread_pages(F, i);
        return F->oom;
    }
    if (F->g->vertical) {
        if (F->drawing) return 0;
        if (F->qn == F->qcap) {
            size_t cap = F->qcap ? F->qcap * 2 : 16;
            size_t *q = realloc(F->q, cap * sizeof *q);
            if (!q) { F->oom = 1; return 1; }
            F->q = q; F->qcap = cap;
        }
        F->q[F->qn++] = i;
        /* It goes on the next left page: on a right page the text fills it
         * and the picture faces it (a little before its text goes on); on
         * a left page the text fills it and the next right page first. */
        return 0;
    }
    int w, h, pitch;
    inline_size(F, b, &w, &h, &pitch);
    if (!F->drawing && F->open && F->used + pitch > F->across) close_page(F, at(i, 0));
    Line ln = {.type = LN_IMAGE, .block = i, .c0 = 0, .c1 = b->len, .s = F->px, .img_w = w, .img_h = h};
    return put(F, at(i, 0), pitch, &ln);
}

/* The footnote's label "[^id]　" in code points. */
static size_t note_label(const Block *b, uint32_t *label, size_t cap)
{
    size_t lab = 0;
    label[lab++] = '[';
    label[lab++] = '^';
    if (b->caption) {
        size_t n = 0;
        uint32_t *id = book_utf8_decode(b->caption, strlen(b->caption), &n);
        for (size_t k = 0; id && k < n && lab + 2 < cap; ++k) label[lab++] = id[k];
        free(id);
    }
    label[lab++] = ']';
    label[lab++] = 0x3000;
    return lab;
}

/* One block of the body. */
/* The manuscript form for the book (as the novel editor's 原稿形式,
 * novel_form_manuscript; 2026-12-17, the user: a book is set in the
 * publisher's form). A blank paragraph alone between two lines is dropped
 * (the blank lines of a text written for the Web); two or more in a row
 * become one; a blank next to a scene-break line stays. The file is not
 * changed. */
static int blank_para(const Block *b)
{
    if (b->kind != BK_PARA || !b->text) return 0;
    for (size_t k = 0; k < b->len; ++k)
        if (b->text[k] != ' ' && b->text[k] != '\t' && b->text[k] != 0x3000) return 0;
    return 1;
}
static int scene_block(const Book *bk, size_t i)
{
    const Block *b = &bk->b[i];
    if (b->kind == BK_SCENE) return 1;
    if (b->kind != BK_PARA || !b->text || !b->len || b->len > 16) return 0;
    char u[16 * 4 + 1];
    size_t n = 0;
    for (size_t k = 0; k < b->len; ++k) {
        uint32_t c = b->text[k];
        if (c < 0x80) u[n++] = (char)c;
        else if (c < 0x800) { u[n++] = (char)(0xc0 | c >> 6); u[n++] = (char)(0x80 | (c & 0x3f)); }
        else if (c < 0x10000) { u[n++] = (char)(0xe0 | c >> 12); u[n++] = (char)(0x80 | (c >> 6 & 0x3f)); u[n++] = (char)(0x80 | (c & 0x3f)); }
        else { u[n++] = (char)(0xf0 | c >> 18); u[n++] = (char)(0x80 | (c >> 12 & 0x3f)); u[n++] = (char)(0x80 | (c >> 6 & 0x3f)); u[n++] = (char)(0x80 | (c & 0x3f)); }
    }
    return novel_scene_line(u, n);
}
static int skip_blank(const Book *bk, size_t i)
{
    if (!blank_para(&bk->b[i])) return 0;
    size_t a = i, z = i;
    while (a > 0 && (blank_para(&bk->b[a - 1]) || bk->b[a - 1].kind == BK_META)) --a;
    while (z + 1 < bk->n && (blank_para(&bk->b[z + 1]) || bk->b[z + 1].kind == BK_META)) ++z;
    size_t first = a;
    while (first < i && !blank_para(&bk->b[first])) ++first;
    if (first != i) return 1;                  /* only the first blank of a run */
    size_t run = 0;
    for (size_t k = a; k <= z; ++k) run += blank_para(&bk->b[k]);
    if (run >= 2) return 0;
    if (a > 0 && scene_block(bk, a - 1)) return 0;
    if (z + 1 < bk->n && scene_block(bk, z + 1)) return 0;
    return 1;
}
static int flow_block(Flow *F, size_t i, size_t from_ch)
{
    const Block *b = &F->bk->b[i];
    if (skip_blank(F->bk, i)) return 0;
    if (!b->text && b->path && b->kind == BK_PARA) return 0;   /* a diary day that could not be loaded */
    switch (b->kind) {
    case BK_META:
        return 0;
    case BK_TITLE:
    case BK_CHAPTER:
        if (F->drawing) { F->stopped = 1; return 1; }
        close_page(F, at(i, 0));
        flush_pictures(F);
        push_page(F, PG_CHAPTER, F->last_end, at(i + 1, 0), i, 0);
        F->last_end = at(i + 1, 0);
        return F->oom;
    case BK_PAGEBREAK:
        if (F->drawing) { if (F->used > 0) { F->stopped = 1; return 1; } return 0; }
        close_page(F, at(i + 1, 0));
        return 0;
    case BK_IMAGE:
        return flow_picture(F, i);
    case BK_SCENE:
        return flow_scene(F, i);
    case BK_EPISODE:
        return flow_heading(F, i);
    case BK_QUOTE:
        return flow_para(F, i, from_ch, b->indent + 2, NULL, 0);
    case BK_FOOTNOTE: {   /* not at the end of the book: where it is written */
        uint32_t label[80];
        size_t lab = note_label(b, label, 80);
        return flow_para(F, i, from_ch, b->indent, label, lab);
    }
    default:
        return flow_para(F, i, from_ch, b->indent, NULL, 0);
    }
}

/* Virtual lines (not from a block): the catch copy, the notes' heading. */
static int flow_virtual(Flow *F, const char *utf8, int s)
{
    if (text_utf8(&F->h, utf8) || text_build(&F->h, s, F->g->vertical, F->along)) { F->oom = 1; return 1; }
    if (!F->h.np) return 0;
    if (put_lines(F, &F->h, NONE, 0, LN_HEAD, s, 0, F->along)) return 1;
    Line ln = {.type = LN_BLANK, .block = NONE, .s = F->px};
    return put(F, at(0, 0), BOOK_LINE_PITCH(F->px), &ln);
}

/* ---- the parts of the book ----------------------------------------------------- */
static int blank_text(const Block *b)
{
    for (size_t k = 0; b->text && k < b->len; ++k)
        if (b->text[k] != ' ' && b->text[k] != 0x3000 && b->text[k] != '\t') return 0;
    return 1;
}
/* The body begins with the first chapter, heading or written paragraph;
 * pictures before it are frontispieces. */
static size_t body_start(const Book *bk)
{
    for (size_t i = 0; i < bk->n; ++i) {
        const Block *b = &bk->b[i];
        switch (b->kind) {
        case BK_CHAPTER: case BK_EPISODE: case BK_SCENE: case BK_QUOTE: case BK_PAGEBREAK:
            return i;
        case BK_PARA:
            if (!blank_text(b)) return i;
            break;
        default:
            break;
        }
    }
    return bk->n;
}
/* The footnotes at the end (book_src.c gathers them there). */
static size_t notes_start(const Book *bk, size_t body)
{
    size_t i = bk->n;
    while (i > body && (bk->b[i - 1].kind == BK_FOOTNOTE || bk->b[i - 1].kind == BK_META)) --i;
    while (i < bk->n && bk->b[i].kind == BK_META) ++i;
    return i;
}
static size_t find_kind(const Book *bk, BlockKind k, size_t to)
{
    for (size_t i = 0; i < to && i < bk->n; ++i)
        if (bk->b[i].kind == k) return i;
    return NONE;
}

static int flow_notes_heading(Flow *F) { return flow_virtual(F, T("注"), BOOK_HEADING_PX(F->px)); }

int book_paginate(Book *bk, const BookGeometry *g, BookPages *out)
{
    memset(out, 0, sizeof *out);
    out->g = *g;
    for (size_t i = 0; i < bk->n; ++i)
        if (!bk->b[i].text && bk->b[i].path && bk->b[i].kind == BK_PARA) book_block_load(bk, i);
    Flow F;
    flow_init(&F, bk, g);
    F.out = out;
    size_t body = body_start(bk), notes = notes_start(bk, body);
    push_page(&F, PG_COVER, at(0, 0), at(0, 0), NONE, 0);
    blank_page(&F);
    /* Frontispieces in the order written; a spread on a spread. */
    for (size_t i = 0; i < body && !F.oom; ++i) {
        if (bk->b[i].kind != BK_IMAGE) continue;
        F.last_end = at(i, 0);
        if (bk->b[i].role == IMG_SPREAD) spread_pages(&F, i);
        else push_page(&F, PG_FRONT, at(i, 0), at(i + 1, 0), i, 0);
    }
    size_t title = find_kind(bk, BK_TITLE, body);
    push_page(&F, PG_TITLE, at(title == NONE ? 0 : title, 0), at(title == NONE ? 0 : title + 1, 0), title, 0);
    /* The catch copy and the synopsis. */
    size_t blurb = find_kind(bk, BK_BLURB, body);
    if (blurb != NONE || (bk->catch_copy && bk->catch_copy[0])) {
        F.kind = PG_BLURB;
        F.last_end = at(blurb != NONE ? blurb : 0, 0);
        if (bk->catch_copy && bk->catch_copy[0]) flow_virtual(&F, bk->catch_copy, BOOK_HEADING_PX(F.px));
        size_t last = NONE;
        for (size_t i = 0; i < body && !F.oom; ++i)
            if (bk->b[i].kind == BK_BLURB) { flow_para(&F, i, 0, bk->b[i].indent, NULL, 0); last = i; }
        close_page(&F, at(last != NONE ? last + 1 : F.last_end.block, 0));
    }
    /* The body begins on the first page of a spread. */
    F.kind = PG_TEXT;
    if (!first_side(out->n)) blank_page(&F);
    F.last_end = at(body, 0);
    for (size_t i = body; i < notes && !F.oom; ++i) flow_block(&F, i, 0);
    close_page(&F, at(notes, 0));
    flush_pictures(&F);
    if (notes < bk->n && !F.oom) {
        F.kind = PG_FOOTNOTES;
        F.last_end = at(notes, 0);
        flow_notes_heading(&F);
        uint32_t label[80];
        for (size_t i = notes; i < bk->n && !F.oom; ++i)
            if (bk->b[i].kind == BK_FOOTNOTE) {
                size_t lab = note_label(&bk->b[i], label, 80);
                flow_para(&F, i, 0, bk->b[i].indent, label, lab);
            }
        close_page(&F, at(bk->n, 0));
    }
    int oom = F.oom;
    flow_free(&F);
    if (oom) { book_pages_free(out); return -1; }
    return 0;
}

void book_pages_free(BookPages *p)
{
    free(p->p);
    p->p = NULL;
    p->n = p->cap = 0;
}

/* ---- finding pages ------------------------------------------------------------- */
/* The first page of the body: page ranges from here on only grow. */
static size_t body_page(const BookPages *p)
{
    for (size_t k = 0; k < p->n; ++k)
        switch (p->p[k].kind) {
        case PG_CHAPTER: case PG_TEXT: case PG_IMAGE: case PG_FOOTNOTES: return k;
        default: break;
        }
    return p->n;
}

size_t book_pages_find(const BookPages *p, BookPos pos)
{
    if (!p->n) return 0;
    size_t fb = body_page(p);
    if (fb < p->n && !pos_lt(pos, p->p[fb].start)) {
        size_t lo = fb, hi = p->n;   /* the first page whose end is past pos */
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if (pos_lt(pos, p->p[mid].end)) hi = mid; else lo = mid + 1;
        }
        if (lo == p->n) {   /* past the end: the last page with text */
            for (size_t k = p->n; k > fb; --k)
                if (p->p[k - 1].kind == PG_TEXT || p->p[k - 1].kind == PG_FOOTNOTES) return k - 1;
            return p->n - 1;
        }
        return lo;
    }
    /* The front matter: not in the order of the blocks. */
    size_t title = NONE;
    for (size_t k = 0; k < fb && k < p->n; ++k) {
        const BookPage *g = &p->p[k];
        if (g->kind == PG_BLURB && !pos_lt(pos, g->start) && pos_lt(pos, g->end)) return k;
        if ((g->kind == PG_TITLE || g->kind == PG_FRONT || g->kind == PG_SPREAD) && g->block == pos.block) return k;
        if (g->kind == PG_TITLE && title == NONE) title = k;
    }
    return title != NONE ? title : (fb < p->n ? fb : 0);
}

size_t book_pages_block(const BookPages *p, size_t block)
{
    size_t k = book_pages_find(p, at(block, 0));
    /* A chapter, a picture: its own page (a spread just before the text
     * that follows it, a picture waiting some pages after). */
    for (size_t j = k > 8 ? k - 8 : 0; j < p->n && j < k + 64; ++j) {
        const BookPage *g = &p->p[j];
        if ((g->kind == PG_CHAPTER || g->kind == PG_IMAGE || g->kind == PG_SPREAD || g->kind == PG_FRONT) &&
            g->block == block)
            return j;
        if (j > k && g->kind == PG_CHAPTER && g->block > block) break;
    }
    return k;
}

/* ---- drawing ---------------------------------------------------------------------- */
typedef struct {
    Canvas *c;
    BookFont *f;
    Book *bk;
    int vertical, px;
    uint32_t ink;
    int ox, oy;            /* the page's top left on the canvas */
    FDRect box;            /* page-relative, mirrored for this page */
    int off_across, off_along;
} Pen;

static void blend(Canvas *c, int x, int y, uint32_t rgb, int a)
{
    if (x < 0 || y < 0 || x >= c->w || y >= c->h || a <= 0) return;
    if (a > 255) a = 255;
    unsigned char *d = CANVAS_PX(c, x, y);
    int m = 255 - a;
    d[0] = (unsigned char)(((int)(rgb >> 16 & 255) * a + d[0] * m + 127) / 255);
    d[1] = (unsigned char)(((int)(rgb >> 8 & 255) * a + d[1] * m + 127) / 255);
    d[2] = (unsigned char)(((int)(rgb & 255) * a + d[2] * m + 127) / 255);
    d[3] = 255;
}
static void rect(Canvas *c, int x, int y, int w, int h, uint32_t rgb)
{
    if (w > 0 && h > 0) book_fill(c, (FDRect){x, y, w, h}, rgb, 255);
}

#define GLYPHS 32
static void glyph(Pen *P, int s, const BookGlyph *g, int x, int y, uint32_t rgb, int bold)
{
    book_font_draw(P->f, P->c, s, g, x, y, rgb);
    if (bold) book_font_draw(P->f, P->c, s, g, x + 1, y, rgb);
}
/* One cluster (a character and its marks) with its em box at along position a. */
static void cluster(Pen *P, const uint32_t *cp, size_t n, int s, int vertical, int x, int y, uint32_t rgb, int bold)
{
    BookGlyph g[GLYPHS];
    size_t m = book_font_shape(P->f, s, vertical, cp, n, g, GLYPHS);
    int pen = 0;   /* 26.6 along */
    for (size_t k = 0; k < m; ++k) {
        int d = (pen + 32) >> 6;
        glyph(P, s, &g[k], vertical ? x : x + d, vertical ? y + d : y, rgb, bold);
        pen += vertical ? -g[k].y_advance : g[k].x_advance;
    }
}

/* The scratch picture for Latin turned on its side. */
static Canvas *scratch(int w, int h)
{
    static Canvas *sc;
    if (!sc && !(sc = malloc(sizeof(Canvas)))) return NULL;
    if (w > CANVAS_W_MAX) w = CANVAS_W_MAX;
    if (h > CANVAS_H_MAX) h = CANVAS_H_MAX;
    sc->w = w; sc->h = h; sc->full_dirty = 0;
    canvas_clear(sc, 0xffffff);
    return sc;
}

/* Horizontal glyphs of cp[0..n) at size s, the pen positions squeezed into
 * width w when wider, centred when narrower. Draws with pen origin (x, base). */
static void latin_run(Pen *P, Canvas *c, const uint32_t *cp, size_t n, int s, int w, int x, int base, uint32_t rgb, int bold)
{
    BookGlyph g[GLYPHS * 4];
    size_t m = book_font_shape(P->f, s, 0, cp, n, g, GLYPHS * 4);
    long long total = 0;
    for (size_t k = 0; k < m; ++k) total += g[k].x_advance;
    long long want = (long long)w * 64, pen = 0, shift = total < want ? (want - total) / 2 : 0;
    for (size_t k = 0; k < m; ++k) {
        long long p = total > want && total > 0 ? pen * want / total : pen + shift;
        book_font_draw(P->f, c, s, &g[k], x + (int)((p + 32) >> 6), base, rgb);
        if (bold) book_font_draw(P->f, c, s, &g[k], x + 1 + (int)((p + 32) >> 6), base, rgb);
        pen += g[k].x_advance;
    }
}

/* Visible body code points of [a, b) into out. */
static size_t visible(const Text *t, size_t a, size_t b, uint32_t *out, size_t cap, int *style)
{
    size_t n = 0;
    *style = 0;
    for (size_t i = a; i < b && n < cap; ++i)
        if (t->vis[i] & V_BODY) { out[n++] = t->cp[i]; *style |= t->st[i]; }
    return n;
}

typedef struct {
    int vertical, s, rpx;
    int cx, top;      /* vertical: the body's centre line, the line's top */
    int rx;           /* vertical: the ruby's centre line */
    int left, etop;   /* horizontal: the line's left, the body's em box top */
    int rtop;         /* horizontal: the ruby's em box top */
} LinePos;

/* Marks on one character's box: emphasis dots, CriticMarkup lines. a: along
 * position, sz: its length along. */
static void marks(Pen *P, const LinePos *L, int a, int sz, int style, int dot, uint32_t rgb)
{
    if (dot) {
        uint32_t d = 0xfe45;   /* ﹅ */
        BookGlyph g;
        if (book_font_shape(P->f, L->rpx, L->vertical, &d, 1, &g, 1) == 1 && g.glyph) {
            if (L->vertical) glyph(P, L->rpx, &g, L->rx, L->top + a + (sz - L->rpx) / 2, rgb, 0);
            else glyph(P, L->rpx, &g, L->left + a + (sz - L->rpx) / 2, L->rtop + ASCENT(L->rpx), rgb, 0);
        } else {
            int r = L->rpx / 4 + 1;
            if (L->vertical) rect(P->c, L->rx - r / 2, L->top + a + sz / 2 - r / 2, r, r, rgb);
            else rect(P->c, L->left + a + sz / 2 - r / 2, L->rtop + L->rpx / 2 - r / 2, r, r, rgb);
        }
    }
    if (style & ST_INS) {
        if (L->vertical) rect(P->c, L->cx - L->s / 2 - 3, L->top + a, 2, sz, INK_RED);
        else rect(P->c, L->left + a, L->etop + L->s + 1, sz, 2, INK_RED);
    }
    if (style & ST_DEL) {
        if (L->vertical) rect(P->c, L->cx - 1, L->top + a, 2, sz, INK_RED);
        else rect(P->c, L->left + a, L->etop + L->s / 2, sz, 2, INK_RED);
    }
}

static uint32_t style_ink(const Pen *P, int style) { return style & (ST_INS | ST_DEL) ? INK_RED : P->ink; }

/* Character-by-character (PK_CHAR and ruby bases): each non-zero code
 * point starts a cluster at the next slot of width slot (0: s). */
static void chars(Pen *P, const LinePos *L, const Text *t, size_t a, size_t b, int start, int slot)
{
    int s = L->s, k = 0;
    for (size_t i = a; i < b; ++i) {
        if (!(t->vis[i] & V_BODY) || (t->vis[i] & V_ZERO)) continue;
        uint32_t cp[8];
        size_t n = 0;
        int style = t->st[i];
        cp[n++] = t->cp[i];
        for (size_t j = i + 1; j < b && n < 8 && (t->vis[j] & V_ZERO); ++j) cp[n++] = t->cp[j];
        int w = slot ? slot : (!L->vertical && (latin(t->cp[i]) || halfkana(t->cp[i])) ? s / 2 : s);
        int pos = start + (slot ? k * slot : 0);
        uint32_t rgb = style_ink(P, style);
        int bold = (style & ST_BOLD) != 0;
        if (L->vertical) cluster(P, cp, n, s, 1, L->cx, L->top + pos + (w - s) / 2, rgb, bold);
        else cluster(P, cp, n, s, 0, L->left + pos + (w - (latin(t->cp[i]) || halfkana(t->cp[i]) ? s / 2 : s)) / 2,
                     L->etop + ASCENT(s), rgb, bold);
        marks(P, L, pos, w, style, (t->vis[i] & V_DOT) != 0, rgb);
        if (!slot) start += w;
        ++k;
    }
}

static void draw_piece(Pen *P, const LinePos *L, const Text *t, const Piece *p, int a)
{
    int s = L->s;
    uint32_t cp[GLYPHS * 4];
    int style;
    switch (p->kind) {
    case PK_SPACE:
        return;
    case PK_CHAR:
        chars(P, L, t, p->ch0, p->ch1, a, 0);
        return;
    case PK_TCY: {
        size_t n = visible(t, p->ch0, p->ch1, cp, GLYPHS, &style);
        if (!n) return;
        BookGlyph g[GLYPHS];
        int size = s;
        size_t m = book_font_shape(P->f, size, 0, cp, n, g, GLYPHS);
        long w = 0;
        for (size_t k = 0; k < m; ++k) w += g[k].x_advance;
        if (w > (long)s * 64) {
            size = (int)((long)s * s * 64 / w);
            if (size < 6) size = 6;
            m = book_font_shape(P->f, size, 0, cp, n, g, GLYPHS);
            w = 0;
            for (size_t k = 0; k < m; ++k) w += g[k].x_advance;
        }
        uint32_t rgb = style_ink(P, style);
        int x = L->cx - (int)((w + 64) >> 7), base = L->top + a + s / 2 + size * 36 / 100;
        long pen = 0;
        for (size_t k = 0; k < m; ++k) {
            glyph(P, size, &g[k], x + (int)((pen + 32) >> 6), base, rgb, (style & ST_BOLD) != 0);
            pen += g[k].x_advance;
        }
        marks(P, L, a, s, style, 0, rgb);
        return;
    }
    case PK_WORD: {
        size_t n = visible(t, p->ch0, p->ch1, cp, GLYPHS * 4, &style);
        uint32_t rgb = style_ink(P, style);
        latin_run(P, P->c, cp, n, s, p->w, L->left + a, L->etop + ASCENT(s), rgb, (style & ST_BOLD) != 0);
        marks(P, L, a, p->w, style, 0, rgb);
        int dots = 0;
        for (size_t i = p->ch0; i < p->ch1; ++i) dots |= t->vis[i] & V_DOT;
        if (dots) for (int d = 0; d + s / 2 <= p->w; d += s / 2) marks(P, L, a + d, s / 2, 0, 1, rgb);
        return;
    }
    case PK_ROT: {
        /* Drawn across on the scratch picture, then turned a quarter clockwise. */
        size_t n = visible(t, p->ch0, p->ch1, cp, GLYPHS * 4, &style);
        int h = s + 4, w = p->w + 2;
        Canvas *sc = scratch(w, h);
        if (!sc || !n) return;
        latin_run(P, sc, cp, n, s, p->w, 1, 2 + ASCENT(s), 0x000000, (style & ST_BOLD) != 0);
        uint32_t rgb = style_ink(P, style);
        int x0 = L->cx - s / 2, y0 = L->top + a - 1;
        for (int sy = 0; sy < h; ++sy)
            for (int sx = 0; sx < w; ++sx) {
                int cov = 255 - CANVAS_PX(sc, sx, sy)[0];
                if (cov > 0) blend(P->c, x0 + (s - 1) - (sy - 2), y0 + sx, rgb, cov);
            }
        marks(P, L, a, p->w, style, 0, rgb);
        return;
    }
    case PK_RUBY: {
        int rpx = L->rpx, nb = 0, bw = 0;
        for (size_t i = p->b0; i < p->b1; ++i)
            if ((t->vis[i] & V_BODY) && !(t->vis[i] & V_ZERO)) { ++nb; bw += base_width(t, t->cp[i]); }
        /* the base: spread over the group when the ruby made it wider */
        if (nb && p->w > bw) chars(P, L, t, p->b0, p->b1, a, p->w / nb);
        else chars(P, L, t, p->b0, p->b1, a + (p->w - bw) / 2, 0);
        int nr = ruby_count(t, p), rw = nr * rpx;
        if (!nr) return;
        long start, step;   /* 1/64 px */
        if (rw <= p->w) {
            long gap = (long)(p->w - rw) * 64;
            start = (long)a * 64 + gap / (2 * nr);
            step = (long)rpx * 64 + gap / nr;
        } else {
            int ov = rw - p->w, l = ov / 2 < p->ov_l ? ov / 2 : p->ov_l, r = ov - l;
            if (r > p->ov_r) { r = p->ov_r; l = ov - r; }
            if (l > p->ov_l) {   /* clamped to a line: squeeze the ruby */
                start = (long)(a - p->ov_l) * 64;
                step = (long)(p->w + p->ov_l + p->ov_r) * 64 / nr;
            } else {
                start = (long)(a - l) * 64;
                step = (long)rpx * 64;
            }
        }
        int q = 0;
        for (size_t i = p->r0; i < p->r1; ++i) {
            if (t->vis[i] != V_RUBY) continue;
            uint32_t c = t->cp[i];
            int pos = (int)((start + step * q++ + 32) >> 6);
            if (L->vertical) cluster(P, &c, 1, rpx, 1, L->rx, L->top + pos, P->ink, 0);
            else cluster(P, &c, 1, rpx, 0, L->left + pos, L->rtop + ASCENT(rpx), P->ink, 0);
        }
        return;
    }
    }
}

/* Draws pieces [k0, k1) of t at size s. Vertical: col_right is the right
 * edge of the column (ruby on the right of the body), top the along start.
 * Horizontal: left the along start, top the line's top (ruby above). */
static void draw_pieces(Pen *P, const Text *t, size_t k0, size_t k1, int s, int col, int top)
{
    LinePos L = {.vertical = P->vertical, .s = s, .rpx = BOOK_RUBY_PX(s)};
    if (P->vertical) {
        L.cx = col - L.rpx - s / 2;
        L.rx = col - L.rpx / 2;
        L.top = top;
    } else {
        L.left = col;
        L.rtop = top;
        L.etop = top + L.rpx;
    }
    int a = 0;
    for (size_t k = k0; k < k1; ++k) {
        draw_piece(P, &L, t, &t->p[k], a);
        a += t->p[k].w;
    }
}

/* The line's place on the canvas: (col, top) for draw_pieces. */
static void line_origin(const Pen *P, int used, int indent, int *col, int *top)
{
    if (P->vertical) {
        *col = P->ox + P->box.x + P->box.w - P->off_across - used;
        *top = P->oy + P->box.y + P->off_along + indent;
    } else {
        *col = P->ox + P->box.x + P->off_along + indent;
        *top = P->oy + P->box.y + P->off_across + used;
    }
}

/* Pictures: the last two kept (a spread draws one picture on two pages). */
typedef struct { char *path; int w, h; BookImage im; } Kept;
static Kept kept[2];
static const BookImage *picture(const char *path, int w, int h)
{
    if (!path || w < 1 || h < 1) return NULL;
    for (int k = 0; k < 2; ++k)
        if (kept[k].path && !strcmp(kept[k].path, path) && kept[k].w == w && kept[k].h == h) return &kept[k].im;
    free(kept[1].path);
    book_image_free(&kept[1].im);
    kept[1] = kept[0];
    memset(&kept[0], 0, sizeof kept[0]);
    char err[256];
    if (book_image_load(path, w, h, &kept[0].im, err, sizeof err)) return NULL;
    if (!(kept[0].path = strdup(path))) { book_image_free(&kept[0].im); return NULL; }
    kept[0].w = w; kept[0].h = h;
    return &kept[0].im;
}
/* Copies the part (sx, sy, w, h) of im to (dx, dy), opaque, clipped. */
static void blit_part(Canvas *c, const BookImage *im, int sx, int sy, int w, int h, int dx, int dy)
{
    for (int y = 0; y < h; ++y) {
        int yy = dy + y, iy = sy + y;
        if (yy < 0 || yy >= c->h || iy < 0 || iy >= im->h) continue;
        for (int x = 0; x < w; ++x) {
            int xx = dx + x, ix = sx + x;
            if (xx < 0 || xx >= c->w || ix < 0 || ix >= im->w) continue;
            const unsigned char *s = im->rgba + ((size_t)iy * im->w + ix) * 4;
            blend(c, xx, yy, (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2], s[3]);
        }
    }
}
static void missing_picture(Pen *P, const char *path, int x, int y, int w)
{
    char msg[512];
    const char *name = path ? strrchr(path, '/') : NULL;
    snprintf(msg, sizeof msg, T("（絵を読めません: %s）"), name ? name + 1 : path ? path : "");
    book_font_text(P->f, P->c, CAPTION_PX(P->px), x, y, msg, P->ink, w);
}
static void caption(Pen *P, const char *text, int cx, int y, int max_w)
{
    if (!text || !text[0]) return;
    int s = CAPTION_PX(P->px), w = book_font_text_width(P->f, s, text);
    if (w > max_w) w = max_w;
    book_font_text(P->f, P->c, s, cx - w / 2, y, text, P->ink, max_w);
}

/* The sentence read aloud (bookview.c, docs/FDTP_TTS.md 8): a tint under
 * the pieces of [a, b), body and ruby both, set by book_draw_highlight. */
static struct { int on, alpha; BookPos a, b; uint32_t rgb; } hl;
void book_draw_highlight(BookPos from, BookPos to, uint32_t rgb, int alpha)
{
    hl.on = pos_lt(from, to);
    hl.a = from; hl.b = to; hl.rgb = rgb; hl.alpha = alpha;
}
static void highlight(Pen *P, const Line *ln, int col, int top)
{
    if (!hl.on || ln->block == NONE || !ln->t || ln->block < hl.a.block || ln->block > hl.b.block) return;
    const Text *t = ln->t;
    size_t lo = ln->block == hl.a.block ? hl.a.ch : 0, hi = ln->block == hl.b.block ? hl.b.ch : (size_t)-1;
    int s = ln->s, rpx = BOOK_RUBY_PX(s), a = 0;
    for (size_t k = ln->k0; k < ln->k1; ++k) {
        const Piece *p = &t->p[k];
        if (p->ch1 > t->lab) {   /* not a footnote's label */
            size_t c0 = p->ch0 > t->lab ? p->ch0 - t->lab : 0, c1 = p->ch1 - t->lab;
            if (c0 < hi && c1 > lo) {
                if (P->vertical) book_fill(P->c, (FDRect){col - rpx - s - 2, top + a, s + rpx + 2, p->w}, hl.rgb, hl.alpha);
                else book_fill(P->c, (FDRect){col + a, top, p->w, rpx + s + 2}, hl.rgb, hl.alpha);
            }
        }
        a += p->w;
    }
}

static void draw_emit(Flow *F, const Line *ln)
{
    Pen *P = F->ctx;
    int col, top;
    line_origin(P, ln->used, ln->indent, &col, &top);
    switch (ln->type) {
    case LN_BLANK:
        return;
    case LN_IMAGE: {
        const Block *b = &F->bk->b[ln->block];
        int x = col + (F->along - ln->indent - ln->img_w) / 2, y = top + F->px / 2;
        const BookImage *im = picture(b->path, ln->img_w, ln->img_h);
        if (im) book_blit(P->c, im, x + (ln->img_w - im->w) / 2, y + (ln->img_h - im->h) / 2);
        else missing_picture(P, b->path, col, y, F->along);
        caption(P, b->caption, col + F->along / 2, y + ln->img_h + F->px / 4, F->along);
        return;
    }
    default:
        highlight(P, ln, col, top);
        draw_pieces(P, ln->t, ln->k0, ln->k1, ln->s, col, top);
        return;
    }
}

/* Lines of a short text (the title page, a chapter opening), centred. */
#define FEW 16
static size_t fold_few(const Text *t, int cap, size_t (*k)[2], int *len)
{
    size_t n = 0, a = 0;
    int hang;
    while (a < t->np && n < FEW) {
        size_t e = fold(t, a, cap, &len[n], &hang);
        k[n][0] = a; k[n][1] = e;
        ++n;
        a = e;
    }
    return n;
}
/* The kind of character for where a title may be cut: 1 kanji, 2 hiragana,
 * 3 katakana, 4 Latin letters and digits, 0 others. */
static int char_class(uint32_t c)
{
    if (novel_is_kanji(c)) return 1;
    if (c >= 0x3041 && c <= 0x309f) return 2;
    if ((c >= 0x30a0 && c <= 0x30ff) || (c >= 0x31f0 && c <= 0x31ff) || (c >= 0xff66 && c <= 0xff9f)) return 3;
    if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0xff10 && c <= 0xff19) ||
        (c >= 0xff21 && c <= 0xff3a) || (c >= 0xff41 && c <= 0xff5a)) return 4;
    return 0;
}
static int particle(uint32_t c)
{
    static const uint32_t set[] = {0x306f, 0x306e, 0x3092, 0x304c, 0x306b, 0x3078, 0x3068, 0x3067, 0x3082}; /* はのをがにへとでも */
    for (size_t i = 0; i < sizeof set / sizeof set[0]; ++i)
        if (set[i] == c) return 1;
    return 0;
}
/* A cut at piece q that would be ugly even in the middle (the cover's rule,
 * bookview.c 2026-12-17): a character that may not begin a line (ー, small
 * kana, closing marks) after it, one that may not end a line before it, or
 * inside a katakana or a Latin word. */
static int bad_cut(const Text *t, size_t q)
{
    if ((t->p[q].flags & PF_START_NG) || (t->p[q - 1].flags & PF_END_NG)) return 1;
    size_t a = last_vis(t, t->p[q - 1].ch0, t->p[q - 1].ch1), b = first_vis(t, t->p[q].ch0, t->p[q].ch1);
    if (a == NONE || b == NONE) return 0;
    uint32_t ca = t->cp[a], cb = t->cp[b];
    if (book_start_ng(cb) || book_end_ng(ca)) return 1;
    int ka = char_class(ca), kb = char_class(cb);
    return ka == kb && (ka == 3 || ka == 4);
}
/* A title or chapter name of two lines: where to cut it (a piece index),
 * 0 when no good place. Near the middle (the middle 40 %), first after a
 * particle (not followed by more hiragana), then after a comma, then where
 * the kind of character changes; never inside a katakana word, a Latin word
 * or a kanji compound. Without such a place: the cut nearest the middle
 * that is not bad_cut (inside a kanji compound is allowed there); none: 0
 * (draw_centred then tries a smaller size, as the cover does). */
static size_t split_two(const Text *t, int along)
{
    int total = 0;
    for (size_t q = 0; q < t->np; ++q) total += t->p[q].w;
    size_t best = 0;
    int best_rank = 0, best_dist = 1 << 30, left = 0;
    for (size_t q = 1; q < t->np; ++q) {
        left += t->p[q - 1].w;
        if (left > along || total - left > along) continue;
        if (left * 10 < total * 3 || left * 10 > total * 7) continue;
        if ((t->p[q].flags & PF_START_NG) || (t->p[q - 1].flags & PF_END_NG)) continue;
        size_t a = last_vis(t, t->p[q - 1].ch0, t->p[q - 1].ch1), b = first_vis(t, t->p[q].ch0, t->p[q].ch1);
        if (a == NONE || b == NONE) continue;
        uint32_t ca = t->cp[a], cb = t->cp[b];
        int ka = char_class(ca), kb = char_class(cb), rank = 0;
        if (t->p[q - 1].kind == PK_CHAR && particle(ca) && kb != 2) rank = 3;
        else if (ca == 0x3001 || ca == 0xff0c || ca == ',' || ca == 0x3000 || ca == ' ') rank = 2;
        else if (ka && kb && ka != kb) rank = 1;
        if (!rank) continue;
        int dist = left * 2 > total ? left * 2 - total : total - left * 2;
        if (rank > best_rank || (rank == best_rank && dist < best_dist)) { best = q; best_rank = rank; best_dist = dist; }
    }
    if (best) return best;
    /* the nearest to the middle that is not ugly */
    left = 0;
    best_dist = 1 << 30;
    for (size_t q = 1; q < t->np; ++q) {
        left += t->p[q - 1].w;
        if (total - left > along || left > along || bad_cut(t, q)) continue;
        int dist = left * 2 > total ? left * 2 - total : total - left * 2;
        /* ties: the longer first line, as before */
        if (dist < best_dist || (dist == best_dist && left * 2 >= total)) { best = q; best_dist = dist; }
    }
    return best;
}

/* The last resort for a title without a good cut at any size (one katakana
 * or Latin word): the cut nearest the middle that keeps the kinsoku (no ー
 * or small kana at the head of the second line), so the two lines are even;
 * 0 when there is none. */
static size_t split_middle(const Text *t, int along)
{
    int total = 0, left = 0, best_dist = 1 << 30;
    size_t best = 0;
    for (size_t q = 0; q < t->np; ++q) total += t->p[q].w;
    for (size_t q = 1; q < t->np; ++q) {
        left += t->p[q - 1].w;
        if (total - left > along || left > along) continue;
        if ((t->p[q].flags & PF_START_NG) || (t->p[q - 1].flags & PF_END_NG)) continue;
        size_t a = last_vis(t, t->p[q - 1].ch0, t->p[q - 1].ch1), b = first_vis(t, t->p[q].ch0, t->p[q].ch1);
        if (a != NONE && b != NONE && (book_start_ng(t->cp[b]) || book_end_ng(t->cp[a]))) continue;
        int dist = left * 2 > total ? left * 2 - total : total - left * 2;
        if (dist < best_dist || (dist == best_dist && left * 2 >= total)) { best = q; best_dist = dist; }
    }
    return best;
}
/* Draws t at size s centred across on the line through the page's middle
 * (shift: px from it towards the page's end), each line placed along by
 * align: 0 centred, 1 ending at end_at (px from the box's along start). */
static void draw_centred(Pen *P, Text *t, int s, int shift, int align, int end_at)
{
    /* Kept off the decorated paper's ornaments at both ends. */
    int box = P->vertical ? P->box.h : P->box.w, margin = P->vertical ? 2 * P->px : 0, along = box - 2 * margin;
    if (along < s) along = s;
    if (text_build(t, s, P->vertical, along)) return;
    size_t k[FEW][2];
    int len[FEW];
    size_t n = fold_few(t, along, k, len);
    if (!n) return;
    /* Two lines without a good place to cut: a size or two smaller (down to
     * three quarters, never below the body), as the cover does; the first
     * size that fits on one line or has a good cut. None: at s, the even
     * cut of split_middle (inside the word, never against the kinsoku). */
    if (n == 2 && !split_two(t, along)) {
        int found = 0;
        for (int s2 = s - 2; s2 >= s * 3 / 4 && s2 >= P->px && !found; s2 -= 2) {
            if (text_build(t, s2, P->vertical, along)) break;
            size_t n2 = fold_few(t, along, k, len);
            if (n2 == 1 || (n2 == 2 && split_two(t, along))) { s = s2; n = n2; found = 1; }
        }
        if (!found) {
            if (text_build(t, s, P->vertical, along)) return;
            n = fold_few(t, along, k, len);
        }
    }
    if (n == 2) {
        size_t cut = split_two(t, along);
        if (!cut) cut = split_middle(t, along);
        if (cut) {
            k[0][0] = 0; k[0][1] = cut; k[1][0] = cut; k[1][1] = t->np;
            len[0] = len[1] = 0;
            for (size_t q = 0; q < t->np; ++q) len[q < cut ? 0 : 1] += t->p[q].w;
        }
    } else if (n > 2 && n < FEW) {
        /* Lines of even length rather than a full one and a short rest. */
        int total = 0;
        for (size_t q = 0; q < t->np; ++q) total += t->p[q].w;
        for (int cap = (total + (int)n - 1) / (int)n; cap < along; cap += s / 2) {
            size_t k2[FEW][2];
            int len2[FEW];
            if (fold_few(t, cap, k2, len2) <= n) {
                n = fold_few(t, cap, k, len);
                break;
            }
        }
    }
    int pitch = BOOK_LINE_PITCH(s), group = (int)n * pitch;
    for (size_t i = 0; i < n; ++i) {
        int a = align ? end_at - len[i] : margin + (along - len[i]) / 2;
        if (a < 0) a = 0;
        if (P->vertical) {
            /* body columns centred on the page's centre line, right to left */
            int cx = P->ox + P->box.x + P->box.w / 2 - shift + ((int)n - 1) * pitch / 2 - (int)i * pitch;
            int col = cx + BOOK_RUBY_PX(s) + s / 2;
            draw_pieces(P, t, k[i][0], k[i][1], s, col, P->oy + P->box.y + a);
        } else {
            int y = P->oy + P->box.y + P->box.h / 2 + shift - group / 2 + (int)i * pitch;
            draw_pieces(P, t, k[i][0], k[i][1], s, P->ox + P->box.x + a, y);
        }
    }
}
static int title_text(Text *t, const Book *bk, const BookPage *pg, int author)
{
    const char *s = author ? bk->author : bk->title;
    if (s && s[0]) return text_utf8(t, s);
    size_t b = author ? find_kind(bk, BK_AUTHOR, bk->n) : pg->block;
    if (b != NONE && b < bk->n) return text_set(t, NULL, 0, bk->b[b].text, bk->b[b].style, bk->b[b].len);
    if (author || !bk->path) return text_set(t, NULL, 0, NULL, NULL, 0);
    /* No title: the file's name without its extension. */
    const char *name = strrchr(bk->path, '/');
    name = name ? name + 1 : bk->path;
    char buf[512];
    snprintf(buf, sizeof buf, "%s", name);
    char *dot = strrchr(buf, '.');
    if (dot && dot != buf) *dot = 0;
    return text_utf8(t, buf);
}

/* A whole-page picture (a frontispiece or a vertical book's illustration):
 * as a light novel prints them, to the edges of the page and without a
 * caption. A picture close to the page's shape (within 0.8x to 1.25x of its
 * aspect) covers the page, its overflow cut evenly; another (a wide picture
 * on a tall page) is fitted whole and centred, on the paper. */
static int full_page(Canvas *c, const char *path, int pw, int ph, int x, int y)
{
    int iw = 0, ih = 0;
    if (!path || picture_size(path, &iw, &ih) || iw < 1 || ih < 1) return -1;
    double pa = (double)pw / ph, ia = (double)iw / ih;
    if (ia >= pa * 0.8 && ia <= pa * 1.25) {
        double s = (double)pw / iw > (double)ph / ih ? (double)pw / iw : (double)ph / ih;
        int w = (int)(iw * s + 0.999), h = (int)(ih * s + 0.999);
        const BookImage *im = picture(path, w, h);
        if (!im || im->w < 1 || im->h < 1) return -1;
        /* The decoder may return a little less than asked (it scales by
         * steps): cover the page from what came, bilinear, clipped to it. */
        double k = (double)pw / im->w > (double)ph / im->h ? (double)pw / im->w : (double)ph / im->h;
        double ox = (im->w * k - pw) / 2, oy = (im->h * k - ph) / 2;
        for (int yy = 0; yy < ph; ++yy) {
            int cy = y + yy;
            if (cy < 0 || cy >= c->h) continue;
            double sy = (yy + oy + 0.5) / k - 0.5;
            int y0 = (int)sy; double fy = sy - y0;
            if (y0 < 0) { y0 = 0; fy = 0; }
            int y1 = y0 + 1 < im->h ? y0 + 1 : y0;
            for (int xx = 0; xx < pw; ++xx) {
                int cx = x + xx;
                if (cx < 0 || cx >= c->w) continue;
                double sx = (xx + ox + 0.5) / k - 0.5;
                int x0 = (int)sx; double fx = sx - x0;
                if (x0 < 0) { x0 = 0; fx = 0; }
                int x1 = x0 + 1 < im->w ? x0 + 1 : x0;
                const unsigned char *a = im->rgba + ((size_t)y0 * im->w + x0) * 4, *b = im->rgba + ((size_t)y0 * im->w + x1) * 4;
                const unsigned char *d = im->rgba + ((size_t)y1 * im->w + x0) * 4, *e = im->rgba + ((size_t)y1 * im->w + x1) * 4;
                unsigned char *o = CANVAS_PX(c, cx, cy);
                for (int ch = 0; ch < 3; ++ch) {
                    double v = (a[ch] * (1 - fx) + b[ch] * fx) * (1 - fy) + (d[ch] * (1 - fx) + e[ch] * fx) * fy;
                    o[ch] = (unsigned char)(v + 0.5);
                }
                o[3] = 255;
            }
        }
        return 0;
    }
    const BookImage *im = picture(path, pw, ph);
    if (!im) return -1;
    book_blit(c, im, x + (pw - im->w) / 2, y + (ph - im->h) / 2);
    return 0;
}
/* Runs the flow again over one page of text (PG_TEXT, PG_BLURB,
 * PG_FOOTNOTES) from its start to its end, giving each line to F->emit. */
static void reflow(Flow *F, const BookPages *pages, size_t page)
{
    Book *bk = F->bk;
    const BookPage *pg = &pages->p[page];
    F->drawing = 1;
    F->kind = pg->kind;
    F->stop = pg->end;
    F->used = 0;
    F->lines = 0;
    int first = page == 0 || pages->p[page - 1].kind != pg->kind;
    if (pg->kind == PG_BLURB) {
        if (first && bk->catch_copy && bk->catch_copy[0] && flow_virtual(F, bk->catch_copy, BOOK_HEADING_PX(F->px))) return;
        for (size_t i = pg->start.block; i < bk->n && !F->stopped && !F->oom; ++i)
            if (bk->b[i].kind == BK_BLURB) flow_para(F, i, i == pg->start.block ? pg->start.ch : 0, bk->b[i].indent, NULL, 0);
    } else if (pg->kind == PG_FOOTNOTES) {
        if (first && flow_notes_heading(F)) return;
        uint32_t label[80];
        for (size_t i = pg->start.block; i < bk->n && !F->stopped && !F->oom; ++i)
            if (bk->b[i].kind == BK_FOOTNOTE) {
                size_t lab = note_label(&bk->b[i], label, 80);
                flow_para(F, i, i == pg->start.block ? pg->start.ch : 0, bk->b[i].indent, label, lab);
            }
    } else {
        for (size_t i = pg->start.block; i < bk->n && !F->stopped && !F->oom; ++i)
            flow_block(F, i, i == pg->start.block ? pg->start.ch : 0);
    }
}

void book_draw_page(Canvas *c, Book *bk, BookFont *f, const BookPages *pages, size_t page,
                    int x, int y, int right, uint32_t ink)
{
    if (!c || !bk || !pages || page >= pages->n) return;
    const BookGeometry *g = &pages->g;
    const BookPage *pg = &pages->p[page];
    Flow F;
    flow_init(&F, bk, g);
    Pen P = {.c = c, .f = f, .bk = bk, .vertical = g->vertical, .px = F.px, .ink = ink, .ox = x, .oy = y, .box = g->box};
    /* The box is given for a vertical book's right page and a horizontal
     * book's left page; the facing page has its mirror image. */
    if (g->vertical ? !right : right) P.box.x = g->page_w - g->box.x - g->box.w;
    int box_across = g->vertical ? P.box.w : P.box.h, box_along = g->vertical ? P.box.h : P.box.w;
    P.off_across = (box_across - F.across) / 2;
    P.off_along = (box_along - F.along) / 2;
    switch (pg->kind) {
    case PG_COVER:
    case PG_BLANK:
        break;
    case PG_FRONT: {
        const Block *b = pg->block < bk->n ? &bk->b[pg->block] : NULL;
        if (full_page(c, b ? b->path : NULL, g->page_w, g->page_h, x, y) && f)
            missing_picture(&P, b ? b->path : NULL, x + P.box.x, y + P.box.y, P.box.w);
        break;
    }
    case PG_SPREAD: {
        const Block *b = pg->block < bk->n ? &bk->b[pg->block] : NULL;
        const BookImage *im = b ? picture(b->path, 2 * g->page_w, g->page_h) : NULL;
        if (!im) { if (f && pg->image_side == (g->vertical ? 1 : 0)) missing_picture(&P, b ? b->path : NULL, x + P.box.x, y + P.box.y, P.box.w); break; }
        /* The picture centred on the spread; this page shows its half. */
        int sx0 = (2 * g->page_w - im->w) / 2, sy0 = (g->page_h - im->h) / 2;
        int from = pg->image_side ? g->page_w : 0;
        blit_part(c, im, from - sx0, 0, g->page_w, im->h, x, y + sy0);
        break;
    }
    case PG_IMAGE: {
        const Block *b = pg->block < bk->n ? &bk->b[pg->block] : NULL;
        if (full_page(c, b ? b->path : NULL, g->page_w, g->page_h, x, y) && f)
            missing_picture(&P, b ? b->path : NULL, x + P.box.x, y + P.box.y, P.box.w);
        break;
    }
    case PG_TITLE: {
        if (!f) break;
        int ts = BOOK_TITLE_PX(F.px), as = BOOK_HEADING_PX(F.px);
        int along = g->vertical ? P.box.h : P.box.w;
        if (title_text(&F.h, bk, pg, 0)) break;
        draw_centred(&P, &F.h, ts, g->vertical ? 0 : -BOOK_LINE_PITCH(ts), 0, 0);
        if (title_text(&F.t, bk, pg, 1) || !F.t.n) break;
        /* the author: left of the title (vertical, ending low) / under it */
        if (g->vertical) draw_centred(&P, &F.t, as, BOOK_LINE_PITCH(ts) + BOOK_LINE_PITCH(as), 1, along - 3 * F.px);
        else draw_centred(&P, &F.t, as, BOOK_LINE_PITCH(ts) * 2, 0, 0);
        break;
    }
    case PG_CHAPTER: {
        if (!f || pg->block >= bk->n) break;
        const Block *b = &bk->b[pg->block];
        if (text_set(&F.h, NULL, 0, b->text, b->style, b->len)) break;
        draw_centred(&P, &F.h, CHAPTER_PX(F.px), 0, 0, 0);
        break;
    }
    case PG_TEXT:
    case PG_BLURB:
    case PG_FOOTNOTES:
        if (!f) break;
        F.emit = draw_emit;
        F.ctx = &P;
        reflow(&F, pages, page);
        break;
    }
    flow_free(&F);
}

/* ---- a title in two lines, for the cover (bookview.c) ---------------------------- */
size_t book_title_split(const uint32_t *cp, size_t n, int px, int vertical, int along)
{
    Text t = {0};
    size_t at = 0;
    if (cp && n && px > 0 && along > 0 && !text_set(&t, NULL, 0, cp, NULL, n) && !text_build(&t, px, vertical, along)) {
        size_t k[FEW][2];
        int len[FEW];
        if (fold_few(&t, along, k, len) == 2) {
            size_t cut = split_two(&t, along);
            if (cut && cut < t.np) at = t.p[cut].ch0;
        }
    }
    text_free(&t);
    return at;
}
