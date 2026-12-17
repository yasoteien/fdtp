// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* The book mode's line reader: Markdown, front matter, Aozora Bunko notes,
 * CriticMarkup (book_md.h). */
#include "book_md.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NONE ((size_t)-1)

/* ---- small helpers -------------------------------------------------------- */
uint32_t *book_utf8_decode(const char *s, size_t n, size_t *out_n)
{
    uint32_t *a = malloc((n ? n : 1) * sizeof *a);
    size_t k = 0;
    if (!a) { *out_n = 0; return NULL; }
    const unsigned char *p = (const unsigned char *)s;
    size_t i = 0;
    while (i < n) {
        unsigned c = p[i];
        uint32_t cp = 0xfffd;
        size_t len = 1, need = 0;
        if (c < 0x80) cp = c;
        else if ((c & 0xe0) == 0xc0) { cp = c & 0x1f; need = 1; }
        else if ((c & 0xf0) == 0xe0) { cp = c & 0x0f; need = 2; }
        else if ((c & 0xf8) == 0xf0) { cp = c & 0x07; need = 3; }
        if (need) {
            {
                size_t j;
                for (j = 1; j <= need; ++j)
                    if (i + j >= n || (p[i + j] & 0xc0) != 0x80) break;
                if (j <= need) cp = 0xfffd;
                else {
                    for (j = 1; j <= need; ++j) cp = (cp << 6) | (p[i + j] & 0x3f);
                    len = need + 1;
                }
            }
        }
        a[k++] = cp;
        i += len;
    }
    *out_n = k;
    return a;
}

static size_t utf8_put(char *o, uint32_t cp)
{
    if (cp < 0x80) { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xc0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 0x3f)); return 2; }
    if (cp < 0x10000) {
        o[0] = (char)(0xe0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 0x3f)); o[2] = (char)(0x80 | (cp & 0x3f));
        return 3;
    }
    o[0] = (char)(0xf0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3f)); o[3] = (char)(0x80 | (cp & 0x3f));
    return 4;
}

static char *cps_to_utf8(const uint32_t *a, size_t n)
{
    char *o = malloc(n * 4 + 1);
    size_t k = 0;
    if (!o) return NULL;
    for (size_t i = 0; i < n; ++i) k += utf8_put(o + k, a[i]);
    o[k] = 0;
    return o;
}

void book_blocks_clear(Book *bk)
{
    for (size_t i = 0; i < bk->n; ++i) {
        free(bk->b[i].text); free(bk->b[i].style); free(bk->b[i].path); free(bk->b[i].caption);
    }
    free(bk->b);
    bk->b = NULL; bk->n = bk->cap = 0;
}

Block *book_add_styled(Book *bk, BlockKind kind, const uint32_t *text, const uint8_t *style, size_t len)
{
    Block *b = book_add(bk, kind, text, len);
    if (!b || !style) return b;
    size_t i;
    for (i = 0; i < len && !style[i]; ++i) {}
    if (i == len) return b;
    b->style = malloc(len);
    if (!b->style) return NULL;
    memcpy(b->style, style, len);
    return b;
}

Block *book_add_utf8(Book *bk, BlockKind kind, const char *s, size_t n)
{
    size_t k;
    uint32_t *a = book_utf8_decode(s, n, &k);
    if (!a) return NULL;
    Block *b = book_add(bk, kind, a, k);
    free(a);
    return b;
}

