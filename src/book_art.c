// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* The book mode's pictures (book_art.h, docs/FDTP_装丁本_設計.md 9). */
#include "book_art.h"
#include "img_decode.h"
#include "i18n.h"
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#define BOOK_ART_MAX 4096   /* the largest side a .rgba may have */

static int is_dir(const char *p)
{
    struct stat st;
    return p && !stat(p, &st) && S_ISDIR(st.st_mode);
}

const char *book_art_dir(void)
{
    static char dir[4096 + 16];
    const char *env = getenv("FDTP_BOOK_ART");
    if (env && *env) return env;
    if (is_dir("/usr/share/fdtp/book")) return "/usr/share/fdtp/book";
    if (dir[0]) return dir;
    char exe[4096];
    int found = 0;
#ifdef __APPLE__
    uint32_t size = sizeof(exe);
    found = _NSGetExecutablePath(exe, &size) == 0;
#else
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) { exe[n] = 0; found = 1; }
#endif
    /* A relative start (../fdtp-preview): the real path first. */
    char real[PATH_MAX];
    if (found && realpath(exe, real) && strlen(real) < sizeof(exe)) strcpy(exe, real);
    /* build/fdtp -> build -> the tree -> the tree/book/art */
    for (int i = 0; found && i < 2; ++i) {
        char *slash = strrchr(exe, '/');
        if (!slash) { found = 0; break; }
        *slash = 0;
    }
    if (!found) return NULL;
    /* PREFIX/bin/fdtp (make install) -> PREFIX/share/fdtp/book */
    snprintf(dir, sizeof(dir), "%s/share/fdtp/book", exe);
    if (is_dir(dir)) return dir;
    /* the public tree (tools/make_public.sh) keeps them in data/book/art */
    snprintf(dir, sizeof(dir), "%s/data/book/art", exe);
    if (is_dir(dir)) return dir;
    snprintf(dir, sizeof(dir), "%s/book/art", exe);
    return dir;
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int book_art_load(const char *name, BookImage *out, char *err, size_t errlen)
{
    memset(out, 0, sizeof(*out));
    const char *dir = book_art_dir();
    char path[4096 + 16 + 256];
    if (!dir) { if (errlen) snprintf(err, errlen, T("本の絵の置き場が分かりません")); return -1; }
    if ((size_t)snprintf(path, sizeof(path), "%s/%s.rgba", dir, name) >= sizeof(path)) {
        if (errlen) snprintf(err, errlen, T("本の絵を開けません: %s"), name);
        return -1;
    }
    FILE *f = fopen(path, "rb");
    if (!f) { if (errlen) snprintf(err, errlen, T("本の絵を開けません: %s"), path); return -1; }
    /* "FDBK": raw w*h*4 bytes follow; "FDBZ": the same bytes, zlib-compressed
     * (what tools/gen_book_art.py writes, to keep the tree small). */
    unsigned char head[12];
    struct stat st;
    int ok = fread(head, 1, sizeof(head), f) == sizeof(head) && !fstat(fileno(f), &st);
    int z = ok && !memcmp(head, "FDBZ", 4);
    ok = ok && (z || !memcmp(head, "FDBK", 4));
    uint32_t w = ok ? le32(head + 4) : 0, h = ok ? le32(head + 8) : 0;
    ok = ok && w >= 1 && h >= 1 && w <= BOOK_ART_MAX && h <= BOOK_ART_MAX &&
         (z ? st.st_size > 12 : (uint64_t)st.st_size == 12 + (uint64_t)w * h * 4);
    size_t need = (size_t)w * h * 4;
    unsigned char *px = ok ? malloc(need) : NULL;
    if (px && z) {
        size_t zn = (size_t)st.st_size - 12;
        unsigned char *zb = malloc(zn);
        uLongf got = need;
        ok = zb && fread(zb, 1, zn, f) == zn && uncompress(px, &got, zb, zn) == Z_OK && got == need;
        free(zb);
    } else {
        ok = px && fread(px, 1, need, f) == need;
    }
    fclose(f);
    if (!ok) {
        free(px);
        if (errlen) snprintf(err, errlen, T("本の絵が壊れています: %s"), path);
        return -1;
    }
    out->w = (int)w; out->h = (int)h; out->rgba = px;
    return 0;
}

