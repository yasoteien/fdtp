// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#define _XOPEN_SOURCE 700
/* The book mode's screen (bookview.h, docs/FDTP_装丁本_設計.md 6, 7).
 *
 * The screen is 1024 x 600 as the user chose it from the mock on
 * 2026-12-17: the spread on the left (two pages of 379 x 600 from x 33, the
 * fold at x 412), the column at the right (x 816 ..): the table of contents
 * at the top, eight keys in a 200 x 200 square below it, the page number at
 * the bottom. Larger canvases (X11, the Mac) get the same picture centred.
 *
 * Pages: page 0 is the cover, alone; then spreads (1, 2), (3, 4) ...
 * (book_layout.h). cur is always the first page of the spread shown (0 for
 * the cover). Turning is immediate (the animation is a later stage, 4b). */
#include "bookview.h"
#include "app.h"
#include "book_art.h"
#include "book_export.h"
#include "book_font.h"
#include "book_layout.h"
#include "book_md.h"
#include "i18n.h"
#include "novel_format.h"
#include "novel_glyph.h"
#include "noveledit.h"
#include "raster.h"
#include "statefile.h"
#include "tts.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---- the picture (the mock, docs/FDTP_装丁本_設計.md 6) ------------------- */
#define SCREEN_W 1024
#define SCREEN_H 600
#define PAGE_W 379
#define PAGE_H 600
#define LEFT_X 33
#define FOLD_X 412          /* the right page begins here */
#define COVER_W 400
#define COVER_H 600
#define COLUMN_X 816        /* the column's ground */
#define PANEL_X 820         /* its contents */
#define PANEL_W 200
#define UI_PX 15
#define HEAD_Y 9
#define TOC_TOP 34
#define TOC_BOTTOM 340
#define BAND_H 26
#define BAND_PITCH 32
#define EP_PITCH 27
#define TEXT_DY 5           /* a row's text below its top */
#define KEYS_TOP 366        /* the square of the eight keys */
#define KEYS_SIZE 200
#define KEYS_PITCH 24
#define PAGENO_Y 570
#define BOX_X 37            /* the text box of a right page (vertical), page-relative */
#define BOX_Y 26
#define BOX_W 300
#define BOX_H 548

#define GROUND 0x1E1714
#define PANEL 0x291F1C
#define BAND 0x453630
#define KEYS_BG 0x382B26
#define UI_INK 0xD9C79E
#define DOT 0xEE2323
#define INK 0x2B1D14
#define GOLD 0xF0CD78
#define GOLD_SHADOW 0x3C1414
#define PAPER 0xF2E8D0      /* when the paper's picture is missing */
#define SELECT 0x7A6250
#define POPUP 0x241B18

#define MARKS 5
#define STATE_ENTRIES 500
#define STATE_MAX (4u * 1024 * 1024)
#define NONE ((size_t)-1)

#define SHELF_MAX 64
#define SPINE_COLORS 6

enum { MODE_READ, MODE_TOC, MODE_MARKS, MODE_HELP, MODE_SHELF };
enum { ASK_NONE, ASK_GOTO, ASK_EXPORT, ASK_FORMAT, ASK_OVERWRITE };

typedef struct { BookPos pos; int color; } Mark;   /* color 1 .. MARKS (tab_1 ..) */
/* ymd: a diary day's date (YYYYMMDD), else 0. */
typedef struct { int chapter, ymd; size_t block, page; char *text; } TocEntry;
/* Where a place was in the source: the line (1-based), the character, for a
 * diary the day's file, and the block's text (the editor's way back,
 * src_line; the text finds the block again when lines were added or taken
 * out above it). */
typedef struct { size_t line, ch; char *file; uint32_t *text; size_t len; } SrcPlace;

typedef struct {
    Screen screen;
    char *key;            /* the state's key: the book's path ("PATH#YEAR" for a diary) */
    char *state;          /* ~/.fdtp/book-state */
    char *debug;          /* $FDTP_BOOK_DEBUG */
    Book *bk;
    BookFont *font;
    BookOptions opt;
    BookPages pages;
    int ready;            /* pages cut for vertical / px */
    int loading_drawn;    /* 「Now Loading…」 has been drawn: the next tick cuts the pages */
    int vertical, px, contrast;
    size_t cur;
    /* Where to be after the next pagination: kept while the reader does not
     * turn, so that + and - again and again stay on the same character. */
    int anchor_set, anchor_cover;
    BookPos anchor;
    Mark marks[MARKS];
    int nmarks;
    TocEntry *toc;
    size_t ntoc, nepisodes, nchapters;
    char status[64];      /* Kakuyomu's 連載状態 */
    int mode, ask;
    size_t toc_sel, toc_top;
    int mark_sel;
    int pend_date, pend_y, pend_m, pend_d;   /* a diary date to show after the next pagination */
    int dirty;            /* the state changed since it was written */
    double changed_at;
    BookImage plain_l, plain_r, deco_l, deco_r, cover, spin, tab[MARKS], custom;
    int has_custom;
    /* x: the export being asked about (0 Word, 1 Markdown) */
    int export_kind, export_format;
    char *export_dest;
    /* e: the novel editor is on top; where to come back to */
    int editing, edit_cover;
    SrcPlace edit_at, edit_marks[MARKS];
    /* The diary's bookshelf: opened at Pomera_memo with two years or more.
     * years newest first (book_diary_shelf); shelf_sel indexes them. */
    int shelf, nyears, shelf_sel;
    int years[SHELF_MAX];
    size_t year_days[SHELF_MAX];
    BookImage spines[SPINE_COLORS];
    int spines_made;
    /* The diary's table of contents, a month's calendar: the day chosen. */
    int cal_m, cal_d;
    /* The day last asked for (g, the calendar, F5) and the spread it showed:
     * e edits that day while that spread is shown (short days share one). */
    int picked_ymd;
    size_t picked_cur;
    /* Reading aloud (r, docs/FDTP_TTS.md 8): the sentence read now (tinted),
     * where it stopped (r goes on from there, e opens the editor there, while
     * that spread is shown); the reader's places for one block. */
    int reading, has_resume;
    BookPos read_a, read_b, resume;
    TtsPos *read_pos;
    size_t read_cap;
} BookView;

static void origin(int *ox, int *oy)
{
    *ox = CANVAS_W > SCREEN_W ? (CANVAS_W - SCREEN_W) / 2 : 0;
    *oy = CANVAS_H > SCREEN_H ? (CANVAS_H - SCREEN_H) / 2 : 0;
}
static void info(App *a, const char *message)
{
    widgets_info(&a->widgets, message, NULL, NULL, 0);
    a->changed = 1;
}

/* ---- text ---------------------------------------------------------------- */
static size_t enc(uint32_t c, char *o)
{
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xc0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xe0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xf0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}
/* The text without the ruby notation (｜, 《ruby》 dropped; 《《emphasis》》
 * keeps its letters), into cp (at most cap code points). Returns the count. */
static size_t plain_cp(const uint32_t *in, size_t n, uint32_t *cp, size_t cap)
{
    size_t m = 0;
    for (size_t i = 0; i < n && m < cap; ++i) {
        uint32_t c = in[i];
        if (c == 0xff5c) continue;                       /* ｜ */
        if (c == 0x300a && i + 1 < n && in[i + 1] == 0x300a) { ++i; continue; }  /* 《《 */
        if (c == 0x300b && i + 1 < n && in[i + 1] == 0x300b) { ++i; continue; }  /* 》》 */
        if (c == 0x300a) {                               /* 《ruby》 */
            size_t j = i + 1;
            while (j < n && in[j] != 0x300b) ++j;
            if (j < n) { i = j; continue; }
        }
        if (c < 0x20) c = ' ';
        cp[m++] = c;
    }
    return m;
}
static char *utf8_of(const uint32_t *cp, size_t n)
{
    char *s = malloc(n * 4 + 1), *p = s;
    if (!s) return NULL;
    for (size_t i = 0; i < n; ++i) p += enc(cp[i], p);
    *p = 0;
    return s;
}
static char *plain_utf8(const uint32_t *in, size_t n)
{
    uint32_t *cp = malloc((n ? n : 1) * sizeof *cp);
    if (!cp) return NULL;
    size_t m = plain_cp(in, n, cp, n);
    char *s = utf8_of(cp, m);
    free(cp);
    return s;
}
static char *title_utf8(const Book *bk)
{
    if (bk->title && bk->title[0]) {
        size_t n = 0;
        uint32_t *cp = book_utf8_decode(bk->title, strlen(bk->title), &n);
        char *s = cp ? plain_utf8(cp, n) : NULL;
        free(cp);
        return s;
    }
    for (size_t i = 0; i < bk->n; ++i)
        if (bk->b[i].kind == BK_TITLE) return plain_utf8(bk->b[i].text, bk->b[i].len);
    const char *name = bk->path ? strrchr(bk->path, '/') : NULL;
    name = name ? name + 1 : bk->path ? bk->path : "";
    char *s = strdup(name);
    char *dot = s ? strrchr(s, '.') : NULL;
    if (dot && dot != s) *dot = 0;
    return s;
}
static void text(const BookView *v, Canvas *c, int x, int y, const char *s, uint32_t rgb, int max_w)
{
    book_font_text(v->font, c, UI_PX, x, y, s, rgb, max_w);
}
static int text_w(const BookView *v, const char *s) { return book_font_text_width(v->font, UI_PX, s); }
static void fill(Canvas *c, int x, int y, int w, int h, uint32_t rgb, int alpha)
{
    book_fill(c, (FDRect){x, y, w, h}, rgb, alpha);
}
static void frame(Canvas *c, int x, int y, int w, int h, uint32_t rgb)
{
    fill(c, x, y, w, 1, rgb, 255); fill(c, x, y + h - 1, w, 1, rgb, 255);
    fill(c, x, y, 1, h, rgb, 255); fill(c, x + w - 1, y, 1, h, rgb, 255);
}
static void dot(Canvas *c, int cx, int cy, int r, uint32_t rgb)
{
    for (int y = -r; y <= r; ++y)
        for (int x = -r; x <= r; ++x)
            if (x * x + y * y <= r * r + r) fill(c, cx + x, cy + y, 1, 1, rgb, 255);
}

/* ---- pages ----------------------------------------------------------------- */
static size_t spread_of(size_t page) { return page == 0 ? 0 : (page & 1) ? page : page - 1; }
static size_t last_shown(const BookView *v)
{
    if (!v->cur || v->cur + 1 >= v->pages.n) return v->cur;
    return v->cur + 1;
}
static BookGeometry geometry(const BookView *v)
{
    BookGeometry g = {.vertical = v->vertical, .px = v->px, .page_w = PAGE_W, .page_h = PAGE_H,
                      .box = {BOX_X, BOX_Y, BOX_W, BOX_H}};
    /* the box is for a vertical book's right page, a horizontal book's left page */
    if (!g.vertical) g.box.x = PAGE_W - BOX_X - BOX_W;
    return g;
}
static void set_cur(BookView *v, App *a, size_t page)
{
    if (!v->pages.n) return;
    if (page >= v->pages.n) page = v->pages.n - 1;
    page = spread_of(page);
    if (page != v->cur) { v->dirty = 1; v->changed_at = a->now; }
    v->cur = page;
    v->anchor_set = 0;
}
/* The place of the spread: its first page's start; the cover has none. */
static int place(const BookView *v, BookPos *pos)
{
    if (v->anchor_set) { *pos = v->anchor; return !v->anchor_cover; }
    if (!v->ready || !v->cur || v->cur >= v->pages.n) { *pos = (BookPos){0, 0}; return 0; }
    /* The first page of the spread whose start finds this spread again: a
     * blank page's start is where the previous range ended (the front
     * matter's [blank | frontispiece] would find the title page). */
    for (size_t p = v->cur; p < v->cur + 2 && p < v->pages.n; ++p)
        if (spread_of(book_pages_find(&v->pages, v->pages.p[p].start)) == v->cur) { *pos = v->pages.p[p].start; return 1; }
    *pos = v->pages.p[v->cur].start;
    return 1;
}
static size_t page_of(const BookView *v, BookPos pos) { return spread_of(book_pages_find(&v->pages, pos)); }

/* ---- the table of contents ---------------------------------------------------- */
static void toc_free(BookView *v)
{
    for (size_t i = 0; i < v->ntoc; ++i) free(v->toc[i].text);
    free(v->toc);
    v->toc = NULL;
    v->ntoc = v->nepisodes = v->nchapters = 0;
}
static int day_of(const Book *bk, size_t block, int *y, int *m, int *d);
static void build_toc(BookView *v)
{
    toc_free(v);
    size_t n = 0;
    for (size_t i = 0; i < v->bk->n; ++i)
        if (v->bk->b[i].kind == BK_CHAPTER || v->bk->b[i].kind == BK_EPISODE) ++n;
    if (!n || !(v->toc = calloc(n, sizeof *v->toc))) return;
    for (size_t i = 0; i < v->bk->n; ++i) {
        const Block *b = &v->bk->b[i];
        if (b->kind != BK_CHAPTER && b->kind != BK_EPISODE) continue;
        TocEntry *e = &v->toc[v->ntoc++];
        e->chapter = b->kind == BK_CHAPTER;
        e->block = i;
        e->page = book_pages_block(&v->pages, i);
        e->text = plain_utf8(b->text, b->len);
        int y, m, d;
        if (!e->chapter && v->bk->source == BOOK_DIARY && !day_of(v->bk, i, &y, &m, &d)) e->ymd = y * 10000 + m * 100 + d;
        if (e->chapter) ++v->nchapters; else ++v->nepisodes;
    }
    if (v->toc_sel >= v->ntoc) v->toc_sel = 0;
}
/* The entries ↓ ↑ walk: the episodes, or the chapters when there are none. */
static int walked(const BookView *v, size_t i, int chapters)
{
    if (chapters || !v->nepisodes) return v->toc[i].chapter;
    return !v->toc[i].chapter;
}
/* The entry being read: the last one (of that kind) beginning on a page
 * shown or before it; NONE before the first. */
