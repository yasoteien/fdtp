// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_BOOK_LAYOUT_H
#define FDTP_BOOK_LAYOUT_H
/* The book mode's layout (docs/FDTP_装丁本_設計.md 5): a Book is cut into
 * pages for one geometry (font size, orientation). Line breaks and page
 * breaks are found by counting (full-width advance = the font size; ruby,
 * tate-chu-yoko and kinsoku decided by counts), without shaping; shaping and
 * drawing happen only for the pages on screen. The whole book is paginated
 * at once (Now Loading while it runs, never a partial book).
 * Page 0 is the cover, alone. After it the pages pair into spreads (1, 2),
 * (3, 4) ...: the odd page is the first side of its spread in reading order,
 * the right page of a vertical book (opening right to left), the left page
 * of a horizontal one (left to right); see book_page_is_right.
 * Page ranges (BookPage start, end): PG_TEXT, PG_BLURB and PG_FOOTNOTES hold
 * the text they show. From the first page of the body on (the first
 * PG_CHAPTER, PG_TEXT, PG_IMAGE or PG_FOOTNOTES) the ranges follow each other
 * and never go back: PG_CHAPTER covers its block, pages without text
 * (PG_IMAGE, PG_SPREAD, PG_BLANK) an empty range where they stand. The front
 * matter (cover, blank, frontispieces, title, blurb) comes in the order of a
 * book, not of the blocks: its PG_FRONT, PG_SPREAD and PG_TITLE are found by
 * their block, PG_BLURB by its range. */
#include <stddef.h>
#include <stdint.h>
#include "book_model.h"
#include "book_font.h"
#include "canvas.h"

typedef struct {
    int vertical;       /* 1: vertical, columns right to left */
    int px;             /* body font size: 16, 18, 20 (default), 22, 24 */
    int page_w, page_h; /* one page: 379 x 600 on the Pomera */
    FDRect box;         /* the text box inside a right page (vertical) / left page (horizontal),
                           page-relative; the facing page uses the mirror image */
} BookGeometry;

/* Heading sizes: one step (2 dots) above the body; the title larger. */
#define BOOK_HEADING_PX(px) ((px) + 2)
#define BOOK_TITLE_PX(px) ((px) + 12)
#define BOOK_RUBY_PX(px) ((px) / 2)
#define BOOK_LINE_PITCH(px) ((px) * 7 / 4)   /* a column (vertical) / line (horizontal) with room for ruby */

typedef enum {
    PG_COVER,     /* the cover (always page 0, alone; the book opens on it) */
    PG_BLANK,     /* an empty page (the other side of the cover, before a left-page illustration) */
    PG_FRONT,     /* a one-page frontispiece (an image before the first chapter) */
    PG_SPREAD,    /* half of a "見開き" frontispiece: image_side 0 left half, 1 right half */
    PG_TITLE,     /* the title page: title, author */
    PG_BLURB,     /* catch copy and synopsis */
    PG_CHAPTER,   /* a chapter opening (the decorated paper, the chapter name) */
    PG_TEXT,      /* body text from (block, ch) to (end_block, end_ch) */
    PG_IMAGE,     /* an illustration page (vertical: always a left page) */
    PG_FOOTNOTES  /* the notes at the end */
} BookPageKind;

typedef struct {
    BookPageKind kind;
    BookPos start, end;     /* PG_TEXT / PG_BLURB / PG_FOOTNOTES: [start, end) in blocks and code
                               points (the other pages: see the note at the top) */
    size_t block;           /* PG_CHAPTER / PG_IMAGE / PG_FRONT / PG_SPREAD: the block */
    int image_side;         /* PG_SPREAD */
    size_t lines;           /* PG_TEXT: lines (columns) used, for the drawing */
} BookPage;

typedef struct {
    BookPage *p;
    size_t n, cap;
    BookGeometry g;
} BookPages;

/* Paginates the whole book. Diary days not loaded yet are loaded (book_block_load).
 * 0 on success, -1 when out of memory. Measured on the Pomera (15 万字): see
 * docs/FDTP_装丁本_設計.md 5. */
int book_paginate(Book *bk, const BookGeometry *g, BookPages *out);
void book_pages_free(BookPages *p);
/* 1 when page is the right page of its spread (page 0, the cover: 1).
 * Vertical: the odd pages; horizontal: the even pages from 2. */
int book_page_is_right(const BookGeometry *g, size_t page);
/* The page holding pos (the first page whose range contains it). */
size_t book_pages_find(const BookPages *p, BookPos pos);
/* The page where block i begins (a heading: its chapter page or the text page). */
size_t book_pages_block(const BookPages *p, size_t block);
/* Draws one page with its top left at (x, y): the text, ruby, emphasis dots,
 * headings, scene breaks, CriticMarkup marks (ST_INS red underline, ST_DEL
 * red strike) and the illustration. The paper is drawn by the caller. ink is
 * the text colour. right: the page is the right page of its spread (mirrors
 * the text box). */
void book_draw_page(Canvas *c, Book *bk, BookFont *f, const BookPages *pages, size_t page,
                    int x, int y, int right, uint32_t ink);
/* A tint of rgb (alpha 0 .. 255) under the text of [from, to) for the
 * pages drawn next (the sentence read aloud); from == to: none. */
void book_draw_highlight(BookPos from, BookPos to, uint32_t rgb, int alpha);
/* Where a title of two lines is cut, by the rule of the title page
 * (draw_centred's split_two: near the middle, after a particle, a comma, or
 * where the kind of character changes; never inside a word): the code point
 * that begins the second line. 0 when the n code points fit on one line of
 * along px at px, need more than two, or have no place to cut where both
 * lines fit (the caller tries a smaller size). For the cover (bookview.c). */
size_t book_title_split(const uint32_t *cp, size_t n, int px, int vertical, int along);
#endif