int book_image_load(const char *path, int max_w, int max_h, BookImage *out, char *err, size_t errlen)
{
    memset(out, 0, sizeof(*out));
    Img img;
    if (img_load(path, max_w, max_h, &img, err, errlen)) return -1;
    size_t n = (size_t)img.width * (size_t)img.height;
    unsigned char *px = malloc(n * 4);
    if (!px) {
        img_free(&img);
        if (errlen) snprintf(err, errlen, "%s", strerror(ENOMEM));
        return -1;
    }
    for (size_t i = 0; i < n; ++i) {
        memcpy(px + i * 4, img.pixels + i * 3, 3);
        px[i * 4 + 3] = 255;
    }
    out->w = img.width; out->h = img.height; out->rgba = px;
    img_free(&img);
    return 0;
}

void book_image_free(BookImage *im)
{
    if (!im) return;
    free(im->rgba);
    memset(im, 0, sizeof(*im));
}

/* Straight alpha over the canvas (which is opaque). */
static inline void over(unsigned char *d, int r, int g, int b, int a)
{
    if (a <= 0) return;
    if (a >= 255) { d[0] = (unsigned char)r; d[1] = (unsigned char)g; d[2] = (unsigned char)b; }
    else {
        int k = 255 - a;
        d[0] = (unsigned char)((r * a + d[0] * k + 127) / 255);
        d[1] = (unsigned char)((g * a + d[1] * k + 127) / 255);
        d[2] = (unsigned char)((b * a + d[2] * k + 127) / 255);
    }
    d[3] = 255;
}

/* r clipped to the canvas; 0 when nothing is left. */
static int clip(const Canvas *c, FDRect *r)
{
    int x0 = r->x < 0 ? 0 : r->x, y0 = r->y < 0 ? 0 : r->y;
    int x1 = r->x + r->w > c->w ? c->w : r->x + r->w, y1 = r->y + r->h > c->h ? c->h : r->y + r->h;
    if (x1 <= x0 || y1 <= y0) return 0;
    r->x = x0; r->y = y0; r->w = x1 - x0; r->h = y1 - y0;
    return 1;
}

void book_blit(Canvas *c, const BookImage *im, int x, int y)
{
    if (!im || !im->rgba) return;
    FDRect r = {x, y, im->w, im->h};
    if (!clip(c, &r)) return;
    for (int j = r.y; j < r.y + r.h; ++j) {
        const unsigned char *s = im->rgba + ((size_t)(j - y) * im->w + (r.x - x)) * 4;
        unsigned char *d = CANVAS_PX(c, r.x, j);
        for (int i = 0; i < r.w; ++i, s += 4, d += 4) {
            /* Paper and leather are opaque: a whole pixel at once. */
            if (s[3] == 255) memcpy(d, s, 4);
            else over(d, s[0], s[1], s[2], s[3]);
        }
    }
}

