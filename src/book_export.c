// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#define _XOPEN_SOURCE 700
/* The book mode's exports (book_export.h, docs/FDTP_装丁本_設計.md 8). */
#include "book_export.h"
#include "book_md.h"
#include "i18n.h"
#include "novel_docx.h"
#include "statefile.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char episode_mark[64] = "\xe2\x97\x87";   /* ◇ */
void book_export_set_episode_mark(const char *mark)
{
    snprintf(episode_mark, sizeof episode_mark, "%s", mark ? mark : "");
}

/* ---- a growing string ------------------------------------------------------ */
typedef struct { char *p; size_t n, cap; int fail; } Buf;
static void put(Buf *b, const char *s, size_t n)
{
    if (b->fail) return;
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->n + n + 1) cap *= 2;
        char *p = realloc(b->p, cap);
        if (!p) { b->fail = 1; return; }
        b->p = p; b->cap = cap;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}
static void puts_(Buf *b, const char *s) { put(b, s, strlen(s)); }
static void put_cp(Buf *b, uint32_t c)
{
    char o[4];
    size_t n;
    if (c < 0x80) { o[0] = (char)c; n = 1; }
    else if (c < 0x800) { o[0] = (char)(0xc0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); n = 2; }
    else if (c < 0x10000) { o[0] = (char)(0xe0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); n = 3; }
    else { o[0] = (char)(0xf0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63)); n = 4; }
    put(b, o, n);
}
static void put_cps(Buf *b, const uint32_t *t, size_t n)
{
    for (size_t i = 0; i < n; ++i) put_cp(b, t[i]);
}

static void load_all(Book *bk)
{
    /* A loaded day's lines are inserted after it and are not lazy. */
    for (size_t i = 0; i < bk->n; ++i) book_block_load(bk, i);
}

/* ---- where ------------------------------------------------------------------ */
char *book_export_dest(const Book *bk, const char *ext)
{
    const char *p = bk->path ? bk->path : "book";
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/') --n;
    Buf b = {0};
    if (bk->source == BOOK_DIARY) {
        char year[32];
        snprintf(year, sizeof year, "_%d", bk->year);
        put(&b, p, n);
        puts_(&b, year);
    } else {
        size_t s = n;
        while (s > 0 && p[s - 1] != '/') --s;
        size_t keep = n;
        for (size_t i = n; i > s + 1; --i)
            if (p[i - 1] == '.') { keep = i - 1; break; }
        put(&b, p, keep);
    }
    puts_(&b, ext);
    if (b.fail) { free(b.p); return NULL; }
    return b.p;
}

/* ---- Word ------------------------------------------------------------------- */
typedef struct { char **s; size_t *n; unsigned char *heading; size_t count, cap; int fail; } Lines;
static void line_add(Lines *L, const char *s, size_t n, int heading)
{
    if (L->fail) return;
    if (L->count == L->cap) {
        size_t cap = L->cap ? L->cap * 2 : 256;
        char **a = realloc(L->s, cap * sizeof *a);
        if (a) L->s = a;
        size_t *b = a ? realloc(L->n, cap * sizeof *b) : NULL;
        if (b) L->n = b;
        unsigned char *h = b ? realloc(L->heading, cap) : NULL;
        if (!h) { L->fail = 1; return; }
        L->heading = h; L->cap = cap;
    }
    char *c = malloc(n + 1);
    if (!c) { L->fail = 1; return; }
    memcpy(c, s, n);
    c[n] = 0;
    L->s[L->count] = c; L->n[L->count] = n; L->heading[L->count] = (unsigned char)heading;
    ++L->count;
}
static void line_cps(Lines *L, const uint32_t *t, size_t n, int heading)
{
    Buf b = {0};
    put(&b, "", 0);
    for (size_t i = 0; i < n; ++i) put_cp(&b, t[i] == '\n' || t[i] == '\r' ? ' ' : t[i]);
    if (b.fail) L->fail = 1;
    else line_add(L, b.p, b.n, heading);
    free(b.p);
}
static void lines_free(Lines *L)
{
    for (size_t i = 0; i < L->count; ++i) free(L->s[i]);
    free(L->s); free(L->n); free(L->heading);
}