static size_t current_entry(const BookView *v, int chapters)
{
    size_t found = NONE, last = last_shown(v);
    if (!v->cur) return NONE;
    for (size_t i = 0; i < v->ntoc; ++i)
        if (walked(v, i, chapters) && v->toc[i].page <= last) found = i;
    return found;
}
static void walk(BookView *v, App *a, int forward, int chapters)
{
    size_t now = current_entry(v, chapters);
    if (forward) {
        for (size_t i = now == NONE ? 0 : now + 1; i < v->ntoc; ++i)
            if (walked(v, i, chapters) && spread_of(v->toc[i].page) > v->cur) { set_cur(v, a, v->toc[i].page); return; }
        /* Past the last heading: the last page (2026-12-17, the user). */
        if (v->pages.n > 1 && spread_of(v->pages.n - 1) > v->cur) set_cur(v, a, v->pages.n - 1);
    } else {
        /* The one before the entry being read, on an earlier spread (short
         * episodes may share this one). */
        if (now != NONE)
            for (size_t i = now; i-- > 0;)
                if (walked(v, i, chapters) && spread_of(v->toc[i].page) < v->cur) { set_cur(v, a, v->toc[i].page); return; }
        /* Before the first heading: the cover. */
        if (v->cur) set_cur(v, a, 0);
    }
}
/* Kakuyomu's 連載状態, from the about.txt kept as BK_META. */
static void read_status(BookView *v)
{
    static const char head[] = "kakuyomu:about";
    static const uint32_t field[] = {0x9023, 0x8f09, 0x72b6, 0x614b};   /* 連載状態 */
    v->status[0] = 0;
    for (size_t i = 0; i < v->bk->n; ++i) {
        const Block *b = &v->bk->b[i];
        if (b->kind != BK_META || b->len < sizeof head - 1) continue;
        size_t k = 0;
        while (k < sizeof head - 1 && b->text[k] == (uint32_t)(unsigned char)head[k]) ++k;
        if (k < sizeof head - 1) continue;
        for (size_t j = k; j + 4 <= b->len; ++j) {
            if (memcmp(b->text + j, field, sizeof field)) continue;
            size_t p = j + 4;
            while (p < b->len && (b->text[p] == 0x3011 || b->text[p] == '\n' || b->text[p] == '\r' || b->text[p] == ':' ||
                                  b->text[p] == 0xff1a || b->text[p] == ' ' || b->text[p] == 0x3000)) ++p;
            size_t e = p;
            while (e < b->len && b->text[e] != '\n' && e - p < 12) ++e;
            char *s = utf8_of(b->text + p, e - p);
            if (s) { snprintf(v->status, sizeof v->status, "%s", s); free(s); }
            return;
        }
    }
}

/* ---- book-state ---------------------------------------------------------------- */
/* One line a book, newest last, at most STATE_ENTRIES:
 *   B1 <TAB> v|h <TAB> px <TAB> c | BLOCK.CH <TAB> - | BLOCK.CH.COLOR,... <TAB> key
 * c is the cover; key is the book's absolute path ("PATH#YEAR" for a diary). */
static const char *state_key(const char *line)
{
    if (strncmp(line, "B1\t", 3)) return NULL;
    const char *p = line;
    for (int tabs = 0; tabs < 5; ++tabs) {
        p = strchr(p, '\t');
        if (!p) return NULL;
        ++p;
    }
    return p;
}
static int parse_pos(const char *s, char **end, BookPos *pos)
{
    char *e;
    unsigned long long b = strtoull(s, &e, 10);
    if (e == s || *e != '.') return -1;
    const char *c = e + 1;
    unsigned long long ch = strtoull(c, &e, 10);
    if (e == c) return -1;
    pos->block = (size_t)b;
    pos->ch = (size_t)ch;
    *end = e;
    return 0;
}
static void state_apply(BookView *v, char *line)
{
    char *f[6];
    f[0] = line;
    for (int i = 1; i < 6; ++i) {
        char *t = strchr(f[i - 1], '\t');
        if (!t) return;
        *t = 0;
        f[i] = t + 1;
    }
    v->vertical = f[1][0] != 'h';
    int px = atoi(f[2]);
    if (px >= 16 && px <= 24 && px % 2 == 0) v->px = px;
    char *end;
    v->anchor_set = 1;
    v->anchor_cover = 1;
    if (strcmp(f[3], "c") && !parse_pos(f[3], &end, &v->anchor)) v->anchor_cover = 0;
    v->nmarks = 0;
    for (char *p = f[4]; *p && *p != '-' && v->nmarks < MARKS;) {
        Mark m;
        if (parse_pos(p, &end, &m.pos) || *end != '.') break;
        m.color = (int)strtol(end + 1, &end, 10);
        if (m.color < 1 || m.color > MARKS) break;
        v->marks[v->nmarks++] = m;
        if (*end != ',') break;
        p = end + 1;
    }
}
static void state_load(BookView *v)
{
    size_t n;
    char *text = v->state ? statefile_read(v->state, &n, STATE_MAX) : NULL;
    if (!text) return;
    char *found = NULL;
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        const char *k = state_key(line);
        if (k && !strcmp(k, v->key)) found = line;
        line = end ? end + 1 : NULL;
    }
    if (found) state_apply(v, found);
    free(text);
}
static void state_save(BookView *v)
{
    if (!v->state || strchr(v->key, '\n')) return;
    BookPos pos;
    int at = place(v, &pos);
    if (!v->ready && !v->anchor_set) return;   /* closed before the pages were cut: nothing new */
    size_t n = 0, kept = 0;
    char *text = statefile_read(v->state, &n, STATE_MAX);
    char **lines = calloc(STATE_ENTRIES + 1, sizeof(char *));
    if (!lines) { free(text); return; }
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end) *end = 0;
        const char *k = state_key(line);
        if (k && strcmp(k, v->key)) {
            if (kept == STATE_ENTRIES - 1) { memmove(lines, lines + 1, (STATE_ENTRIES - 2) * sizeof(char *)); --kept; }
            lines[kept++] = line;
        }
        line = end ? end + 1 : NULL;
    }
    size_t total = strlen(v->key) + 64 + (size_t)v->nmarks * 64;
    for (size_t i = 0; i < kept; ++i) total += strlen(lines[i]) + 1;
    char *out = malloc(total + 1), *p = out;
    if (out) {
        for (size_t i = 0; i < kept; ++i) { size_t l = strlen(lines[i]); memcpy(p, lines[i], l); p += l; *p++ = '\n'; }
        p += sprintf(p, "B1\t%c\t%d\t", v->vertical ? 'v' : 'h', v->px);
        if (at) p += sprintf(p, "%zu.%zu", pos.block, pos.ch);
        else *p++ = 'c';
        *p++ = '\t';
        if (!v->nmarks) *p++ = '-';
        for (int i = 0; i < v->nmarks; ++i)
            p += sprintf(p, "%s%zu.%zu.%d", i ? "," : "", v->marks[i].pos.block, v->marks[i].pos.ch, v->marks[i].color);
        p += sprintf(p, "\t%s\n", v->key);
        if (!statefile_write(v->state, out, (size_t)(p - out))) v->dirty = 0;
    }
    free(out); free(lines); free(text);
}

/* ---- pagination (after one frame of Now Loading) -------------------------------- */
static void goto_date(BookView *v, App *a, int y, int m, int d);
static int paginate(BookView *v, App *a)
{
    BookPos anchor = {0, 0};
    int cover = 1;
    if (v->anchor_set) { anchor = v->anchor; cover = v->anchor_cover; }
    else if (v->ready && v->cur) cover = !place(v, &anchor);
    book_pages_free(&v->pages);
    v->ready = 0;
    BookGeometry g = geometry(v);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int rc = book_paginate(v->bk, &g, &v->pages);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ms = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
    fprintf(stderr, "bookview: %zu pages in %.1f ms (%s, %d px, %zu blocks)\n", v->pages.n, ms,
            v->vertical ? "vertical" : "horizontal", v->px, v->bk->n);
    if (rc || !v->pages.n) { app_error(a, T("メモリが足りません")); return -1; }
    v->ready = 1;
    v->loading_drawn = 0;
    build_toc(v);
    v->cur = cover ? 0 : page_of(v, anchor);
    if (v->pend_date) {
        v->pend_date = 0;
        goto_date(v, a, v->pend_y, v->pend_m, v->pend_d);
    }
    a->changed = 1;
    return 0;
}
static void relayout(BookView *v, App *a)
{
    if (!v->anchor_set) {
        BookPos pos;
        v->anchor_cover = !place(v, &pos);
        v->anchor = pos;
        v->anchor_set = 1;
    }
    v->ready = 0;
    v->loading_drawn = 0;
    v->dirty = 1;
    v->changed_at = a->now;
}

/* ---- the diary: a date ----------------------------------------------------------- */
static int day_of(const Book *bk, size_t block, int *y, int *m, int *d)
{
    const char *p = block < bk->n ? bk->b[block].path : NULL;
    const char *name = p ? strrchr(p, '/') : NULL;
    name = name ? name + 1 : p;
    if (!name || strlen(name) < 8) return -1;
    for (int i = 0; i < 8; ++i) if (name[i] < '0' || name[i] > '9') return -1;
    *y = (name[0] - '0') * 1000 + (name[1] - '0') * 100 + (name[2] - '0') * 10 + (name[3] - '0');
    *m = (name[4] - '0') * 10 + (name[5] - '0');
    *d = (name[6] - '0') * 10 + (name[7] - '0');
    return 0;
}
static int reopen_year(BookView *v, App *a, int year)
{
    Book *nb = NULL;
    char err[256] = "";
    if (book_open(v->bk->path, &v->opt, year, &nb, err, sizeof err)) { info(a, err); return -1; }
    if (v->dirty) state_save(v);
    book_close(v->bk);
    v->bk = nb;
    toc_free(v);
    book_pages_free(&v->pages);
    char key[PATH_MAX + 16];
    snprintf(key, sizeof key, "%s#%d", nb->path ? nb->path : "", nb->year);
    char *k = strdup(key);
    if (k) { free(v->key); v->key = k; }
    v->nmarks = 0;
    v->has_resume = 0;   /* another year's blocks */
    v->anchor_set = 1;
    v->anchor_cover = 1;
    state_load(v);
    v->ready = 0;
    v->loading_drawn = 0;
    return 0;
}
static void goto_date(BookView *v, App *a, int y, int m, int d)
{
    if (y != v->bk->year) {
        int years[256];
        size_t n = book_diary_years(v->bk->path, years, 256), i;
        for (i = 0; i < n && years[i] != y; ++i) {}
        char msg[128];
        if (i == n) { snprintf(msg, sizeof msg, T("%d年の日記はありません"), y); info(a, msg); return; }
        if (reopen_year(v, a, y)) return;
        v->pend_date = 1; v->pend_y = y; v->pend_m = m; v->pend_d = d;
        return;
    }
    int exact = 0;
    size_t b = book_diary_find(v->bk, y, m, d, &exact);
    if (b == NONE) { info(a, T("まだ日記がありません")); return; }
    set_cur(v, a, book_pages_block(&v->pages, b));
    int fy, fm, fd;
    if (!day_of(v->bk, b, &fy, &fm, &fd)) { v->picked_ymd = fy * 10000 + fm * 100 + fd; v->picked_cur = v->cur; }
    if (!exact && !day_of(v->bk, b, &fy, &fm, &fd)) {
        int later = fy * 10000 + fm * 100 + fd > y * 10000 + m * 100 + d;
        char msg[192];
        snprintf(msg, sizeof msg, later ? T("%d月%d日は書いていません。次の %d月%d日 を出しました")
                                        : T("%d月%d日は書いていません。前の %d月%d日 を出しました"), m, d, fm, fd);
        info(a, msg);
    }
}
/* The date shown: the day being read, else the first day, else 1 January. */
static void shown_date(const BookView *v, int *y, int *m, int *d)
{
    *y = v->bk->year; *m = 1; *d = 1;
    size_t e = current_entry(v, 0);
    if (e == NONE) for (size_t i = 0; i < v->ntoc; ++i) if (!v->toc[i].chapter) { e = i; break; }
    if (e != NONE) day_of(v->bk, v->toc[e].block, y, m, d);
}
static void ask_goto(BookView *v, App *a)
{
    char label[96];
    if (v->bk->source == BOOK_DIARY) snprintf(label, sizeof label, "%s", T("日付（YYYYMMDD・MMDD・DD）"));
    else snprintf(label, sizeof label, T("ページ（1〜%zu）"), v->pages.n > 1 ? v->pages.n - 1 : 1);
    widgets_input(&a->widgets, label, "", NULL);
    v->ask = ASK_GOTO;
}
static void answer_goto(BookView *v, App *a, const char *s)
{
    size_t len = strlen(s);
    for (size_t i = 0; i < len; ++i)
        if (s[i] < '0' || s[i] > '9') { info(a, v->bk->source == BOOK_DIARY ? T("日付は数字で入れてください（YYYYMMDD・MMDD・DD）") : T("ページは数字で入れてください")); return; }
    if (!len) return;
    if (v->bk->source != BOOK_DIARY) {
        unsigned long p = strtoul(s, NULL, 10);
        if (len > 9 || p < 1 || p >= v->pages.n) {
            char msg[96];
            snprintf(msg, sizeof msg, T("ページは 1〜%zu です"), v->pages.n > 1 ? v->pages.n - 1 : 1);
            info(a, msg);
            return;
        }
        set_cur(v, a, (size_t)p);
        return;
    }
    int y, m, d;
    shown_date(v, &y, &m, &d);
    long x = strtol(s, NULL, 10);
    if (len == 8) { y = (int)(x / 10000); m = (int)(x / 100 % 100); d = (int)(x % 100); }
    else if (len == 4 || len == 3) { m = (int)(x / 100); d = (int)(x % 100); }
    else if (len <= 2) d = (int)x;
    else { info(a, T("日付は数字で入れてください（YYYYMMDD・MMDD・DD）")); return; }
    if (m < 1 || m > 12 || d < 1 || d > 31) { info(a, T("日付は数字で入れてください（YYYYMMDD・MMDD・DD）")); return; }
    goto_date(v, a, y, m, d);
}