static int is_space(uint32_t c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f' || c == 0x3000 || c == 0xa0 ||
           c == 0x1680 || (c >= 0x2000 && c <= 0x200a) || c == 0x202f || c == 0x205f || c == 0xfeff;
}
static int ascii_alnum(uint32_t c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
/* a[0..n) begins with the UTF-8 literal lit: its length in code points, else 0. */
static size_t lit_match(const uint32_t *a, size_t n, const char *lit)
{
    size_t k, ln = strlen(lit);
    uint32_t *l = book_utf8_decode(lit, ln, &k);
    size_t r = 0;
    if (l && k <= n && !memcmp(a, l, k * sizeof *l)) r = k;
    free(l);
    return r;
}
static size_t find_bytes(const char *s, size_t n, size_t from, const char *pat)
{
    size_t pn = strlen(pat);
    for (size_t i = from; i + pn <= n; ++i)
        if (!memcmp(s + i, pat, pn)) return i;
    return NONE;
}
/* Leading and trailing white space (ASCII, U+3000) of a code point range. */
static void trim(const uint32_t *a, size_t n, size_t *b, size_t *e)
{
    size_t i = 0, j = n;
    while (i < j && is_space(a[i])) ++i;
    while (j > i && is_space(a[j - 1])) --j;
    *b = i; *e = j;
}

/* A growing byte buffer. */
typedef struct { char *p; size_t n, cap; int fail; } Buf;
static void buf_put(Buf *b, const char *s, size_t n)
{
    if (b->fail) return;
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 128;
        while (cap < b->n + n + 1) cap *= 2;
        char *p = realloc(b->p, cap);
        if (!p) { b->fail = 1; return; }
        b->p = p; b->cap = cap;
    }
    if (n) memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

/* Moves the blocks of src to the end of dst. 0, or -1 when out of memory. */
static int move_blocks(Book *dst, Book *src)
{
    int rc = 0;
    for (size_t i = 0; i < src->n; ++i) {
        Block *b = rc ? NULL : book_add(dst, src->b[i].kind, NULL, 0);
        if (!b) { rc = -1; continue; }
        free(b->text);
        *b = src->b[i];
        memset(&src->b[i], 0, sizeof src->b[i]);
    }
    book_blocks_clear(src);
    return rc;
}

/* ---- numbers in Aozora notes ---------------------------------------------- */
static int kanji_digit(uint32_t c)
{
    static const uint32_t k[] = {0x3007, 0x4e00, 0x4e8c, 0x4e09, 0x56db, 0x4e94, 0x516d, 0x4e03, 0x516b, 0x4e5d};
    for (int i = 0; i < 10; ++i) if (k[i] == c) return i;
    return -1;
}
/* A number written in ASCII, full-width or kanji digits (十 too); the code
 * points used in *used. -1 when there is none. */
static int note_number(const uint32_t *a, size_t n, size_t *used)
{
    size_t i = 0;
    int v = 0, any = 0;
    while (i < n) {
        uint32_t c = a[i];
        int d = -1;
        if (c >= '0' && c <= '9') d = (int)(c - '0');
        else if (c >= 0xff10 && c <= 0xff19) d = (int)(c - 0xff10);
        else if ((d = kanji_digit(c)) < 0 && c == 0x5341) { /* 十 */
            v = (any ? (v ? v : 1) : 1) * 10;
            any = 1; ++i;
            continue;
        }
        if (d < 0) break;
        if (any && i > 0 && a[i - 1] == 0x5341) v += d;
        else v = v * 10 + d;
        any = 1;
        ++i;
        if (v > 1000) break;
    }
    *used = i;
    return any ? v : -1;
}

/* ---- Aozora notes ［＃...］ -------------------------------------------------- */
enum { NOTE_OTHER, NOTE_PAGEBREAK, NOTE_FROM, NOTE_END, NOTE_LINE, NOTE_DOT, NOTE_TCY };
typedef struct { int kind, number; size_t target, target_n; } Note;

/* a[i] starts a note: its length (through ］) and what it is; 0 when not a note. */
static size_t note_at(const uint32_t *a, size_t n, size_t i, Note *note)
{
    if (i + 2 >= n || a[i] != 0xff3b || a[i + 1] != 0xff03) return 0; /* ［＃ */
    size_t c = i + 2, j = c;
    memset(note, 0, sizeof *note);
    note->kind = NOTE_OTHER;
    if (a[c] == 0x300c) { /* 「...」: the target may hold ］ */
        size_t q = c + 1;
        while (q < n && a[q] != 0x300d) ++q;
        if (q >= n) return 0;
        note->target = c + 1; note->target_n = q - c - 1;
        j = q + 1;
    }
    while (j < n && a[j] != 0xff3d) ++j;
    if (j >= n) return 0;
    const uint32_t *x = a + c;
    size_t xn = j - c, u = 0;
    if (a[c] == 0x300c) {
        size_t rest = c + 2 + note->target_n; /* after 」 */
        if (j - rest == 3 && lit_match(a + rest, j - rest, "に傍点")) note->kind = NOTE_DOT; /* i18n:keep */
        else if (j - rest == 4 && lit_match(a + rest, j - rest, "は縦中横")) note->kind = NOTE_TCY; /* i18n:keep */
    } else if (xn == 4 && lit_match(x, xn, "改ページ")) note->kind = NOTE_PAGEBREAK; /* i18n:keep */
    else if (xn == 9 && lit_match(x, xn, "ここで字下げ終わり")) note->kind = NOTE_END; /* i18n:keep */
    else if (lit_match(x, xn, "ここから")) { /* i18n:keep */
        int v = note_number(x + 4, xn - 4, &u);
        if (v >= 0 && lit_match(x + 4 + u, xn - 4 - u, "字下げ")) { note->kind = NOTE_FROM; note->number = v; } /* i18n:keep */
    } else {
        int v = note_number(x, xn, &u);
        if (v >= 0 && xn - u == 3 && lit_match(x + u, xn - u, "字下げ")) { note->kind = NOTE_LINE; note->number = v; } /* i18n:keep */
    }
    return j + 1 - i;
}

/* ---- inline marks ----------------------------------------------------------- */
typedef struct { uint32_t *t; uint8_t *st; size_t n; } Run;
typedef struct { size_t start, count, used; uint32_t ch; int open, close; } Delim;

/* Finds text (non-deleted) equal to tg[0..tn) ending right before end, or
 * else the last one before end; marks it with flag. */
static void mark_before(const uint32_t *a, const uint8_t *del, uint8_t *st, size_t end,
                        const uint32_t *tg, size_t tn, uint8_t flag)
{
    if (!tn) return;
    size_t *idx = malloc(end * sizeof *idx + 1), m = 0;
    if (!idx) return;
    for (size_t i = 0; i < end; ++i) if (!del[i]) idx[m++] = i;
    for (size_t k = m; k >= tn; --k) {
        size_t s = k - tn, j;
        for (j = 0; j < tn && a[idx[s + j]] == tg[j]; ++j) {}
        if (j == tn) {
            for (j = 0; j < tn; ++j) st[idx[s + j]] |= flag;
            break;
        }
    }
    free(idx);
}

/* Inline marks of a[0..n): escapes, CriticMarkup, Aozora notes in the text,
 * **bold**, *emphasis* and _emphasis_. Comments {>>...<<} go to metas as
 * BK_META. The result has the marks removed and a style per code point. */
static int inline_parse(const uint32_t *a, size_t n, Run *out, Book *metas, size_t line, int src_file, int draft)
{
    uint8_t *del = calloc(n + 1, 1), *lit = calloc(n + 1, 1), *st = calloc(n + 1, 1);
    Delim *d = NULL;
    size_t nd = 0;
    int rc = -1;
    memset(out, 0, sizeof *out);
    if (!del || !lit || !st) goto done;
    /* Backslash escapes of the marks. */
    for (size_t i = 0; i + 1 < n; ++i)
        if (a[i] == '\\' && !lit[i] && strchr("*_\\{}[]!#>-<`", (int)a[i + 1]) && a[i + 1] < 0x80) {
            del[i] = 1; lit[i + 1] = 1; ++i;
        }
    /* CriticMarkup. */
    for (size_t i = 0; i + 2 < n; ++i) {
        if (lit[i] || del[i] || a[i] != '{') continue;
        uint32_t c1 = a[i + 1], c2 = a[i + 2], e1, e2;
        int kind;
        if (c1 == '+' && c2 == '+') { kind = ST_INS; e1 = '+'; e2 = '+'; }
        else if (c1 == '-' && c2 == '-') { kind = ST_DEL; e1 = '-'; e2 = '-'; }
        else if (c1 == '>' && c2 == '>') { kind = 0; e1 = '<'; e2 = '<'; }
        else continue;
        size_t j;
        for (j = i + 3; j + 2 < n; ++j)
            if (a[j] == e1 && a[j + 1] == e2 && a[j + 2] == '}' && !lit[j]) break;
        if (j + 2 >= n) continue;
        del[i] = del[i + 1] = del[i + 2] = del[j] = del[j + 1] = del[j + 2] = 1;
        if (kind) for (size_t k = i + 3; k < j; ++k) st[k] |= (uint8_t)kind;
        else {
            size_t b0, e0;
            trim(a + i + 3, j - i - 3, &b0, &e0);
            Block *mb = book_add(metas, BK_META, a + i + 3 + b0, e0 - b0);
            if (!mb) goto done;
            mb->src_line = line; mb->src_file = src_file; mb->draft = draft;
            for (size_t k = i + 3; k < j; ++k) del[k] = 1;
        }
        i = j + 2;
    }
    /* Aozora notes inside the text: emphasis dots and tate-chu-yoko mark the
     * text before them; every other note is dropped. */
    for (size_t i = 0; i < n; ++i) {
        Note note;
        size_t len;
        if (del[i] || lit[i] || !(len = note_at(a, n, i, &note))) continue;
        if (note.kind == NOTE_DOT || note.kind == NOTE_TCY)
            mark_before(a, del, st, i, a + note.target, note.target_n, note.kind == NOTE_DOT ? ST_DOT : ST_TCY);
        for (size_t k = i; k < i + len; ++k) del[k] = 1;
        i += len - 1;
    }
    /* Emphasis: runs of * and _ (simplified CommonMark: an opener has no
     * white space after it, a closer none before it; _ is not used inside
     * ASCII words). */
    d = malloc((n + 1) * sizeof *d);
    if (!d) goto done;
    for (size_t i = 0; i < n; ++i) {
        if (del[i] || lit[i] || (a[i] != '*' && a[i] != '_')) continue;
        size_t j = i;
        while (j < n && a[j] == a[i] && !del[j] && !lit[j]) ++j;
        uint32_t prev = 0, next = 0;
        int has_prev = 0, has_next = 0;
        for (size_t k = i; k-- > 0;) if (!del[k]) { prev = a[k]; has_prev = 1; break; }
        for (size_t k = j; k < n; ++k) if (!del[k]) { next = a[k]; has_next = 1; break; }
        Delim *x = &d[nd++];
        x->start = i; x->count = j - i; x->used = 0; x->ch = a[i];
        x->open = has_next && !is_space(next);
        x->close = has_prev && !is_space(prev);
        if (a[i] == '_') {
            if (has_prev && ascii_alnum(prev)) x->open = 0;
            if (has_next && ascii_alnum(next)) x->close = 0;
        }
        i = j - 1;
    }
    for (size_t k = 0; k < nd; ++k) {
        Delim *c = &d[k];
        if (!c->close) continue;
        while (c->count > 0) {
            size_t o;
            for (o = k; o-- > 0;)
                if (d[o].count > 0 && d[o].open && d[o].ch == c->ch) break;
            if (o == NONE) break;
            Delim *p = &d[o];
            size_t use = p->count >= 2 && c->count >= 2 ? 2 : 1;
            size_t inner_from = p->start + p->count, inner_to = c->start;
            for (size_t q = p->start + p->count - use; q < p->start + p->count; ++q) del[q] = 1;
            for (size_t q = c->start; q < c->start + use; ++q) del[q] = 1;
            for (size_t q = inner_from; q < inner_to; ++q) st[q] |= use == 2 ? ST_BOLD : ST_DOT;
            p->count -= use;
            c->count -= use; c->start += use;
            for (size_t q = o + 1; q < k; ++q) d[q].count = 0;
        }
    }
    /* Compact. */
    out->t = malloc((n + 1) * sizeof *out->t);
    out->st = malloc(n + 1);
    if (!out->t || !out->st) { free(out->t); free(out->st); memset(out, 0, sizeof *out); goto done; }
    for (size_t i = 0; i < n; ++i)
        if (!del[i]) { out->t[out->n] = a[i]; out->st[out->n] = st[i]; ++out->n; }
    rc = 0;
done:
    free(del); free(lit); free(st); free(d);
    return rc;
}

static void run_free(Run *r) { free(r->t); free(r->st); memset(r, 0, sizeof *r); }

/* Adds a block from text with inline marks; metas from {>> <<} follow it. */
static Block *add_inline(BookMd *m, BlockKind kind, const uint32_t *a, size_t n, size_t line)
{
    Run r;
    Book metas = {0};
    if (inline_parse(a, n, &r, &metas, line, m->src_file, m->draft)) { book_blocks_clear(&metas); m->fail = 1; return NULL; }
    Book *dst = kind == BK_FOOTNOTE ? &m->notes : m->bk;
    Block *b = book_add_styled(dst, kind, r.t, r.st, r.n);
    run_free(&r);
    if (!b) { book_blocks_clear(&metas); m->fail = 1; return NULL; }
    b->src_line = line; b->src_file = m->src_file; b->draft = m->draft;
    size_t at = (size_t)(b - dst->b);
    if (move_blocks(m->bk, &metas)) { m->fail = 1; return NULL; }
    return &dst->b[at];
}

static Block *add_plain(BookMd *m, BlockKind kind, const uint32_t *a, size_t n, size_t line)
{
    Block *b = book_add(m->bk, kind, a, n);
    if (!b) { m->fail = 1; return NULL; }
    b->src_line = line; b->src_file = m->src_file; b->draft = m->draft;
    return b;
}

/* ---- images ---------------------------------------------------------------- */
static int hexv(uint32_t c)
{
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
    return -1;
}
/* dir + "/" + rel, %XX decoded, "." and ".." removed (lexically). */
static char *resolve_path(const char *dir, const char *rel)
{
    Buf raw = {0};
    for (size_t i = 0; rel[i]; ++i) {
        int h, l;
        if (rel[i] == '%' && (h = hexv((unsigned char)rel[i + 1])) >= 0 && (l = hexv((unsigned char)rel[i + 2])) >= 0) {
            char c = (char)(h * 16 + l);
            buf_put(&raw, &c, 1);
            i += 2;
        } else buf_put(&raw, rel + i, 1);
    }
    if (raw.fail || !raw.p) { free(raw.p); return NULL; }
    if (strstr(raw.p, "://")) return raw.p;
    Buf all = {0};
    if (raw.p[0] != '/') { buf_put(&all, dir ? dir : ".", strlen(dir ? dir : ".")); buf_put(&all, "/", 1); }
    buf_put(&all, raw.p, raw.n);
    free(raw.p);
    if (all.fail) { free(all.p); return NULL; }
    /* Normalize. */
    char *o = malloc(all.n + 2);
    size_t on = 0;
    if (!o) { free(all.p); return NULL; }
    const char *p = all.p;
    while (*p) {
        while (*p == '/') ++p;
        const char *e = p;
        while (*e && *e != '/') ++e;
        size_t sn = (size_t)(e - p);
        if (sn == 0) break;
        if (sn == 1 && p[0] == '.') {}
        else if (sn == 2 && p[0] == '.' && p[1] == '.') {
            while (on > 0 && o[on - 1] != '/') --on;
            if (on > 0) --on;
        } else {
            o[on++] = '/';
            memcpy(o + on, p, sn); on += sn;
        }
        p = e;
    }
    if (on == 0) o[on++] = '/';
    o[on] = 0;
    free(all.p);
    return o;
}

typedef struct { size_t alt, alt_n, dest, dest_n, title, title_n; int has_title; } Img;
/* ![alt](dest "title") at a[i]: its length, 0 when not one. */
static size_t image_at(const uint32_t *a, size_t n, size_t i, Img *im)
{
    memset(im, 0, sizeof *im);
    if (i + 1 >= n || a[i] != '!' || a[i + 1] != '[') return 0;
    size_t j = i + 2;
    while (j < n && a[j] != ']') ++j;
    if (j + 1 >= n || a[j + 1] != '(') return 0;
    im->alt = i + 2; im->alt_n = j - i - 2;
    j += 2;
    while (j < n && (a[j] == ' ' || a[j] == '\t')) ++j;
    if (j < n && a[j] == '<') {
        size_t s = ++j;
        while (j < n && a[j] != '>') ++j;
        if (j >= n) return 0;
        im->dest = s; im->dest_n = j - s;
        ++j;
    } else {
        size_t s = j;
        int depth = 0;
        while (j < n && a[j] != ' ' && a[j] != '\t') {
            if (a[j] == '(') ++depth;
            else if (a[j] == ')') { if (!depth) break; --depth; }
            ++j;
        }
        im->dest = s; im->dest_n = j - s;
    }
    while (j < n && (a[j] == ' ' || a[j] == '\t')) ++j;
    if (j < n && (a[j] == '"' || a[j] == '\'' || a[j] == '(')) {
        uint32_t close = a[j] == '(' ? ')' : a[j];
        size_t s = ++j;
        while (j < n && a[j] != close) ++j;
        if (j >= n) return 0;
        im->title = s; im->title_n = j - s; im->has_title = 1;
        ++j;
        while (j < n && (a[j] == ' ' || a[j] == '\t')) ++j;
    }
    if (j >= n || a[j] != ')' || im->dest_n == 0) return 0;
    return j + 1 - i;
}

/* The line is images only: adds them. 1 when it was, 0 when not. */
static int image_line(BookMd *m, const uint32_t *a, size_t n, size_t line)
{
    size_t i = 0, count = 0;
    Img im;
    while (i < n) {
        while (i < n && is_space(a[i])) ++i;
        if (i >= n) break;
        size_t len = image_at(a, n, i, &im);
        if (!len) return 0;
        i += len; ++count;
    }
    if (!count) return 0;
    for (i = 0; i < n;) {
        while (i < n && is_space(a[i])) ++i;
        if (i >= n) break;
        i += image_at(a, n, i, &im);
        char *dest = cps_to_utf8(a + im.dest, im.dest_n), *alt = cps_to_utf8(a + im.alt, im.alt_n);
        char *path = dest ? resolve_path(m->dir, dest) : NULL;
        free(dest);
        Block *b = path && alt ? add_plain(m, BK_IMAGE, NULL, 0, line) : NULL;
        if (!b) { free(path); free(alt); m->fail = 1; return 1; }
        b->path = path; b->caption = alt;
        b->role = IMG_INLINE;
        if (im.has_title && im.title_n == 3 && lit_match(a + im.title, 3, "見開き")) /* i18n:keep */
            b->role = IMG_SPREAD;
    }
    return 1;
}

/* ---- one line ---------------------------------------------------------------- */
static int scene_line(const uint32_t *a, size_t n)
{
    uint32_t ch = 0;
    size_t count = 0;
    for (size_t i = 0; i < n; ++i) {
        if (a[i] == ' ' || a[i] == '\t' || a[i] == 0x3000) continue;
        if (a[i] != '-' && a[i] != '*' && a[i] != '_') return 0;
        if (ch && a[i] != ch) return 0;
        ch = a[i]; ++count;
    }
    return count >= 3;
}

static void set_title(BookMd *m, const uint32_t *a, size_t n)
{
    if (m->bk->title) return;
    if (!(m->bk->title = cps_to_utf8(a, n))) m->fail = 1;
}

/* A line without comments. blank_ok: an empty line is an empty paragraph. */
static void md_line(BookMd *m, const uint32_t *a0, size_t n0, size_t line, int blank_ok)
{
    const uint32_t *a = a0;
    size_t n = n0;
    if (n == 0) { if (blank_ok) add_plain(m, BK_PARA, NULL, 0, line); return; }
    size_t tb, te;
    trim(a, n, &tb, &te);
    /* Lines of Aozora notes only. */
    if (te > tb) {
        size_t i = tb;
        int only = 1;
        Note note;
        while (i < te) {
            size_t len = note_at(a, te, i, &note);
            if (!len) { only = 0; break; }
            i += len;
            while (i < te && is_space(a[i])) ++i;
        }
        if (only) {
            for (i = tb; i < te;) {
                size_t len = note_at(a, te, i, &note);
                if (note.kind == NOTE_PAGEBREAK) add_plain(m, BK_PAGEBREAK, NULL, 0, line);
                else if (note.kind == NOTE_FROM) m->indent = note.number;
                else if (note.kind == NOTE_END) m->indent = 0;
                i += len;
                while (i < te && is_space(a[i])) ++i;
            }
            return;
        }
    }
    /* ［＃○字下げ］ at the head of the line. */
    int indent = m->indent;
    {
        Note note;
        size_t len = note_at(a, n, 0, &note);
        if (len && note.kind == NOTE_LINE) { indent = note.number; a += len; n -= len; }
    }
    /* Headings: #, ##, ### (the space after them may be absent). */
    size_t sp = 0;
    while (sp < 3 && sp < n && a[sp] == ' ') ++sp;
    if (sp < n && a[sp] == '#' && a == a0) {
        size_t h = sp;
        while (h < n && a[h] == '#') ++h;
        size_t level = h - sp;
        size_t b = h, e = n;
        while (b < e && (a[b] == ' ' || a[b] == '\t' || a[b] == 0x3000)) ++b;
        while (e > b && is_space(a[e - 1])) --e;
        /* A closing run of # after a space. */
        size_t c = e;
        while (c > b && a[c - 1] == '#') --c;
        if (c < e && c > b && (a[c - 1] == ' ' || a[c - 1] == '\t')) { e = c; while (e > b && is_space(a[e - 1])) --e; }
        if (level <= 3 && e > b) {
            BlockKind k = level == 1 ? BK_TITLE : level == 2 ? BK_CHAPTER : BK_EPISODE;
            Block *bl = add_inline(m, k, a + b, e - b, line);
            if (bl && k == BK_TITLE) { set_title(m, bl->text, bl->len); m->title_done = 1; }
            return;
        }
    }
    if (a == a0 && scene_line(a, n)) { add_plain(m, BK_SCENE, NULL, 0, line); return; }
    if (a == a0 && sp < n && a[sp] == '>') {
        size_t i = sp;
        while (i < n && a[i] == '>') { ++i; if (i < n && a[i] == ' ') ++i; }
        add_inline(m, BK_QUOTE, a + i, n - i, line);
        return;
    }
    /* [^id]: a footnote. */
    if (a == a0 && n > 4 && a[0] == '[' && a[1] == '^') {
        size_t j = 2;
        while (j < n && a[j] != ']' && !is_space(a[j])) ++j;
        if (j > 2 && j + 1 < n && a[j] == ']' && a[j + 1] == ':') {
            size_t s = j + 2;
            while (s < n && (a[s] == ' ' || a[s] == '\t')) ++s;
            char *id = cps_to_utf8(a + 2, j - 2);
            Block *bl = id ? add_inline(m, BK_FOOTNOTE, a + s, n - s, line) : NULL;
            if (!bl) { free(id); m->fail = 1; return; }
            bl->caption = id;
            return;
        }
    }
    if (a == a0 && image_line(m, a, n, line)) return;
    Block *bl = add_inline(m, BK_PARA, a, n, line);
    if (bl) bl->indent = indent;
}

static void md_line_utf8(BookMd *m, const char *s, size_t n, size_t line, int blank_ok)
{
    size_t k;
    uint32_t *a = book_utf8_decode(s, n, &k);
    if (!a) { m->fail = 1; return; }
    md_line(m, a, k, line, blank_ok);
    free(a);
}

/* ---- front matter ---------------------------------------------------------- */
static int field_header(const NLine *l, const char *name)
{
    char want[64];
    snprintf(want, sizeof want, "【%s】", name); /* i18n:keep */
    return l->len == strlen(want) && !memcmp(l->s, want, l->len);
}
static int any_header(const NLine *l)
{
    static const char open[] = "【", close[] = "】"; /* i18n:keep */
    return l->len > 6 && !memcmp(l->s, open, 3) && !memcmp(l->s + l->len - 3, close, 3);
}
static int blank_line(const NLine *l)
{
    size_t k, b, e;
    uint32_t *a = book_utf8_decode(l->s, l->len, &k);
    if (!a) return 0;
    trim(a, k, &b, &e);
    free(a);
    return b == e;
}

/* The front matter of lines [0, r). */
static void front_matter(BookMd *m, const NLine *L, size_t r, size_t first_line)
{
    size_t i = 0;
    int seen = 0;
    while (i < r && !m->fail) {
        size_t line = first_line + i;
        if (field_header(&L[i], "作品タイトル") || field_header(&L[i], "ペンネーム")) { /* i18n:keep */
            int title = field_header(&L[i], "作品タイトル"); /* i18n:keep */
            size_t j = i + 1;
            seen = 1;
            while (j < r && blank_line(&L[j])) ++j;
            if (j < r && !any_header(&L[j])) {
                size_t k;
                uint32_t *a = book_utf8_decode(L[j].s, L[j].len, &k);
                if (!a) { m->fail = 1; return; }
                size_t b = 0, e;
                if (title && k > 0 && a[0] == '#' && (k < 2 || a[1] != '#')) b = 1;
                size_t tb, te;
                trim(a + b, k - b, &tb, &te);
                tb += b; te += b;
                Block *bl = add_inline(m, title ? BK_TITLE : BK_AUTHOR, a + tb, te - tb, first_line + j);
                if (bl && title) { set_title(m, bl->text, bl->len); m->title_done = 1; }
                else if (bl && !m->bk->author && !(m->bk->author = cps_to_utf8(bl->text, bl->len))) m->fail = 1;
                free(a);
                e = j + 1;
                (void)e;
                j++;
            }
            i = j;
            continue;
        }
        if (field_header(&L[i], "あらすじ")) { /* i18n:keep */
            size_t j = i + 1, e;
            seen = 1;
            while (j < r && !any_header(&L[j]) && !(L[j].len > 1 && L[j].s[0] == '#')) ++j;
            e = j;
            size_t b = i + 1;
            while (b < e && blank_line(&L[b])) ++b;
            while (e > b && blank_line(&L[e - 1])) --e;
            for (size_t k = b; k < e && !m->fail; ++k) {
                size_t cn;
                uint32_t *a = book_utf8_decode(L[k].s, L[k].len, &cn);
                if (!a) { m->fail = 1; return; }
                add_inline(m, BK_BLURB, a, cn, first_line + k);
                free(a);
            }
            i = j;
            continue;
        }
        if (!seen) {
            if (!blank_line(&L[i])) {
                Block *bl = book_add_utf8(m->bk, BK_META, L[i].s, L[i].len);
                if (!bl) { m->fail = 1; return; }
                bl->src_line = line; bl->src_file = m->src_file;
            }
            ++i;
            continue;
        }
        if (!blank_line(&L[i])) md_line_utf8(m, L[i].s, L[i].len, line, 0);
        ++i;
    }
}

/* ---- the reader ----------------------------------------------------------- */
void book_md_init(BookMd *m, Book *bk, const char *dir, int front)
{
    memset(m, 0, sizeof *m);
    m->bk = bk; m->dir = dir; m->front = front; m->src_file = -1;
}

/* ---- YAML front matter (Pandoc) -------------------------------------------- */
static int yaml_fence(const NLine *l)
{
    size_t n = l->len;
    while (n > 0 && (l->s[n - 1] == ' ' || l->s[n - 1] == '\t')) --n;
    return n == 3 && (!memcmp(l->s, "---", 3) || !memcmp(l->s, "...", 3));
}
/* A scalar value without its quotes; malloc'd. */
static char *yaml_value(const char *s, size_t n)
{
    while (n && (*s == ' ' || *s == '\t')) { ++s; --n; }
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) --n;
    if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') || (s[0] == '\'' && s[n - 1] == '\''))) { ++s; n -= 2; }
    char *o = malloc(n + 1);
    if (!o) return NULL;
    memcpy(o, s, n); o[n] = 0;
    return o;
}
/* Lines 1..close-1 hold the YAML: title, author and cover-image go to the
 * Book (before any # or 【作品タイトル】, so they win); the other keys (with
 * their indented or list lines) stay as one BK_META "yaml\n...". */
