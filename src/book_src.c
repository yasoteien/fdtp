// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* The book mode's sources (book_model.h, docs/FDTP_装丁本_設計.md 3):
 * Markdown and plain text files, Kakuyomu's export zip, the Pomera's diary
 * (Pomera_memo/YYYYMM/YYYYMMDD.txt). */
#include "book_model.h"
#include "book_md.h"
#include "i18n.h"
#include "jis.h"
#include "novel_doc.h"
#include "zipfile.h"
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define TEXT_MAX ((size_t)64 << 20)
#define ENTRY_MAX ((size_t)16 << 20)

static void seterr(char *err, size_t errlen, const char *fmt, ...)
{
    if (!err || !errlen) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, errlen, fmt, ap);
    va_end(ap);
}

/* ---- the model ---------------------------------------------------------------- */
Block *book_add(Book *bk, BlockKind kind, const uint32_t *text, size_t len)
{
    if (bk->n == bk->cap) {
        size_t cap = bk->cap ? bk->cap * 2 : 64;
        Block *b = realloc(bk->b, cap * sizeof *b);
        if (!b) return NULL;
        bk->b = b; bk->cap = cap;
    }
    uint32_t *t = malloc((len ? len : 1) * sizeof *t);
    if (!t) return NULL;
    if (len) memcpy(t, text, len * sizeof *t);
    Block *b = &bk->b[bk->n++];
    memset(b, 0, sizeof *b);
    b->kind = kind; b->text = t; b->len = len; b->src_file = -1;
    return b;
}

void book_close(Book *bk)
{
    if (!bk) return;
    book_blocks_clear(bk);
    free(bk->title); free(bk->author); free(bk->catch_copy); free(bk->cover_path); free(bk->path);
    free(bk);
}

/* ---- paths -------------------------------------------------------------------- */
/* The last part of a path (trailing slashes ignored), copied to out. */
static void base_name(const char *path, char *out, size_t size)
{
    size_t n = strlen(path);
    while (n > 1 && path[n - 1] == '/') --n;
    size_t s = n;
    while (s > 0 && path[s - 1] != '/') --s;
    size_t k = n - s < size - 1 ? n - s : size - 1;
    memcpy(out, path + s, k);
    out[k] = 0;
}
static char *abs_path(const char *path)
{
    char buf[PATH_MAX];
    if (realpath(path, buf)) return strdup(buf);
    if (path[0] == '/') return strdup(path);
    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof cwd)) return strdup(path);
    size_t n = strlen(cwd) + strlen(path) + 2;
    char *o = malloc(n);
    if (o) snprintf(o, n, "%s/%s", cwd, path);
    return o;
}
static char *dir_of(const char *abs)
{
    char *d = strdup(abs);
    if (!d) return NULL;
    char *s = strrchr(d, '/');
    if (s == d) s[1] = 0;
    else if (s) *s = 0;
    return d;
}
static int digits(const char *s, size_t n)
{
    for (size_t i = 0; i < n; ++i) if (s[i] < '0' || s[i] > '9') return 0;
    return 1;
}

/* ---- text ------------------------------------------------------------------- */
/* Bytes in any of the encodings novel_doc_load knows into a document (lines). */
static int doc_from_bytes(NovelDoc *d, const unsigned char *bytes, size_t size)
{
    size_t skip = size >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf ? 3 : 0;
    JisEncoding enc = skip ? JIS_UTF8 : jis_detect(bytes, size);
    char *utf8 = NULL;
    size_t n = 0;
    if (jis_to_utf8(bytes + skip, size - skip, enc, 1, &utf8, &n)) return -1;
    int rc = novel_doc_set_text(d, utf8, n);
    free(utf8);
    return rc;
}
/* The number of lines without the empty last one a final line end leaves. */
static size_t doc_lines(const NovelDoc *d)
{
    size_t n = d->count;
    if (n > 0 && d->lines[n - 1].len == 0) --n;
    return n;
}

/* ---- Kakuyomu ----------------------------------------------------------------- */
/* A field: 【name】 or 【name（N行）】 and the lines of its value. */
typedef struct { const char *name; size_t name_n; size_t header, first, count, value_off; } Field;

static int is_header(const NLine *l)
{
    return l->len > 6 && !memcmp(l->s, "【", 3) && !memcmp(l->s + l->len - 3, "】", 3); /* i18n:keep */
}
/* "（N行）" at the end of a field name: N, and the name without it. */
static long field_lines(const char *s, size_t n, size_t *base)
{
    static const char open[] = "（", close[] = "行）"; /* i18n:keep */
    *base = n;
    if (n < 3 + 6 || memcmp(s + n - 6, close, 6)) return -1;
    size_t e = n - 6, b = e;
    long v = 0;
    while (b > 0) {
        unsigned char c = (unsigned char)s[b - 1];
        if (c >= '0' && c <= '9') { --b; continue; }
        if (b >= 3 && (unsigned char)s[b - 3] == 0xef && (unsigned char)s[b - 2] == 0xbc &&
            (unsigned char)s[b - 1] >= 0x90 && (unsigned char)s[b - 1] <= 0x99) { b -= 3; continue; }
        break;
    }
    if (b == e || b < 3 || memcmp(s + b - 3, open, 3)) return -1;
    for (size_t i = b; i < e;) {
        if (s[i] >= '0' && s[i] <= '9') { v = v * 10 + (s[i] - '0'); ++i; }
        else { v = v * 10 + ((unsigned char)s[i + 2] - 0x90); i += 3; }
        if (v > 10000000) return -1;
    }
    *base = b - 3;
    return v;
}