/* ---- bookmarks ------------------------------------------------------------------ */
static size_t mark_page(const BookView *v, int i) { return page_of(v, v->marks[i].pos); }
static int mark_on(const BookView *v, size_t spread)
{
    for (int i = 0; i < v->nmarks; ++i)
        if (mark_page(v, i) == spread) return i;
    return -1;
}
static void toggle_mark(BookView *v, App *a)
{
    if (!v->cur) { info(a, T("表紙には栞を挟めません")); return; }
    int i = mark_on(v, v->cur);
    if (i >= 0) {
        memmove(v->marks + i, v->marks + i + 1, (size_t)(v->nmarks - i - 1) * sizeof *v->marks);
        --v->nmarks;
    } else if (v->nmarks == MARKS) {
        info(a, T("栞は 5 本までです（Shift+b の一覧で外せます）"));
        return;
    } else {
        int color = 1;
        for (int c = 1; c <= MARKS; ++c) {
            int used = 0;
            for (int k = 0; k < v->nmarks; ++k) used |= v->marks[k].color == c;
            if (!used) { color = c; break; }
        }
        BookPos pos;
        place(v, &pos);
        v->marks[v->nmarks++] = (Mark){pos, color};
    }
    v->dirty = 1;
    v->changed_at = a->now;
}
static void next_mark(BookView *v, App *a, int forward)
{
    size_t best = NONE;
    for (int i = 0; i < v->nmarks; ++i) {
        size_t p = mark_page(v, i);
        if (forward ? p > v->cur && (best == NONE || p < best) : p < v->cur && (best == NONE || p > best)) best = p;
    }
    if (best == NONE) { info(a, forward ? T("後ろに栞はありません") : T("前に栞はありません")); return; }
    set_cur(v, a, best);
}
/* The bookmarks in the order of their pages (the list). */
static int marks_sorted(const BookView *v, int *order)
{
    for (int i = 0; i < v->nmarks; ++i) order[i] = i;
    for (int i = 1; i < v->nmarks; ++i)
        for (int j = i; j > 0 && mark_page(v, order[j]) < mark_page(v, order[j - 1]); --j) {
            int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
        }
    return v->nmarks;
}
static const char *entry_title(const BookView *v, size_t page)
{
    const char *t = NULL;
    for (size_t i = 0; i < v->ntoc; ++i)
        if (v->toc[i].page <= page) t = v->toc[i].text;
    return t;
}

static int plain(const Key *k) { return k->key == KCHAR && !(k->mods & (MOD_CTRL | MOD_ALT)); }
static int ctrl(const Key *k, uint32_t ch)
{
    uint32_t c = k->ch >= 'A' && k->ch <= 'Z' ? k->ch + 32 : k->ch;
    return k->key == KCHAR && c == ch && (k->mods & (MOD_CTRL | MOD_ALT)) == MOD_CTRL;
}

/* ---- the cover ----------------------------------------------------------------- */
static void load_art(const char *name, BookImage *im);
/* The book's own picture (cover-image), else the leather in its colour. */
static void load_cover(BookView *v)
{
    char err[512] = "";
    book_image_free(&v->custom);
    book_image_free(&v->cover);
    v->has_custom = 0;
    if (v->bk->cover_path) {
        /* The book's own cover: shown as it is (it carries the title). */
        if (!book_image_load(v->bk->cover_path, COVER_W, COVER_H, &v->custom, err, sizeof err)) v->has_custom = 1;
        else fprintf(stderr, "bookview: %s\n", err);
    }
    if (!v->has_custom) {
        load_art("cover_blank", &v->cover);
        if (v->bk->has_color && v->cover.rgba) book_image_tint(&v->cover, v->bk->color);
    }
}

/* ---- x: the exports (book_export.h) -------------------------------------------------- */
static const char *base_of(const char *path)
{
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}
static void ask_export(BookView *v, App *a)
{
    static const char *opts[2];
    int n = 0;
    opts[n++] = T("出版社向けの Word（縦書き）(W)");
    /* A Markdown book is a Markdown file already. */
    if (v->bk->source != BOOK_MARKDOWN) opts[n++] = T("Markdown の 1 本 (M)");
    widgets_choice(&a->widgets, T("書き出し"), opts, n);
    v->ask = ASK_EXPORT;
}
static void export_run(BookView *v, App *a)
{
    char err[512] = "", message[1024];
    const char *dest = v->export_dest;
    if (!dest) return;
    if (v->export_kind == 1) {
        if (book_export_markdown_write(v->bk, dest, err, sizeof err)) {
            snprintf(message, sizeof message, T("書き出せません: %s"), err);
            app_error(a, message);
        } else {
            snprintf(message, sizeof message, T("%s に書き出しました"), base_of(dest));
            app_notice(a, message);
        }
        return;
    }
    int missing = 0;
    char *template_path = statefile_word_template(&missing);
    int rules[NOVEL_FORMAT_COUNT];
    for (int i = 0; i < NOVEL_FORMAT_COUNT; ++i) rules[i] = a->settings.novel_format[i] != 0;
    NFLog log = {0};
    book_export_set_episode_mark(a->settings.book_episode_mark);
    if (book_export_word(v->bk, v->export_format ? rules : NULL, &log, missing ? NULL : template_path, dest,
                         a->settings.novel_word_ruby, err, sizeof err)) {
        snprintf(message, sizeof message, T("書き出せません: %s"), err);
        app_error(a, message);
    } else {
        if (v->export_format) {
            /* The changes are logged where the editor logs its own. */
            char *log_path = statefile_home("FDTP_FORMAT_LOG", "format.log");
            if (log_path) novel_format_log_append(log_path, T("出版社の書式に整形"), v->bk->path, &log);
            free(log_path);
        }
        char how[96];
        if (v->export_format) snprintf(how, sizeof how, T("整形 %zu 件"), log.count);
        else snprintf(how, sizeof how, "%s", T("整形なし"));
        const char *ruby = a->settings.novel_word_ruby ? T("Word のルビ") : T("記法のまま");
        snprintf(message, sizeof message, missing ? T("%s に既定の雛形で書き出しました（%s、ルビ: %s）")
                                                  : T("%s に書き出しました（%s、ルビ: %s）"), base_of(dest), how, ruby);
        app_notice(a, message);
    }
    nf_log_free(&log);
    free(template_path);
}
/* Beside the source (book_export_dest); an existing file is asked about first. */
static void export_dest(BookView *v, App *a)
{
    free(v->export_dest);
    v->export_dest = book_export_dest(v->bk, v->export_kind ? ".md" : ".docx");
    if (!v->export_dest) { app_error(a, T("メモリが足りません")); return; }
    struct stat st;
    if (!stat(v->export_dest, &st)) {
        char message[512];
        snprintf(message, sizeof message, T("%s は既にあります。上書きしますか？"), base_of(v->export_dest));
        widgets_confirm(&a->widgets, message);
        v->ask = ASK_OVERWRITE;
        return;
    }
    export_run(v, a);
}
static void export_chosen(BookView *v, App *a, int which)
{
    v->export_kind = which;
    v->export_format = 0;
    if (which == 1) { export_dest(v, a); return; }
    /* As the editor's F2: the format only after y/n (Esc: nothing). */
    widgets_confirm(&a->widgets, T("出版社の書式に整形してから書き出しますか（y: 整形する　n: 整形しない　Esc: やめる）"));
    v->ask = ASK_FORMAT;
}

/* ---- e: the novel editor (noveledit.h) ------------------------------------------------ */
static void src_place_free(SrcPlace *p)
{
    free(p->file);
    free(p->text);
    memset(p, 0, sizeof *p);
}
/* pos as a line of the source; a diary's also the day's file. -1: no such
 * line (a diary's title page or month). */
static int src_place(const Book *bk, BookPos pos, SrcPlace *out)
{
    memset(out, 0, sizeof *out);
    if (pos.block >= bk->n) return -1;
    const Block *b = &bk->b[pos.block];
    out->line = b->src_line ? b->src_line : 1;
    out->ch = pos.ch;
    if (b->text && b->len && (out->text = malloc(b->len * sizeof *out->text))) {
        memcpy(out->text, b->text, b->len * sizeof *out->text);
        out->len = b->len;
    }
    if (bk->source != BOOK_DIARY) return 0;
    if (!b->path || (b->kind != BK_PARA && b->kind != BK_EPISODE)) return -1;
    if (b->kind == BK_EPISODE) { out->line = 1; out->ch = 0; }
    return (out->file = strdup(b->path)) ? 0 : -1;
}
static int same_text(const Block *b, const SrcPlace *p)
{
    return b->kind != BK_META && b->text && b->len == p->len && !memcmp(b->text, p->text, p->len * sizeof *p->text);
}
/* The place of p in a book read again: the block of that line (the first
 * that is not a memo), else the next line's, else the last before it; a
 * diary looks in the day of p's file only (all days loaded first, so that
 * the indices found stay); when that block's text is not p's any more, the
 * nearest block with p's text. The character is kept within the block. */
static BookPos find_place(Book *bk, const SrcPlace *p)
{
    size_t from = 0, to = bk->n;
    if (p->file) {
        size_t e = NONE;
        for (size_t i = 0; i < bk->n && e == NONE; ++i)
            if (bk->b[i].kind == BK_EPISODE && bk->b[i].path && !strcmp(bk->b[i].path, p->file)) e = i;
        if (e == NONE) return (BookPos){0, 0};
        from = e; to = e + 1;
        while (to < bk->n && bk->b[to].kind == BK_PARA) ++to;
    }
    size_t exact = NONE, after = NONE, before = NONE;
    for (size_t i = from; i < to && exact == NONE && after == NONE; ++i) {
        const Block *b = &bk->b[i];
        if (b->kind == BK_META || (p->file && b->kind == BK_EPISODE)) continue;
        /* the notes are gathered at the end: only their own line finds them */
        if (b->kind == BK_FOOTNOTE && b->src_line != p->line) continue;
        if (b->src_line == p->line) exact = i;
        else if (b->src_line > p->line) after = i;
        else before = i;
    }
    size_t k = exact != NONE ? exact : after != NONE ? after : before != NONE ? before : from;
    if (k >= bk->n) return (BookPos){0, 0};
    /* Lines added or taken out above move the text: the nearest block with
     * the same text (not an empty one), within 500 blocks. */
    if (p->len && !same_text(&bk->b[k], p))
        for (size_t d = 1; d <= 500; ++d) {
            if (k + d < to && same_text(&bk->b[k + d], p)) { k += d; break; }
            if (k >= from + d && same_text(&bk->b[k - d], p)) { k -= d; break; }
        }
    size_t len = bk->b[k].text ? bk->b[k].len : 0;
    return (BookPos){k, p->ch < len ? p->ch : len};
}
static size_t entry_of_day(const BookView *v, int ymd);
static int resume_shown(const BookView *v);
/* with: 0 the built-in editor, 1 the stock one of the Pomera, 2 the external one. */
static void open_editor(BookView *v, App *a, int with)
{
    Book *bk = v->bk;
    if (bk->source == BOOK_KAKUYOMU) {
        info(a, T("zip は直せません。x で Markdown に書き出してから、その Markdown を開いて直してください"));
        return;
    }
    BookPos pos;
    int at = place(v, &pos);
    /* After reading aloud: the sentence where it stopped, on this spread. */
    if (resume_shown(v)) { pos = v->resume; at = 1; }
    SrcPlace here;
    memset(&here, 0, sizeof here);
    here.line = 1;
    size_t picked = v->picked_ymd && v->picked_cur == v->cur && v->cur ? entry_of_day(v, v->picked_ymd) : NONE;
    if (bk->source == BOOK_DIARY && picked != NONE) {
        /* The day asked for by its date (g, the calendar). */
        if (!(here.file = strdup(bk->b[v->toc[picked].block].path ? bk->b[v->toc[picked].block].path : ""))) {
            app_error(a, T("メモリが足りません"));
            return;
        }
    } else if (bk->source == BOOK_DIARY) {
        if (!at || src_place(bk, pos, &here)) {
            /* The cover, the title page, a month's opening: the first day that
             * begins on the spread, else the day being read, else the first day. */
            src_place_free(&here);
            size_t e = NONE, last = last_shown(v);
            for (size_t i = 0; at && e == NONE && i < v->ntoc; ++i)
                if (v->toc[i].ymd && v->toc[i].page >= v->cur && v->toc[i].page <= last) e = i;
            if (e == NONE) e = current_entry(v, 0);
            for (size_t i = 0; e == NONE && i < v->ntoc; ++i) if (v->toc[i].ymd) e = i;
            if (e == NONE || !bk->b[v->toc[e].block].path) { info(a, T("まだ日記がありません")); return; }
            here.line = 1;
            if (!(here.file = strdup(bk->b[v->toc[e].block].path))) { app_error(a, T("メモリが足りません")); return; }
        }
    } else if (at) src_place(bk, pos, &here);
    const char *file = here.file ? here.file : bk->path;
    if (v->dirty) state_save(v);
    if (with) {
        int asked = with == 1 ? stock_editor_open(a, file) : external_editor_open(a, file, NULL);
        if (asked < 0) { src_place_free(&here); return; }
        if (!asked) with = 0;   /* not installed: the built-in editor */
    }
    Screen *ed = with ? NULL : noveledit_create_at(a, file, here.line);
    if (!ed && !with) { src_place_free(&here); return; }
    if (ed && bk->source == BOOK_DIARY) noveledit_diary_form(ed);
    if (ed && app_push(a, ed) < 0) {
        if (ed->destroy) ed->destroy(ed);
        src_place_free(&here);
        return;
    }
    src_place_free(&v->edit_at);
    v->edit_at = here;
    v->edit_cover = !at;
    for (int i = 0; i < MARKS; ++i) src_place_free(&v->edit_marks[i]);
    for (int i = 0; i < v->nmarks; ++i)
        if (src_place(bk, v->marks[i].pos, &v->edit_marks[i])) src_place_free(&v->edit_marks[i]);   /* line 0: kept as it is */
    v->editing = 1;
}
/* The editor has closed: the file is read again and cut into pages again,
 * the place and the bookmarks found by their lines (the blocks may have
 * moved). */