void book_blit_scaled(Canvas *c, const BookImage *im, FDRect dst)
{
    if (!im || !im->rgba || dst.w <= 0 || dst.h <= 0) return;
    FDRect r = dst;
    if (!clip(c, &r)) return;
    /* Source span of each destination column: [x0, x1), at least one pixel. */
    int *span = malloc(sizeof(int) * 2 * (size_t)r.w);
    if (!span) return;
    for (int i = 0; i < r.w; ++i) {
        int dx = r.x + i - dst.x;
        int s0 = (int)((int64_t)dx * im->w / dst.w), s1 = (int)((int64_t)(dx + 1) * im->w / dst.w);
        if (s1 <= s0) s1 = s0 + 1;
        if (s1 > im->w) s1 = im->w;
        span[2 * i] = s0; span[2 * i + 1] = s1;
    }
    for (int j = 0; j < r.h; ++j) {
        int dy = r.y + j - dst.y;
        int t0 = (int)((int64_t)dy * im->h / dst.h), t1 = (int)((int64_t)(dy + 1) * im->h / dst.h);
        if (t1 <= t0) t1 = t0 + 1;
        if (t1 > im->h) t1 = im->h;
        unsigned char *d = CANVAS_PX(c, r.x, r.y + j);
        for (int i = 0; i < r.w; ++i, d += 4) {
            /* Area average on premultiplied colour. */
            uint32_t sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
            for (int t = t0; t < t1; ++t) {
                const unsigned char *s = im->rgba + ((size_t)t * im->w + span[2 * i]) * 4;
                for (int u = span[2 * i]; u < span[2 * i + 1]; ++u, s += 4) {
                    sr += (uint32_t)s[0] * s[3]; sg += (uint32_t)s[1] * s[3]; sb += (uint32_t)s[2] * s[3];
                    sa += s[3]; ++n;
                }
            }
            if (!sa) continue;
            over(d, (int)(sr / sa), (int)(sg / sa), (int)(sb / sa), (int)((sa + n / 2) / n));
        }
    }
    free(span);
}

void book_fill(Canvas *c, FDRect r, uint32_t rgb, int alpha)
{
    if (alpha <= 0 || !clip(c, &r)) return;
    if (alpha >= 255) { canvas_fill(c, r.x, r.y, r.w, r.h, rgb); return; }
    int cr = (int)(rgb >> 16 & 255), cg = (int)(rgb >> 8 & 255), cb = (int)(rgb & 255);
    for (int j = r.y; j < r.y + r.h; ++j) {
        unsigned char *d = CANVAS_PX(c, r.x, j);
        for (int i = 0; i < r.w; ++i, d += 4) over(d, cr, cg, cb, alpha);
    }
}

#define GUTTER_W 34
void book_gutter(Canvas *c, int x, int y, int h)
{
    /* Shadow colour R0.25 G0.15 B0.08, at most 32 %, quadratic towards the
     * fold; the line on the fold R0.2 G0.1 B0.05 at 55 %. */
    int alpha[GUTTER_W];
    for (int d = 0; d < GUTTER_W; ++d) {
        double t = (double)(GUTTER_W - d) / GUTTER_W;
        alpha[d] = (int)lround(0.32 * t * t * 255.0);
    }
    /* Row by row: a column at a time touches another page of memory at every pixel. */
    FDRect r = {x - GUTTER_W, y, 2 * GUTTER_W, h};
    if (!clip(c, &r)) return;
    for (int j = r.y; j < r.y + r.h; ++j) {
        unsigned char *p = CANVAS_PX(c, r.x, j);
        for (int i = r.x; i < r.x + r.w; ++i, p += 4)
            over(p, 0x40, 0x26, 0x14, alpha[i < x ? x - 1 - i : i - x]);   /* left of the fold : right of it */
    }
    book_fill(c, (FDRect){x - 1, y, 2, h}, 0x331a0d, (int)lround(0.55 * 255.0));
}

/* ---- tint ------------------------------------------------------------------ */
static void to_hsv(double r, double g, double b, double *h, double *s, double *v)
{
    double mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b)), d = mx - mn;
    *v = mx;
    *s = mx > 0 ? d / mx : 0;
    if (d <= 0) { *h = 0; return; }
    if (mx == r) *h = fmod((g - b) / d, 6.0);
    else if (mx == g) *h = (b - r) / d + 2.0;
    else *h = (r - g) / d + 4.0;
    *h *= 60.0;
    if (*h < 0) *h += 360.0;
}
static void from_hsv(double h, double s, double v, double *r, double *g, double *b)
{
    double c = v * s, hp = fmod(h, 360.0) / 60.0, x = c * (1 - fabs(fmod(hp, 2.0) - 1)), m = v - c;
    double rr = 0, gg = 0, bb = 0;
    if (hp < 1) { rr = c; gg = x; }
    else if (hp < 2) { rr = x; gg = c; }
    else if (hp < 3) { gg = c; bb = x; }
    else if (hp < 4) { gg = x; bb = c; }
    else if (hp < 5) { rr = x; bb = c; }
    else { rr = c; bb = x; }
    *r = rr + m; *g = gg + m; *b = bb + m;
}
static double ramp(double v, double lo, double hi)
{
    return v <= lo ? 0 : v >= hi ? 1 : (v - lo) / (hi - lo);
}