/* The fields of lines [0, n). A value is the lines up to an empty line, or
 * with （N行） exactly N lines when they end at the end, an empty line or a
 * field; when N does not fit, the lines up to the next field. */
static size_t parse_fields(const NLine *L, size_t n, Field *f, size_t max)
{
    size_t count = 0, i = 0;
    while (i < n && count < max) {
        if (!is_header(&L[i])) { ++i; continue; }
        Field *x = &f[count++];
        size_t base;
        x->value_off = 0;
        x->header = i;
        x->name = L[i].s + 3;
        long lines = field_lines(x->name, L[i].len - 6, &base);
        x->name_n = base;
        size_t j = i + 1;
        x->first = j;
        if (lines >= 0) {
            size_t end = j + (size_t)lines;
            if (end <= n && (end == n || L[end].len == 0 || is_header(&L[end]))) {
                x->count = (size_t)lines;
                i = end;
                continue;
            }
            while (j < n && !is_header(&L[j])) ++j;
            size_t e = j;
            while (e > x->first && L[e - 1].len == 0) --e;
            x->count = e - x->first;
            i = j;
            continue;
        }
        while (j < n && L[j].len != 0 && !is_header(&L[j])) ++j;
        x->count = j - x->first;
        i = j;
    }
    return count;
}
/* The "項目: 値" form of the memo (docs/FDTP_装丁本_日記_構想.md 「zip から
 * Markdown の 1 本へ」): one line per field, the value after ": " (or "："). */
static size_t colon_fields(const NLine *L, size_t n, Field *f, size_t max)
{
    size_t count = 0;
    for (size_t i = 0; i < n && count < max; ++i) {
        const char *s = L[i].s;
        size_t len = L[i].len, c, v = 0;
        for (c = 0; c < len; ++c) {
            if (s[c] == ':' ) { v = c + 1; break; }
            if (c + 3 <= len && !memcmp(s + c, "：", 3)) { v = c + 3; break; } /* i18n:keep */
        }
        if (c == 0 || c >= len) continue;
        while (v < len && s[v] == ' ') ++v;
        Field *x = &f[count++];
        x->name = s; x->name_n = c; x->header = i; x->first = i; x->count = 1;
        x->value_off = v;
    }
    return count;
}
static const Field *field_get(const Field *f, size_t n, const char *name)
{
    size_t k = strlen(name);
    for (size_t i = 0; i < n; ++i)
        if (f[i].name_n == k && !memcmp(f[i].name, name, k)) return &f[i];
    return NULL;
}
/* The value's lines joined by '\n'. */
static char *field_text(const NLine *L, const Field *x)
{
    size_t total = 1;
    for (size_t i = 0; i < x->count; ++i) total += L[x->first + i].len + 1;
    char *o = malloc(total), *p = o;
    if (!o) return NULL;
    for (size_t i = 0; i < x->count; ++i) {
        size_t off = i ? 0 : x->value_off; /* "項目: 値": the value after the colon */
        if (i) *p++ = '\n';
        memcpy(p, L[x->first + i].s + off, L[x->first + i].len - off);
        p += L[x->first + i].len - off;
    }
    *p = 0;
    return o;
}
static int parse_color(const char *s, uint32_t *out)
{
    while (*s == ' ') ++s;
    if (*s == '#') ++s;
    uint32_t v = 0;
    for (int i = 0; i < 6; ++i) {
        char c = s[i];
        int h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (h < 0) return 0;
        v = v * 16 + (uint32_t)h;
    }
    *out = v;
    return 1;
}
/* The author without a trailing "（@account）". */
static char *author_name(const char *s)
{
    char *o = strdup(s);
    if (!o) return NULL;
    char *p = strstr(o, "（@"); /* i18n:keep */
    size_t n = strlen(o);
    if (p && p > o && n >= 3 && !memcmp(o + n - 3, "）", 3)) *p = 0; /* i18n:keep */
    return o;
}
/* Fields of about.txt (or the same text in a <!-- kakuyomu:about --> memo)
 * that the book shows: title, author, catch copy, colour. Fields already set
 * are kept. */