static void back_from_editor(BookView *v, App *a)
{
    v->editing = 0;
    v->has_resume = 0;   /* the blocks may have moved: r starts from the spread again */
    Book *nb = NULL;
    char err[512] = "";
    if (book_open(v->bk->path, &v->opt, v->bk->source == BOOK_DIARY ? v->bk->year : 0, &nb, err, sizeof err)) {
        info(a, err);
        return;
    }
    if (nb->source == BOOK_DIARY)
        for (size_t i = 0; i < nb->n; ++i) book_block_load(nb, i);
    v->anchor_set = 1;
    v->anchor_cover = v->edit_cover;
    v->anchor = v->edit_cover ? (BookPos){0, 0} : find_place(nb, &v->edit_at);
    for (int i = 0; i < v->nmarks; ++i) {
        if (v->edit_marks[i].line) v->marks[i].pos = find_place(nb, &v->edit_marks[i]);
        else if (v->marks[i].pos.block >= nb->n) v->marks[i].pos = (BookPos){nb->n ? nb->n - 1 : 0, 0};
    }
    book_close(v->bk);
    v->bk = nb;
    toc_free(v);
    book_pages_free(&v->pages);
    v->ready = 0;
    v->loading_drawn = 0;
    v->dirty = 1;
    v->changed_at = a->now;
    load_cover(v);
    read_status(v);
    a->changed = 1;
}