static void yaml_front(BookMd *m, const NLine *L, size_t close, size_t first_line)
{
    Buf rest = {0};
    int keep = 0;
    buf_put(&rest, "yaml", 4);
    for (size_t i = 1; i < close && !m->fail; ++i) {
        const char *s = L[i].s;
        size_t n = L[i].len;
        int top = n > 0 && s[0] != ' ' && s[0] != '\t' && s[0] != '-' && s[0] != '#';
        if (top) {
            const char *colon = memchr(s, ':', n);
            size_t kn = colon ? (size_t)(colon - s) : 0;
            char **dst = NULL;
            if (kn == 5 && !memcmp(s, "title", 5)) dst = &m->bk->title;
            else if (kn == 6 && !memcmp(s, "author", 6)) dst = &m->bk->author;
            else if (kn == 11 && !memcmp(s, "cover-image", 11)) dst = &m->bk->cover_path;
            char *v = dst ? yaml_value(colon + 1, n - kn - 1) : NULL;
            if (dst && !v) { m->fail = 1; break; }
            if (v && !*v) { free(v); v = NULL; dst = NULL; } /* a list or block value: kept as it is */
            if (dst) {
                if (dst == &m->bk->cover_path && *v) {
                    char *p = resolve_path(m->dir, v);
                    free(v);
                    if (!(v = p)) { m->fail = 1; break; }
                }
                free(*dst); *dst = v;
                keep = 0;
                continue;
            }
            keep = 1;
        } else if (!keep) continue; /* a continuation of a key read above */
        buf_put(&rest, "\n", 1);
        buf_put(&rest, s, n);
    }
    if (rest.fail) m->fail = 1;
    else if (rest.n > 4) {
        Block *bl = book_add_utf8(m->bk, BK_META, rest.p, rest.n);
        if (!bl) m->fail = 1;
        else { bl->src_line = first_line; bl->src_file = m->src_file; }
    }
    free(rest.p);
}