int book_export_doc(Book *bk, const int *rules, NFLog *log, NovelDoc *out)
{
    load_all(bk);
    Lines L = {0};
    /* A title from the YAML front matter alone has no block: it heads the text. */
    int titled = 0;
    for (size_t i = 0; i < bk->n; ++i) titled |= bk->b[i].kind == BK_TITLE;
    if (!titled && bk->title && bk->title[0]) {
        size_t n;
        uint32_t *t = book_utf8_decode(bk->title, strlen(bk->title), &n);
        if (t) line_cps(&L, t, n, 1);
        else L.fail = 1;
        free(t);
    }
    for (size_t i = 0; i < bk->n && !L.fail; ++i) {
        const Block *b = &bk->b[i];
        switch (b->kind) {
        case BK_EPISODE:
            if (bk->source == BOOK_KAKUYOMU && strcmp(episode_mark, "TITLE")) {
                /* A manuscript for a publisher (the intent of the user's own
                 * scripts, head_cut.pl): no Web episode titles; the first
                 * episode of a chapter follows the chapter's heading, the
                 * others are set off by a mark line (BOOK_EPISODE_MARK,
                 * default ◇; empty: blank lines only. 2026-12-17). */
                size_t k = i;
                while (k > 0 && bk->b[k - 1].kind == BK_META) --k;
                int first = k == 0 || bk->b[k - 1].kind == BK_CHAPTER || bk->b[k - 1].kind == BK_TITLE ||
                            bk->b[k - 1].kind == BK_AUTHOR || bk->b[k - 1].kind == BK_BLURB;
                if (!first) {
                    line_add(&L, "", 0, 0);
                    if (episode_mark[0]) {
                        char m[3 + sizeof episode_mark];
                        int mn = snprintf(m, sizeof m, "\xe3\x80\x80%s", episode_mark);   /* 　◇ */
                        line_add(&L, m, (size_t)mn, 0);
                    }
                    line_add(&L, "", 0, 0);
                }
                break;
            }
            line_cps(&L, b->text, b->len, 1);
            break;
        case BK_TITLE: case BK_CHAPTER:
            line_cps(&L, b->text, b->len, 1);
            break;
        case BK_PARA: case BK_QUOTE:
            line_cps(&L, b->text, b->len, 0);
            break;
        case BK_SCENE:
            line_add(&L, "", 0, 0);
            line_add(&L, "", 0, 0);
            break;
        case BK_FOOTNOTE: {
            Buf f = {0};
            puts_(&f, "注"); /* i18n:keep (a mark in the manuscript, not a message) */
            puts_(&f, b->caption ? b->caption : "");
            puts_(&f, "\xe3\x80\x80");   /* 　 */
            put_cps(&f, b->text, b->len);
            if (f.fail) L.fail = 1;
            else line_add(&L, f.p, f.n, 0);
            free(f.p);
            break;
        }
        default: break;   /* the author, the synopsis, metas, pictures, page breaks */
        }
    }
    if (L.fail) { lines_free(&L); return -1; }
    Buf text = {0};
    put(&text, "", 0);
    for (size_t i = 0; i < L.count && !text.fail; ++i) {
        if (i) put(&text, "\n", 1);
        if (!rules) { put(&text, L.s[i], L.n[i]); continue; }
        size_t n;
        char *f = novel_format_line(L.s[i], L.n[i], rules, L.heading[i], i + 1, log, &n);
        if (!f) { text.fail = 1; break; }
        put(&text, f, n);
        free(f);
    }
    lines_free(&L);
    int rc = text.fail ? -1 : novel_doc_set_text(out, text.p, text.n);
    free(text.p);
    if (!rc && rules && rules[NF_BLANK] && novel_form_manuscript(out, rules[NF_SCENE], log, NULL) < 0) rc = -1;
    return rc;
}

int book_export_word(Book *bk, const int *rules, NFLog *log, const char *template_path, const char *dest, int ruby,
                     char *err, size_t errlen)
{
    NovelDoc d;
    novel_doc_init(&d);
    if (book_export_doc(bk, rules, log, &d)) {
        novel_doc_free(&d);
        snprintf(err, errlen, "%s", T("メモリが足りません"));
        return -1;
    }
    int rc = novel_docx_write(&d, template_path, dest, ruby, err, errlen);
    novel_doc_free(&d);
    return rc;
}

/* ---- Markdown ------------------------------------------------------------------ */
static int ascii_space(uint32_t c) { return c == ' ' || c == '\t'; }
static int md_space(uint32_t c) { return ascii_space(c) || c == 0x3000; }

/* One character of text, escaped where book_md.c would read a mark: the
 * emphasis and escape characters always; { before ++ -- >>; ! before [ and
 * after < before --; the first character of a line when it would begin a
 * heading, a quote, a scene break or a note ([^). heading: every #. */