static int about_apply(Book *bk, const NLine *L, const Field *f, size_t nf)
{
    const Field *x;
    if (!bk->title && (x = field_get(f, nf, "タイトル")) && x->count && !(bk->title = field_text(L, x))) return -1; /* i18n:keep */
    if (!bk->author && (x = field_get(f, nf, "作者名")) && x->count) { /* i18n:keep */
        char *t = field_text(L, x);
        if (!t || !(bk->author = author_name(t))) { free(t); return -1; }
        free(t);
    }
    if (!bk->catch_copy && (x = field_get(f, nf, "キャッチコピー")) && x->count && /* i18n:keep */
        !(bk->catch_copy = field_text(L, x))) return -1;
    if (!bk->has_color && (x = field_get(f, nf, "イメージカラー")) && x->count) { /* i18n:keep */
        char *t = field_text(L, x);
        if (!t) return -1;
        if (parse_color(t, &bk->color)) bk->has_color = 1;
        free(t);
    }
    return 0;
}

static Block *add_meta(Book *bk, const char *head, const NLine *L, size_t from, size_t to, size_t line, int file, int draft)
{
    size_t total = strlen(head) + 1;
    for (size_t i = from; i < to; ++i) total += L[i].len + 1;
    char *o = malloc(total), *p = o;
    if (!o) return NULL;
    p += snprintf(p, total, "%s", head);
    for (size_t i = from; i < to; ++i) { *p++ = '\n'; memcpy(p, L[i].s, L[i].len); p += L[i].len; }
    Block *b = book_add_utf8(bk, BK_META, o, (size_t)(p - o));
    free(o);
    if (b) { b->src_line = line; b->src_file = file; b->draft = draft; }
    return b;
}

static int read_entry_doc(ZipArchive *z, long index, NovelDoc *d, char *err, size_t errlen)
{
    unsigned char *data = NULL;
    size_t size = 0;
    if (zip_read(z, (size_t)index, ENTRY_MAX, &data, &size, err, errlen)) return -1;
    int rc = doc_from_bytes(d, data, size);
    free(data);
    if (rc) seterr(err, errlen, "%s", T("メモリが足りません"));
    return rc;
}

/* The folder (with "/") holding about.txt and an episode, or -1. */
static int kakuyomu_prefix(ZipArchive *z, char *prefix, size_t size)
{
    for (size_t i = 0; i < zip_count(z); ++i) {
        const char *name = zip_entry(z, i)->name;
        size_t n = strlen(name);
        if (n < 9 || strcmp(name + n - 9, "about.txt") || (n > 9 && name[n - 10] != '/')) continue;
        if (n - 9 >= size) continue;
        memcpy(prefix, name, n - 9);
        prefix[n - 9] = 0;
        size_t pn = n - 9;
        for (size_t k = 0; k < zip_count(z); ++k) {
            const char *e = zip_entry(z, k)->name;
            size_t en = strlen(e);
            if (en > pn + 12 && !strncmp(e, prefix, pn) && !strncmp(e + pn, "episode_", 8) &&
                !strcmp(e + en - 4, ".txt") && digits(e + pn + 8, en - pn - 12) && !strchr(e + pn, '/'))
                return 0;
        }
    }
    return -1;
}

typedef struct { int number; long index; } Episode;
static int ep_cmp(const void *a, const void *b)
{
    const Episode *x = a, *y = b;
    return (x->number > y->number) - (x->number < y->number);
}

/* One episode: its heading, its fields as BK_META and its body. Skipped (0)
 * when it is a draft and drafts are not wanted. *chapter: a chapter name
 * waiting to be added before the first episode added under it. */
static int kakuyomu_episode(Book *bk, Book *notes, ZipArchive *z, const Episode *ep, const char *toc_title,
                            const BookOptions *opt, char **chapter, size_t chapter_line, char *err, size_t errlen)
{
    NovelDoc d;
    novel_doc_init(&d);
    if (read_entry_doc(z, ep->index, &d, err, errlen)) { novel_doc_free(&d); return -1; }
    size_t n = doc_lines(&d);
    Field f[64];
    size_t nf = parse_fields(d.lines, n, f, 64);
    const Field *body = field_get(f, nf, "本文"), *x; /* i18n:keep */
    int draft = 0;
    if ((x = field_get(f, nf, "公開状態")) && x->count) { /* i18n:keep */
        static const char pub[] = "公開済"; /* i18n:keep */
        const NLine *v = &d.lines[x->first];
        draft = !(v->len >= sizeof pub - 1 && !memcmp(v->s, pub, sizeof pub - 1));
    }
    if (draft && !(opt && opt->drafts)) { novel_doc_free(&d); return 0; }
    int rc = -1;
    char name[64];
    snprintf(name, sizeof name, "episode_%04d.txt", ep->number);
    if (*chapter) {
        Block *c = book_add_utf8(bk, BK_CHAPTER, *chapter, strlen(*chapter));
        if (!c) goto oom;
        c->src_line = chapter_line;
        free(*chapter); *chapter = NULL;
    }
    {
        Block *e;
        if ((x = field_get(f, nf, "タイトル")) && x->count) /* i18n:keep */
            e = book_add_utf8(bk, BK_EPISODE, d.lines[x->first].s, d.lines[x->first].len);
        else if (toc_title) e = book_add_utf8(bk, BK_EPISODE, toc_title, strlen(toc_title));
        else e = book_add_utf8(bk, BK_EPISODE, name, strlen(name));
        if (!e) goto oom;
        e->src_file = ep->number; e->draft = draft; e->src_line = x && x->count ? x->first + 1 : 1;
    }
    {
        char head[96];
        snprintf(head, sizeof head, "kakuyomu:episode file=%s", name);
        size_t to = body ? body->header : n;
        while (to > 0 && d.lines[to - 1].len == 0) --to;
        if (!add_meta(bk, head, d.lines, 0, to, 1, ep->number, draft)) goto oom;
    }
    if (body) {
        BookMd m;
        book_md_init(&m, bk, NULL, 0);
        m.src_file = ep->number; m.draft = draft;
        int r = book_md_lines(&m, d.lines + body->first, body->count, body->first + 1);
        if (book_md_finish_into(&m, notes) || r) goto oom;
    }
    rc = 0;
    novel_doc_free(&d);
    return rc;
oom:
    seterr(err, errlen, "%s", T("メモリが足りません"));
    novel_doc_free(&d);
    return -1;
}

