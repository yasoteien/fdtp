// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* The book mode's outline font (book_font.h, docs/FDTP_装丁本_設計.md 4).
 * The file is read once into a HarfBuzz blob (mapped); FreeType draws from
 * the same memory, so drawing never opens or reads a file. */
#include "book_font.h"
#include "i18n.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>
#include <hb-ot.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef BOOK_FONT_CACHE_MAX
#define BOOK_FONT_CACHE_MAX 2000   /* glyph bitmaps kept; the oldest goes first */
#endif
#define BUCKETS 1024

typedef struct Cached {
    uint32_t glyph;
    int px;
    int w, h, left, top;          /* bitmap size; left/top from the pen, FreeType's sense */
    unsigned char *a;             /* w*h coverage */
    struct Cached *next;          /* in the bucket */
    struct Cached *newer, *older; /* the use order */
} Cached;

struct BookFont {
    hb_blob_t *blob;
    hb_face_t *hface;
    hb_font_t *hfont;
    hb_buffer_t *buf;
    FT_Library lib;
    FT_Face face;
    int face_px;
    Cached *bucket[BUCKETS];
    Cached *newest, *oldest;
    int count;
};

static char custom_path[4096];

void book_font_set_path(const char *path)
{
    snprintf(custom_path, sizeof(custom_path), "%s", path ? path : "");
}

static int readable(const char *p) { return p && *p && !access(p, R_OK); }

const char *book_font_default_path(void)
{
    if (readable(custom_path)) return custom_path;
    static const char noto[] = "/usr/share/fonts/opentype/noto/NotoSerifCJK-Bold.ttc";
    if (readable(noto)) return noto;
#ifdef __APPLE__
    static const char hiragino[] = "/System/Library/Fonts/ヒラギノ明朝 ProN.ttc"; /* i18n:keep */
    if (readable(hiragino)) return hiragino;
#endif
    return NULL;
}

static const char *missing_message(void) { return T("フォントが見つかりません（fonts-noto-cjk を入れてください）"); }

int book_font_open(const char *path, BookFont **out, char *err, size_t errlen)
{
    *out = NULL;
    if (!readable(path)) { if (errlen) snprintf(err, errlen, "%s", missing_message()); return -1; }
    BookFont *f = calloc(1, sizeof(*f));
    if (!f) { if (errlen) snprintf(err, errlen, "%s", missing_message()); return -1; }
    f->blob = hb_blob_create_from_file_or_fail(path);
    unsigned len = 0;
    const char *data = f->blob ? hb_blob_get_data(f->blob, &len) : NULL;
    if (!data || !len || FT_Init_FreeType(&f->lib)) goto bad;
    /* The face: in a collection, the one whose family names Japan ("Noto
     * Serif CJK JP"); else the first. */
    unsigned faces = hb_face_count(f->blob), index = 0;
    for (unsigned i = 0; i < faces; ++i) {
        FT_Face probe;
        if (FT_New_Memory_Face(f->lib, (const FT_Byte *)data, (FT_Long)len, (FT_Long)i, &probe)) continue;
        int jp = probe->family_name && strstr(probe->family_name, " JP");
        FT_Done_Face(probe);
        if (jp) { index = i; break; }
    }
    if (FT_New_Memory_Face(f->lib, (const FT_Byte *)data, (FT_Long)len, (FT_Long)index, &f->face)) goto bad;
    f->hface = hb_face_create(f->blob, index);
    f->hfont = hb_font_create(f->hface);   /* HarfBuzz's own OpenType functions (vmtx, VORG) */
    f->buf = hb_buffer_create();
    if (!hb_buffer_allocation_successful(f->buf)) goto bad;
    *out = f;
    return 0;
bad:
    if (errlen) snprintf(err, errlen, T("フォントを読めません: %s"), path);
    book_font_close(f);
    return -1;
}

void book_font_close(BookFont *f)
{
    if (!f) return;
    for (Cached *c = f->newest, *next; c; c = next) { next = c->older; free(c->a); free(c); }
    if (f->buf) hb_buffer_destroy(f->buf);
    if (f->hfont) hb_font_destroy(f->hfont);
    if (f->hface) hb_face_destroy(f->hface);
    if (f->face) FT_Done_Face(f->face);
    if (f->lib) FT_Done_FreeType(f->lib);
    if (f->blob) hb_blob_destroy(f->blob);
    free(f);
}