/* How much of a pixel is the red leather, 0..1. Measured on cover_blank
 * (2026-12-17): the leather is hue -8..-5 degrees, saturation 0.52..0.76,
 * value 0.63..0.88; the heart jewel -20..-6, brighter (to 0.97); the roses
 * +3..+22, less saturated (0.29..0.64); the gold about +30..+40. Colour
 * alone cannot part the heart from the leather fully: the bright and the
 * far-hued parts of it are kept. */
static double leather(double h, double s, double v)
{
    double d = h > 180 ? h - 360 : h;                         /* -180..180 */
    double hue = d < -7 ? 1 - ramp(-7 - d, 7, 13) : 1 - ramp(d + 7, 13, 19);  /* full -14..+6 */
    return hue * ramp(s, 0.42, 0.52) * ramp(v, 0.04, 0.10) * (1 - ramp(v, 0.90, 0.96));
}

void book_image_tint(BookImage *im, uint32_t rgb)
{
    if (!im || !im->rgba) return;
    double th, ts, tv;
    to_hsv((rgb >> 16 & 255) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0, &th, &ts, &tv);
    size_t n = (size_t)im->w * (size_t)im->h;
    /* The leather's typical value and saturation. The hue and the
     * saturation move to the colour's (relative to the leather's own, so the
     * grain is kept); the value is kept, and only a darker colour darkens it
     * (a black or navy cover is dark; a bright colour such as Kakuyomu's
     * #EE2323 keeps the deep leather instead of a pale salmon). */
    unsigned hv[64] = {0}, hs[64] = {0}, total = 0;
    for (size_t i = 0; i < n; ++i) {
        const unsigned char *p = im->rgba + i * 4;
        double h, s, v;
        to_hsv(p[0] / 255.0, p[1] / 255.0, p[2] / 255.0, &h, &s, &v);
        if (leather(h, s, v) >= 1) { ++hv[(int)(v * 63.0)]; ++hs[(int)(s * 63.0)]; ++total; }
    }
    double mid = 0.7, smid = 0.64;
    for (unsigned k = 0, acc = 0; total && k < 64; ++k)
        if ((acc += hv[k]) * 2 >= total) { mid = (k + 0.5) / 63.0; break; }
    for (unsigned k = 0, acc = 0; total && k < 64; ++k)
        if ((acc += hs[k]) * 2 >= total) { smid = (k + 0.5) / 63.0; break; }
    double scale = tv < mid ? tv / mid : 1.0, sscale = smid > 0 ? ts / smid : 1.0;
    for (size_t i = 0; i < n; ++i) {
        unsigned char *p = im->rgba + i * 4;
        double h, s, v;
        to_hsv(p[0] / 255.0, p[1] / 255.0, p[2] / 255.0, &h, &s, &v);
        double w = leather(h, s, v);
        if (w <= 0) continue;
        double d = h > 180 ? h - 360 : h;
        double nh = th + d + 7;                      /* keep the small hue spread */
        nh = fmod(nh + 360.0, 360.0);
        double ns = s * sscale, nv = v * scale;
        double r, g, b;
        from_hsv(nh, ns > 1 ? 1 : ns, nv > 1 ? 1 : nv, &r, &g, &b);
        p[0] = (unsigned char)lround(p[0] * (1 - w) + r * 255 * w);
        p[1] = (unsigned char)lround(p[1] * (1 - w) + g * 255 * w);
        p[2] = (unsigned char)lround(p[2] * (1 - w) + b * 255 * w);
    }
}