static int open_kakuyomu(Book *bk, const char *path, const BookOptions *opt, char *err, size_t errlen)
{
    ZipArchive *z = NULL;
    NovelDoc about;
    Episode *eps = NULL;
    char *chapter = NULL;
    Book notes = {0};
    int rc = -1;
    novel_doc_init(&about);
    if (zip_open(path, &z, err, errlen)) return -1;
    char prefix[PATH_MAX];
    if (kakuyomu_prefix(z, prefix, sizeof prefix)) {
        seterr(err, errlen, "%s", T("カクヨムの書き出しの zip ではありません（about.txt と episode_0001.txt がありません）"));
        goto done;
    }
    size_t pn = strlen(prefix);
    {
        char name[PATH_MAX + 16];
        snprintf(name, sizeof name, "%sabout.txt", prefix);
        if (read_entry_doc(z, zip_find(z, name), &about, err, errlen)) goto done;
    }
    /* The episodes in the zip, by number. */
    size_t ne = 0;
    eps = calloc(zip_count(z) + 1, sizeof *eps);
    if (!eps) goto oom;
    for (size_t k = 0; k < zip_count(z); ++k) {
        const char *e = zip_entry(z, k)->name;
        size_t en = strlen(e);
        if (en > pn + 12 && !strncmp(e, prefix, pn) && !strncmp(e + pn, "episode_", 8) && !strcmp(e + en - 4, ".txt") &&
            digits(e + pn + 8, en - pn - 12) && en - pn - 12 < 9) {
            eps[ne].number = atoi(e + pn + 8);
            eps[ne].index = (long)k;
            ++ne;
        }
    }
    qsort(eps, ne, sizeof *eps, ep_cmp);
    size_t n = doc_lines(&about);
    const NLine *L = about.lines;
    Field f[64];
    size_t nf = parse_fields(L, n, f, 64);
    if (about_apply(bk, L, f, nf)) goto oom;
    {
        Block *b;
        if (bk->title && !(b = book_add_utf8(bk, BK_TITLE, bk->title, strlen(bk->title)))) goto oom;
        if (bk->author && !(b = book_add_utf8(bk, BK_AUTHOR, bk->author, strlen(bk->author)))) goto oom;
        size_t to = n;
        while (to > 0 && L[to - 1].len == 0) --to;
        if (!add_meta(bk, "kakuyomu:about", L, 0, to, 1, -1, 0)) goto oom;
        const Field *x = field_get(f, nf, "紹介文"); /* i18n:keep */
        if (x) {
            size_t a = x->first, e = x->first + x->count;
            while (a < e && L[a].len == 0) ++a;
            while (e > a && L[e - 1].len == 0) --e;
            for (size_t i = a; i < e; ++i) {
                if (!(b = book_add_utf8(bk, BK_BLURB, L[i].s, L[i].len))) goto oom;
                b->src_line = i + 1;
            }
        }
    }
    /* The table of contents: § chapter, "  N. title" episodes. */
    unsigned char *used = calloc(ne + 1, 1);
    if (!used) goto oom;
    const Field *toc = field_get(f, nf, "目次"); /* i18n:keep */
    size_t listed = 0;
    if (toc) {
        for (size_t i = toc->first; i < toc->first + toc->count; ++i) {
            const char *s = L[i].s;
            size_t len = L[i].len, p = 0;
            if (len >= 2 && (unsigned char)s[0] == 0xc2 && (unsigned char)s[1] == 0xa7) { /* § */
                p = 2;
                while (p < len && s[p] == ' ') ++p;
                free(chapter);
                if (!(chapter = strndup(s + p, len - p))) { free(used); goto oom; }
                continue;
            }
            while (p < len && s[p] == ' ') ++p;
            size_t q = p;
            while (q < len && s[q] >= '0' && s[q] <= '9') ++q;
            if (q == p || q >= len || s[q] != '.') continue;
            int num = atoi(s + p);
            ++q;
            while (q < len && s[q] == ' ') ++q;
            size_t k;
            for (k = 0; k < ne && eps[k].number != num; ++k) {}
            if (k == ne || used[k]) continue;
            used[k] = 1; ++listed;
            char *title = strndup(s + q, len - q);
            if (!title) { free(used); goto oom; }
            int r = kakuyomu_episode(bk, &notes, z, &eps[k], title, opt, &chapter, i + 1, err, errlen);
            free(title);
            if (r) { free(used); goto done; }
        }
    }
    /* Episodes the table did not name (or no table): in number order, after
     * the last chapter added (a chapter of drafts only stays out). */
    free(chapter);
    chapter = NULL;
    for (size_t k = 0; k < ne; ++k) {
        if (used[k]) continue;
        if (kakuyomu_episode(bk, &notes, z, &eps[k], NULL, opt, &chapter, 0, err, errlen)) { free(used); goto done; }
    }
    free(used);
    (void)listed;
    if (book_move_blocks(bk, &notes)) goto oom;
    rc = 0;
    goto done;
oom:
    seterr(err, errlen, "%s", T("メモリが足りません"));
done:
    book_blocks_clear(&notes);
    free(chapter);
    free(eps);
    novel_doc_free(&about);
    zip_close(z);
    return rc;
}

