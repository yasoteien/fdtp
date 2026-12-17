// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_BOOK_ART_H
#define FDTP_BOOK_ART_H
/* The book mode's pictures (docs/FDTP_装丁本_設計.md 9): the paper, the
 * covers and the bookmarks, made at the Pomera's size by tools/gen_book_art.py
 * and shipped as raw RGBA (book/art/NAME.rgba: the 4 bytes "FDBK", width and
 * height as 32-bit little endian, then w*h*4 bytes, straight alpha).
 * Illustrations from a book are read with img_load. */
#include <stddef.h>
#include <stdint.h>
#include "canvas.h"

typedef struct { int w, h; unsigned char *rgba; } BookImage;  /* straight alpha */

/* The art directory: $FDTP_BOOK_ART, else /usr/share/fdtp/book, else
 * share/fdtp/book above the executable's directory (make install with
 * another PREFIX; tools/deploy.sh's ~/.fdtp), else data/book/art beside the
 * executable's directory (a build of the public tree), else book/art there
 * (a build of this tree). */
const char *book_art_dir(void);
/* Loads NAME.rgba from the art directory (e.g. "page_plain_left"). 0 / -1. */
int book_art_load(const char *name, BookImage *out, char *err, size_t errlen);
/* Loads an illustration (whatever img_load reads) to fit max_w x max_h,
 * keeping the aspect; alpha 255. 0 / -1. */
int book_image_load(const char *path, int max_w, int max_h, BookImage *out, char *err, size_t errlen);
void book_image_free(BookImage *im);

/* Draws im with its top left at (x, y), alpha blended, clipped to the canvas. */
void book_blit(Canvas *c, const BookImage *im, int x, int y);
/* Draws im scaled (area average) into dst, alpha blended, clipped. */
void book_blit_scaled(Canvas *c, const BookImage *im, FDRect dst);
/* Fills r with rgb at alpha 0..255, clipped. */
void book_fill(Canvas *c, FDRect r, uint32_t rgb, int alpha);
/* The fold of an open book at x, h tall from y: a shadow 34 dots to each
 * side, darker towards the fold (quadratic, at most 32 %), and a 2-dot dark
 * line on the fold (the mock the user accepted on 2026-12-17). */
void book_gutter(Canvas *c, int x, int y, int h);
/* Turns the hue of im's saturated red parts towards rgb (the cover colour);
 * the gold and the paper keep their colour. */
void book_image_tint(BookImage *im, uint32_t rgb);
#endif
