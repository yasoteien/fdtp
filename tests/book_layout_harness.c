// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* tests/check_book_layout.py's harness for the book mode's layout
 * (src/book_layout.c, included here to reach the line breaker):
 *   book-layout-harness BOOK FONT OUTDIR [--geom PX v|h]... [--lines]
 *                       [--draw PAGE]... [--drafts] [--year Y]
 *   book-layout-harness --split TEXT SIZE ALONG
 * FONT is required (no search). For each geometry (default: 20 v) prints
 * one JSON object per line on stdout: the pages (kind, range, block, side,
 * lines), the time book_paginate took, and with --lines every line of every
 * text page as the drawing sees it (block, code points, first and last
 * character, hanging, a ruby group cut by the line's start), the pages
 * book_pages_find gave for each line's first and last character that were
 * not the line's page, and the same for book_pages_block on chapters and
 * pictures. --draw writes the spread holding PAGE, on the paper, to
 * OUTDIR/spread-PX-v|h-PAGE.ppm. */
#include "book_layout.c"
#include <time.h>
#include <unistd.h>

static void put_str(const char *s)
{
    if (!s) { printf("null"); return; }
    putchar('"');
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') printf("\\%c", c);
        else if (c < 0x20) printf("\\u%04x", c);
        else putchar(c);
    }
    putchar('"');
}
static const char *kind_name(BookPageKind k)
{
    static const char *n[] = {"cover", "blank", "front", "spread", "title", "blurb", "chapter", "text", "image", "footnotes"};
    return (unsigned)k < sizeof n / sizeof *n ? n[k] : "?";
}
static const char *line_name(LineType t)
{
    static const char *n[] = {"text", "blank", "head", "scene", "image"};
    return (unsigned)t < sizeof n / sizeof *n ? n[t] : "?";
}

typedef struct {
    const BookPages *pages;
    size_t page;
    int printed;
    size_t find_bad, find_checked, ruby_split;
    NRuby *sp;
    size_t spcap;
} Rec;

static void check_find(Rec *r, Book *bk, size_t block, size_t ch)
{
    size_t got = book_pages_find(r->pages, (BookPos){block, ch});
    ++r->find_checked;
    if (got != r->page) {
        if (r->find_bad < 5)
            fprintf(stdout, "%s{\"find_bad\": [%zu, %zu, %zu, %zu]}", r->printed++ ? ", " : "", block, ch, r->page, got);
        ++r->find_bad;
    }
    (void)bk;
}

static void rec_emit(Flow *F, const Line *ln)
{
    Rec *r = F->ctx;
    Book *bk = F->bk;
    long first = -1, last = -1;
    if (ln->t && ln->k1 > ln->k0) {
        size_t a = ln->t->p[ln->k0].ch0, b = ln->t->p[ln->k1 - 1].ch1;
        size_t f = first_vis(ln->t, a, b), l = last_vis(ln->t, a, b);
        if (f != NONE) first = (long)ln->t->cp[f];
        if (l != NONE) last = (long)ln->t->cp[l];
    }
    /* A ruby group whose code points the line's start cuts. */
    int split = 0;
    if (ln->block != NONE && ln->c0 > 0 && (ln->type == LN_TEXT || ln->type == LN_HEAD)) {
        const Block *b = &bk->b[ln->block];
        size_t ns = novel_ruby_parse(b->text, b->len, &r->sp, &r->spcap);
        for (size_t k = 0; ns != NONE && k < ns; ++k) {
            const NRuby *s = &r->sp[k];
            if (s->kind == NR_ESCAPE || s->kind == NR_EMPHASIS) continue;
            if (s->start < ln->c0 && ln->c0 < s->end) split = 1;
        }
    }
    r->ruby_split += (size_t)split;
    printf("%s{\"p\": %zu, \"t\": \"%s\", \"b\": %ld, \"c0\": %zu, \"c1\": %zu, \"first\": %ld, \"last\": %ld, "
           "\"hang\": %d, \"len\": %d, \"cap\": %d, \"s\": %d, \"used\": %d, \"pitch\": %d, \"split\": %d}",
           r->printed++ ? ", " : "", r->page, line_name(ln->type), ln->block == NONE ? -1L : (long)ln->block,
           ln->c0, ln->c1, first, last, ln->hang, ln->len, ln->cap, ln->s, ln->used, ln->pitch, split);
    if (ln->block != NONE && ln->type != LN_BLANK) {
        check_find(r, bk, ln->block, ln->c0);
        if (ln->c1 > ln->c0 + 1) check_find(r, bk, ln->block, ln->c1 - 1);
    }
}