/* ---- Markdown -------------------------------------------------------------------- */
/* The lines of 紹介文 (without empty lines at its ends) as BK_BLURB, put in
 * before block at. 0, or -1 when out of memory (bk unchanged). */
static int blurb_insert(Book *bk, size_t at, const NLine *L, const Field *x, size_t line)
{
    Book tmp = {0};
    size_t a = x->first, e = x->first + x->count;
    while (a < e && L[a].len == 0) ++a;
    while (e > a && L[e - 1].len == 0) --e;
    for (size_t i = a; i < e; ++i) {
        Block *b = book_add_utf8(&tmp, BK_BLURB, L[i].s, L[i].len);
        if (!b) { book_blocks_clear(&tmp); return -1; }
        b->src_line = line;
    }
    if (!tmp.n) return 0;
    if (bk->n + tmp.n > bk->cap) {
        size_t cap = bk->cap ? bk->cap : 64;
        while (cap < bk->n + tmp.n) cap *= 2;
        Block *nb = realloc(bk->b, cap * sizeof *nb);
        if (!nb) { book_blocks_clear(&tmp); return -1; }
        bk->b = nb; bk->cap = cap;
    }
    memmove(&bk->b[at + tmp.n], &bk->b[at], (bk->n - at) * sizeof *bk->b);
    memcpy(&bk->b[at], tmp.b, tmp.n * sizeof *tmp.b);
    bk->n += tmp.n;
    free(tmp.b);
    return 0;
}
static int open_markdown(Book *bk, const char *path, char *err, size_t errlen)
{
    NovelDoc d;
    novel_doc_init(&d);
    if (novel_doc_load(&d, path, TEXT_MAX)) {
        int e = errno;
        novel_doc_free(&d);
        if (e == EFBIG) seterr(err, errlen, "%s", T("ファイルが大きすぎます"));
        else seterr(err, errlen, T("読み込めませんでした: %s"), strerror(e));
        return -1;
    }
    char *dir = dir_of(bk->path);
    BookMd m;
    book_md_init(&m, bk, dir, 1);
    int r = book_md_lines(&m, d.lines, doc_lines(&d), 1);
    if (book_md_finish(&m)) r = -1;
    free(dir);
    novel_doc_free(&d);
    if (r) { seterr(err, errlen, "%s", T("メモリが足りません")); return -1; }
    /* <!-- kakuyomu:about ... --> written by the Markdown export: the colour
     * and the rest come from it as from the zip. */
    for (size_t i = 0; i < bk->n; ++i) {
        Block *b = &bk->b[i];
        static const char head[] = "kakuyomu:about";
        if (b->kind != BK_META || b->len < sizeof head - 1) continue;
        size_t k;
        for (k = 0; k < sizeof head - 1 && b->text[k] == (uint32_t)(unsigned char)head[k]; ++k) {}
        if (k < sizeof head - 1 || (b->len > k && b->text[k] != '\n')) continue;
        /* To lines. */
        char *u = malloc(b->len * 4 + 1);
        if (!u) return -1;
        size_t un = 0;
        for (size_t j = 0; j < b->len; ++j) {
            uint32_t c = b->text[j];
            if (c < 0x80) u[un++] = (char)c;
            else if (c < 0x800) { u[un++] = (char)(0xc0 | (c >> 6)); u[un++] = (char)(0x80 | (c & 0x3f)); }
            else if (c < 0x10000) { u[un++] = (char)(0xe0 | (c >> 12)); u[un++] = (char)(0x80 | ((c >> 6) & 0x3f)); u[un++] = (char)(0x80 | (c & 0x3f)); }
            else { u[un++] = (char)(0xf0 | (c >> 18)); u[un++] = (char)(0x80 | ((c >> 12) & 0x3f)); u[un++] = (char)(0x80 | ((c >> 6) & 0x3f)); u[un++] = (char)(0x80 | (c & 0x3f)); }
        }
        NovelDoc a;
        novel_doc_init(&a);
        int ok = !novel_doc_set_text(&a, u, un);
        free(u);
        if (ok) {
            Field f[64];
            size_t nf = parse_fields(a.lines, a.count, f, 64);
            if (!nf) nf = colon_fields(a.lines, a.count, f, 64);
            if (about_apply(bk, a.lines, f, nf)) ok = 0;
            /* The synopsis page, as from the zip (book_export.c writes the
             * synopsis only here): 紹介文 right after the memo, unless the
             * Markdown has a synopsis of its own (【あらすじ】). */
            const Field *x = ok ? field_get(f, nf, "紹介文") : NULL; /* i18n:keep */
            int has = 0;
            for (size_t k = 0; k < bk->n; ++k) has |= bk->b[k].kind == BK_BLURB;
            if (x && !has && blurb_insert(bk, i + 1, a.lines, x, bk->b[i].src_line)) ok = 0;
        }
        novel_doc_free(&a);
        if (!ok) { seterr(err, errlen, "%s", T("メモリが足りません")); return -1; }
        break;
    }
    return 0;
}