/* ---- the diary: the bookshelf and the calendar ------------------------------------ */
static int month_days(int y, int m)
{
    static const int k[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return k[(m - 1) % 12];
}
/* 0 Sunday .. 6 Saturday. */
static int week_day(int y, int m, int d)
{
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}
/* Days since 1970-01-01 (civil, proleptic Gregorian). */
static long day_number(int y, int m, int d)
{
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400, doy = (153L * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static size_t entry_of_day(const BookView *v, int ymd)
{
    for (size_t i = 0; i < v->ntoc; ++i)
        if (v->toc[i].ymd == ymd) return i;
    return NONE;
}
static int first_day(const BookView *v)
{
    for (size_t i = 0; i < v->ntoc; ++i) if (v->toc[i].ymd) return v->toc[i].ymd;
    return 0;
}
/* The calendar's day by delta days, within the book's year. */
static void cal_move(BookView *v, int delta)
{
    int y = v->bk->year;
    long lo = day_number(y, 1, 1), hi = day_number(y, 12, 31), n = day_number(y, v->cal_m, v->cal_d) + delta;
    if (n < lo) n = lo;
    if (n > hi) n = hi;
    int m = 1;
    long first = lo;
    while (m < 12 && n >= first + month_days(y, m)) { first += month_days(y, m); ++m; }
    v->cal_m = m;
    v->cal_d = (int)(n - first) + 1;
}
static void cal_month(BookView *v, int delta)
{
    int m = v->cal_m + delta;
    if (m < 1 || m > 12) return;
    v->cal_m = m;
    if (v->cal_d > month_days(v->bk->year, m)) v->cal_d = month_days(v->bk->year, m);
}
/* The written day nearest today (F5, as the stock calendar's 今日); NONE without days. */
static size_t nearest_today(const BookView *v, App *a)
{
    time_t now = a->now > 0 ? (time_t)a->now : time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    long t = day_number(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday), best_d = 0;
    size_t best = NONE;
    for (size_t i = 0; i < v->ntoc; ++i) {
        int ymd = v->toc[i].ymd;
        if (!ymd) continue;
        long dd = labs(day_number(ymd / 10000, ymd / 100 % 100, ymd % 100) - t);
        if (best == NONE || dd < best_d) { best = i; best_d = dd; }
    }
    return best;
}
static void cal_set(BookView *v, int ymd)
{
    if (ymd) { v->cal_m = ymd / 100 % 100; v->cal_d = ymd % 100; }
    else { v->cal_m = 1; v->cal_d = 1; }
}
static int key_calendar(BookView *v, App *a, const Key *k)
{
    if (k->key == KESC || k->key == KTAB || k->key == KMENU || (plain(k) && k->ch == 'q')) { v->mode = MODE_READ; return 0; }
    if (k->key == KLEFT) cal_move(v, -1);
    else if (k->key == KRIGHT) cal_move(v, 1);
    else if (k->key == KUP) cal_move(v, -7);
    else if (k->key == KDOWN) cal_move(v, 7);
    else if (k->key == KF1 || k->key == KPGUP) cal_month(v, -1);
    else if (k->key == KF2 || k->key == KPGDN) cal_month(v, 1);
    else if (k->key == KF5) {
        size_t e = nearest_today(v, a);
        if (e != NONE) cal_set(v, v->toc[e].ymd);
    } else if (k->key == KRET) {
        /* A day without a diary: nothing (it has no mark). */
        size_t e = entry_of_day(v, v->bk->year * 10000 + v->cal_m * 100 + v->cal_d);
        if (e != NONE) {
            set_cur(v, a, v->toc[e].page);
            v->mode = MODE_READ;
            v->picked_ymd = v->toc[e].ymd;
            v->picked_cur = v->cur;
        }
    }
    return 0;
}
static void to_shelf(BookView *v, App *a)
{
    if (v->dirty) state_save(v);
    v->mode = MODE_SHELF;
    for (int i = 0; i < v->nyears; ++i)
        if (v->years[i] == v->bk->year) v->shelf_sel = i;
    a->changed = 1;
}
static int key_shelf(BookView *v, App *a, const Key *k)
{
    if (k->key == KESC || (plain(k) && k->ch == 'q')) return 1;
    /* Oldest on the left, newest on the right (years[] is newest first). */
    if (k->key == KLEFT && v->shelf_sel + 1 < v->nyears) ++v->shelf_sel;
    else if (k->key == KRIGHT && v->shelf_sel > 0) --v->shelf_sel;
    else if (k->key == KHOME) v->shelf_sel = v->nyears - 1;
    else if (k->key == KEND) v->shelf_sel = 0;
    else if (k->key == KRET || (plain(k) && k->ch == ' ')) {
        int year = v->years[v->shelf_sel];
        if (year != v->bk->year && reopen_year(v, a, year)) return 0;
        v->mode = MODE_READ;
    }
    return 0;
}

/* ---- drawing --------------------------------------------------------------------- */
static void draw_loading(const BookView *v, Canvas *c)
{
    int ox, oy;
    origin(&ox, &oy);
    canvas_clear(c, GROUND);
    static const char loading[] = "Now Loading\xe2\x80\xa6";
    int w = book_font_text_width(v->font, 28, loading);
    book_font_text(v->font, c, 28, ox + (SCREEN_W - w) / 2 + 2, oy + 262, loading, GOLD_SHADOW, -1);
    book_font_text(v->font, c, 28, ox + (SCREEN_W - w) / 2, oy + 260, loading, GOLD, -1);
    char *title = title_utf8(v->bk);
    if (title) {
        int tw = book_font_text_width(v->font, 18, title);
        if (tw > SCREEN_W - 80) tw = SCREEN_W - 80;
        book_font_text(v->font, c, 18, ox + (SCREEN_W - tw) / 2, oy + 310, title, UI_INK, SCREEN_W - 80);
        free(title);
    }
}
static void gold_text(const BookView *v, Canvas *c, int px, int cx, int y, const char *s, int max_w)
{
    int w = book_font_text_width(v->font, px, s);
    if (w > max_w) w = max_w;
    book_font_text(v->font, c, px, cx - w / 2 + 2, y + 2, s, GOLD_SHADOW, max_w);
    book_font_text(v->font, c, px, cx - w / 2, y, s, GOLD, max_w);
}
/* book_title_split falls back to the middle when it finds no good place,
 * which may cut a katakana word or put ー at the head of a line (the title
 * page has the same fallback): the cover tries a smaller size instead. */
static int bad_cut(const uint32_t *cp, size_t cut)
{
    static const uint32_t head_ng[] = {0x30fc, 0x3001, 0x3002, 0xff0c, 0xff0e, 0x300d, 0x300f, 0xff09, 0x3011, 0xff01,
                                       0xff1f, 0x2026, 0x2025, 0x3063, 0x30c3, 0x3083, 0x3085, 0x3087, 0x30e3, 0x30e5,
                                       0x30e7, 0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x30a1, 0x30a3, 0x30a5, 0x30a7, 0x30a9};
    uint32_t a = cp[cut - 1], b = cp[cut];
    for (size_t i = 0; i < sizeof head_ng / sizeof *head_ng; ++i) if (b == head_ng[i]) return 1;
    int ka = a >= 0x30a0 && a <= 0x30ff, kb = b >= 0x30a0 && b <= 0x30ff;
    int la = a < 0x80 && (a == '_' || (a >= '0' && a <= '9') || ((a | 32) >= 'a' && (a | 32) <= 'z'));
    int lb = b < 0x80 && (b == '_' || (b >= '0' && b <= '9') || ((b | 32) >= 'a' && (b | 32) <= 'z'));
    return (ka && kb) || (la && lb);
}
/* The title on the leather above the emblem, in one line or two (the title
 * page's rule, book_title_split), the author's name under it. */
static void cover_title(const BookView *v, Canvas *c, int x0, int y0)
{
    /* The face's centre: 204 dots from the spine side (mirrored for a vertical book). */
    const int cx = v->vertical ? x0 + COVER_W - 204 : x0 + 204, maxw = 256, mid = y0 + 132;
    char *title = title_utf8(v->bk);
    size_t n = 0;
    uint32_t *cp = title ? book_utf8_decode(title, strlen(title), &n) : NULL;
    int done = 0;
    for (int s = 34; title && cp && s >= 18 && !done; s -= 2) {
        if (book_font_text_width(v->font, s, title) <= maxw) {
            gold_text(v, c, s, cx, mid - s * 6 / 10, title, maxw);
            done = 1;
            break;
        }
        size_t cut = book_title_split(cp, n, s, 0, maxw);
        if (!cut || bad_cut(cp, cut)) continue;
        char *one = utf8_of(cp, cut), *two = utf8_of(cp + cut, n - cut);
        if (one && two && book_font_text_width(v->font, s, one) <= maxw && book_font_text_width(v->font, s, two) <= maxw) {
            int pitch = s * 3 / 2;
            gold_text(v, c, s, cx, mid - pitch / 2 - s * 6 / 10, one, maxw);
            gold_text(v, c, s, cx, mid + pitch / 2 - s * 6 / 10, two, maxw);
            done = 1;
        }
        free(one); free(two);
    }
    if (title && !done) gold_text(v, c, 18, cx, mid - 11, title, maxw);
    free(cp);
    free(title);
    const char *author = v->bk->author;
    char *from_block = NULL;
    if (!author || !author[0])
        for (size_t i = 0; i < v->bk->n; ++i)
            if (v->bk->b[i].kind == BK_AUTHOR) { author = from_block = plain_utf8(v->bk->b[i].text, v->bk->b[i].len); break; }
    if (author && author[0]) gold_text(v, c, 18, cx, y0 + 458, author, maxw);
    free(from_block);
}
static void draw_cover(const BookView *v, Canvas *c, int ox, int oy)
{
    /* Closed, the spine lies on the fold: a vertical book (bound on the
     * right) sits on the left page's place, its cover opening to the right;
     * a horizontal book (bound on the left) on the right page's place
     * (2026-12-17, the user: the place was the wrong way round too). */
    int x = v->vertical ? ox + FOLD_X - COVER_W : ox + FOLD_X;
    if (v->has_custom) {
        book_blit(c, &v->custom, x + (COVER_W - v->custom.w) / 2, oy + (COVER_H - v->custom.h) / 2);
        return;
    }
    /* The leather cover is drawn with its spine on the left: a book bound
     * on the left (horizontal writing). A vertical book is bound on the
     * right (its spine on the right, opened from the left edge), so the
     * picture is mirrored for it (2026-12-17, the user, with real books). */
    if (v->cover.rgba && v->vertical) {
        const BookImage *im = &v->cover;
        for (int yy = 0; yy < im->h; ++yy) {
            int cy = oy + yy;
            if (cy < 0 || cy >= c->h) continue;
            for (int xx = 0; xx < im->w; ++xx) {
                int cx = x + xx;
                if (cx < 0 || cx >= c->w) continue;
                const unsigned char *sp = im->rgba + ((size_t)yy * im->w + (size_t)(im->w - 1 - xx)) * 4;
                unsigned char *dp = CANVAS_PX(c, cx, cy);
                unsigned a = sp[3];
                for (int ch = 0; ch < 3; ++ch) dp[ch] = (unsigned char)((sp[ch] * a + dp[ch] * (255 - a) + 127) / 255);
            }
        }
    } else if (v->cover.rgba) book_blit(c, &v->cover, x, oy);
    else fill(c, x, oy, COVER_W, COVER_H, 0x8A1E2A, 255);
    cover_title(v, c, x, oy);
}
static int paper_kind(BookPageKind k)
{
    switch (k) {
    case PG_TITLE: case PG_CHAPTER: return 2;
    case PG_FRONT: case PG_SPREAD: case PG_COVER: return 0;
    default: return 1;
    }
}
static void draw_paper(const BookView *v, Canvas *c, int kind, int right, int x, int y)
{
    if (!kind) return;
    const BookImage *im = kind == 2 ? (right ? &v->deco_r : &v->deco_l) : (right ? &v->plain_r : &v->plain_l);
    if (v->contrast) fill(c, x, y, PAGE_W, PAGE_H, 0xFFFFFF, 255);
    else if (im->rgba) book_blit(c, im, x, y);
    else fill(c, x, y, PAGE_W, PAGE_H, PAPER, 255);
}
static void draw_spread(const BookView *v, Canvas *c, int ox, int oy)
{
    const BookGeometry *g = &v->pages.g;
    uint32_t ink = v->contrast ? 0x000000 : INK;
    size_t shown[2] = {v->cur, v->cur + 1};
    int drawn[2] = {0, 0};   /* [left, right] */
    for (int k = 0; k < 2; ++k) {
        size_t p = shown[k];
        if (p >= v->pages.n) continue;
        int right = book_page_is_right(g, p), x = ox + (right ? FOLD_X : LEFT_X);
        draw_paper(v, c, paper_kind(v->pages.p[p].kind), right, x, oy);
        /* The sentence read aloud: the selection's colour, thin over the paper. */
        if (v->reading) book_draw_highlight(v->read_a, v->read_b, SELECT, 96);
        book_draw_page(c, v->bk, v->font, &v->pages, p, x, oy, right, ink);
        book_draw_highlight((BookPos){0, 0}, (BookPos){0, 0}, 0, 0);
        drawn[right] = 1;
    }
    /* The last page alone: the other side of the leaf is empty paper. */
    for (int right = 0; right < 2; ++right)
        if (!drawn[right]) draw_paper(v, c, 1, right, ox + (right ? FOLD_X : LEFT_X), oy);
    book_gutter(c, ox + FOLD_X, oy, PAGE_H);
    /* The thickness of the book: the edges of the leaves outside the spread,
     * the part read on the side the pages turn to (vertical: right), the
     * rest on the other (2026-12-17, the user). The whole book is 1 dot for
     * every 25 pages, from 4 (a short diary) to 36 (18 a side, a novel). */
    if (v->pages.n > 2) {
        int most = (int)(v->pages.n / 50);
        if (most < 2) most = 2;
        if (most > 18) most = 18;
        double f = (double)v->cur / (double)(v->pages.n - 1);
        int read = (int)(most * f + 0.5), rest = most - read;
        if (v->cur > 0 && read < 2) read = 2;
        if (v->cur + 2 < v->pages.n && rest < 2) rest = 2;
        int left = v->vertical ? rest : read, right = v->vertical ? read : rest;
        for (int side = 0; side < 2; ++side) {
            int t = side ? right : left;
            for (int i = 0; i < t; ++i) {
                int x = side ? ox + FOLD_X + PAGE_W + i : ox + LEFT_X - 1 - i;
                int inset = (i + 1) / 2;   /* the leaves below show a little less */
                uint32_t col = i & 1 ? 0xB59E7A : 0xEFE2C8;
                if (i == t - 1) col = 0x6E5A44;
                fill(c, x, oy + inset, 1, PAGE_H - 2 * inset, col, 255);
            }
        }
    }
    /* The ribbon of a bookmark, hanging from the top in the margin by the fold. */
    for (int k = 0; k < 2; ++k) {
        size_t p = shown[k];
        if (p >= v->pages.n || !v->spin.rgba) continue;
        int on = 0;
        for (int i = 0; i < v->nmarks; ++i) on |= book_pages_find(&v->pages, v->marks[i].pos) == p;
        if (!on) continue;
        int right = book_page_is_right(g, p);
        book_blit(c, &v->spin, ox + (right ? FOLD_X + 8 : FOLD_X - 8 - v->spin.w), oy);
    }
}
static int row_h(const TocEntry *e) { return e->chapter ? BAND_PITCH : EP_PITCH; }
/* A row fits when its text does (the line under it may run into the gap). */
#define ROW_INK (TEXT_DY + UI_PX + 2)
/* The first entry shown so that focus is in the list: a few rows above it
 * when reading, the least scrolling in the table's own mode. */
static void toc_scroll(BookView *v, size_t focus)
{
    const int room = TOC_BOTTOM - TOC_TOP;
    if (focus == NONE || focus >= v->ntoc) { if (v->toc_top >= v->ntoc) v->toc_top = 0; return; }
    if (v->mode != MODE_TOC) v->toc_top = focus >= 2 ? focus - 2 : 0;
    if (v->toc_top > focus) v->toc_top = focus;
    for (;;) {
        int h = 0;
        for (size_t i = v->toc_top; i < focus; ++i) h += row_h(&v->toc[i]);
        if (h + ROW_INK <= room || v->toc_top == focus) break;
        ++v->toc_top;
    }
    /* No empty rows at the end while there is more above. */
    while (v->toc_top > 0) {
        int h = 0;
        for (size_t i = v->toc_top - 1; i + 1 < v->ntoc; ++i) h += row_h(&v->toc[i]);
        if (h + ROW_INK > room) break;
        --v->toc_top;
    }
}
static int has_mark_in(const BookView *v, size_t entry, int *color)
{
    size_t from = v->toc[entry].page, to = NONE;
    for (size_t i = entry + 1; i < v->ntoc; ++i)
        if (v->toc[i].page > from) { to = v->toc[i].page; break; }
    for (int i = 0; i < v->nmarks; ++i) {
        size_t p = book_pages_find(&v->pages, v->marks[i].pos);
        if (p >= from && (to == NONE || p < to)) { *color = v->marks[i].color; return 1; }
    }
    return 0;
}
static void draw_calendar(BookView *v, Canvas *c, int px, int oy);
static void draw_column(BookView *v, Canvas *c, int ox, int oy)
{
    const int px = ox + PANEL_X;
    fill(c, ox + COLUMN_X, oy, SCREEN_W - COLUMN_X, SCREEN_H, PANEL, 255);
    char head[160];
    if (v->bk->source == BOOK_DIARY && v->nepisodes) snprintf(head, sizeof head, T("目次　全 %zu 日"), v->nepisodes);
    else if (v->status[0] && v->nepisodes) snprintf(head, sizeof head, T("目次　%s 全%zu話"), v->status, v->nepisodes);
    else if (v->nepisodes) snprintf(head, sizeof head, T("目次　全%zu話"), v->nepisodes);
    else snprintf(head, sizeof head, "%s", T("目次"));
    text(v, c, px + 6, oy + HEAD_Y, head, UI_INK, PANEL_W - 8);
    const int room = TOC_BOTTOM - TOC_TOP;
    int calendar = v->bk->source == BOOK_DIARY && v->nepisodes;
    if (calendar) draw_calendar(v, c, px, oy);
    size_t now = current_entry(v, 0);
    if (!calendar) {
        /* the list of chapters and episodes, scrolled */
        toc_scroll(v, v->mode == MODE_TOC ? v->toc_sel : now);
        int y = oy + TOC_TOP, total = 0, before = 0;
        for (size_t i = 0; i < v->ntoc; ++i) { total += row_h(&v->toc[i]); if (i < v->toc_top) before += row_h(&v->toc[i]); }
        if (!v->ntoc) text(v, c, px + 12, y + TEXT_DY, T("（見出しがありません）"), UI_INK, PANEL_W - 16);
        for (size_t i = v->toc_top; i < v->ntoc; ++i) {
            const TocEntry *e = &v->toc[i];
            int h = row_h(e);
            if (y + ROW_INK > oy + TOC_BOTTOM) break;
            int selected = v->mode == MODE_TOC && i == v->toc_sel, color = 0;
            int marked = has_mark_in(v, i, &color);
            int room_w = marked ? 34 : 8;   /* the room of a bookmark's tab only where there is one */
            const char *t = e->text ? e->text : "";
            if (e->chapter) {
                fill(c, px, y, PANEL_W - 6, BAND_H, selected ? SELECT : BAND, 255);
                text(v, c, px + 20, y + TEXT_DY - 1, t, UI_INK, PANEL_W - 20 - room_w);
            } else {
                if (selected) fill(c, px, y, PANEL_W - 6, EP_PITCH - 1, SELECT, 255);
                if (i == now) dot(c, px + 4, y + EP_PITCH / 2, 3, DOT);
                text(v, c, px + 12, y + TEXT_DY, t, UI_INK, PANEL_W - 12 - room_w);
                fill(c, px + 8, y + EP_PITCH - 1, PANEL_W - 14, 1, 0xFFFFFF, 20);
            }
            if (marked && v->tab[color - 1].rgba)
                book_blit_scaled(c, &v->tab[color - 1], (FDRect){px + PANEL_W - 32, y + (e->chapter ? 8 : 9), 22, 11});
            y += h;
        }
        if (total > room) {
            int bx = px + PANEL_W - 4;
            fill(c, bx, oy + TOC_TOP, 3, room, 0xFFFFFF, 31);
            int th = room * room / total, ty = room * before / total;
            if (th < 12) th = 12;
            if (ty + th > room) ty = room - th;
            fill(c, bx, oy + TOC_TOP + ty, 3, th, 0xFFFFFF, 115);
        }
    }
    if (v->mode == MODE_TOC) {
        frame(c, px - 2, oy + TOC_TOP - 3, PANEL_W + 4, room + 6, UI_INK);
        const char *hint = calendar ? T("←→↑↓ 日　F1 F2 月　Enter 開く") : T("↑↓ 選ぶ Enter 開く Esc 戻る");
        int hs = UI_PX;
        while (hs > 11 && book_font_text_width(v->font, hs, hint) > PANEL_W - 8) --hs;
        book_font_text(v->font, c, hs, px + 4, oy + TOC_BOTTOM + 6 + (UI_PX - hs) / 2, hint, GOLD, PANEL_W - 6);
    }
    /* The eight keys, in a square of their own. */
    fill(c, px, oy + KEYS_TOP, PANEL_W, KEYS_SIZE, KEYS_BG, 255);
    static const char *const keys[8][2] = {
        {NULL, N_("めくる・戻る")}, {"\xe2\x86\x91 \xe2\x86\x93", N_("前・次の話")}, {"e", N_("編集する")},
        {"\xef\xbc\x8b \xe2\x88\x92", NULL}, {"C-t", N_("縦横の切替")}, {"b", N_("栞")}, {"h", N_("ヘルプ")}, {"Esc", N_("閉じる")}};
    for (int i = 0; i < 8; ++i) {
        int ky = oy + KEYS_TOP + 8 + i * KEYS_PITCH;
        char size[64];
        const char *desc = keys[i][1] ? T(keys[i][1]) : size;
        if (!keys[i][1]) snprintf(size, sizeof size, "%s", T("字の大きさ"));
        /* The first row names the way the page turns: the arrow that turns
         * it first, then the one that turns back (vertical → ←, horizontal ← →). */
        const char *key = keys[i][0] ? keys[i][0] : v->vertical ? "\xe2\x86\x92 \xe2\x86\x90" : "\xe2\x86\x90 \xe2\x86\x92";
        text(v, c, px + 14, ky, key, UI_INK, 46);
        /* The size's row is the longest: a dot smaller when it would not fit. */
        int room = PANEL_W - 62 - 4, s = text_w(v, desc) > room ? UI_PX - 1 : UI_PX;
        book_font_text(v->font, c, s, px + 62, ky + (UI_PX - s), desc, UI_INK, room);
    }
    char pageno[64];
    size_t last = v->pages.n > 1 ? v->pages.n - 1 : 0;
    if (v->cur) snprintf(pageno, sizeof pageno, "p. %zu / %zu", v->cur, last);
    else snprintf(pageno, sizeof pageno, T("表紙 / %zu"), last);
    text(v, c, px + PANEL_W - 8 - text_w(v, pageno), oy + PAGENO_Y, pageno, UI_INK, -1);
    /* The font size on the same line, from the left (2026-12-17, the user). */
    char sz[64];
    snprintf(sz, sizeof sz, "%dpx", v->px);
    text(v, c, px + 6, oy + PAGENO_Y, sz, UI_INK, -1);
}
static void popup(Canvas *c, int x, int y, int w, int h)
{
    fill(c, x + 4, y + 4, w, h, 0x000000, 90);
    fill(c, x, y, w, h, POPUP, 255);
    frame(c, x, y, w, h, UI_INK);
}
static void draw_marks(const BookView *v, Canvas *c, int ox, int oy)
{
    int order[MARKS], n = marks_sorted(v, order);
    int rows = n ? n : 1, w = 600, h = 78 + rows * 30;
    int x = ox + LEFT_X + (2 * PAGE_W - w) / 2, y = oy + (SCREEN_H - h) / 2;
    popup(c, x, y, w, h);
    book_font_text(v->font, c, 18, x + 16, y + 12, T("栞の一覧"), GOLD, w - 32);
    text(v, c, x + 16, y + 40, T("↑↓ 選ぶ　Enter 開く　Del 外す　Esc 閉じる"), UI_INK, w - 32);
    if (!n) text(v, c, x + 40, y + 72, T("栞はありません（b で挟みます）"), UI_INK, w - 56);
    for (int r = 0; r < n; ++r) {
        const Mark *m = &v->marks[order[r]];
        int ry = y + 68 + r * 30;
        if (r == v->mark_sel) fill(c, x + 8, ry, w - 16, 28, SELECT, 255);
        if (v->tab[m->color - 1].rgba) book_blit_scaled(c, &v->tab[m->color - 1], (FDRect){x + 16, ry + 7, 28, 14});
        size_t page = book_pages_find(&v->pages, m->pos);
        const char *t = entry_title(v, page);
        text(v, c, x + 56, ry + 6, t ? t : T("前付け"), UI_INK, w - 56 - 110);
        char pn[32];
        snprintf(pn, sizeof pn, "p. %zu", spread_of(page));
        text(v, c, x + w - 20 - text_w(v, pn), ry + 6, pn, UI_INK, -1);
    }
}
typedef struct { const char *key, *text; } HelpRow;
static const HelpRow help_keys[] = {
    {"\xe2\x86\x90 \xe2\x86\x92", N_("めくる（紙をめくる向き。縦書きは → が次、横書きは ← が次）")},
    {"Space PgDn", N_("次の見開き")},
    {"PgUp", N_("前の見開き")},
    {"\xe2\x86\x93 \xe2\x86\x91", N_("次の話・前の話の頭へ")},
    {"Shift+\xe2\x86\x93 \xe2\x86\x91", N_("次の章・前の章へ")},
    {"Home End", N_("表紙・最後へ")},
    {N_("Tab メニュー"), N_("目次（↑↓ で選び Enter で開く、Esc で戻る）")},
    {"g", N_("ページ番号へ飛ぶ（日記は日付へ）")},
    {"C-t", N_("縦書き・横書き")},
    {"\xef\xbc\x8b \xe2\x88\x92", N_("字の大きさ（16〜24、2 ずつ）")},
    {"b", N_("栞を挟む・外す（5 本まで）")},
    {"Shift+b", N_("栞の一覧（Enter で開く、Del で外す）")},
    {"n p", N_("次の栞・前の栞")},
    {"c", N_("白地に黒の字（高コントラスト）")},
    {"e", N_("小説用エディタで直す（日記はその日のファイル。閉じると本に戻る）")},
    {"C-e", N_("外部のエディタで直す（設定の EDITOR）")},
    {"Alt+e", N_("ポメラの純正エディタで直す（ATOK 入り）")},
    {"x", N_("書き出し（出版社向けの Word・Markdown の 1 本）")},
    {"F1 F2 F5", N_("日記の目次（カレンダー）で前・次の月、今日に近い日")},
    {"h", N_("このヘルプ（Esc か h で閉じる）")},
    {"Esc q", N_("本を閉じる（日記は本棚へ）")},
};
static const HelpRow help_formats[] = {
    {"#", N_("題名（扉）")},
    {"##", N_("章（改ページして章扉）")},
    {"###", N_("話・節の見出し")},
    {"---  ***  ___", N_("場面転換")},
    {"**\xe5\xa4\xaa\xe5\xad\x97**", N_("太字")},
    {"*\xe5\xbc\xb7\xe8\xaa\xbf*  _\xe5\xbc\xb7\xe8\xaa\xbf_", N_("傍点")},
    {"> ", N_("引用")},
    {"[^1]  [^1]:", N_("脚注（本の終わりに）")},
    {"<!-- -->", N_("本には出さないメモ")},
    {"![\xe8\xaa\xac\xe6\x98\x8e](\xe3\x83\x91\xe3\x82\xb9)", N_("挿絵（\"見開き\" で口絵の見開き）")},
    {"\xef\xbd\x9c\xe8\xa6\xaa\xe3\x80\x8a\xe3\x83\xab\xe3\x83\x93\xe3\x80\x8b", N_("ルビ（漢字《かな》・漢字（かな）も）")},
    {"\xe3\x80\x8a\xe3\x80\x8a\xe5\x82\x8d\xe7\x82\xb9\xe3\x80\x8b\xe3\x80\x8b", N_("傍点")},
    {"\xef\xbc\xbb\xef\xbc\x83\xe6\x94\xb9\xe3\x83\x9a\xe3\x83\xbc\xe3\x82\xb8\xef\xbc\xbd", N_("改ページ（青空文庫の注記）")},
    {"{++ ++} {-- --}", N_("朱入れ（挿入・削除）")},
    {"title: author:", N_("冒頭の --- の中（cover-image: で表紙）")},
    {N_("カクヨムの zip"), N_("書き出したまま開く")},
    {N_("ポメラの日記"), N_("Pomera_memo で 1 年 1 冊")},
};
/* Draws s in lines of at most max_w from (x, y), cut between characters;
 * returns the lines used. */
static int wrapped_n(const BookView *v, Canvas *c, int x, int y, int pitch, const char *s, int max_w, int max_lines)
{
    char line[512];
    int lines = 0;
    while (*s && lines < max_lines) {
        size_t n = 0, fit = 0;
        while (s[n]) {
            size_t k = 1;
            while (s[n + k] && ((unsigned char)s[n + k] & 0xc0) == 0x80) ++k;
            if (n + k >= sizeof line) break;
            memcpy(line, s, n + k);
            line[n + k] = 0;
            if (fit && text_w(v, line) > max_w) break;
            n += k;
            fit = n;
        }
        memcpy(line, s, fit);
        line[fit] = 0;
        text(v, c, x, y + lines * pitch, line, UI_INK, -1);
        ++lines;
        s += fit;
        while (*s == ' ') ++s;
    }
    return lines ? lines : 1;
}
static int wrapped(const BookView *v, Canvas *c, int x, int y, int pitch, const char *s, int max_w)
{
    return wrapped_n(v, c, x, y, pitch, s, max_w, 1 << 20);
}
/* The month of the day chosen (the table of contents, MODE_TOC) or of the day
 * being read, as the stock calendar shows it: Sunday first, a ring round
 * each written day, the day chosen reversed, a red dot on the day being
 * read; under it the day's first line. */
#define CAL_TOP (TOC_TOP + 2)
#define CAL_WEEK (TOC_TOP + 30)
#define CAL_GRID (TOC_TOP + 50)
#define CAL_CELL 28
#define CAL_PITCH 29
static void ring(Canvas *c, int cx, int cy, int r, uint32_t rgb)
{
    for (int y = -r - 1; y <= r + 1; ++y)
        for (int x = -r - 1; x <= r + 1; ++x) {
            int d = x * x + y * y;
            if (d >= (r - 1) * (r - 1) && d <= (r + 1) * (r + 1)) fill(c, cx + x, cy + y, 1, 1, rgb, 200);
        }
}
static void draw_calendar(BookView *v, Canvas *c, int px, int oy)
{
    const int year = v->bk->year;
    size_t now = current_entry(v, 0);
    int cur = now != NONE ? v->toc[now].ymd : 0, m, d;
    if (v->mode == MODE_TOC) { m = v->cal_m; d = v->cal_d; }
    else {
        int ymd = cur ? cur : first_day(v);
        m = ymd ? ymd / 100 % 100 : 1;
        d = ymd ? ymd % 100 : 1;
    }
    char head[64];
    snprintf(head, sizeof head, T("%d 年 %d 月"), year, m);
    gold_text(v, c, 18, px + PANEL_W / 2, oy + CAL_TOP, head, PANEL_W - 8);
    /* The days of the week in one string, a character each (Sunday first). */
    const char *names = T("日月火水木金土");
    for (int k = 0; k < 7 && *names; ++k) {
        char n[8];
        size_t len = 1;
        while (names[len] && ((unsigned char)names[len] & 0xc0) == 0x80 && len < sizeof n - 1) ++len;
        memcpy(n, names, len);
        n[len] = 0;
        names += len;
        int w = text_w(v, n);
        text(v, c, px + 2 + k * CAL_CELL + (CAL_CELL - w) / 2, oy + CAL_WEEK, n, k == 0 ? 0xE08070 : k == 6 ? 0x90B0E8 : UI_INK, -1);
    }
    fill(c, px + 2, oy + CAL_WEEK + UI_PX + 3, 7 * CAL_CELL, 1, UI_INK, 90);
    int first = week_day(year, m, 1), days = month_days(year, m);
    for (int day = 1; day <= days; ++day) {
        int idx = first + day - 1, x = px + 2 + idx % 7 * CAL_CELL, y = oy + CAL_GRID + idx / 7 * CAL_PITCH;
        int ymd = year * 10000 + m * 100 + day, written = entry_of_day(v, ymd) != NONE;
        if (v->mode == MODE_TOC && day == d) fill(c, x + 1, y, CAL_CELL - 2, CAL_PITCH - 2, SELECT, 255);
        if (written) ring(c, x + CAL_CELL / 2, y + CAL_PITCH / 2 - 1, 12, GOLD);
        char num[12];
        snprintf(num, sizeof num, "%d", day);
        int w = text_w(v, num);
        text(v, c, x + (CAL_CELL - w) / 2, y + 5, num, written ? GOLD : UI_INK, -1);
        if (ymd == cur) dot(c, x + 4, y + 4, 3, DOT);
    }
    /* The day chosen (or being read): its heading and first line. */
    size_t e = entry_of_day(v, year * 10000 + m * 100 + d);
    int py = oy + CAL_GRID + 6 * CAL_PITCH + 2;
    if (e == NONE) {
        if (v->mode == MODE_TOC) text(v, c, px + 6, py, T("この日の日記はありません"), UI_INK, PANEL_W - 10);
        return;
    }
    text(v, c, px + 6, py, v->toc[e].text ? v->toc[e].text : "", GOLD, PANEL_W - 10);
    for (size_t i = v->toc[e].block + 1; i < v->bk->n && v->bk->b[i].kind == BK_PARA; ++i) {
        const Block *b = &v->bk->b[i];
        if (!b->text || !b->len) continue;
        char *line = plain_utf8(b->text, b->len);
        if (line) wrapped_n(v, c, px + 6, py + 20, 19, line, PANEL_W - 12, 1);
        free(line);
        break;
    }
}

/* The diary's bookshelf: a book of each year, the oldest on the left; the
 * spines are the leather cover's own spine, in a colour of their year. */
static void make_spines(BookView *v)
{
    if (v->spines_made) return;
    v->spines_made = 1;
    BookImage base;
    char err[512] = "";
    if (book_art_load("cover_blank", &base, err, sizeof err)) { fprintf(stderr, "bookview: %s\n", err); return; }
    static const uint32_t colors[SPINE_COLORS] = {0, 0x1F3A6E, 0x2F6B3F, 0x6B4A2A, 0x5A2E78, 0x2A6B6B};
    const int sx = 3, sw = 28;   /* the spine of cover_blank (400 x 600) */
    for (int k = 0; k < SPINE_COLORS && base.w > sx + sw; ++k) {
        BookImage *im = &v->spines[k];
        im->rgba = malloc((size_t)sw * (size_t)base.h * 4);
        if (!im->rgba) continue;
        im->w = sw; im->h = base.h;
        for (int y = 0; y < base.h; ++y)
            memcpy(im->rgba + (size_t)y * sw * 4, base.rgba + ((size_t)y * base.w + sx) * 4, (size_t)sw * 4);
        if (colors[k]) book_image_tint(im, colors[k]);
    }
    book_image_free(&base);
}
#define SPINE_W 46
#define SPINE_GAP 10
#define SPINE_TOP 112
#define SHELF_Y 548
static void draw_shelf(BookView *v, Canvas *c)
{
    int ox, oy;
    origin(&ox, &oy);
    canvas_clear(c, GROUND);
    make_spines(v);
    gold_text(v, c, 22, ox + SCREEN_W / 2, oy + 20, T("日記の本棚"), SCREEN_W - 80);
    int n = v->nyears, sel = v->shelf_sel;
    if (!n) return;
    char cap[128];
    snprintf(cap, sizeof cap, T("%d 年の日記（%zu 日）"), v->years[sel], v->year_days[sel]);
    int cw = book_font_text_width(v->font, 18, cap);
    book_font_text(v->font, c, 18, ox + (SCREEN_W - cw) / 2, oy + 58, cap, UI_INK, SCREEN_W - 80);
    /* The shelf board. */
    fill(c, ox + 30, oy + SHELF_Y, SCREEN_W - 60, 14, 0x5A3A22, 255);
    fill(c, ox + 30, oy + SHELF_Y, SCREEN_W - 60, 2, 0x8A6040, 255);
    fill(c, ox + 30, oy + SHELF_Y + 14, SCREEN_W - 60, 6, 0x000000, 90);
    int fit = (SCREEN_W - 80) / (SPINE_W + SPINE_GAP), count = n < fit ? n : fit, shown_sel = n - 1 - sel, first = 0;
    if (n > fit) {
        first = shown_sel - fit / 2;
        if (first < 0) first = 0;
        if (first > n - fit) first = n - fit;
    }
    int total = count * SPINE_W + (count - 1) * SPINE_GAP, x0 = ox + (SCREEN_W - total) / 2;
    for (int i = 0; i < count; ++i) {
        int yi = n - 1 - (first + i), chosen = yi == sel;
        int x = x0 + i * (SPINE_W + SPINE_GAP), y = oy + SPINE_TOP - (chosen ? 18 : 0), h = oy + SHELF_Y - y;
        const BookImage *sp = &v->spines[((v->years[yi] % SPINE_COLORS) + SPINE_COLORS) % SPINE_COLORS];
        if (sp->rgba) book_blit_scaled(c, sp, (FDRect){x, y, SPINE_W, h});
        else fill(c, x, y, SPINE_W, h, 0x8A1E2A, 255);
        fill(c, x + SPINE_W, y + 4, 3, h - 4, 0x000000, 80);
        /* The year on a label, its digits one under another. */
        char digits[16];
        snprintf(digits, sizeof digits, "%d", v->years[yi]);
        int nd = (int)strlen(digits), lx = x + 7, ly = y + 66, lw = SPINE_W - 14, lh = nd * 19 + 14;
        fill(c, lx, ly, lw, lh, 0x23120E, 230);
        frame(c, lx, ly, lw, lh, GOLD);
        for (int j = 0; j < nd; ++j) {
            char one[2] = {digits[j], 0};
            int w = book_font_text_width(v->font, 17, one);
            book_font_text(v->font, c, 17, lx + (lw - w) / 2, ly + 5 + j * 19, one, GOLD, -1);
        }
        if (chosen) frame(c, x - 3, y - 3, SPINE_W + 6, h + 3, GOLD);
    }
    /* More years than fit: a mark on the side where books are hidden. */
    {
        int my = oy + (SPINE_TOP + SHELF_Y) / 2 - 12;
        if (first > 0) book_font_text(v->font, c, 24, x0 - 36, my, "\xe2\x97\x80", GOLD, -1);
        if (first + count < n) book_font_text(v->font, c, 24, x0 + total + 12, my, "\xe2\x96\xb6", GOLD, -1);
    }
    const char *hint = T("← → 選ぶ　Enter 開く　Esc 閉じる");
    int hw = text_w(v, hint);
    text(v, c, ox + (SCREEN_W - hw) / 2, oy + SHELF_Y + 26, hint, UI_INK, -1);
}
static const HelpRow reading_keys[] = {
    {"r", N_("読み上げる（自動でめくる。何かキーで止まる）")},
};
static void draw_help(const BookView *v, App *a, Canvas *c, int ox, int oy)
{
    int x = ox + 16, y = oy + 12, w = SCREEN_W - 32, h = SCREEN_H - 24;
    popup(c, x, y, w, h);
    book_font_text(v->font, c, 18, x + 18, y + 12, T("装丁本モードのヘルプ（Esc か h で閉じる）"), GOLD, w - 36);
    const int pitch = 21, top = y + 46, kx = x + 18, dx = x + 140, fx = x + 530, gx = x + 700;
    text(v, c, kx, top, T("キー"), GOLD, -1);
    int row = 1;
    for (size_t i = 0; i < sizeof help_keys / sizeof *help_keys; ++i) {
        text(v, c, kx, top + row * pitch, T(help_keys[i].key), UI_INK, dx - kx - 6);
        row += wrapped(v, c, dx, top + row * pitch, pitch, T(help_keys[i].text), fx - dx - 30);
    }
    /* Only when it can be used (docs/FDTP_TTS.md 7). */
    for (size_t i = 0; tts_available(&a->settings) && i < sizeof reading_keys / sizeof *reading_keys; ++i) {
        text(v, c, kx, top + row * pitch, T(reading_keys[i].key), UI_INK, dx - kx - 6);
        row += wrapped(v, c, dx, top + row * pitch, pitch, T(reading_keys[i].text), fx - dx - 30);
    }
    fill(c, fx - 14, top, 1, h - 60, UI_INK, 90);
    text(v, c, fx, top, T("対応する書式"), GOLD, -1);
    row = 1;
    for (size_t i = 0; i < sizeof help_formats / sizeof *help_formats; ++i) {
        text(v, c, fx, top + row * pitch, T(help_formats[i].key), UI_INK, gx - fx - 6);
        row += wrapped(v, c, gx, top + row * pitch, pitch, T(help_formats[i].text), x + w - gx - 14);
    }
}
static void draw_cells_row(Canvas *c, const Cells *cells, int row)
{
    for (int col = 0; col < FD_COLS; ++col) {
        const Cell *cell = &cells->data[row][col];
        if (cell->part == 2) continue;
        int w = cell->part == 1 ? 24 : 12;
        ng_fill(c, CANVAS_GRID_X + col * 12, row * 24, w, 24, fd_palette[cell->bg]);
        ng_body(c, CANVAS_GRID_X + col * 12, row * 24, cell->code, fd_palette[cell->fg], NG_UPRIGHT);
    }
}
static void debug_line(const BookView *v)
{
    if (!v->debug) return;
    FILE *f = fopen(v->debug, "a");
    if (!f) return;
    fprintf(f, "{\"ready\":%d,\"cur\":%zu,\"n\":%zu,\"vertical\":%d,\"px\":%d,\"contrast\":%d,\"mode\":%d,\"ask\":%d,"
               "\"toc_sel\":%zu,\"toc_top\":%zu,\"ntoc\":%zu,\"current\":%ld,\"source\":%d,\"year\":%d,\"dirty\":%d,\"mark_sel\":%d,"
               "\"shelf\":%d,\"shelf_sel\":%d,\"cal\":[%d,%d],\"editing\":%d,\"reading\":[%d,%zu,%zu,%zu,%zu,%d,%zu,%zu],\"years\":[",
            v->ready, v->cur, v->pages.n, v->vertical, v->px, v->contrast, v->mode, v->ask, v->toc_sel, v->toc_top, v->ntoc,
            v->ready ? (long)(current_entry(v, 0) == NONE ? -1 : (long)current_entry(v, 0)) : -1L, (int)v->bk->source, v->bk->year, v->dirty, v->mark_sel,
            v->shelf, v->shelf_sel, v->cal_m, v->cal_d, v->editing, v->reading, v->read_a.block, v->read_a.ch,
            v->read_b.block, v->read_b.ch, v->has_resume, v->resume.block, v->resume.ch);
    for (int i = 0; i < v->nyears; ++i) fprintf(f, "%s[%d,%zu]", i ? "," : "", v->years[i], v->year_days[i]);
    fprintf(f, "],\"marks\":[");
    for (int i = 0; i < v->nmarks; ++i)
        fprintf(f, "%s[%zu,%zu,%d,%zu]", i ? "," : "", v->marks[i].pos.block, v->marks[i].pos.ch, v->marks[i].color,
                v->ready ? book_pages_find(&v->pages, v->marks[i].pos) : 0);
    fprintf(f, "],\"spread\":[");
    if (v->ready) {
        size_t shown[2] = {v->cur, v->cur + 1};
        int k = v->cur ? 2 : 1;
        for (int i = 0, first = 1; i < k; ++i) {
            size_t p = shown[i];
            if (p >= v->pages.n) continue;
            const BookPage *g = &v->pages.p[p];
            fprintf(f, "%s[%zu,%d,%zu,%zu,%zu,%zu,%zu,%d]", first ? "" : ",", p, (int)g->kind, g->start.block, g->start.ch,
                    g->end.block, g->end.ch, g->block, book_page_is_right(&v->pages.g, p));
            first = 0;
        }
    }
    fprintf(f, "],\"toc\":[");
    for (size_t i = 0; i < v->ntoc; ++i) fprintf(f, "%s[%d,%zu,%zu]", i ? "," : "", v->toc[i].chapter, v->toc[i].block, v->toc[i].page);
    fprintf(f, "]}\n");
    fclose(f);
}
static void book_draw(Screen *s, App *a, Canvas *c, Cells *cells)
{
    BookView *v = s->self;
    int ox, oy;
    origin(&ox, &oy);
    if (v->editing && !a->external.pending) back_from_editor(v, a);
    if (v->mode == MODE_SHELF) draw_shelf(v, c);
    else if (!v->ready) {
        draw_loading(v, c);
        v->loading_drawn = 1;
    } else {
        canvas_clear(c, GROUND);
        if (v->cur) draw_spread(v, c, ox, oy);
        else draw_cover(v, c, ox, oy);
        draw_column(v, c, ox, oy);
        if (v->mode == MODE_MARKS) draw_marks(v, c, ox, oy);
        if (v->mode == MODE_HELP) draw_help(v, a, c, ox, oy);
        if (v->reading) {
            /* The band in the bottom margin of the spread. */
            fill(c, ox + LEFT_X, oy + SCREEN_H - 24, FOLD_X + PAGE_W - LEFT_X, 22, POPUP, 235);
            text(v, c, ox + LEFT_X + 10, oy + SCREEN_H - 22, tts_band(), UI_INK, FOLD_X + PAGE_W - LEFT_X - 20);
        }
    }
    debug_line(v);
    /* The boxes of App's widgets (an input, an information box) over it. */
    cells_init(cells);
    if (a->widgets.kind != WIDGET_NONE) {
        widgets_draw(&a->widgets, cells);
        if (widgets_row23(&a->widgets)) draw_cells_row(c, cells, FD_LINE);
    }
    raster_boxes(c, cells);
    c->full_dirty = 1;
}

/* ---- keys ------------------------------------------------------------------------- */
static void turn(BookView *v, App *a, int forward)
{
    if (forward) { if (v->cur + (v->cur ? 2 : 1) < v->pages.n) set_cur(v, a, v->cur + (v->cur ? 2 : 1)); }
    else if (v->cur) set_cur(v, a, v->cur == 1 ? 0 : v->cur - 2);
}
static int key_toc(BookView *v, App *a, const Key *k)
{
    if (v->bk->source == BOOK_DIARY && v->nepisodes) return key_calendar(v, a, k);
    if (k->key == KESC || k->key == KTAB || k->key == KMENU || (plain(k) && k->ch == 'q')) { v->mode = MODE_READ; return 0; }
    if (!v->ntoc) return 0;
    if (k->key == KUP && v->toc_sel) --v->toc_sel;
    else if (k->key == KDOWN && v->toc_sel + 1 < v->ntoc) ++v->toc_sel;
    else if (k->key == KPGUP) v->toc_sel = v->toc_sel > 8 ? v->toc_sel - 8 : 0;
    else if (k->key == KPGDN) v->toc_sel = v->toc_sel + 8 < v->ntoc ? v->toc_sel + 8 : v->ntoc - 1;
    else if (k->key == KHOME) v->toc_sel = 0;
    else if (k->key == KEND) v->toc_sel = v->ntoc - 1;
    else if (k->key == KRET) { set_cur(v, a, v->toc[v->toc_sel].page); v->mode = MODE_READ; }
    return 0;
}
static int key_marks(BookView *v, App *a, const Key *k)
{
    int order[MARKS], n = marks_sorted(v, order);
    if (k->key == KESC || (plain(k) && (k->ch == 'q' || k->ch == 'B'))) { v->mode = MODE_READ; return 0; }
    if (!n) return 0;
    if (k->key == KUP && v->mark_sel) --v->mark_sel;
    else if (k->key == KDOWN && v->mark_sel + 1 < n) ++v->mark_sel;
    else if (k->key == KRET) { set_cur(v, a, mark_page(v, order[v->mark_sel])); v->mode = MODE_READ; }
    else if (k->key == KDEL || k->key == KBS) {
        int i = order[v->mark_sel];
        memmove(v->marks + i, v->marks + i + 1, (size_t)(v->nmarks - i - 1) * sizeof *v->marks);
        --v->nmarks;
        if (v->mark_sel >= v->nmarks && v->mark_sel) --v->mark_sel;
        v->dirty = 1;
        v->changed_at = a->now;
    }
    return 0;
}
/* ---- reading aloud (r, docs/FDTP_TTS.md 8) ------------------------------------
 * The body's blocks (paragraphs, quotations, chapter and episode headings),
 * the places (block, code point). The pages turn by themselves to the
 * spread of each sentence; any key stops it. */
static int body_block(const Block *b)
{
    return b->text && (b->kind == BK_PARA || b->kind == BK_QUOTE || b->kind == BK_CHAPTER || b->kind == BK_EPISODE);
}
static int read_block(void *ctx, TtsPos at, const uint32_t **cp, const TtsPos **pos, size_t *n, TtsPos *next)
{
    BookView *v = ctx;
    const Book *bk = v->bk;
    size_t i = (size_t)at.a, ch = (size_t)at.b;
    while (i < bk->n && !body_block(&bk->b[i])) { ++i; ch = 0; }
    if (i >= bk->n) return 0;
    const Block *b = &bk->b[i];
    if (ch > b->len) ch = b->len;
    size_t len = b->len - ch;
    if (len + 1 > v->read_cap) {
        TtsPos *p = realloc(v->read_pos, (len + 1) * sizeof *p);
        if (!p) return 0;
        v->read_pos = p;
        v->read_cap = len + 1;
    }
    for (size_t k = 0; k <= len; ++k) v->read_pos[k] = (TtsPos){i, ch + k};
    *cp = b->text + ch;
    *pos = v->read_pos;
    *n = len;
    *next = (TtsPos){i + 1, 0};
    return 1;
}
/* The first sentence that begins at or after pos (a page may begin in the
 * middle of one). */
static BookPos sentence_from(const BookView *v, BookPos pos)
{
    const Book *bk = v->bk;
    if (pos.block >= bk->n || !pos.ch) return pos;
    const Block *b = &bk->b[pos.block];
    if (!b->text || pos.ch >= b->len) return (BookPos){pos.block + 1, 0};
    /* After the paragraph's indentation, or after a sentence's end: a start. */
    size_t q = pos.ch;
    while (q > 0 && (b->text[q - 1] == 0x3000 || b->text[q - 1] == ' ' || b->text[q - 1] == '\t')) --q;
    uint32_t prev = q ? b->text[q - 1] : 0;
    int ended = !q || prev == 0x3002 || prev == 0xff01 || prev == 0xff1f || prev == '!' || prev == '?' ||
                prev == 0x300d || prev == 0x300f || prev == 0xff09;
    if (ended) return pos;
    for (size_t k = pos.ch; k < b->len; ++k) {
        uint32_t c = b->text[k];
        if (c == 0x3002 || c == 0xff01 || c == 0xff1f || c == '!' || c == '?') {
            ++k;
            while (k < b->len && (b->text[k] == 0x300d || b->text[k] == 0x300f || b->text[k] == 0xff09 ||
                                  b->text[k] == 0x3002 || b->text[k] == 0xff01 || b->text[k] == 0xff1f)) ++k;
            return k < b->len ? (BookPos){pos.block, k} : (BookPos){pos.block + 1, 0};
        }
    }
    return (BookPos){pos.block + 1, 0};
}
static int resume_shown(const BookView *v)
{
    return v->has_resume && v->ready && page_of(v, v->resume) == v->cur;
}
static void reading_start(BookView *v, App *a)
{
    if (!tts_available(&a->settings) || !v->ready) return;
    BookPos from = {0, 0};
    if (resume_shown(v)) from = v->resume;
    else if (v->cur) { place(v, &from); from = sentence_from(v, from); }
    if (tts_start(&a->settings, v, read_block, v, (TtsPos){from.block, from.ch})) { info(a, tts_message()); return; }
    v->reading = 1;
    v->read_a = v->read_b = from;
}
static void reading_stop(BookView *v, App *a)
{
    tts_stop(v);
    v->reading = 0;
    v->resume = v->read_a;
    v->has_resume = 1;
    /* The place is written once now, not at every page turned while reading. */
    v->dirty = 1;
    v->changed_at = a->now;
}
static void reading_tick(BookView *v, App *a)
{
    TtsPos from, to;
    switch (tts_poll(v, &from, &to)) {
    case TTS_SENTENCE: {
        v->read_a = (BookPos){(size_t)from.a, (size_t)from.b};
        v->read_b = (BookPos){(size_t)to.a, (size_t)to.b};
        size_t page = page_of(v, v->read_a);
        if (page != v->cur) { v->cur = page; v->anchor_set = 0; }
        a->changed = 1;
        break;
    }
    case TTS_BAND: a->changed = 1; break;
    case TTS_END: v->reading = 0; v->has_resume = 0; v->dirty = 1; v->changed_at = a->now; a->changed = 1; break;
    case TTS_ERROR: v->reading = 0; info(a, tts_message()); break;
    default: break;
    }
}
static int book_key(Screen *s, App *a, const Key *k)
{
    BookView *v = s->self;
    if (v->reading) {
        /* Any key stops the reading and is used for nothing else. */
        reading_stop(v, a);
        return 0;
    }
    if (v->editing && !a->external.pending) back_from_editor(v, a);
    if (v->ask != ASK_NONE) {
        /* The App's boxes of ours (a choice, an input, y/n) take the key here. */
        int ask = v->ask;
        WidgetKind want = ask == ASK_GOTO ? WIDGET_INPUT : ask == ASK_EXPORT ? WIDGET_CHOICE : WIDGET_CONFIRM;
        if (a->widgets.kind != want) { v->ask = ASK_NONE; return 0; }
        WidgetResult r = widgets_key(&a->widgets, k);
        if (r == WIDGET_ACCEPT) {
            v->ask = ASK_NONE;
            if (ask == ASK_GOTO) {
                char text[sizeof a->widgets.text];
                memcpy(text, a->widgets.text, sizeof text);
                text[sizeof text - 1] = 0;
                answer_goto(v, a, text);
            } else if (ask == ASK_EXPORT) export_chosen(v, a, a->widgets.selected);
            else if (ask == ASK_FORMAT) { v->export_format = 1; export_dest(v, a); }
            else export_run(v, a);
        } else if (r == WIDGET_CANCEL) {
            v->ask = ASK_NONE;
            a->widgets.kind = WIDGET_NONE;
            /* n: without the format; Esc: nothing at all. */
            if (ask == ASK_FORMAT && k->key != KESC) { v->export_format = 0; export_dest(v, a); }
        }
        return 0;
    }
    if (v->mode == MODE_SHELF) return key_shelf(v, a, k);
    /* A key before the pages were cut (no frame drawn in between): cut them now. */
    if (!v->ready && paginate(v, a)) return 1;
    if (v->mode == MODE_HELP) {
        if (k->key == KESC || (plain(k) && (k->ch == 'h' || k->ch == 'q' || k->ch == '?'))) v->mode = MODE_READ;
        return 0;
    }
    if (v->mode == MODE_TOC) return key_toc(v, a, k);
    if (v->mode == MODE_MARKS) return key_marks(v, a, k);
    int shift = k->mods & MOD_SHIFT, next = v->vertical ? KRIGHT : KLEFT, prev = v->vertical ? KLEFT : KRIGHT;
    /* The arrows follow the hand turning the page, not the reading: a
     * vertical book's page is turned to the right (→ next), a horizontal
     * book's to the left (← next). 2026-12-17, the user. */
    /* A diary of several years goes back to its bookshelf. */
    if (k->key == KESC || (plain(k) && k->ch == 'q')) {
        if (!v->shelf) return 1;
        to_shelf(v, a);
        return 0;
    }
    if (k->key == next || k->key == KPGDN || (plain(k) && k->ch == ' ')) turn(v, a, 1);
    else if (k->key == prev || k->key == KPGUP) turn(v, a, 0);
    else if (k->key == KDOWN) walk(v, a, 1, shift != 0);
    else if (k->key == KUP) walk(v, a, 0, shift != 0);
    else if (k->key == KHOME) set_cur(v, a, 0);
    else if (k->key == KEND) set_cur(v, a, v->pages.n - 1);
    else if (k->key == KTAB || k->key == KMENU) {
        v->mode = MODE_TOC;
        size_t now = current_entry(v, 0);
        v->toc_sel = now != NONE ? now : 0;
        cal_set(v, now != NONE && v->toc[now].ymd ? v->toc[now].ymd : first_day(v));
    } else if (k->key == KF5 && v->bk->source == BOOK_DIARY) {
        size_t e = nearest_today(v, a);
        if (e != NONE) {
            set_cur(v, a, v->toc[e].page);
            v->picked_ymd = v->toc[e].ymd;
            v->picked_cur = v->cur;
        }
    } else if (ctrl(k, 't')) { v->vertical = !v->vertical; relayout(v, a); }
    else if (ctrl(k, 'e')) open_editor(v, a, 2);
    else if (k->key == KCHAR && (k->ch == 'e' || k->ch == 'E') && (k->mods & (MOD_CTRL | MOD_ALT)) == MOD_ALT) open_editor(v, a, 1);
    else if (plain(k)) {
        switch (k->ch) {
        case '+': case '=': if (v->px < 24) { v->px += 2; relayout(v, a); } break;
        case '-': case '_': if (v->px > 16) { v->px -= 2; relayout(v, a); } break;
        case 'b': toggle_mark(v, a); break;
        case 'B': v->mode = MODE_MARKS; v->mark_sel = 0; break;
        case 'n': next_mark(v, a, 1); break;
        case 'p': next_mark(v, a, 0); break;
        case 'g': ask_goto(v, a); break;
        case 'h': case '?': v->mode = MODE_HELP; break;
        case 'c': v->contrast = !v->contrast; break;
        case 'e': open_editor(v, a, 0); break;
        case 'r': reading_start(v, a); break;
        case 'x': ask_export(v, a); break;
        default: break;
        }
    }
    return 0;
}
static void book_tick(Screen *s, App *a, double now)
{
    BookView *v = s->self;
    if (v->reading) reading_tick(v, a);
    else tts_reap();
    if (v->editing && !a->external.pending) { back_from_editor(v, a); return; }
    if (!v->ready && v->loading_drawn && v->mode != MODE_SHELF) {
        if (paginate(v, a)) app_pop(a);
        return;
    }
    if (v->dirty && now - v->changed_at >= 2) {
        state_save(v);
        v->changed_at = now;   /* failed (a full or read-only card): again 2 seconds later, not every tick */
    }
}
static void book_destroy(Screen *s)
{
    BookView *v = s->self;
    tts_stop(v);
    free(v->read_pos);
    state_save(v);
    toc_free(v);
    book_pages_free(&v->pages);
    book_close(v->bk);
    book_font_close(v->font);
    BookImage *ims[] = {&v->plain_l, &v->plain_r, &v->deco_l, &v->deco_r, &v->cover, &v->spin, &v->custom};
    for (size_t i = 0; i < sizeof ims / sizeof *ims; ++i) book_image_free(ims[i]);
    for (int i = 0; i < MARKS; ++i) book_image_free(&v->tab[i]);
    for (int i = 0; i < SPINE_COLORS; ++i) book_image_free(&v->spines[i]);
    src_place_free(&v->edit_at);
    for (int i = 0; i < MARKS; ++i) src_place_free(&v->edit_marks[i]);
    free(v->export_dest);
    free(v->key); free(v->state); free(v->debug);
    free(v);
}

/* ---- opening ----------------------------------------------------------------------- */
static void load_art(const char *name, BookImage *im)
{
    char err[512] = "";
    if (book_art_load(name, im, err, sizeof err)) fprintf(stderr, "bookview: %s\n", err);
}
static char *absolute(const char *path)
{
    char resolved[PATH_MAX];
    if (realpath(path, resolved)) return strdup(resolved);
    if (path[0] == '/') return strdup(path);
    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof cwd)) return strdup(path);
    return statefile_join(cwd, path);
}
Screen *bookview_create(App *a, const char *path)
{
    if (!path || !*path) { info(a, T("本として開けません")); return NULL; }
    char *abs = absolute(path);
    if (!abs) { info(a, T("メモリが足りません")); return NULL; }
    if (book_detect(abs) < 0) { info(a, T("本として開けません")); free(abs); return NULL; }
    /* The font: $FDTP_BOOK_FONT alone (the tests), else BOOK_FONT, then the search. */
    const char *env = getenv("FDTP_BOOK_FONT"), *font_path;
    if (env && *env) font_path = env;
    else { book_font_set_path(a->settings.book_font); font_path = book_font_default_path(); }
    char err[512] = "";
    BookFont *font = NULL;
    if (book_font_open(font_path, &font, err, sizeof err)) { info(a, err); free(abs); return NULL; }
    BookOptions opt = {.drafts = a->settings.book_drafts};
    Book *bk = NULL;
    if (book_open(abs, &opt, 0, &bk, err, sizeof err)) { info(a, err); book_font_close(font); free(abs); return NULL; }
    /* The diary opened at Pomera_memo itself (not at a month) has a bookshelf. */
    int at_root = bk->source == BOOK_DIARY && !strcmp(base_of(abs), "Pomera_memo");
    free(abs);
    BookView *v = calloc(1, sizeof *v);
    char key[PATH_MAX + 16];
    if (bk->source == BOOK_DIARY) snprintf(key, sizeof key, "%s#%d", bk->path ? bk->path : "", bk->year);
    else snprintf(key, sizeof key, "%s", bk->path ? bk->path : "");
    if (!v || !(v->key = strdup(key))) {
        info(a, T("メモリが足りません"));
        if (v) free(v);
        book_close(bk); book_font_close(font);
        return NULL;
    }
    v->bk = bk;
    v->font = font;
    v->opt = opt;
    v->vertical = 1;
    int size = a->settings.book_size;
    v->px = size >= 16 && size <= 24 && size % 2 == 0 ? size : APP_BOOK_SIZE_DEFAULT;
    v->state = statefile_home("FDTP_BOOK_STATE", "book-state");
    const char *debug = getenv("FDTP_BOOK_DEBUG");
    if (debug && *debug) v->debug = strdup(debug);
    v->anchor_set = 1;
    v->anchor_cover = 1;
    state_load(v);
    /* The pictures, read once now (book_art.h). */
    load_art("page_plain_left", &v->plain_l);
    load_art("page_plain_right", &v->plain_r);
    load_art("page_left", &v->deco_l);
    load_art("page_right", &v->deco_r);
    load_art("spin", &v->spin);
    for (int i = 0; i < MARKS; ++i) {
        char name[16];
        snprintf(name, sizeof name, "tab_%d", i + 1);
        load_art(name, &v->tab[i]);
    }
    load_cover(v);
    read_status(v);
    if (at_root) {
        v->nyears = (int)book_diary_shelf(bk->path, v->years, v->year_days, SHELF_MAX);
        if (v->nyears >= 2) { v->shelf = 1; v->mode = MODE_SHELF; v->shelf_sel = 0; }
    }
    v->screen = (Screen){v, book_key, book_draw, 1, book_tick, book_destroy};
    tts_warm(&a->settings);
    return &v->screen;
}