static void put_escaped(Buf *b, const uint32_t *t, size_t n, size_t i, int line_head, int heading)
{
    uint32_t c = t[i], d1 = i + 1 < n ? t[i + 1] : 0, d2 = i + 2 < n ? t[i + 2] : 0;
    int esc = 0;
    if (c == '\\' || c == '*' || c == '_' || c == '`') esc = 1;
    else if (c == '{' && ((d1 == '+' && d2 == '+') || (d1 == '-' && d2 == '-') || (d1 == '>' && d2 == '>'))) esc = 1;
    else if (c == '!' && (d1 == '[' || (i > 0 && t[i - 1] == '<' && d1 == '-' && d2 == '-'))) esc = 1;
    else if (c == '#' && (heading || line_head)) esc = 1;
    else if (line_head && (c == '>' || c == '-' || (c == '[' && d1 == '^'))) esc = 1;
    if (esc) put(b, "\\", 1);
    put_cp(b, c == '\n' || c == '\r' ? ' ' : c);
}

/* text with its style marks as Markdown. line_head: text begins the line. */
static void put_md_text(Buf *b, const uint32_t *t, const uint8_t *st, size_t n, int line_head, int heading)
{
    const uint8_t mask = ST_BOLD | ST_DOT | ST_INS | ST_DEL | ST_TCY;
    size_t head = 0;   /* the first character that is not a space */
    while (head < n && md_space(t[head])) ++head;
    for (size_t a = 0; a < n;) {
        uint8_t m = st ? (uint8_t)(st[a] & mask) : 0;
        size_t e = a + 1;
        while (e < n && (st ? (uint8_t)(st[e] & mask) : 0) == m) ++e;
        /* Emphasis cannot begin or end with a space (CommonMark): those go outside. */
        size_t s0 = a, s1 = e;
        if (m & (ST_BOLD | ST_DOT)) {
            while (s0 < s1 && md_space(t[s0])) ++s0;
            while (s1 > s0 && md_space(t[s1 - 1])) --s1;
        }
        for (size_t i = a; i < s0; ++i) put_escaped(b, t, n, i, line_head && i == head, heading);
        if (s0 < s1) {
            if (m & ST_INS) puts_(b, "{++");
            if (m & ST_DEL) puts_(b, "{--");
            if (m & ST_BOLD) puts_(b, "**");
            if (m & ST_DOT) puts_(b, "*");
            for (size_t i = s0; i < s1; ++i) put_escaped(b, t, n, i, line_head && i == head && !m, heading);
            if (m & ST_DOT) puts_(b, "*");
            if (m & ST_BOLD) puts_(b, "**");
            if (m & ST_DEL) puts_(b, "--}");
            if (m & ST_INS) puts_(b, "++}");
            if (m & ST_TCY) {
                puts_(b, "\xef\xbc\xbb\xef\xbc\x83\xe3\x80\x8c");          /* ［＃「 */
                put_cps(b, t + s0, s1 - s0);
                puts_(b, "\xe3\x80\x8d\xe3\x81\xaf\xe7\xb8\xa6\xe4\xb8\xad\xe6\xa8\xaa\xef\xbc\xbd"); /* 」は縦中横］ */
            }
        }
        for (size_t i = s1; i < e; ++i) put_escaped(b, t, n, i, line_head && i == head, heading);
        a = e;
    }
}

/* A path relative to dir (both absolute), %-escaped for book_md.c's reader;
 * in <> when it holds a space or a parenthesis. A URL stays as it is. */
static void put_path(Buf *b, const char *dir, const char *path)
{
    Buf r = {0};
    put(&r, "", 0);
    if (strstr(path, "://") || path[0] != '/' || !dir || dir[0] != '/') puts_(&r, path);
    else {
        /* The common directories. */
        size_t i = 0, last = 0;
        while (dir[i] && path[i] && dir[i] == path[i]) { if (dir[i] == '/') last = i; ++i; }
        if (!dir[i] && path[i] == '/') last = i;
        else if (!dir[i] && !path[i]) last = i;
        for (const char *p = dir + last; *p; ++p)
            if (*p == '/' && p[1]) puts_(&r, "../");
        const char *rest = path + last;
        while (*rest == '/') ++rest;
        puts_(&r, rest);
    }
    int wrap = 0;
    for (const char *p = r.p ? r.p : ""; *p; ++p) if (*p == ' ' || *p == '(' || *p == ')' || *p == '\t') wrap = 1;
    if (wrap) put(b, "<", 1);
    for (const char *p = r.p ? r.p : ""; *p; ++p) {
        if (*p == '%') puts_(b, "%25");
        else if (*p == '>' && wrap) puts_(b, "%3E");
        else put(b, p, 1);
    }
    if (wrap) put(b, ">", 1);
    if (r.fail) b->fail = 1;
    free(r.p);
}