/* ---- the diary --------------------------------------------------------------------- */
typedef struct { int ymd; } Day;
typedef struct { Day *d; size_t n, cap; } Days;

static int days_in_month(int y, int m)
{
    static const int k[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return k[m - 1];
}
/* 0 Sunday .. 6 Saturday (Sakamoto). */
static int weekday(int y, int m, int d)
{
    static const int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}
static int is_dir(const char *path)
{
    struct stat st;
    return !stat(path, &st) && S_ISDIR(st.st_mode);
}
static int ymd_cmp(const void *a, const void *b)
{
    const Day *x = a, *y = b;
    return (x->ymd > y->ymd) - (x->ymd < y->ymd);
}
/* The written days under root (Pomera_memo): YYYYMM directories holding
 * YYYYMMDD.txt files of that month. Sorted; -1 when out of memory. A missing
 * or empty root has no days. */
static int scan_days(const char *root, Days *out)
{
    memset(out, 0, sizeof *out);
    DIR *dr = opendir(root);
    if (!dr) return 0;
    struct dirent *e;
    int rc = 0;
    while ((e = readdir(dr)) && !rc) {
        const char *mn = e->d_name;
        if (strlen(mn) != 6 || !digits(mn, 6)) continue;
        int ym = atoi(mn), y = ym / 100, mo = ym % 100;
        if (mo < 1 || mo > 12) continue;
        size_t pl = strlen(root) + 8;
        char *mp = malloc(pl);
        if (!mp) { rc = -1; break; }
        snprintf(mp, pl, "%s/%s", root, mn);
        DIR *md = is_dir(mp) ? opendir(mp) : NULL;
        struct dirent *f;
        while (md && (f = readdir(md))) {
            const char *fn = f->d_name;
            if (strlen(fn) != 12 || !digits(fn, 8) || strncmp(fn, mn, 6) || strcasecmp(fn + 8, ".txt")) continue;
            int day = (fn[6] - '0') * 10 + (fn[7] - '0');
            if (day < 1 || day > days_in_month(y, mo)) continue;
            size_t fl = pl + 14;
            char *fp = malloc(fl);
            if (!fp) { rc = -1; break; }
            snprintf(fp, fl, "%s/%s", mp, fn);
            struct stat st;
            int reg = !stat(fp, &st) && S_ISREG(st.st_mode);
            free(fp);
            if (!reg) continue;
            if (out->n == out->cap) {
                size_t cap = out->cap ? out->cap * 2 : 64;
                Day *nd = realloc(out->d, cap * sizeof *nd);
                if (!nd) { rc = -1; break; }
                out->d = nd; out->cap = cap;
            }
            out->d[out->n++].ymd = ym * 100 + day;
        }
        if (md) closedir(md);
        free(mp);
    }
    closedir(dr);
    if (rc) { free(out->d); memset(out, 0, sizeof *out); return -1; }
    qsort(out->d, out->n, sizeof *out->d, ymd_cmp);
    return 0;
}
/* The Pomera_memo directory of path, and the year a YYYYMM directory names
 * (0 otherwise). Caller frees. */
static char *diary_root(const char *path, int *year)
{
    char base[NAME_MAX + 1];
    char *abs = abs_path(path);
    if (!abs) return NULL;
    base_name(abs, base, sizeof base);
    *year = 0;
    if (strlen(base) == 6 && digits(base, 6) && is_dir(abs)) {
        *year = atoi(base) / 100;
        size_t n = strlen(abs);
        while (n > 1 && abs[n - 1] == '/') abs[--n] = 0;
        char *p = dir_of(abs);
        free(abs);
        return p;
    }
    return abs;
}

size_t book_diary_years(const char *path, int *years, size_t max)
{
    int hint;
    char *root = diary_root(path, &hint);
    Days days;
    size_t count = 0;
    if (!root) return 0;
    if (scan_days(root, &days) == 0) {
        for (size_t i = days.n; i-- > 0;) {
            int y = days.d[i].ymd / 10000;
            if (count && years[count - 1] == y) continue;
            if (count < max) years[count] = y;
            else break;
            ++count;
        }
        free(days.d);
    }
    free(root);
    return count;
}

size_t book_diary_shelf(const char *path, int *years, size_t *days, size_t max)
{
    int hint;
    char *root = diary_root(path, &hint);
    Days all;
    size_t count = 0;
    if (!root) return 0;
    if (scan_days(root, &all) == 0) {
        for (size_t i = all.n; i-- > 0;) {
            int y = all.d[i].ymd / 10000;
            if (count && years[count - 1] == y) { ++days[count - 1]; continue; }
            if (count == max) break;
            years[count] = y;
            days[count] = 1;
            ++count;
        }
        free(all.d);
    }
    free(root);
    return count;
}

static Block *add_fmt(Book *bk, BlockKind kind, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    return book_add_utf8(bk, kind, buf, strlen(buf));
}

static int open_diary(Book *bk, const char *path, int year, char *err, size_t errlen)
{
    static const char *const wd[] = {N_("（日）"), N_("（月）"), N_("（火）"), N_("（水）"), N_("（木）"), N_("（金）"), N_("（土）")};
    int hint;
    char *root = diary_root(path, &hint);
    Days days;
    if (!root || scan_days(root, &days)) { free(root); seterr(err, errlen, "%s", T("メモリが足りません")); return -1; }
    free(bk->path);
    bk->path = root;
    if (!year) year = hint;
    if (!year && days.n) year = days.d[days.n - 1].ymd / 10000;
    if (!year) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        year = tm.tm_year + 1900;
    }
    bk->year = year;
    char title[64];
    snprintf(title, sizeof title, T("%d 年の日記"), year);
    if (!(bk->title = strdup(title)) || !book_add_utf8(bk, BK_TITLE, title, strlen(title))) goto oom;
    int month = 0, any = 0;
    for (size_t i = 0; i < days.n; ++i) {
        int ymd = days.d[i].ymd, y = ymd / 10000, m = ymd / 100 % 100, d = ymd % 100;
        if (y != year) continue;
        any = 1;
        if (m != month) {
            if (!add_fmt(bk, BK_CHAPTER, T("%d 月"), m)) goto oom;
            month = m;
        }
        char fp[PATH_MAX];
        snprintf(fp, sizeof fp, "%s/%06d/%08d.txt", root, ymd / 100, ymd);
        /* The name as it is on the disk (.TXT on some cards). */
        struct stat st;
        if (stat(fp, &st)) snprintf(fp, sizeof fp, "%s/%06d/%08d.TXT", root, ymd / 100, ymd);
        Block *e = add_fmt(bk, BK_EPISODE, T("%d 月 %d 日%s"), m, d, T(wd[weekday(y, m, d)]));
        if (!e || !(e->path = strdup(fp))) goto oom;
        Block *p = book_add(bk, BK_PARA, NULL, 0);
        if (!p || !(p->path = strdup(fp))) goto oom;
        free(p->text); p->text = NULL; p->src_line = 1;
    }
    if (!any && !add_fmt(bk, BK_PARA, "%s",
                         T("まだ日記がありません。ポメラ本体のツール → カレンダーで書くと、ここに 1 年ごとの本になって並びます")))
        goto oom;
    free(days.d);
    return 0;
oom:
    free(days.d);
    seterr(err, errlen, "%s", T("メモリが足りません"));
    return -1;
}

