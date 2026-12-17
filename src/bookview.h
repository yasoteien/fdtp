// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_BOOKVIEW_H
#define FDTP_BOOKVIEW_H
/* The book mode's screen (docs/FDTP_装丁本_設計.md 6, 7): a text or Markdown
 * file, a Kakuyomu export zip or the Pomera's diary shown as a bound book
 * (the cover, spreads on the paper, the table of contents and the keys in
 * the column at the right, bookmarks). A pixel screen (pixel = 1).
 *
 * Opening reads the book and the font; the pages are cut after one frame of
 * 「Now Loading…」 has been drawn (and again after the font size or the
 * orientation changed), never showing a partial book. The place, the
 * bookmarks, the orientation and the size are kept per book in
 * ~/.fdtp/book-state ($FDTP_BOOK_STATE), written when the book is closed
 * and 2 seconds after the last change (not on every key).
 *
 * x exports the whole book beside its source (book_export.h): Word for a
 * publisher (after y/n for the publisher format) or one Markdown file (not
 * for a Markdown book); an existing file is asked about. e opens the novel
 * editor (noveledit.h) at the source line of the spread's first character
 * (a diary: that day's file, kept UTF-8 with BOM and CRLF; a Kakuyomu zip:
 * a box saying to export it to Markdown first); when the editor closes the
 * book is read and cut again and the place and the bookmarks are found by
 * their lines. A diary opened at Pomera_memo with two years or more shows
 * its bookshelf first (← →, Enter; Esc in the book comes back to it); a
 * diary's table of contents is a month's calendar (←→↑↓ F1 F2 F5 Enter).
 *
 * Test hooks: $FDTP_BOOK_FONT is the font file, used alone (missing: the
 * error box, no search); $FDTP_BOOK_DEBUG names a file that gets one line
 * of JSON per drawing (the spread, the pages' ranges, the mode, the marks). */
#include "screen.h"

/* NULL after an information box (not a book: 「本として開けません」; no
 * font; a file that cannot be read). path: a file, zip or directory
 * (book_detect). */
Screen *bookview_create(App *app, const char *path);
#endif
