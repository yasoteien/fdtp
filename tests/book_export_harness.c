// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* tests/check_book_export.py's harness: opens a book (src/book_src.c) and
 * exports it (src/book_export.c).
 *   book_export_harness SRC --md DEST            the Markdown file
 *   book_export_harness SRC --word DEST [--format] [--template T] [--ruby]
 *   book_export_harness SRC --doc [--format]     the manuscript's lines as JSON
 *   book_export_harness SRC --dest EXT           where an export would go
 *   book_export_harness SRC --dump               the blocks (kind, text, style) as JSON
 * --drafts includes Kakuyomu's drafts. Exit 0, or 1 with the error on stdout. */
#include "book_export.h"
#include "i18n.h"
#include "novel_docx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put_str(const char *s, size_t n)
{
    putchar('"');
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') printf("\\%c", c);
        else if (c < 0x20) printf("\\u%04x", c);
        else putchar(c);
    }
    putchar('"');
}
static void put_cps(const uint32_t *t, size_t n)
{
    putchar('"');
    for (size_t i = 0; i < n; ++i) {
        uint32_t c = t[i];
        if (c == '"' || c == '\\') printf("\\%c", (int)c);
        else if (c < 0x20) printf("\\u%04x", (unsigned)c);
        else if (c < 0x80) putchar((int)c);
        else if (c < 0x800) printf("%c%c", 0xc0 | (c >> 6), 0x80 | (c & 0x3f));
        else if (c < 0x10000) printf("%c%c%c", 0xe0 | (c >> 12), 0x80 | ((c >> 6) & 0x3f), 0x80 | (c & 0x3f));
        else printf("%c%c%c%c", 0xf0 | (c >> 18), 0x80 | ((c >> 12) & 0x3f), 0x80 | ((c >> 6) & 0x3f), 0x80 | (c & 0x3f));
    }
    putchar('"');
}

int main(int argc, char **argv)
{
    if (argc < 3) { fprintf(stderr, "usage: %s SRC (--md DEST | --word DEST | --doc | --dest EXT | --dump) [options]\n", argv[0]); return 2; }
    const char *md = NULL, *word = NULL, *ext = NULL, *template_path = NULL;
    int doc = 0, dump = 0, format = 0, ruby = 0;
    BookOptions opt = {0};
    for (int i = 2; i < argc; ++i) {
        if (!strcmp(argv[i], "--md") && i + 1 < argc) md = argv[++i];
        else if (!strcmp(argv[i], "--word") && i + 1 < argc) word = argv[++i];
        else if (!strcmp(argv[i], "--dest") && i + 1 < argc) ext = argv[++i];
        else if (!strcmp(argv[i], "--template") && i + 1 < argc) template_path = argv[++i];
        else if (!strcmp(argv[i], "--doc")) doc = 1;
        else if (!strcmp(argv[i], "--dump")) dump = 1;
        else if (!strcmp(argv[i], "--format")) format = 1;
        else if (!strcmp(argv[i], "--ruby")) ruby = 1;
        else if (!strcmp(argv[i], "--drafts")) opt.drafts = 1;
        else { fprintf(stderr, "unknown option %s\n", argv[i]); return 2; }
    }
    Book *bk = NULL;
    char err[512] = "";
    if (book_open(argv[1], &opt, 0, &bk, err, sizeof err)) {
        printf("{\"error\": ");
        put_str(err, strlen(err));
        printf("}\n");
        return 1;
    }
    int rules[NOVEL_FORMAT_COUNT];
    for (int i = 0; i < NOVEL_FORMAT_COUNT; ++i) rules[i] = novel_format_defaults[i];
    NFLog log = {0};
    int rc = 0;
    if (ext) {
        char *d = book_export_dest(bk, ext);
        printf("{\"dest\": ");
        put_str(d ? d : "", d ? strlen(d) : 0);
        printf("}\n");
        free(d);
    } else if (md) {
        rc = book_export_markdown_write(bk, md, err, sizeof err);
        printf("{\"ok\": %d, \"error\": ", !rc);
        put_str(err, strlen(err));
        printf("}\n");
    } else if (word) {
        rc = book_export_word(bk, format ? rules : NULL, &log, template_path, word, ruby, err, sizeof err);
        printf("{\"ok\": %d, \"changes\": %zu, \"error\": ", !rc, log.count);
        put_str(err, strlen(err));
        printf("}\n");
    } else if (doc) {
        NovelDoc d;
        novel_doc_init(&d);
        rc = book_export_doc(bk, format ? rules : NULL, &log, &d);
        printf("{\"changes\": %zu, \"lines\": [", log.count);
        for (size_t i = 0; !rc && i < d.count; ++i) {
            if (i) printf(",\n");
            put_str(d.lines[i].s, d.lines[i].len);
        }
        printf("]}\n");
        novel_doc_free(&d);
    } else if (dump) {
        for (size_t i = 0; i < bk->n; ++i) book_block_load(bk, i);
        printf("{\"title\": ");
        put_str(bk->title ? bk->title : "", bk->title ? strlen(bk->title) : 0);
        printf(", \"author\": ");
        put_str(bk->author ? bk->author : "", bk->author ? strlen(bk->author) : 0);
        printf(", \"has_color\": %d, \"color\": %u, \"cover\": ", bk->has_color, (unsigned)bk->color);
        put_str(bk->cover_path ? bk->cover_path : "", bk->cover_path ? strlen(bk->cover_path) : 0);
        printf(", \"blocks\": [");
        for (size_t i = 0; i < bk->n; ++i) {
            const Block *b = &bk->b[i];
            printf("%s\n[%d, ", i ? "," : "", (int)b->kind);
            put_cps(b->text, b->text ? b->len : 0);
            printf(", \"");
            for (size_t k = 0; b->text && k < b->len; ++k) printf("%02x", b->style ? b->style[k] & 0x1f : 0);
            printf("\", %d, %d, ", b->indent, (int)b->role);
            put_str(b->caption ? b->caption : "", b->caption ? strlen(b->caption) : 0);
            printf(", ");
            put_str(b->path ? b->path : "", b->path ? strlen(b->path) : 0);
            printf(", %zu]", b->src_line);
        }
        printf("]}\n");
    }
    nf_log_free(&log);
    book_close(bk);
    return rc ? 1 : 0;
}
