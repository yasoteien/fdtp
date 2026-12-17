// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#define _XOPEN_SOURCE 700
/* Small files of FDTP's own under ~/.fdtp (statefile.h). Taken out of
 * noveledit.c unchanged (home_file, read_all, write_file) so that the book
 * view (bookview.c) shares them. */
#include "statefile.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

char *statefile_join(const char *a, const char *b)
{
    size_t n = strlen(a) + strlen(b) + 2;
    char *p = malloc(n);
    if (p) snprintf(p, n, "%s/%s", a, b);
    return p;
}
void statefile_make_parents(const char *path)
{
    char buffer[PATH_MAX];
    if (strlen(path) >= sizeof(buffer)) return;
    strcpy(buffer, path);
    for (char *p = buffer + 1; *p; ++p)
        if (*p == '/') { *p = 0; mkdir(buffer, 0700); *p = '/'; }
}
char *statefile_home(const char *env, const char *name)
{
    const char *set = getenv(env);
    if (set && *set) return strdup(set);
    const char *home = getenv("HOME");
    if (!home || !*home) return NULL;
    char *dir = statefile_join(home, ".fdtp");
    char *p = dir ? statefile_join(dir, name) : NULL;
    free(dir);
    return p;
}
char *statefile_read(const char *path, size_t *len, size_t max)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 4096, n = 0;
    char *p = malloc(cap);
    while (p) {
        size_t got = fread(p + n, 1, cap - n - 1, f);
        n += got;
        if (got == 0) break;
        if (n + 1 == cap) {
            if (cap > max) { free(p); p = NULL; break; }
            char *q = realloc(p, cap * 2);
            if (!q) { free(p); p = NULL; break; }
            p = q; cap *= 2;
        }
    }
    if (p && ferror(f)) { free(p); p = NULL; }
    fclose(f);
    if (p) { p[n] = 0; *len = n; }
    return p;
}
int statefile_write(const char *path, const char *data, size_t n)
{
    statefile_make_parents(path);
    size_t pl = strlen(path);
    char *tmp = malloc(pl + 8);
    if (!tmp) return -1;
    snprintf(tmp, pl + 8, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    int rc = -1;
    if (f) {
        rc = fwrite(data, 1, n, f) == n ? 0 : -1;
        if (fclose(f)) rc = -1;
        if (!rc) rc = rename(tmp, path);
        if (rc) unlink(tmp);
    }
    free(tmp);
    return rc;
}

char *statefile_word_template(int *missing)
{
    const char *set = getenv("FDTP_WORD_TEMPLATE");
    struct stat st;
    *missing = 0;
    if (set && *set) {
        *missing = stat(set, &st) != 0;
        return strdup(set);
    }
    char *first = statefile_home("FDTP_WORD_TEMPLATE", "template/本文フォーマット.docx"); /* i18n:keep */
    if (!first || !stat(first, &st)) return first;
    char *second = statefile_home("FDTP_WORD_TEMPLATE", "template/本文フォ－マット.docx"); /* i18n:keep */
    if (second && !stat(second, &st)) { free(first); return second; }
    free(second);
    *missing = 1;
    return first;
}
