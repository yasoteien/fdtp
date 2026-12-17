// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_BOOK_MODEL_H
#define FDTP_BOOK_MODEL_H
/* The book mode's model (docs/FDTP_装丁本_設計.md 2): a book is a list of
 * blocks. Every source (Markdown, a Kakuyomu export zip, the Pomera's diary)
 * is read into this shape; layout, the view and the exports look only at it.
 * Requirements: docs/FDTP_装丁本_日記_構想.md. */
#include <stddef.h>
#include <stdint.h>

typedef enum {
    BK_TITLE,      /* # : the book's title (title page) */
    BK_AUTHOR,     /* the author's name (title page) */
    BK_BLURB,      /* catch copy / synopsis (a page of its own before the body) */
    BK_CHAPTER,    /* ## (Kakuyomu: § in the about.txt table of contents) */
    BK_EPISODE,    /* ### (Kakuyomu: one episode file; diary: one day) */
    BK_PARA,       /* one line of the source = one paragraph */
    BK_SCENE,      /* ---, ***, ___ alone on a line: a scene break */
    BK_QUOTE,      /* > a quotation paragraph */
    BK_IMAGE,      /* ![caption](path "title"); see BookImageRole */
    BK_FOOTNOTE,   /* [^id]: text, gathered at the end of the book */
    BK_PAGEBREAK,  /* ［＃改ページ］ */
    BK_META        /* <!-- ... --> and Kakuyomu's fields: never shown, kept for the exports */
} BlockKind;

typedef enum {
    IMG_INLINE,    /* in the body: vertical, the spread's left page; horizontal, where written.
                      Before the first chapter: a one-page frontispiece */
    IMG_SPREAD     /* title "見開き": a frontispiece over the whole spread */
} BookImageRole;

/* Style marks, one byte per code point of a block's text. */
enum {
    ST_BOLD = 1,   /* **bold** */
    ST_DOT = 2,    /* *emphasis*, _emphasis_, ［＃「…」に傍点］ (《《》》 stays as notation) */
    ST_INS = 4,    /* CriticMarkup {++insert++} */
    ST_DEL = 8,    /* CriticMarkup {--delete--} */
    ST_TCY = 16    /* ［＃「…」は縦中横］ */
};

typedef struct {
    BlockKind kind;
    uint32_t *text;     /* code points, the inline Markdown marks removed; ruby/emphasis notation
                           (｜親《ルビ》 etc.) kept as written for novel_ruby_parse. NULL while a
                           diary day is not loaded yet (book_block_load). */
    size_t len;
    uint8_t *style;     /* len bytes of ST_* (NULL: all 0) */
    char *path;         /* BK_IMAGE: absolute path; a diary day's BK_EPISODE and BK_PARA: its
                           file (YYYYMMDD.txt; book_diary_find reads the date from it). A block
                           is lazy (not loaded) when it is a BK_PARA with path and text NULL. */
    char *caption;      /* BK_IMAGE: the alt text, UTF-8 (may be empty); BK_FOOTNOTE: the id
                           of [^id]: (text is the note without "[^id]:") */
    BookImageRole role; /* BK_IMAGE */
    int indent;         /* Aozora ［＃ここから○字下げ］ / ［＃○字下げ］: characters */
    int draft;          /* Kakuyomu: the episode is not published */
    int src_file;       /* Kakuyomu: the episode number (episode_NNNN), else -1 */
    size_t src_line;    /* 1-based line in the source file (the editor jump, the exports) */
} Block;

typedef enum { BOOK_MARKDOWN, BOOK_KAKUYOMU, BOOK_DIARY } BookSource;

typedef struct {
    Block *b;
    size_t n, cap;
    char *title, *author, *catch_copy; /* UTF-8, may be NULL */
    uint32_t color;                    /* the cover colour 0xRRGGBB (Kakuyomu's イメージカラー) */
    int has_color;
    char *cover_path;                  /* the YAML front matter's cover-image (Pandoc's key), absolute,
                                          or NULL. Given: that picture IS the cover (it already carries
                                          the title; nothing is drawn on it). NULL: the leather cover
                                          with the title and author drawn in gold. */
    BookSource source;
    char *path;                        /* the file, zip or directory opened (absolute) */
    int year;                          /* BOOK_DIARY: the year shown */
} Book;

/* A place in the book that survives relayout (font size, orientation). */
typedef struct { size_t block, ch; } BookPos;

typedef struct {
    int drafts;        /* Kakuyomu: include draft episodes (BOOK_DRAFTS) */
} BookOptions;

/* book_src.c ----------------------------------------------------------- */
/* What path is: BOOK_KAKUYOMU (a zip with about.txt and episode_0001.txt),
 * BOOK_DIARY (a directory named Pomera_memo, or a YYYYMM directory holding
 * YYYYMMDD.txt), BOOK_MARKDOWN (any other regular file), or -1. A path
 * that does not exist but ends in Pomera_memo is BOOK_DIARY (no days). A zip
 * that is not Kakuyomu's is -1. */
int book_detect(const char *path);
/* Opens a book. 0 on success; -1 with a Japanese message in err. A diary
 * directory opens as one year (year 0: the latest year that has days).
 * A diary with no days at all (no Pomera_memo, empty, or only empty month
 * directories) is not an error: the book has the title and one BK_PARA
 * telling how to write one (docs/FDTP_装丁本_設計.md 3). */
int book_open(const char *path, const BookOptions *opt, int year, Book **out, char *err, size_t errlen);
/* The years a diary directory has, newest first. Returns the count. */
size_t book_diary_years(const char *path, int *years, size_t max);
/* As book_diary_years, with the number of written days of each year in
 * days (the diary's bookshelf, bookview.c). */
size_t book_diary_shelf(const char *path, int *years, size_t *days, size_t max);
/* A diary: the block index of the day (BK_EPISODE) on y-m-d, or of the
 * nearest written day after it (*exact 0), else before it; (size_t)-1 when
 * the book has no days. */
size_t book_diary_find(const Book *bk, int y, int m, int d, int *exact);
/* Loads a lazy block's text (a diary day). 0 on success, -1 on failure
 * (the block then holds an error line instead). A day of k lines becomes k
 * BK_PARA: block i holds the first line and k - 1 blocks are inserted right
 * after it, so later indices (and book_diary_find's results, and Block
 * pointers) move by bk->n's growth; an empty day is one empty BK_PARA. Each
 * loaded line keeps path and has a non-NULL text (len may be 0), so a block
 * is never read twice. Not lazy: 0 and nothing changes. */
int book_block_load(Book *bk, size_t i);
void book_close(Book *bk);
/* Appends a block (used by the readers and the tests). The text is copied
 * (text may be NULL with len 0); the block's text is never NULL (an empty
 * array for len 0) and src_file is -1. Returns the block, NULL when out of
 * memory. */
Block *book_add(Book *bk, BlockKind kind, const uint32_t *text, size_t len);
#endif
