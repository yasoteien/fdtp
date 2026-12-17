// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
/* Checks of the book mode's font and pictures (src/book_font.c,
 * src/book_art.c), run by tests/check_book_font.py:
 *   book-font-harness FONT OUTDIR
 * FONT is required (no search, no skipping); the pictures come from
 * $FDTP_BOOK_ART. Prints "ok NAME" per check, "FAIL NAME: ..." and exit 1
 * on the first failure; writes OUTDIR/book-sample.ppm. */
#include "book_font.h"
#include "book_art.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failed;
#define CHECK(name, cond, ...) do { \
    if (cond) printf("ok %s\n", name); \
    else { printf("FAIL %s: ", name); printf(__VA_ARGS__); printf("\n"); failed = 1; } } while (0)

typedef struct { int x0, y0, x1, y1, n; } Box;   /* ink box, x1/y1 exclusive */

static Box ink(const Canvas *c, FDRect r)
{
    Box b = {1 << 30, 1 << 30, -1, -1, 0};
    for (int y = r.y; y < r.y + r.h; ++y)
        for (int x = r.x; x < r.x + r.w; ++x) {
            const unsigned char *p = CANVAS_PX(c, x, y);
            if (p[0] > 128) continue;   /* white ground, black ink */
            if (x < b.x0) b.x0 = x;
            if (y < b.y0) b.y0 = y;
            if (x + 1 > b.x1) b.x1 = x + 1;
            if (y + 1 > b.y1) b.y1 = y + 1;
            ++b.n;
        }
    return b;
}

static size_t one(BookFont *f, int px, int vertical, uint32_t cp, BookGlyph *g)
{
    return book_font_shape(f, px, vertical, &cp, 1, g, 1);
}

/* A column of vertical text, pen on the centre line at the top. Returns
 * the length in pixels. */
static int column(BookFont *f, Canvas *c, int px, int cx, int top, const uint32_t *cp, size_t n, uint32_t rgb)
{
    BookGlyph g[128];
    size_t m = book_font_shape(f, px, 1, cp, n, g, 128);
    int pen = 0;   /* 26.6, downwards */
    for (size_t i = 0; i < m; ++i) {
        book_font_draw(f, c, px, &g[i], cx, top + (pen + 32) / 64, rgb);
        pen -= g[i].y_advance;
    }
    return (pen + 32) / 64;
}

static size_t utf32(const char *s, uint32_t *out, size_t cap)
{
    const unsigned char *p = (const unsigned char *)s;
    size_t n = 0;
    while (*p && n < cap) {
        uint32_t c = *p++;
        int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        if (more) c &= 0x3f >> more;
        while (more-- && *p) c = c << 6 | (*p++ & 0x3f);
        out[n++] = c;
    }
    return n;
}

static void write_bmp(const char *path)
{
    /* 8 x 4, 24-bit: left half red, right half blue. */
    unsigned char h[54] = {'B', 'M'};
    int w = 8, hh = 4, row = w * 3, size = 54 + row * hh;
    h[2] = (unsigned char)size; h[10] = 54; h[14] = 40; h[18] = (unsigned char)w; h[22] = (unsigned char)hh;
    h[26] = 1; h[28] = 24;
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(h, 1, 54, f);
    for (int y = 0; y < hh; ++y)
        for (int x = 0; x < w; ++x) {
            unsigned char bgr[3] = {x < 4 ? 0 : 255, 0, x < 4 ? 255 : 0};
            fwrite(bgr, 1, 3, f);
        }
    fclose(f);
}

