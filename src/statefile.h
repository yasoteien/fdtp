// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_STATEFILE_H
#define FDTP_STATEFILE_H
/* Small files of FDTP's own under ~/.fdtp: the novel editor's novel-state,
 * autosave and backups (noveledit.c), the book view's book-state
 * (bookview.c). Where they are, reading one whole, writing one through a
 * temporary file and rename (a reader never sees half a file). */
#include <stddef.h>

/* "a/b", malloc'd; NULL when out of memory. */
char *statefile_join(const char *a, const char *b);
/* Makes the directories above path (mode 0700); errors are ignored. */
void statefile_make_parents(const char *path);
/* $env when set and not empty, else $HOME/.fdtp/name; malloc'd. NULL
 * without HOME (or out of memory). */
char *statefile_home(const char *env, const char *name);
/* The whole file, NUL-terminated (*len without the NUL); malloc'd. NULL when
 * it cannot be opened or read, or grows past max bytes. */
char *statefile_read(const char *path, size_t *len, size_t max);
/* Writes path.tmp and renames it to path (the directories above are made
 * first). 0, or -1 (the temporary file is removed). */
int statefile_write(const char *path, const char *data, size_t n);
/* The Word template of the novel editor and the book view's export:
 * $FDTP_WORD_TEMPLATE, else ~/.fdtp/template/本文フォーマット.docx (or the
 * name of the user's own file, 本文フォ－マット.docx with U+FF0D). *missing
 * is set when neither exists (the export then uses the built-in template,
 * novel_docx.h). malloc'd; NULL without HOME or memory. */
char *statefile_word_template(int *missing);
#endif