size_t book_diary_find(const Book *bk, int y, int m, int d, int *exact)
{
    int want = y * 10000 + m * 100 + d;
    size_t after = (size_t)-1, before = (size_t)-1;
    int after_ymd = 0;
    if (exact) *exact = 0;
    for (size_t i = 0; i < bk->n; ++i) {
        const Block *b = &bk->b[i];
        if (b->kind != BK_EPISODE || !b->path) continue;
        char base[NAME_MAX + 1];
        base_name(b->path, base, sizeof base);
        if (strlen(base) < 8 || !digits(base, 8)) continue;
        int ymd = atoi(base);
        if (ymd == want) { if (exact) *exact = 1; return i; }
        if (ymd > want && (after == (size_t)-1 || ymd < after_ymd)) { after = i; after_ymd = ymd; }
        if (ymd < want) before = i;
    }
    return after != (size_t)-1 ? after : before;
}

int book_block_load(Book *bk, size_t i)
{
    if (i >= bk->n) return -1;
    Block *b = &bk->b[i];
    if (b->text || !b->path) return 0;
    NovelDoc d;
    novel_doc_init(&d);
    if (novel_doc_load(&d, b->path, TEXT_MAX)) {
        novel_doc_free(&d);
        char msg[PATH_MAX + 128];
        snprintf(msg, sizeof msg, T("（この日の日記を読めませんでした: %s）"), b->path);
        size_t k;
        uint32_t *t = book_utf8_decode(msg, strlen(msg), &k);
        if (t) { b->text = t; b->len = k; }
        return -1;
    }
    size_t n = doc_lines(&d);
    if (n == 0) n = 1; /* an empty day: one empty paragraph */
    /* Room for n - 1 more blocks after i. */
    if (bk->n + n - 1 > bk->cap) {
        size_t cap = bk->cap ? bk->cap : 64;
        while (cap < bk->n + n - 1) cap *= 2;
        Block *nb = realloc(bk->b, cap * sizeof *nb);
        if (!nb) { novel_doc_free(&d); return -1; }
        bk->b = nb; bk->cap = cap;
    }
    Block *lines = calloc(n, sizeof *lines);
    if (!lines) { novel_doc_free(&d); return -1; }
    int fail = 0;
    for (size_t k = 0; k < n; ++k) {
        size_t len = 0;
        uint32_t *t = k < d.count ? book_utf8_decode(d.lines[k].s, d.lines[k].len, &len) : malloc(sizeof *t);
        lines[k].kind = BK_PARA;
        lines[k].text = t; lines[k].len = len;
        lines[k].path = k ? strdup(bk->b[i].path) : NULL;
        lines[k].src_file = -1; lines[k].src_line = k + 1;
        lines[k].draft = bk->b[i].draft;
        if (!t || (k && !lines[k].path)) fail = 1;
    }
    novel_doc_free(&d);
    if (fail) {
        for (size_t k = 0; k < n; ++k) { free(lines[k].text); free(lines[k].path); }
        free(lines);
        return -1;
    }
    lines[0].path = bk->b[i].path;
    memmove(&bk->b[i + n], &bk->b[i + 1], (bk->n - i - 1) * sizeof *bk->b);
    memcpy(&bk->b[i], lines, n * sizeof *lines);
    bk->n += n - 1;
    free(lines);
    return 0;
}