static void shape(BookFont *f, int px, int vertical, const uint32_t *cp, size_t n)
{
    hb_buffer_clear_contents(f->buf);
    hb_buffer_add_codepoints(f->buf, cp, (int)n, 0, (int)n);
    hb_buffer_set_direction(f->buf, vertical ? HB_DIRECTION_TTB : HB_DIRECTION_LTR);
    /* Set, not guessed: a run of only "…" would be guessed as Common. */
    hb_buffer_set_script(f->buf, HB_SCRIPT_HAN);
    hb_buffer_set_language(f->buf, hb_language_from_string("ja", -1));
    hb_font_set_scale(f->hfont, px * 64, px * 64);
    hb_shape(f->hfont, f->buf, NULL, 0);
}

size_t book_font_shape(BookFont *f, int px, int vertical, const uint32_t *cp, size_t n,
                       BookGlyph *out, size_t cap)
{
    if (!f || !n || px <= 0) return 0;
    shape(f, px, vertical, cp, n);
    unsigned count = 0;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(f->buf, &count);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(f->buf, &count);
    size_t m = count < cap ? count : cap;
    for (size_t i = 0; i < m; ++i) {
        /* In TTB, HarfBuzz has already subtracted the glyph's vertical origin
         * from the offsets: they place the glyph's own (horizontal) origin
         * relative to the pen on the column's centre line at the em box's top. */
        out[i] = (BookGlyph){info[i].codepoint, info[i].cluster, pos[i].x_advance, pos[i].y_advance,
                             pos[i].x_offset, pos[i].y_offset};
    }
    return m;
}

/* ---- the bitmap cache ------------------------------------------------------- */
static unsigned slot(int px, uint32_t glyph) { return (glyph * 2654435761u ^ (unsigned)px * 40503u) % BUCKETS; }

static void unlink_use(BookFont *f, Cached *c)
{
    if (c->newer) c->newer->older = c->older; else f->newest = c->older;
    if (c->older) c->older->newer = c->newer; else f->oldest = c->newer;
    c->newer = c->older = NULL;
}
static void push_newest(BookFont *f, Cached *c)
{
    c->older = f->newest; c->newer = NULL;
    if (f->newest) f->newest->newer = c; else f->oldest = c;
    f->newest = c;
}
static void evict_oldest(BookFont *f)
{
    Cached *c = f->oldest;
    if (!c) return;
    unlink_use(f, c);
    for (Cached **p = &f->bucket[slot(c->px, c->glyph)]; *p; p = &(*p)->next)
        if (*p == c) { *p = c->next; break; }
    free(c->a); free(c);
    --f->count;
}

static Cached *bitmap(BookFont *f, int px, uint32_t glyph)
{
    unsigned s = slot(px, glyph);
    for (Cached *c = f->bucket[s]; c; c = c->next)
        if (c->glyph == glyph && c->px == px) {
            if (f->newest != c) { unlink_use(f, c); push_newest(f, c); }
            return c;
        }
    if (f->face_px != px) {
        if (FT_Set_Pixel_Sizes(f->face, 0, (FT_UInt)px)) return NULL;
        f->face_px = px;
    }
    if (FT_Load_Glyph(f->face, glyph, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) ||
        FT_Render_Glyph(f->face->glyph, FT_RENDER_MODE_NORMAL)) return NULL;
    FT_GlyphSlot g = f->face->glyph;
    FT_Bitmap *b = &g->bitmap;
    Cached *c = calloc(1, sizeof(*c));
    if (!c) return NULL;
    c->glyph = glyph; c->px = px;
    c->w = (int)b->width; c->h = (int)b->rows; c->left = g->bitmap_left; c->top = g->bitmap_top;
    if (c->w > 0 && c->h > 0) {
        c->a = malloc((size_t)c->w * c->h);
        if (!c->a) { free(c); return NULL; }
        for (int y = 0; y < c->h; ++y) {
            const unsigned char *row = b->pitch >= 0 ? b->buffer + (size_t)y * b->pitch
                                                     : b->buffer + (size_t)(c->h - 1 - y) * (size_t)(-b->pitch);
            if (b->pixel_mode == FT_PIXEL_MODE_GRAY) memcpy(c->a + (size_t)y * c->w, row, (size_t)c->w);
            else for (int x = 0; x < c->w; ++x)   /* mono, from an embedded bitmap */
                c->a[(size_t)y * c->w + x] = (row[x >> 3] >> (7 - (x & 7)) & 1) ? 255 : 0;
        }
    } else c->w = c->h = 0;
    while (f->count >= BOOK_FONT_CACHE_MAX) evict_oldest(f);
    c->next = f->bucket[s]; f->bucket[s] = c;
    push_newest(f, c);
    ++f->count;
    return c;
}

