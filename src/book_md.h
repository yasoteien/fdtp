// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_BOOK_MD_H
#define FDTP_BOOK_MD_H
/* The book mode's line reader (docs/FDTP_装丁本_設計.md 3), used only by
 * book_src.c: Markdown (the table in docs/FDTP_装丁本_日記_構想.md
 * 「対応する書式」), the posting sites' front matter, Aozora Bunko notes and
 * CriticMarkup, line by line into the blocks of book_model.h. One line of
 * the source is one paragraph (lines are never joined). */
#include <stddef.h>
#include "book_model.h"
#include "novel_doc.h"

typedef struct {
    Book *bk;            /* blocks are appended here */
    const char *dir;     /* the directory of the source file (image paths), absolute */
    int front;           /* read the posting sites' front matter (【作品タイトル】 ...) */
    int src_file;        /* Kakuyomu: the episode number, else -1 */
    int draft;           /* Kakuyomu: the episode is not published */
    /* state */
    int indent;          /* Aozora ［＃ここから○字下げ］ */
    int title_done;      /* a BK_TITLE has been added */
    Book notes;          /* [^id]: definitions, moved to the end by book_md_finish */
    int fail;            /* out of memory */
} BookMd;

void book_md_init(BookMd *m, Book *bk, const char *dir, int front);
/* Reads lines [0, count); first_line is the 1-based line of lines[0] in the
 * source file. A <!-- --> comment may span lines (it must close within these
 * lines, otherwise "<!--" is ordinary text). 0, or -1 when out of memory. */
int book_md_lines(BookMd *m, const NLine *lines, size_t count, size_t first_line);
/* Appends the footnotes gathered so far (in the order written) and frees the
 * state. 0, or -1 when out of memory. */
int book_md_finish(BookMd *m);
/* As book_md_finish, the footnotes moved to notes instead (a Kakuyomu zip
 * gathers them over all episodes and adds them after the last one). */
int book_md_finish_into(BookMd *m, Book *notes);
/* Moves the blocks of src to the end of dst (src is emptied). 0, or -1. */
int book_move_blocks(Book *dst, Book *src);

/* Shared with book_src.c. */
/* UTF-8 to code points (malformed bytes become U+FFFD). Caller frees. */
uint32_t *book_utf8_decode(const char *s, size_t n, size_t *out_n);
/* Frees the blocks of bk (not bk itself) and empties it. */
void book_blocks_clear(Book *bk);
/* Adds a block with a style (style may be NULL; copied only when not all 0). */
Block *book_add_styled(Book *bk, BlockKind kind, const uint32_t *text, const uint8_t *style, size_t len);
/* Adds a block from UTF-8 text. */
Block *book_add_utf8(Book *bk, BlockKind kind, const char *s, size_t n);
#endif
