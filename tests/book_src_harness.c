// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* tests/check_book_src.py's harness: opens a book (src/book_src.c) and
 * writes it as JSON on stdout.
 *   book_src_harness PATH [--drafts] [--year Y] [--load-all] [--summary]
 *                         [--find Y M D]... [--years] [--detect]
 * --summary leaves the blocks out (counts and characters only). */
#include "book_model.h"
#include "i18n.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void put_cp(uint32_t c)
{
    if (c == '"' || c == '\\') printf("\\%c", (int)c);
    else if (c < 0x20) printf("\\u%04x", (unsigned)c);
    else if (c < 0x80) putchar((int)c);
    else if (c < 0x800) printf("%c%c", 0xc0 | (c >> 6), 0x80 | (c & 0x3f));
    else if (c < 0x10000) printf("%c%c%c", 0xe0 | (c >> 12), 0x80 | ((c >> 6) & 0x3f), 0x80 | (c & 0x3f));
    else printf("%c%c%c%c", 0xf0 | (c >> 18), 0x80 | ((c >> 12) & 0x3f), 0x80 | ((c >> 6) & 0x3f), 0x80 | (c & 0x3f));
}
static void put_str(const char *s)
{
    if (!s) { printf("null"); return; }
    putchar('"');
    for (; *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') printf("\\%c", c);
        else if (c < 0x20) printf("\\u%04x", c);
        else putchar(c);
    }
    putchar('"');
}
static const char *kind_name(BlockKind k)
{
    static const char *n[] = {"title", "author", "blurb", "chapter", "episode", "para", "scene", "quote",
                              "image", "footnote", "pagebreak", "meta"};
    return (unsigned)k < sizeof n / sizeof *n ? n[k] : "?";
}
static int space(uint32_t c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0x3000;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: %s PATH [options]\n", argv[0]); return 2; }
    BookOptions opt = {0};
    int year = 0, load_all = 0, summary = 0, years = 0, detect = 0;
    int finds[16][3];
    size_t nfind = 0;
    for (int i = 2; i < argc; ++i) {
        if (!strcmp(argv[i], "--drafts")) opt.drafts = 1;
        else if (!strcmp(argv[i], "--year") && i + 1 < argc) year = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--load-all")) load_all = 1;
        else if (!strcmp(argv[i], "--summary")) summary = 1;
        else if (!strcmp(argv[i], "--years")) years = 1;
        else if (!strcmp(argv[i], "--detect")) detect = 1;
        else if (!strcmp(argv[i], "--find") && i + 3 < argc && nfind < 16) {
            finds[nfind][0] = atoi(argv[i + 1]); finds[nfind][1] = atoi(argv[i + 2]); finds[nfind][2] = atoi(argv[i + 3]);
            ++nfind; i += 3;
        } else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    if (getenv("FDTP_LANGUAGE") && !strcmp(getenv("FDTP_LANGUAGE"), "en")) i18n_set(I18N_EN);
    if (detect) { printf("{\"detect\": %d}\n", book_detect(argv[1])); return 0; }
    if (years) {
        int ys[64];
        size_t n = book_diary_years(argv[1], ys, 64);
        printf("{\"years\": [");
        for (size_t i = 0; i < n; ++i) printf("%s%d", i ? ", " : "", ys[i]);
        printf("]}\n");
        return 0;
    }
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    Book *bk = NULL;
    char err[512] = "";
    if (book_open(argv[1], &opt, year, &bk, err, sizeof err)) {
        printf("{\"error\": ");
        put_str(err);
        printf("}\n");
        return 1;
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
    printf("{\"source\": %d, \"year\": %d, \"title\": ", (int)bk->source, bk->year);
    put_str(bk->title);
    printf(", \"author\": "); put_str(bk->author);
    printf(", \"catch_copy\": "); put_str(bk->catch_copy);
    printf(", \"cover_path\": "); put_str(bk->cover_path);
    printf(", \"path\": "); put_str(bk->path);
    printf(", \"has_color\": %d, \"color\": %u, \"ms\": %.2f", bk->has_color, (unsigned)bk->color, ms);
    int load_fail = 0;
    if (load_all) {
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (size_t i = 0; i < bk->n; ++i)
            if (book_block_load(bk, i)) ++load_fail;
        /* Loading twice changes nothing. */
        size_t n = bk->n;
        for (size_t i = 0; i < bk->n; ++i) book_block_load(bk, i);
        if (bk->n != n) ++load_fail;
        clock_gettime(CLOCK_MONOTONIC, &t1);
        printf(", \"load_ms\": %.2f", (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6);
    }
    printf(", \"load_fail\": %d", load_fail);
    /* Days found after --load-all when given (indices of the loaded book). */
    printf(", \"finds\": [");
    for (size_t i = 0; i < nfind; ++i) {
        int exact = 0;
        size_t at = book_diary_find(bk, finds[i][0], finds[i][1], finds[i][2], &exact);
        printf("%s{\"index\": %ld, \"exact\": %d, \"text\": ", i ? ", " : "", at == (size_t)-1 ? -1L : (long)at, exact);
        if (at == (size_t)-1) printf("null");
        else { putchar('"'); for (size_t k = 0; k < bk->b[at].len; ++k) put_cp(bk->b[at].text[k]); putchar('"'); }
        printf("}");
    }
    printf("]");
    size_t count[12] = {0}, chars[12] = {0};
    for (size_t i = 0; i < bk->n; ++i) {
        const Block *b = &bk->b[i];
        if ((unsigned)b->kind < 12) {
            ++count[b->kind];
            for (size_t k = 0; b->text && k < b->len; ++k) if (!space(b->text[k])) ++chars[b->kind];
        }
    }
    printf(", \"n\": %zu, \"count\": {", bk->n);
    for (int k = 0; k < 12; ++k) printf("%s\"%s\": %zu", k ? ", " : "", kind_name((BlockKind)k), count[k]);
    printf("}, \"chars\": {");
    for (int k = 0; k < 12; ++k) printf("%s\"%s\": %zu", k ? ", " : "", kind_name((BlockKind)k), chars[k]);
    printf("}");
    if (!summary) {
        printf(", \"blocks\": [");
        for (size_t i = 0; i < bk->n; ++i) {
            const Block *b = &bk->b[i];
            printf("%s\n{\"k\": \"%s\", \"text\": ", i ? "," : "", kind_name(b->kind));
            if (!b->text) printf("null");
            else { putchar('"'); for (size_t k = 0; k < b->len; ++k) put_cp(b->text[k]); putchar('"'); }
            printf(", \"style\": [");
            /* Runs: [start, length, mask]. */
            int first = 1;
            for (size_t k = 0; b->style && k < b->len;) {
                size_t e = k;
                while (e < b->len && b->style[e] == b->style[k]) ++e;
                if (b->style[k]) { printf("%s[%zu, %zu, %d]", first ? "" : ", ", k, e - k, b->style[k]); first = 0; }
                k = e;
            }
            printf("], \"path\": "); put_str(b->path);
            printf(", \"caption\": "); put_str(b->caption);
            printf(", \"role\": %d, \"indent\": %d, \"draft\": %d, \"file\": %d, \"line\": %zu}", (int)b->role, b->indent,
                   b->draft, b->src_file, b->src_line);
        }
        printf("]");
    }
    printf("}\n");
    book_close(bk);
    return 0;
}