/* Rounds 26.6 to whole pixels. */
static int px26(int v) { return v >= 0 ? (v + 32) >> 6 : -((-v + 32) >> 6); }

static void blend(Canvas *cv, const Cached *g, int ox, int oy, uint32_t rgb)
{
    int cr = (int)(rgb >> 16 & 255), cg = (int)(rgb >> 8 & 255), cb = (int)(rgb & 255);
    int x0 = ox + g->left, y0 = oy - g->top;
    const CanvasPixel full = canvas_pixel(rgb);
    for (int y = 0; y < g->h; ++y) {
        int yy = y0 + y;
        if (yy < 0 || yy >= cv->h) continue;
        const unsigned char *a = g->a + (size_t)y * g->w;
        for (int x = 0; x < g->w; ++x) {
            int xx = x0 + x, k = a[x];
            if (!k || xx < 0 || xx >= cv->w) continue;
            unsigned char *d = CANVAS_PX(cv, xx, yy);
            if (k == 255) { *(CanvasPixel *)(void *)d = full; continue; }
            int m = 255 - k;
            d[0] = (unsigned char)((cr * k + d[0] * m + 127) / 255);
            d[1] = (unsigned char)((cg * k + d[1] * m + 127) / 255);
            d[2] = (unsigned char)((cb * k + d[2] * m + 127) / 255);
            d[3] = 255;
        }
    }
}

void book_font_draw(BookFont *f, Canvas *c, int px, const BookGlyph *g, int x, int y, uint32_t rgb)
{
    if (!f || !c || !g || px <= 0) return;
    Cached *b = bitmap(f, px, g->glyph);
    if (!b || !b->w) return;
    /* HarfBuzz's y is up, the canvas's down. In vertical text the offsets
     * carry the vertical origin (see book_font_shape). */
    blend(c, b, x + px26(g->x_offset), y - px26(g->y_offset), rgb);
}

/* ---- one line of UTF-8 ------------------------------------------------------- */
#define LINE_MAX_CP 1024

static size_t utf8_decode(const char *s, uint32_t *cp, size_t cap)
{
    const unsigned char *p = (const unsigned char *)s;
    size_t n = 0;
    while (*p && n < cap) {
        uint32_t c = *p++;
        int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        if (c >= 0x80 && c < 0xc0) { cp[n++] = 0xfffd; continue; }
        if (more) c &= 0x3f >> more;
        for (; more && (*p & 0xc0) == 0x80; --more) c = c << 6 | (*p++ & 0x3f);
        cp[n++] = more ? 0xfffd : c;
    }
    return n;
}

int book_font_text_width(BookFont *f, int px, const char *utf8)
{
    if (!f || !utf8 || px <= 0) return 0;
    uint32_t cp[LINE_MAX_CP];
    size_t n = utf8_decode(utf8, cp, LINE_MAX_CP);
    if (!n) return 0;
    shape(f, px, 0, cp, n);
    unsigned count = 0;
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(f->buf, &count);
    int w = 0;
    for (unsigned i = 0; i < count; ++i) w += pos[i].x_advance;
    return px26(w);
}

int book_font_text(BookFont *f, Canvas *c, int px, int x, int y, const char *utf8, uint32_t rgb, int max_width)
{
    if (!f || !c || !utf8 || px <= 0) return 0;
    uint32_t cp[LINE_MAX_CP];
    size_t n = utf8_decode(utf8, cp, LINE_MAX_CP);
    if (!n) return 0;
    static BookGlyph g[LINE_MAX_CP];
    size_t m = book_font_shape(f, px, 0, cp, n, g, LINE_MAX_CP);
    if (f->face_px != px) {
        if (FT_Set_Pixel_Sizes(f->face, 0, (FT_UInt)px)) return 0;
        f->face_px = px;
    }
    /* y is the top of the em box (the full-width square of Japanese type:
     * 0.88 em above the baseline in Noto CJK and Hiragino), not of the font's
     * ascender (1.16 em in Noto), so a line of px dots sits centred in a row
     * of px dots (2026-12-17: the contents' lines looked low in their rows). */
    int baseline = y + (px * 88 + 50) / 100;
    int pen = 0;   /* 26.6 */
    for (size_t i = 0; i < m; ++i) {
        if (max_width >= 0 && px26(pen + g[i].x_advance) > max_width) break;
        book_font_draw(f, c, px, &g[i], x + px26(pen), baseline, rgb);
        pen += g[i].x_advance;
    }
    return px26(pen);
}