static int starts(const Block *b, const char *head)
{
    size_t k = strlen(head);
    if (b->len < k) return 0;
    for (size_t i = 0; i < k; ++i) if (b->text[i] != (uint32_t)(unsigned char)head[i]) return 0;
    return 1;
}
static int is_header_line(const uint32_t *t, size_t n)
{
    return n >= 3 && t[0] == 0x3010 && t[n - 1] == 0x3011;   /* 【…】 */
}
/* "-->" would end the memo early. */
static void put_memo_cps(Buf *b, const uint32_t *t, size_t n)
{
    for (size_t i = 0; i < n; ++i) {
        if (t[i] == '>' && i >= 2 && t[i - 1] == '-' && t[i - 2] == '-') put(b, " ", 1);
        put_cp(b, t[i]);
    }
}
/* kakuyomu:episode file=NAME, then the fields of the episode file (【名前】 and
 * its lines) as one line 名前=値 ... (the title, already the heading, left out). */
static void put_episode_memo(Buf *b, const Block *m)
{
    const uint32_t *t = m->text;
    size_t n = m->len, e = 0;
    while (e < n && t[e] != '\n') ++e;
    puts_(b, "<!-- ");
    put_memo_cps(b, t, e);
    size_t i = e;
    while (i < n) {
        size_t s = i + 1, f = s;
        while (f < n && t[f] != '\n') ++f;
        i = f;
        if (!is_header_line(t + s, f - s)) continue;
        const uint32_t *name = t + s + 1;
        size_t name_n = f - s - 2;
        static const uint32_t title[] = {0x30bf, 0x30a4, 0x30c8, 0x30eb};   /* タイトル */
        int skip = name_n == 4 && !memcmp(name, title, sizeof title);
        /* The value: the lines up to an empty one or the next field. */
        Buf v = {0};
        put(&v, "", 0);
        while (i < n) {
            size_t s2 = i + 1, f2 = s2;
            while (f2 < n && t[f2] != '\n') ++f2;
            if (s2 > n || f2 == s2 || is_header_line(t + s2, f2 - s2)) break;
            if (v.n) put(&v, " ", 1);
            for (size_t k = s2; k < f2; ++k) put_cp(&v, t[k] == '\r' ? ' ' : t[k]);
            i = f2;
        }
        if (!skip) {
            put(b, " ", 1);
            put_memo_cps(b, name, name_n);
            put(b, "=", 1);
            size_t vn;
            uint32_t *vc = book_utf8_decode(v.p ? v.p : "", v.n, &vn);
            if (vc) put_memo_cps(b, vc, vn); else b->fail = 1;
            free(vc);
        }
        if (v.fail) b->fail = 1;
        free(v.p);
    }
    puts_(b, " -->\n");
}
static void put_yaml_value(Buf *b, const char *key, const char *v)
{
    puts_(b, key);
    puts_(b, ": ");
    const char *q = !strchr(v, '"') ? "\"" : !strchr(v, '\'') ? "'" : "";
    puts_(b, q);
    for (; *v; ++v) put(b, *v == '\n' || *v == '\r' ? " " : v, 1);
    puts_(b, q);
    puts_(b, "\n");
}
static char *dir_of(const char *path)
{
    const char *s = strrchr(path, '/');
    if (!s) return strdup(".");
    size_t n = s == path ? 1 : (size_t)(s - path);
    char *d = malloc(n + 1);
    if (d) { memcpy(d, path, n); d[n] = 0; }
    return d;
}

