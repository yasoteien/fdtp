// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_BOOK_EXPORT_H
#define FDTP_BOOK_EXPORT_H
/* The book mode's exports (docs/FDTP_装丁本_設計.md 8; requirements
 * docs/FDTP_装丁本_日記_構想.md 13 and 「zip から Markdown の 1 本へ」):
 * a whole book, read by any of book_src.c's readers, as one Word file for a
 * publisher (the novel editor's novel_format and novel_docx), or as one
 * Markdown file that book_open reads back into the same book. The source
 * (a file, a Kakuyomu zip, the diary's files) is never written. */
#include <stddef.h>
#include "book_model.h"
#include "novel_doc.h"
#include "novel_format.h"

/* Where an export goes: beside the source, its name without the extension
 * (a Kakuyomu zip: without .zip; a diary, whose path is its Pomera_memo
 * directory: Pomera_memo_YEAR) and ext (".docx", ".md"). malloc'd; NULL
 * when out of memory. */
char *book_export_dest(const Book *bk, const char *ext);

/* The book as a manuscript, one paragraph a line: the title, the chapters
 * and the episodes are lines of their own; a scene break is two empty lines
 * (so that the manuscript form keeps one); a title given only in the YAML
 * front matter heads the text; the footnotes come last as
 * 「注ID　text」; the author, the synopsis, BK_META, the pictures and page
 * breaks are left out. The text is as written (ruby notation kept), the
 * style marks (bold, emphasis dots, CriticMarkup) dropped. With rules
 * (NOVEL_FORMAT_COUNT 0/1, may be NULL): the editor's 出版社の書式に整形 —
 * novel_format_line on every line (a heading as a header line: the rules
 * 1-5 only, so it is not indented), then with NF_BLANK novel_form_manuscript;
 * the changes go to log (may be NULL). Diary days not loaded yet are loaded
 * (book_block_load). 0, or -1 when out of memory. */
/* The line between Kakuyomu episodes in the Word export (BOOK_EPISODE_MARK):
 * a mark (default ◇), "TITLE" to keep the episode titles, "" for a blank line. */
void book_export_set_episode_mark(const char *mark);
int book_export_doc(Book *bk, const int *rules, NFLog *log, NovelDoc *out);

/* book_export_doc, then novel_docx_write to dest (template_path NULL: the
 * built-in template; ruby: NOVEL_WORD_RUBY). 0, or -1 with a Japanese
 * message in err. */
int book_export_word(Book *bk, const int *rules, NFLog *log, const char *template_path, const char *dest, int ruby,
                     char *err, size_t errlen);

/* The book as one Markdown file for dest (paths of pictures and the cover
 * relative to dest's directory): a YAML front matter (title, author,
 * cover-image), then one line a block — # title, ## chapter, ### episode,
 * paragraphs as written with **bold**, *emphasis*, {++ ++} and {-- --},
 * > quotes, *** scene breaks, ![caption](path), [^id]: notes, Aozora notes
 * for indents, page breaks and tate-chu-yoko; the characters that would be
 * read as marks escaped with a backslash. Kakuyomu's about.txt goes as it
 * is into <!-- kakuyomu:about ... --> after the title, each episode's fields
 * into one line <!-- kakuyomu:episode file=NAME 項目=値 ... --> after its
 * heading; a diary day gets <!-- pomera:diary file=YYYYMMDD.txt -->. No
 * empty line is added (an empty line is an empty paragraph). Diary days are
 * loaded. malloc'd, *len bytes (NUL-terminated); NULL when out of memory. */
char *book_export_markdown(Book *bk, const char *dest, size_t *len);
/* book_export_markdown written to dest (through a temporary file). dest
 * must not be the source. 0, or -1 with a Japanese message in err. */
int book_export_markdown_write(Book *bk, const char *dest, char *err, size_t errlen);
#endif