int book_md_lines(BookMd *m, const NLine *L, size_t count, size_t first_line)
{
    size_t i = 0, off = 0;
    if (m->front && first_line == 1 && count > 1 && L[0].len >= 3 && !memcmp(L[0].s, "---", 3) && yaml_fence(&L[0])) {
        size_t c;
        for (c = 1; c < count && !yaml_fence(&L[c]); ++c) {}
        if (c < count) {
            yaml_front(m, L, c, first_line);
            L += c + 1; count -= c + 1; first_line += c + 1;
        }
    }
    if (m->front) {
        m->front = 0;
        size_t r = 0, has = 0;
        for (r = 0; r < count; ++r) {
            const NLine *l = &L[r];
            if (l->len >= 2 && l->s[0] == '#' && l->s[1] == '#') break;
            if (field_header(l, "作品タイトル") || field_header(l, "ペンネーム") || field_header(l, "あらすじ")) /* i18n:keep */
                has = 1;
        }
        /* Without a ## heading after it the end of 【あらすじ】 is unknown: the
         * lines are then read as ordinary Markdown (shown, not lost). */
        if (has && r < count) { front_matter(m, L, r, first_line); i = r; }
    }
    while (i < count && !m->fail) {
        const char *s = L[i].s;
        size_t n = L[i].len, line = first_line + i, next_i = i + 1, next_off = 0, pos = off;
        Buf text = {0};
        Book metas = {0};
        int had = 0;
        buf_put(&text, "", 0);
        for (;;) {
            size_t p = find_bytes(s, n, pos, "<!--");
            if (p == NONE) { buf_put(&text, s + pos, n - pos); break; }
            size_t q = find_bytes(s, n, p + 4, "-->");
            if (q != NONE) {
                buf_put(&text, s + pos, p - pos);
                Buf c = {0};
                buf_put(&c, s + p + 4, q - p - 4);
                size_t k = 0;
                uint32_t *a = c.fail ? NULL : book_utf8_decode(c.p ? c.p : "", c.n, &k);
                size_t b, e;
                Block *bl = NULL;
                if (a) { trim(a, k, &b, &e); bl = book_add(&metas, BK_META, a + b, e - b); }
                if (bl) { bl->src_line = line; bl->src_file = m->src_file; bl->draft = m->draft; }
                else m->fail = 1;
                free(a); free(c.p);
                pos = q + 3; had = 1;
                continue;
            }
            size_t k2, q2 = NONE;
            for (k2 = i + 1; k2 < count; ++k2)
                if ((q2 = find_bytes(L[k2].s, L[k2].len, 0, "-->")) != NONE) break;
            if (k2 >= count) { buf_put(&text, s + pos, n - pos); break; }
            buf_put(&text, s + pos, p - pos);
            Buf c = {0};
            buf_put(&c, s + p + 4, n - p - 4);
            for (size_t k = i + 1; k < k2; ++k) { buf_put(&c, "\n", 1); buf_put(&c, L[k].s, L[k].len); }
            buf_put(&c, "\n", 1);
            buf_put(&c, L[k2].s, q2);
            size_t k = 0;
            uint32_t *a = c.fail ? NULL : book_utf8_decode(c.p, c.n, &k);
            size_t b, e;
            Block *bl = NULL;
            if (a) { trim(a, k, &b, &e); bl = book_add(&metas, BK_META, a + b, e - b); }
            if (bl) { bl->src_line = line; bl->src_file = m->src_file; bl->draft = m->draft; }
            else m->fail = 1;
            free(a); free(c.p);
            had = 1;
            next_i = k2; next_off = q2 + 3;
            if (next_off >= L[k2].len) { next_i = k2 + 1; next_off = 0; }
            break;
        }
        if (text.fail) m->fail = 1;
        else md_line_utf8(m, text.p, text.n, line, !had && off == 0);
        free(text.p);
        if (move_blocks(m->bk, &metas)) m->fail = 1;
        i = next_i; off = next_off;
    }
    return m->fail ? -1 : 0;
}

int book_md_finish(BookMd *m)
{
    return book_md_finish_into(m, m->bk);
}

int book_md_finish_into(BookMd *m, Book *notes)
{
    if (move_blocks(notes, &m->notes)) m->fail = 1;
    return m->fail ? -1 : 0;
}

int book_move_blocks(Book *dst, Book *src)
{
    return move_blocks(dst, src);
}