char *book_export_markdown(Book *bk, const char *dest, size_t *len)
{
    load_all(bk);
    char *dir = dir_of(dest);
    if (!dir) return NULL;
    Buf b = {0};
    put(&b, "", 0);
    /* The YAML front matter: the book's fields, then the other keys a
     * Markdown source had (kept as BK_META "yaml"). */
    Buf yaml = {0};
    put(&yaml, "", 0);
    if (bk->title && bk->title[0]) put_yaml_value(&yaml, "title", bk->title);
    if (bk->author && bk->author[0]) put_yaml_value(&yaml, "author", bk->author);
    if (bk->cover_path && bk->cover_path[0]) {
        puts_(&yaml, "cover-image: ");
        put_path(&yaml, dir, bk->cover_path);
        puts_(&yaml, "\n");
    }
    for (size_t i = 0; i < bk->n; ++i)
        if (bk->b[i].kind == BK_META && starts(&bk->b[i], "yaml\n")) {
            put_cps(&yaml, bk->b[i].text + 5, bk->b[i].len - 5);
            puts_(&yaml, "\n");
        }
    if (yaml.n) { puts_(&b, "---\n"); put(&b, yaml.p, yaml.n); puts_(&b, "---\n"); }
    if (yaml.fail) b.fail = 1;
    free(yaml.p);
    for (size_t i = 0; i < bk->n && !b.fail; ++i) {
        const Block *k = &bk->b[i];
        switch (k->kind) {
        case BK_TITLE: case BK_CHAPTER: case BK_EPISODE:
            puts_(&b, k->kind == BK_TITLE ? "# " : k->kind == BK_CHAPTER ? "## " : "### ");
            put_md_text(&b, k->text, k->style, k->len, 0, 1);
            puts_(&b, "\n");
            if (k->kind == BK_EPISODE && bk->source == BOOK_DIARY && k->path) {
                const char *name = strrchr(k->path, '/');
                puts_(&b, "<!-- pomera:diary file=");
                puts_(&b, name ? name + 1 : k->path);
                puts_(&b, " -->\n");
            }
            break;
        case BK_PARA:
            if (k->indent > 0) {
                char note[64];
                /* ［＃N字下げ］ with full-width digits */
                snprintf(note, sizeof note, "%d", k->indent);
                puts_(&b, "\xef\xbc\xbb\xef\xbc\x83");
                for (const char *p = note; *p; ++p) put_cp(&b, 0xff10 + (uint32_t)(*p - '0'));
                puts_(&b, "\xe5\xad\x97\xe4\xb8\x8b\xe3\x81\x92\xef\xbc\xbd");   /* 字下げ］ */
            }
            put_md_text(&b, k->text, k->style, k->len, k->indent <= 0, 0);
            puts_(&b, "\n");
            break;
        case BK_QUOTE:
            puts_(&b, "> ");
            put_md_text(&b, k->text, k->style, k->len, 1, 0);
            puts_(&b, "\n");
            break;
        case BK_SCENE:
            puts_(&b, "***\n");
            break;
        case BK_IMAGE: {
            puts_(&b, "![");
            for (const char *p = k->caption ? k->caption : ""; *p; ++p)
                put(&b, *p == ']' ? "\xef\xbc\xbd" : p, *p == ']' ? 3 : 1);
            puts_(&b, "](");
            put_path(&b, dir, k->path ? k->path : "");
            if (k->role == IMG_SPREAD) puts_(&b, " \"\xe8\xa6\x8b\xe9\x96\x8b\xe3\x81\x8d\"");   /* "見開き" */
            puts_(&b, ")\n");
            break;
        }
        case BK_FOOTNOTE:
            puts_(&b, "[^");
            puts_(&b, k->caption ? k->caption : "");
            puts_(&b, "]: ");
            put_md_text(&b, k->text, k->style, k->len, 0, 0);
            puts_(&b, "\n");
            break;
        case BK_PAGEBREAK:
            puts_(&b, "\xef\xbc\xbb\xef\xbc\x83\xe6\x94\xb9\xe3\x83\x9a\xe3\x83\xbc\xe3\x82\xb8\xef\xbc\xbd\n");   /* ［＃改ページ］ */
            break;
        case BK_META:
            if (starts(k, "yaml\n")) break;
            if (starts(k, "kakuyomu:about\n")) {
                puts_(&b, "<!-- ");
                put_memo_cps(&b, k->text, k->len);
                puts_(&b, "\n-->\n");
            } else if (starts(k, "kakuyomu:episode ")) put_episode_memo(&b, k);
            else {
                puts_(&b, "<!-- ");
                put_memo_cps(&b, k->text, k->len);
                puts_(&b, " -->\n");
            }
            break;
        case BK_BLURB:
            /* Kakuyomu's synopsis is the about memo's 紹介文 (book_src.c reads it
             * back from there); a book of another source has none. */
            break;
        case BK_AUTHOR:   /* in the front matter */
            break;
        }
    }
    free(dir);
    if (b.fail) { free(b.p); return NULL; }
    *len = b.n;
    return b.p;
}

int book_export_markdown_write(Book *bk, const char *dest, char *err, size_t errlen)
{
    char a[PATH_MAX], c[PATH_MAX];
    if (bk->path && (!strcmp(dest, bk->path) || (realpath(dest, a) && realpath(bk->path, c) && !strcmp(a, c)))) {
        snprintf(err, errlen, "%s", T("元のファイルには書き出せません"));
        return -1;
    }
    size_t n = 0;
    char *text = book_export_markdown(bk, dest, &n);
    if (!text) { snprintf(err, errlen, "%s", T("メモリが足りません")); return -1; }
    int rc = statefile_write(dest, text, n);
    free(text);
    if (rc) snprintf(err, errlen, "%s", T("書き込めませんでした"));
    return rc;
}