int main(int argc, char **argv)
{
    if (argc != 3) { fprintf(stderr, "usage: %s FONT OUTDIR\n", argv[0]); return 2; }
    const char *font = argv[1], *outdir = argv[2];
    if (access(font, R_OK)) { printf("FAIL font: %s is not there\n", font); return 1; }
    Canvas *c = malloc(sizeof(Canvas));
    if (!c) return 2;
    c->w = 1024; c->h = 600;
    char err[512];

    /* ---- opening ---- */
    BookFont *f = NULL;
    err[0] = 0;
    CHECK("open-missing", book_font_open(NULL, &f, err, sizeof err) == -1 && !f &&
          !strcmp(err, "フォントが見つかりません（fonts-noto-cjk を入れてください）"), "%s", err);
    err[0] = 0;
    CHECK("open-bad-path", book_font_open("/nonexistent/x.ttc", &f, err, sizeof err) == -1 && strstr(err, "fonts-noto-cjk"), "%s", err);
    book_font_set_path(font);
    CHECK("default-path-setting", book_font_default_path() && !strcmp(book_font_default_path(), font), "%s",
          book_font_default_path() ? book_font_default_path() : "(null)");
    book_font_set_path(NULL);
    if (book_font_open(font, &f, err, sizeof err)) { printf("FAIL open: %s\n", err); return 1; }
    printf("ok open\n");

    /* ---- vertical glyphs: the font's own (vert/vrt2), not the horizontal ones ---- */
    static const char *const vert[] = {"ー", "っ", "ゃ", "、", "。", "（", "）", "「", "」", "…", "—"};
    for (size_t i = 0; i < sizeof vert / sizeof vert[0]; ++i) {
        uint32_t cp = 0;
        utf32(vert[i], &cp, 1);
        BookGlyph h, v;
        int ok = one(f, 20, 0, cp, &h) == 1 && one(f, 20, 1, cp, &v) == 1;
        char name[64];
        snprintf(name, sizeof name, "vertical-form %s U+%04X", vert[i], (unsigned)cp);
        CHECK(name, ok && h.glyph != v.glyph && v.glyph != 0, "horizontal %u vertical %u", (unsigned)h.glyph, (unsigned)v.glyph);
    }
    {
        BookGlyph h, v;
        one(f, 20, 0, 0x56fd, &h); one(f, 20, 1, 0x56fd, &v);
        CHECK("upright 国 keeps its glyph", h.glyph == v.glyph && h.glyph, "%u %u", (unsigned)h.glyph, (unsigned)v.glyph);
        CHECK("vertical advance is one em downwards", v.y_advance == -20 * 64 && v.x_advance == 0, "x %d y %d", v.x_advance, v.y_advance);
    }

    /* ---- where the ink lands (vertical, px 20, pen (100, 100)) ---- */
    const int px = 20, cx = 100, top = 100;
    FDRect cell = {cx - 20, top - 10, 40, 40};
    struct { uint32_t cp; const char *name; } probe[] = {{0x56fd, "国"}, {0x3002, "。"}, {0x30fc, "ー"}, {0x3063, "っ"}};
    for (size_t i = 0; i < sizeof probe / sizeof probe[0]; ++i) {
        canvas_clear(c, 0xffffff);
        BookGlyph g;
        one(f, px, 1, probe[i].cp, &g);
        book_font_draw(f, c, px, &g, cx, top, 0x000000);
        Box b = ink(c, cell);
        printf("ink %s: x %d..%d y %d..%d (pen %d,%d em %d)\n", probe[i].name, b.x0, b.x1, b.y0, b.y1, cx, top, px);
        double mx = (b.x0 + b.x1) / 2.0, my = (b.y0 + b.y1) / 2.0;
        char name[64];
        snprintf(name, sizeof name, "ink-position %s", probe[i].name);
        switch (probe[i].cp) {
        case 0x56fd:   /* centred on the column, inside the em box */
            CHECK(name, b.n && mx >= cx - 1.5 && mx <= cx + 1.5 && b.y0 >= top - 1 && b.y1 <= top + px + 1 &&
                  b.x0 >= cx - px / 2 - 1 && b.x1 <= cx + px / 2 + 1, "box %d..%d x %d..%d", b.x0, b.x1, b.y0, b.y1);
            break;
        case 0x3002:   /* the upper right of the em box */
            CHECK(name, b.n && mx > cx && my < top + px / 2.0 && b.y0 >= top - 1, "centre %.1f,%.1f", mx, my);
            break;
        case 0x30fc:   /* a vertical stroke */
            CHECK(name, b.n && (b.y1 - b.y0) > 2 * (b.x1 - b.x0) && b.y0 >= top - 1 && b.y1 <= top + px + 1 &&
                  mx >= cx - 3 && mx <= cx + 3, "%dx%d", b.x1 - b.x0, b.y1 - b.y0);
            break;
        case 0x3063:   /* small: shifted to the upper right */
            CHECK(name, b.n && mx > cx && my < top + px / 2.0 + 1 && (b.x1 - b.x0) < px * 3 / 4, "centre %.1f,%.1f", mx, my);
            break;
        }
    }
    {   /* horizontal ー stays horizontal */
        canvas_clear(c, 0xffffff);
        BookGlyph g;
        one(f, px, 0, 0x30fc, &g);
        book_font_draw(f, c, px, &g, cx - 10, top + 16, 0x000000);
        Box b = ink(c, cell);
        CHECK("ink-position horizontal ー", b.n && (b.x1 - b.x0) > 2 * (b.y1 - b.y0), "%dx%d", b.x1 - b.x0, b.y1 - b.y0);
    }

    /* ---- the cache: many glyphs, several sizes, and the same pixels after ---- */
    canvas_clear(c, 0xffffff);
    BookGlyph kuni;
    one(f, px, 1, 0x56fd, &kuni);
    book_font_draw(f, c, px, &kuni, cx, top, 0x000000);
    unsigned char before[40 * 40 * 4];
    for (int y = 0; y < 40; ++y) memcpy(before + y * 160, CANVAS_PX(c, cell.x, cell.y + y), 160);
    for (int size = 16; size <= 24; size += 2)
        for (uint32_t cp = 0x4e00; cp < 0x4e00 + 700; ++cp) {
            BookGlyph g;
            if (one(f, size, 1, cp, &g)) book_font_draw(f, c, size, &g, 600, 300, 0x000000);
        }
    canvas_clear(c, 0xffffff);
    book_font_draw(f, c, px, &kuni, cx, top, 0x000000);
    int same = 1;
    for (int y = 0; y < 40; ++y) same &= !memcmp(before + y * 160, CANVAS_PX(c, cell.x, cell.y + y), 160);
    CHECK("cache-churn same pixels", same, "国 differs after 3500 other glyphs");

    /* ---- the pictures ---- */
    BookImage page_l, page_r, tab, spin, cover;
    err[0] = 0;
    int r1 = book_art_load("page_plain_left", &page_l, err, sizeof err);
    int r2 = book_art_load("page_plain_right", &page_r, err, sizeof err);
    CHECK("art-load pages", !r1 && !r2 && page_l.w == 379 && page_l.h == 600 && page_r.w == 379, "%s (%dx%d)", err, page_l.w, page_l.h);
    CHECK("art-load cover", !book_art_load("cover_blank", &cover, err, sizeof err) && cover.h == 600, "%s", err);
    CHECK("art-load spin", !book_art_load("spin", &spin, err, sizeof err) && spin.w == 20 && spin.h == 600, "%s", err);
    {
        const unsigned char *s = spin.rgba;
        int corner = s[3] == 0 && s[(19) * 4 + 3] == 0 && s[((size_t)599 * 20) * 4 + 3] == 0;
        int middle = s[((size_t)300 * 20 + 10) * 4 + 3] == 255;
        CHECK("spin transparent around, opaque ribbon", corner && middle, "corner %d middle %d", corner, middle);
    }
    for (int t = 1; t <= 5; ++t) {
        char name[16], cname[48];
        snprintf(name, sizeof name, "tab_%d", t);
        snprintf(cname, sizeof cname, "%s transparency", name);
        if (book_art_load(name, &tab, err, sizeof err)) { CHECK(cname, 0, "%s", err); continue; }
        const unsigned char *s = tab.rgba;
        int w = tab.w, h = tab.h;
        int corners = s[3] == 0 && s[(w - 1) * 4 + 3] == 0 && s[((size_t)(h - 1) * w) * 4 + 3] == 0 &&
                      s[((size_t)(h - 1) * w + w - 1) * 4 + 3] == 0;
        /* The heart on the right end: opaque magenta-like pink must stay. */
        int gem = 0, holes = 0;
        for (int y = h / 3; y < h * 2 / 3; ++y)
            for (int x = w - 14; x < w - 6; ++x) {
                const unsigned char *p = s + ((size_t)y * w + x) * 4;
                if (p[3] == 255 && p[0] > 180 && p[2] > 90 && p[1] < 120) ++gem;
                if (p[3] == 0) ++holes;
            }
        CHECK(cname, tab.w == 56 && tab.h == 28 && corners && gem >= 3 && holes == 0,
              "%dx%d corners %d gem %d holes %d", tab.w, tab.h, corners, gem, holes);
        book_image_free(&tab);
    }
    {   /* a missing and a broken picture */
        BookImage x;
        CHECK("art-missing", book_art_load("no_such_picture", &x, err, sizeof err) == -1 && !x.rgba && err[0], "%s", err);
        char dir[4096], path[4200];
        snprintf(dir, sizeof dir, "%s/badart", outdir);
        snprintf(path, sizeof path, "mkdir -p '%s'", dir);
        if (system(path)) return 2;
        snprintf(path, sizeof path, "%s/short.rgba", dir);
        FILE *b = fopen(path, "wb");
        if (b) { fwrite("FDBK\x10\0\0\0\x10\0\0\0abc", 1, 15, b); fclose(b); }
        char *saved = getenv("FDTP_BOOK_ART") ? strdup(getenv("FDTP_BOOK_ART")) : NULL;
        setenv("FDTP_BOOK_ART", dir, 1);
        CHECK("art-broken", book_art_load("short", &x, err, sizeof err) == -1 && !x.rgba, "%s", err);
        if (saved) { setenv("FDTP_BOOK_ART", saved, 1); free(saved); }
    }
    {   /* an illustration through img_load: fitted, opaque */
        char path[4200];
        snprintf(path, sizeof path, "%s/illust.bmp", outdir);
        write_bmp(path);
        BookImage im;
        int r = book_image_load(path, 4, 4, &im, err, sizeof err);
        int ok = !r && im.w == 4 && im.h == 2 && im.rgba[3] == 255 && im.rgba[0] > 200 && im.rgba[2] < 50 &&
                 im.rgba[3 * 4 + 2] > 200;
        CHECK("image-load fits and is opaque", ok, "r %d %dx%d %s", r, im.w, im.h, err);
        book_image_free(&im);
    }
    {   /* compositing: half alpha over white, gutter darkest at the fold */
        canvas_clear(c, 0xffffff);
        book_fill(c, (FDRect){10, 10, 4, 4}, 0x000000, 128);
        unsigned char *p = CANVAS_PX(c, 11, 11);
        CHECK("fill half alpha", p[0] >= 126 && p[0] <= 128, "%d", p[0]);
        book_gutter(c, 200, 0, 50);
        int fold = CANVAS_PX(c, 200, 20)[0], near = CANVAS_PX(c, 203, 20)[0], far = CANVAS_PX(c, 230, 20)[0],
            out = CANVAS_PX(c, 240, 20)[0];
        CHECK("gutter darker towards the fold", fold < near && near < far && far < 255 && out == 255,
              "fold %d near %d far %d out %d", fold, near, far, out);
        BookImage tinted;
        book_art_load("cover_blank", &tinted, err, sizeof err);
        book_image_tint(&tinted, 0x204080);
        /* The leather (deep red, not bright) turns blue; the gold stays. */
        int bluer = 0, total = 0, gold = 0, kept = 0;
        for (size_t i = 0; i < (size_t)cover.w * cover.h; i += 97) {
            const unsigned char *a = cover.rgba + i * 4, *b = tinted.rgba + i * 4;
            if (a[0] > a[1] + 80 && a[0] > a[2] + 60 && a[0] < 220) { ++total; bluer += b[2] > b[0]; }
            if (a[0] > 150 && a[1] > 110 && a[2] < 90 && a[0] - a[2] > 90 && a[1] - a[2] > 50) {
                ++gold; kept += abs(a[0] - b[0]) + abs(a[1] - b[1]) + abs(a[2] - b[2]) < 12;
            }
        }
        CHECK("tint turns the red leather", total > 100 && bluer * 10 > total * 9, "%d of %d", bluer, total);
        CHECK("tint keeps the gold", gold > 40 && kept * 20 > gold * 19, "%d of %d", kept, gold);
        book_image_free(&tinted);
        /* Kakuyomu's #EE2323 (bright): the leather keeps its value (a deep red,
         * not a pale salmon) and is not less saturated; black darkens it,
         * white does not lighten it. Means over the leather, value = max. */
        static const uint32_t tints[] = {0xEE2323, 0x101010, 0xFFFFFF};
        double mv[4] = {0}, ms[4] = {0};
        for (int t = 0; t < 4; ++t) {
            BookImage im;
            book_art_load("cover_blank", &im, err, sizeof err);
            if (t) book_image_tint(&im, tints[t - 1]);
            int count = 0;
            for (size_t i = 0; i < (size_t)cover.w * cover.h; i += 97) {
                const unsigned char *a = cover.rgba + i * 4, *b = im.rgba + i * 4;
                if (!(a[0] > a[1] + 80 && a[0] > a[2] + 60 && a[0] < 220)) continue;
                int mx = b[0] > b[1] ? (b[0] > b[2] ? b[0] : b[2]) : (b[1] > b[2] ? b[1] : b[2]);
                int mn = b[0] < b[1] ? (b[0] < b[2] ? b[0] : b[2]) : (b[1] < b[2] ? b[1] : b[2]);
                mv[t] += mx; ms[t] += mx ? (double)(mx - mn) / mx : 0; ++count;
            }
            if (count) { mv[t] /= count; ms[t] /= count; }
            book_image_free(&im);
        }
        CHECK("tint #EE2323 keeps the deep leather", mv[1] <= mv[0] * 1.03 && mv[1] >= mv[0] * 0.9 && ms[1] >= ms[0] * 0.98,
              "value %.1f (was %.1f), saturation %.2f (was %.2f)", mv[1], mv[0], ms[1], ms[0]);
        CHECK("tint black darkens, white does not lighten", mv[2] < mv[0] * 0.3 && mv[3] <= mv[0] * 1.03,
              "black %.1f white %.1f (was %.1f)", mv[2], mv[3], mv[0]);
    }

    /* ---- the sample: a spread with vertical text ---- */
    canvas_clear(c, 0x1a1512);
    book_blit(c, &page_l, 512 - page_l.w, 0);
    book_blit(c, &page_r, 512, 0);
    book_gutter(c, 512, 0, 600);
    static const char *const lines[] = {
        "「ちょっと待って……」と、彼女は言った。",
        "（ほんの一瞬――ためらった後で）",
        "コーヒーを飲もう、そう思った。",
        "ぱっと目が覚めて、窓をあけた。",
        "朝の光は、きっと昨日と同じ色だ。",
    };
    uint32_t cp[128];
    int colx = 512 + 379 - 70;
    for (size_t i = 0; i < sizeof lines / sizeof lines[0]; ++i, colx -= 35)
        column(f, c, px, colx, 70, cp, utf32(lines[i], cp, 128), 0x2a1a10);
    column(f, c, 24, 512 - 379 + 300, 70, cp, utf32("第一章　朝", cp, 128), 0x2a1a10);
    book_blit(c, &spin, 512 + 345, -200);
    for (int t = 1; t <= 5; ++t) {
        char name[16];
        snprintf(name, sizeof name, "tab_%d", t);
        if (!book_art_load(name, &tab, err, sizeof err)) { book_blit(c, &tab, 512 + 379 - 10, 90 + t * 70); book_image_free(&tab); }
    }
    book_blit_scaled(c, &cover, (FDRect){10, 440, 100, 150});
    int w = book_font_text(f, c, 16, 520, 576, "16 ドットの案内：← 前　→ 次", 0x2a1a10, -1);
    CHECK("ui text width", w > 100 && w == book_font_text_width(f, 16, "16 ドットの案内：← 前　→ 次"), "%d", w);
    char out[4200];
    snprintf(out, sizeof out, "%s/book-sample.ppm", outdir);
    CHECK("sample written", !canvas_write_ppm(c, out), "%s", out);

    book_image_free(&page_l); book_image_free(&page_r); book_image_free(&spin); book_image_free(&cover);
    book_font_close(f);
    free(c);
    return failed;
}