static int load_art(const char *name, BookImage *im)
{
    char err[512];
    if (book_art_load(name, im, err, sizeof err)) { fprintf(stderr, "%s\n", err); return -1; }
    return 0;
}

static double draw_ms;   /* book_draw_page only, the last spread */

static int draw_spread(Canvas *c, Book *bk, BookFont *f, const BookPages *pages, size_t page, const char *path)
{
    static BookImage plain_l, plain_r, deco_l, deco_r, cover;
    static int loaded;
    if (!loaded) {
        if (load_art("page_plain_left", &plain_l) || load_art("page_plain_right", &plain_r) ||
            load_art("page_left", &deco_l) || load_art("page_right", &deco_r) || load_art("cover_blank", &cover))
            return -1;
        loaded = 1;
    }
    const BookGeometry *g = &pages->g;
    canvas_clear(c, 0x1a1512);
    int lx = 33, rx = 33 + g->page_w;
    if (page == 0) {
        if (bk->cover_path) {
            char err[256];
            BookImage im;
            if (!book_image_load(bk->cover_path, g->page_w, g->page_h, &im, err, sizeof err)) {
                book_blit(c, &im, rx + (g->page_w - im.w) / 2, (g->page_h - im.h) / 2);
                book_image_free(&im);
            }
        } else book_blit_scaled(c, &cover, (FDRect){rx, 0, g->page_w, g->page_h});
        return canvas_write_ppm(c, path);
    }
    size_t a = first_side(page) ? page : page - 1;
    size_t right = g->vertical ? a : a + 1, left = g->vertical ? a + 1 : a;
    size_t which[2] = {left, right};
    draw_ms = 0;
    for (int k = 0; k < 2; ++k) {
        size_t p = which[k];
        int x = k ? rx : lx;
        if (p >= pages->n) continue;
        BookPageKind kind = pages->p[p].kind;
        const BookImage *paper = kind == PG_CHAPTER || kind == PG_TITLE ? (k ? &deco_r : &deco_l) : (k ? &plain_r : &plain_l);
        book_blit(c, paper, x, 0);
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        book_draw_page(c, bk, f, pages, p, x, 0, k, 0x2a1a10);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        draw_ms += (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
    }
    book_gutter(c, rx, 0, g->page_h);
    return canvas_write_ppm(c, path);
}

int main(int argc, char **argv)
{
    /* --split TEXT SIZE ALONG: where a title of two lines is cut (draw_centred). */
    if (argc == 5 && !strcmp(argv[1], "--split")) {
        Text t = {0};
        int s = atoi(argv[3]), along = atoi(argv[4]);
        if (text_utf8(&t, argv[2]) || text_build(&t, s, 1, along)) return 2;
        size_t k[FEW][2];
        int len[FEW];
        size_t n = fold_few(&t, along, k, len), cut = n == 2 ? split_two(&t, along) : 0;
        printf("{\"lines\": %zu, \"cut\": %zu, \"at\": %zu}\n", n, cut, cut ? t.p[cut].ch0 : 0);
        text_free(&t);
        return 0;
    }
    if (argc < 4) { fprintf(stderr, "usage: %s BOOK FONT OUTDIR [options]\n", argv[0]); return 2; }
    const char *path = argv[1], *font = argv[2], *outdir = argv[3];
    int geoms[16][2], ng = 0, lines = 0, year = 0;
    size_t draws[32], nd = 0;
    BookOptions opt = {0};
    for (int i = 4; i < argc; ++i) {
        if (!strcmp(argv[i], "--geom") && i + 2 < argc && ng < 16) {
            geoms[ng][0] = atoi(argv[i + 1]); geoms[ng][1] = argv[i + 2][0] == 'v'; ++ng; i += 2;
        } else if (!strcmp(argv[i], "--lines")) lines = 1;
        else if (!strcmp(argv[i], "--draw") && i + 1 < argc && nd < 32) draws[nd++] = (size_t)atol(argv[++i]);
        else if (!strcmp(argv[i], "--drafts")) opt.drafts = 1;
        else if (!strcmp(argv[i], "--year") && i + 1 < argc) year = atoi(argv[++i]);
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    if (!ng) { geoms[0][0] = 20; geoms[0][1] = 1; ng = 1; }
    if (access(font, R_OK)) { printf("{\"error\": \"the font is not there\"}\n"); return 1; }
    char err[512] = "";
    BookFont *f = NULL;
    if (book_font_open(font, &f, err, sizeof err)) { printf("{\"error\": "); put_str(err); printf("}\n"); return 1; }
    Book *bk = NULL;
    if (book_open(path, &opt, year, &bk, err, sizeof err)) { printf("{\"error\": "); put_str(err); printf("}\n"); return 1; }
    Canvas *c = NULL;
    if (nd) {
        if (!(c = malloc(sizeof(Canvas)))) return 2;
        c->w = 1024; c->h = 600; c->full_dirty = 0;
    }
    int failed = 0;
    for (int gi = 0; gi < ng; ++gi) {
        BookGeometry g = {.vertical = geoms[gi][1], .px = geoms[gi][0], .page_w = 379, .page_h = 600,
                          .box = {37, 26, 300, 548}};
        /* The box is for the right page (vertical); horizontal: the left page, the mirror. */
        if (!g.vertical) g.box.x = g.page_w - 37 - 300;
        BookPages pages;
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        int rc = book_paginate(bk, &g, &pages);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ms = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
        if (rc) { printf("{\"error\": \"book_paginate failed\"}\n"); failed = 1; continue; }
        printf("{\"px\": %d, \"vertical\": %d, \"ms\": %.3f, \"n\": %zu, \"blocks\": [", g.px, g.vertical, ms, pages.n);
        for (size_t i = 0; i < bk->n; ++i)
            printf("%s[%d, %zu, %d]", i ? ", " : "", (int)bk->b[i].kind, bk->b[i].len, (int)bk->b[i].role);
        printf("], \"pages\": [");
        for (size_t k = 0; k < pages.n; ++k) {
            const BookPage *p = &pages.p[k];
            printf("%s[\"%s\", %zu, %zu, %zu, %zu, %ld, %d, %zu]", k ? ", " : "", kind_name(p->kind), p->start.block,
                   p->start.ch, p->end.block, p->end.ch, p->block == NONE ? -1L : (long)p->block, p->image_side, p->lines);
        }
        printf("]");
        if (lines) {
            Rec r = {.pages = &pages};
            int overflow = 0;
            printf(", \"lines\": [");
            for (size_t k = 0; k < pages.n; ++k) {
                BookPageKind kind = pages.p[k].kind;
                if (kind != PG_TEXT && kind != PG_BLURB && kind != PG_FOOTNOTES) continue;
                Flow F;
                flow_init(&F, bk, &pages.g);
                F.emit = rec_emit;
                F.ctx = &r;
                r.page = k;
                reflow(&F, &pages, k);
                overflow |= F.overflow;
                flow_free(&F);
            }
            printf("], \"overflow\": %d, \"find_bad\": %zu, \"find_checked\": %zu, \"ruby_split\": %zu", overflow,
                   r.find_bad, r.find_checked, r.ruby_split);
            free(r.sp);
            /* book_pages_block on chapters and pictures */
            size_t block_bad = 0;
            for (size_t i = 0; i < bk->n; ++i) {
                BlockKind k = bk->b[i].kind;
                if (k != BK_CHAPTER && k != BK_IMAGE) continue;
                size_t p = book_pages_block(&pages, i);
                const BookPage *pg = &pages.p[p];
                int ok = pg->block == i || (k == BK_IMAGE && !g.vertical && pg->kind == PG_TEXT && bk->b[i].role == IMG_INLINE &&
                                             !pos_lt((BookPos){i, 0}, pg->start) && pos_lt((BookPos){i, 0}, pg->end));
                if (!ok) {
                    if (block_bad < 5) printf(", \"block_bad_%zu\": [%zu, %zu]", block_bad, i, p);
                    ++block_bad;
                }
            }
            printf(", \"block_bad\": %zu", block_bad);
        }
        printf(", \"drawn\": [");
        for (size_t d = 0; d < nd; ++d) {
            char out[4096];
            snprintf(out, sizeof out, "%s/spread-%d-%c-%zu.ppm", outdir, g.px, g.vertical ? 'v' : 'h', draws[d]);
            if (draws[d] >= pages.n || draw_spread(c, bk, f, &pages, draws[d], out)) { failed = 1; continue; }
            printf("%s{\"path\": ", d ? ", " : "");
            put_str(out);
            printf(", \"ms\": %.3f}", draw_ms);
        }
        printf("]}\n");
        book_pages_free(&pages);
    }
    book_close(bk);
    book_font_close(f);
    free(c);
    return failed;
}
