// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* RGA1 against the CPU for FDTP's screens, and what a photograph costs
 * (docs/hwaccel/FDTP.md 5.2). Built by rgabench.sh with FDTP's own objects;
 * on the Pomera, under the device lock:
 *   rgabench rga            a text screen of 85 x 25 cells
 *   rgabench jpg FILE...    libjpeg and the shrinking, as imageview.c loads
 * wall / cpu: ms, the mean of N runs (cpu: this thread's). */
#define _POSIX_C_SOURCE 200809L
#include "raster.h"
#include "font24.h"
#include "img_decode.h"
#include "rga.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <jpeglib.h>
#define N 40
static double at(clockid_t c) { struct timespec t; clock_gettime(c, &t); return (double)t.tv_sec * 1000 + (double)t.tv_nsec / 1e6; }
static double w0, c0;
static void start(void) { w0 = at(CLOCK_MONOTONIC); c0 = at(CLOCK_THREAD_CPUTIME_ID); }
static void stop(const char *what, int n)
{ printf("%-58s wall %6.2f  cpu %6.2f ms\n", what, (at(CLOCK_MONOTONIC) - w0) / n, (at(CLOCK_THREAD_CPUTIME_ID) - c0) / n); }
/* A page of kana and kanji (a wide character every two cells), one colour. */
static void page(Cells *c, int first)
{
    cells_init(c); c->frame = 0;
    for (int y = 0; y < FD_ROWS; ++y)
        for (int x = 0; x + 1 < FD_COLS; x += 2) {
            uint32_t k = (uint32_t)((first + y) * 53 + x * 7) % 400;
            cells_put(c, x, y, k < 80 ? 0x3042 + k : 0x4e00 + (k - 80) * 8, WHITE, BG);
        }
}
static int compare(const char *what, const struct vop_buf *b, const Canvas *c)
{
    int most = 0; long n = 0;
    for (int y = 0; y < c->h; ++y) for (int x = 0; x < c->w; ++x) {
        const uint8_t *p = b->map + (size_t)y * b->pitch[0] + x * 4, *q = CANVAS_PX(c, x, y); int m = 0;
        for (int i = 0; i < 3; ++i) if (abs(p[i] - q[i]) > m) m = abs(p[i] - q[i]);
        n += m != 0; if (m > most) most = m;
    }
    printf("  %s: %ld pixels differ, by %d at most\n", what, n, most);
    return most;
}
static void show(struct vop_buf *b, const Canvas *c, int y0, int y1)
{ for (int y = y0; y < y1; ++y) memcpy(b->map + (size_t)y * b->pitch[0], CANVAS_ROW(c, y), (size_t)c->w * 4); }
/* Quarters of cover of a cell, as raster.c works them out. */
static void quarters(uint32_t code, int part, unsigned char *n)
{
    const Font24Glyph *g = font24_lookup(code);
    for (int y = 0; y < 24; ++y) for (int x = 0; x < 12; ++x) {
        int s = 0;
        for (int d = 0; d < 4; ++d) {
            int u = (2 * (x + (part == 2 ? 12 : 0)) + (d & 1)) / 3, v = (2 * y + (d >> 1)) / 3;
            s += u < g->width && v < 16 && (g->rows[v] >> (g->width - 1 - u) & 1);
        }
        n[y * 12 + x] = (unsigned char)(s * 255 / 4);
    }
}
#define ATLAS 1024
static struct { uint32_t code; int part; } key[ATLAS];
static int keys;
static int slot_of(const Cell *v)
{
    for (int i = 0; i < keys; ++i) if (key[i].code == v->code && key[i].part == v->part) return i;
    key[keys].code = v->code; key[keys].part = v->part;
    return keys++;
}
static int bench_rga(void)
{
    struct vop *v; int e = vop_open(&v, -1), rga;
    if (e < 0) { fprintf(stderr, "vop: %s\n", strerror(-e)); return 1; }
    if ((rga = rga_open()) < 0) { fprintf(stderr, "rga: %s\n", strerror(-rga)); vop_close(v); return 1; }
    struct vop_buf b[2], mask; Canvas *c = malloc(sizeof *c); static Cells cells, next;
    screen_apply(screen_choose(0, 0, 1024, 600)); canvas_init(c);
    /* The mask: bytes of cover (R8); 64 slots of 16 x 24 a row, then 25 strips of a text row. */
    const int mw = 1024, strips = ATLAS / 64 * 24;
    if (vop_buf_new(v, 1024, 600, DRM_FORMAT_XBGR8888, &b[0]) || vop_buf_new(v, 1024, 600, DRM_FORMAT_XBGR8888, &b[1]) ||
        vop_buf_new(v, mw / 4, strips + 600, DRM_FORMAT_XRGB8888, &mask)) return 1;
    int h[2] = { rga_import_buf(rga, v, &b[0]), rga_import_buf(rga, v, &b[1]) }, hm = rga_import_buf(rga, v, &mask);
    struct rga1_surf s[2] = { rga_surf(h[0], &b[0]), rga_surf(h[1], &b[1]) }, m = rga_surf(hm, &mask);
    m.format = DRM_FORMAT_R8;
    FDRect r[FD_ROWS_MAX];
    static struct rga1_op op[RGA1_MAX_OPS];
    page(&cells, 0); raster_update(c, &cells, r);
    printf("-- one frame, %d x %d cells\n", FD_COLS, FD_ROWS);
    start(); for (int i = 0; i < N; ++i) { cells_invalidate(&cells); raster_update(c, &cells, r); } stop("draw every cell into the canvas, CPU", N);
    start(); for (int i = 0; i < N; ++i) show(&b[i & 1], c, 0, 600); stop("copy the canvas to the framebuffer, CPU", N);
    start(); for (int i = 0; i < N; ++i) { struct rga1_op o = rga_copy(s[i & 1], 0, 0, 1024, 600, s[!(i & 1)], 0, 0, 1024, 600, 0); e |= rga_run(rga, &o, 1, NULL); }
    stop("copy framebuffer to framebuffer, RGA", N);
    printf("-- one line further\n");
    start(); for (int i = 0; i < N; ++i) { cells_invalidate(&cells); raster_update(c, &cells, r); show(&b[i & 1], c, 0, 600); }
    stop("A now: draw all, copy all, CPU", N);
    start();
    for (int i = 0; i < N; ++i) {
        memmove(CANVAS_ROW(c, 24), CANVAS_ROW(c, 48), 1024 * 4 * 21 * 24);
        for (int x = 0; x < FD_COLS; ++x) cells.dirty[22][x] = 1;
        raster_update(c, &cells, r); show(&b[i & 1], c, 0, 600);
    }
    stop("B move the canvas, draw one row, copy all, CPU", N);
    start();
    for (int i = 0; i < N; ++i) {
        for (int x = 0; x < FD_COLS; ++x) cells.dirty[22][x] = 1;
        raster_update(c, &cells, r);
        struct rga1_op o[1] = { rga_copy(s[!(i & 1)], 0, 48, 1024, 504, s[i & 1], 0, 24, 1024, 504, 0) };
        e |= rga_run(rga, o, 1, NULL);
        show(&b[i & 1], c, 0, 24); show(&b[i & 1], c, 528, 600);
    }
    stop("C move by RGA from the shown one, one row by the CPU", N);
    start();
    for (int i = 0; i < N; ++i) {
        memmove(CANVAS_ROW(c, 24), CANVAS_ROW(c, 48), 1024 * 4 * 21 * 24);
        for (int x = 0; x < FD_COLS; ++x) cells.dirty[22][x] = 1;
        raster_update(c, &cells, r);
        struct rga1_op o[1] = { rga_copy(s[!(i & 1)], 0, 48, 1024, 504, s[i & 1], 0, 24, 1024, 504, 0) };
        e |= rga_run(rga, o, 1, NULL);
        show(&b[i & 1], c, 0, 24); show(&b[i & 1], c, 528, 600);
    }
    stop("D C with the canvas moved along too", N);
    printf("-- the characters\n");
    /* Each distinct cell once into the mask, then an operation per cell. */
    page(&next, 0); static short where[FD_ROWS_MAX][FD_COLS_MAX];
    for (int y = 0; y < FD_ROWS; ++y) for (int x = 0; x < FD_COLS; ++x) where[y][x] = (short)slot_of(&next.data[y][x]);
    unsigned char q[24 * 12];
    start();
    for (int i = 0; i < 5; ++i) for (int k = 0; k < keys; ++k) {
        quarters(key[k].code, key[k].part, q);
        rga_glyph_store(mask.map + (size_t)(k / 64 * 24) * mask.pitch[0] + k % 64 * 16, (int)mask.pitch[0], q, 12, 12, 24);
    }
    char line[96]; snprintf(line, sizeof line, "E1 the mask of %d distinct cells, CPU (once)", keys); stop(line, 5);
    canvas_init(c); page(&cells, 0); raster_update(c, &cells, r);
    show(&b[0], c, 0, 600); show(&b[1], c, 0, 600);
    start();
    for (int i = 0; i < N; ++i) {
        int n = 0;
        for (int y = 0; y < FD_ROWS; ++y) for (int x = 0; x < FD_COLS; ++x) {
            int k = where[y][x];
            op[n] = rga_glyph(m, k % 64 * 16, k / 64 * 24, s[0], CANVAS_GRID_X + x * 12, y * 24, 12, 24, 0xffffffff);
            op[n].flags = RGA1_F_OPAQUE; op[n].color2 = 0xff000055;
            if (++n == RGA1_MAX_OPS) { e |= rga_run(rga, op, n, NULL); n = 0; }
        }
        if (n) e |= rga_run(rga, op, n, NULL);
    }
    stop("E2 every cell by RGA, an operation each", N);
    compare("E2", &b[0], c);
    /* The covers of a row side by side (from cached memory), one operation a row and colour. */
    unsigned char *store = malloc((size_t)keys * 288), row[24][1024];
    for (int k = 0; k < keys; ++k) quarters(key[k].code, key[k].part, store + k * 288);
    start();
    for (int i = 0; i < N; ++i) {
        for (int y = 0; y < FD_ROWS; ++y) {
            for (int x = 0; x < FD_COLS; ++x) { const unsigned char *g = store + where[y][x] * 288; for (int j = 0; j < 24; ++j) memcpy(row[j] + x * 12, g + j * 12, 12); }
            for (int j = 0; j < 24; ++j) {
                uint32_t w[256]; memcpy(w, row[j], 1024);
                for (int x = 0; x < 256; x += 2) { uint32_t t = __builtin_bswap32(w[x]); w[x] = __builtin_bswap32(w[x + 1]); w[x + 1] = t; }
                memcpy(mask.map + (size_t)(strips + y * 24 + j) * mask.pitch[0], w, 1024);
            }
            op[y] = rga_glyph(m, 0, strips + y * 24, s[1], CANVAS_GRID_X, y * 24, FD_W, 24, 0xffffffff);
            op[y].flags = RGA1_F_OPAQUE; op[y].color2 = 0xff000055;
        }
        e |= rga_run(rga, op, FD_ROWS, NULL);
    }
    stop("F rows of cover by the CPU, coloured by RGA", N);
    compare("F", &b[1], c);
    printf("rga errors: %d\n", e);
    vop_restore(v); vop_buf_free(v, &b[0]); vop_buf_free(v, &b[1]); vop_buf_free(v, &mask); vop_close(v); close(rga);
    return e != 0;
}
static int bench_jpg(const char *path)
{
    unsigned char head[65536]; FILE *f = fopen(path, "rb"); if (!f) { perror(path); return 1; }
    while (fread(head, 1, sizeof head, f) == sizeof head) { }   /* from the page cache after this */
    fclose(f);
    int w = 0, h = 0, denom = 0;
    for (int d = 1; d <= 8; d *= 2) {
        struct jpeg_decompress_struct c; struct jpeg_error_mgr err; c.err = jpeg_std_error(&err);
        start();
        for (int i = 0; i < 3; ++i) {
            f = fopen(path, "rb"); jpeg_create_decompress(&c); jpeg_stdio_src(&c, f); jpeg_read_header(&c, TRUE);
            w = (int)c.image_width; h = (int)c.image_height; c.scale_num = 1; c.scale_denom = (unsigned)d; jpeg_start_decompress(&c);
            JSAMPROW row = malloc((size_t)c.output_width * 3);
            while (c.output_scanline < c.output_height) jpeg_read_scanlines(&c, &row, 1);
            free(row); jpeg_finish_decompress(&c); jpeg_destroy_decompress(&c); fclose(f);
        }
        char line[96]; snprintf(line, sizeof line, "%dx%d libjpeg alone at 1/%d", w, h, d); stop(line, 3);
    }
    (void)denom;
    const int max[3][2] = { { 996, 504 }, { 0, 0 }, { 0, 0 } };
    for (int k = 0; k < 2; ++k) {
        Img im; char err[192]; int mw = k ? w : max[0][0], mh = k ? h : max[0][1];
        start(); for (int i = 0; i < 3; ++i) { if (img_load(path, mw, mh, &im, err, sizeof err)) { puts(err); return 1; } if (i < 2) img_free(&im); }
        char line[96]; snprintf(line, sizeof line, "img_load to fit %d x %d: %d x %d", mw, mh, im.width, im.height); stop(line, 3); img_free(&im);
    }
    return 0;
}
int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "rga")) return bench_rga();
    if (argc > 2 && !strcmp(argv[1], "jpg")) { for (int i = 2; i < argc; ++i) if (bench_jpg(argv[i])) return 1; return 0; }
    fprintf(stderr, "usage: rgabench rga | jpg FILE...\n");
    return 2;
}