/* ---- detection and opening ------------------------------------------------------- */
static int dir_has_day(const char *path, const char *ym)
{
    DIR *dr = opendir(path);
    struct dirent *e;
    int found = 0;
    if (!dr) return 0;
    while (!found && (e = readdir(dr)))
        if (strlen(e->d_name) == 12 && digits(e->d_name, 8) && !strncmp(e->d_name, ym, 6) && !strcasecmp(e->d_name + 8, ".txt"))
            found = 1;
    closedir(dr);
    return found;
}

int book_detect(const char *path)
{
    char base[NAME_MAX + 1];
    struct stat st;
    base_name(path, base, sizeof base);
    if (stat(path, &st)) return !strcmp(base, "Pomera_memo") ? BOOK_DIARY : -1;
    if (S_ISDIR(st.st_mode)) {
        if (!strcmp(base, "Pomera_memo")) return BOOK_DIARY;
        if (strlen(base) == 6 && digits(base, 6) && dir_has_day(path, base)) return BOOK_DIARY;
        return -1;
    }
    if (!S_ISREG(st.st_mode)) return -1;
    unsigned char magic[4] = {0};
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    size_t got = fread(magic, 1, 4, fp);
    fclose(fp);
    if (got == 4 && magic[0] == 'P' && magic[1] == 'K' && ((magic[2] == 3 && magic[3] == 4) || (magic[2] == 5 && magic[3] == 6))) {
        ZipArchive *z = NULL;
        char prefix[PATH_MAX];
        if (zip_open(path, &z, NULL, 0)) return -1;
        int k = kakuyomu_prefix(z, prefix, sizeof prefix);
        zip_close(z);
        return k ? -1 : BOOK_KAKUYOMU;
    }
    return BOOK_MARKDOWN;
}

int book_open(const char *path, const BookOptions *opt, int year, Book **out, char *err, size_t errlen)
{
    *out = NULL;
    int kind = book_detect(path);
    if (kind < 0) {
        struct stat st;
        if (stat(path, &st)) seterr(err, errlen, T("開けませんでした: %s"), strerror(errno));
        else seterr(err, errlen, "%s", T("本として開けない形です"));
        return -1;
    }
    Book *bk = calloc(1, sizeof *bk);
    if (!bk || !(bk->path = abs_path(path))) { free(bk); seterr(err, errlen, "%s", T("メモリが足りません")); return -1; }
    bk->source = (BookSource)kind;
    int rc = kind == BOOK_KAKUYOMU ? open_kakuyomu(bk, path, opt, err, errlen)
           : kind == BOOK_DIARY ? open_diary(bk, path, year, err, errlen)
           : open_markdown(bk, path, err, errlen);
    if (rc) { book_close(bk); return -1; }
    *out = bk;
    return 0;
}
