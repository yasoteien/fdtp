// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_BOOK_FONT_H
#define FDTP_BOOK_FONT_H
/* The book mode's outline font (docs/FDTP_装丁本_設計.md 4): FreeType draws,
 * HarfBuzz shapes. Vertical text is shaped top to bottom with the font's own
 * vertical glyphs (vert/vrt2), not by substitution and rotation. The Pomera:
 * Noto Serif CJK JP Bold from fonts-noto-cjk; the Mac (FDTM): Hiragino Mincho. */
#include <stddef.h>
#include <stdint.h>
#include "canvas.h"

typedef struct BookFont BookFont;

typedef struct {
    uint32_t glyph;            /* glyph index */
    uint32_t cluster;          /* index of the code point it came from */
    int x_advance, y_advance;  /* 26.6 fixed point, as HarfBuzz gives them (vertical: y_advance < 0) */
    int x_offset, y_offset;    /* 26.6 */
} BookGlyph;

/* The default path: BOOK_FONT in ~/.fdtprc (book_font_set_path), then
 * /usr/share/fonts/opentype/noto/NotoSerifCJK-Bold.ttc, then on macOS
 * /System/Library/Fonts/ヒラギノ明朝 ProN.ttc. NULL when none exists. */
const char *book_font_default_path(void);
void book_font_set_path(const char *path);   /* NULL or "": back to the search */
/* Opens a font file (a .ttc: the Japanese face is chosen by its name, "JP"
 * for Noto). 0 / -1 with a Japanese message in err ("フォントが見つかりません
 * （fonts-noto-cjk を入れてください）" when path is NULL or missing). */
int book_font_open(const char *path, BookFont **out, char *err, size_t errlen);
void book_font_close(BookFont *f);
/* Shapes n code points at px pixels per em. vertical: top to bottom (TTB),
 * else left to right. Returns the glyph count (at most cap; more is cut). */
size_t book_font_shape(BookFont *f, int px, int vertical, const uint32_t *cp, size_t n,
                       BookGlyph *out, size_t cap);
/* Draws one shaped glyph, alpha blended in rgb. Horizontal: (x, y) is the pen
 * on the baseline. Vertical: (x, y) is the pen on the column's centre line at
 * the top of the em box (the vertical origin is applied inside). The offsets
 * of g are applied inside. Bitmaps are cached per (px, glyph), bounded. */
void book_font_draw(BookFont *f, Canvas *c, int px, const BookGlyph *g, int x, int y, uint32_t rgb);
/* One line of UTF-8 for the UI (margins, the key guide, headings drawn
 * across): horizontal, (x, y) the top left of the line box; stops before
 * max_width (-1: no limit). Returns the width drawn. */
int book_font_text(BookFont *f, Canvas *c, int px, int x, int y, const char *utf8, uint32_t rgb, int max_width);
int book_font_text_width(BookFont *f, int px, const char *utf8);
#endif
