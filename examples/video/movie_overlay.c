// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/*
 * movie_overlay.c - VPU でデコードした映像をプレーン 0 に、自前の画像をプレーン 1 に重ねて表示する最小のサンプル
 *
 *   MPEG-2 のファイル → V4L2 のステートレス API（リクエスト）→ dmabuf → DRM の atomic
 *
 * ゲームのムービーや、動画の上の字幕・操作表示を想定した構成。デコードしたフレームは CPU でコピーしない。
 * MPEG-2 を使うのは、ヘッダーの解析が短く済むため。H.264・H.265 でも、V4L2 と DRM の部分は同じ構成になる。
 *
 *   ビルド: cc -O2 -Wall -o movie_overlay movie_overlay.c $(pkg-config --cflags --libs libdrm)
 *   使い方: movie_overlay movie.m2v       再生（X11 を起動していないコンソールで実行。Ctrl+C で終了）
 *           movie_overlay -n movie.m2v    VPU も画面も使わず、ピクチャータイプ（I・P・B）を表示順に出力
 *
 * 対応: MPEG-2 の 4:2:0、フレーム構造のピクチャー、途中で解像度が変わらない動画。
 */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <linux/media.h>
#include <linux/videodev2.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

#define AHEAD 3                 /* 先読みするフレーム数 */
#define NCAP  8                 /* CAPTURE バッファの数: 参照 2 + 先読み 3 + 表示中 1 + デコード中 1 + 予備 1 */
#define BAR_H 48                /* オーバーレイバーの高さ */

static volatile sig_atomic_t quit;
static void on_signal(int s) { (void)s; quit = 1; }

static void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr);
    exit(1);                    /* fd が閉じると、プレーンはカーネルが解放し、コンソールの画面に戻る */
}
static int xioctl(int fd, unsigned long req, void *arg)
{
    int r;
    do r = ioctl(fd, req, arg); while (r < 0 && errno == EINTR);
    return r;
}
static int64_t now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

/* ---------------------------------------------------------------- 1. MPEG-2 のヘッダーの解析 */

struct bits { const uint8_t *p, *end; int bit; };
static uint32_t get(struct bits *b, int n)      /* 終端を越えたら 0 を返す */
{
    uint32_t v = 0;
    while (n--) {
        v = v << 1 | (b->p < b->end ? (*b->p >> (7 - b->bit)) & 1 : 0);
        if (++b->bit == 8) { b->bit = 0; if (b->p < b->end) b->p++; }
    }
    return v;
}

/* 規格で定められた既定の量子化行列（ジグザグ順。V4L2 に渡す順も、ビットストリーム中の順も同じ） */
static const uint8_t default_intra[64] = {
     8, 16, 16, 19, 16, 19, 22, 22, 22, 22, 22, 22, 26, 24, 26, 27,
    27, 27, 26, 26, 26, 26, 27, 27, 27, 29, 29, 29, 34, 34, 34, 29,
    29, 29, 27, 27, 29, 29, 32, 32, 34, 34, 37, 38, 37, 35, 35, 34,
    35, 38, 38, 40, 40, 40, 48, 48, 46, 46, 56, 56, 58, 69, 69, 83,
};

struct stream {
    const uint8_t *data; size_t size, pos;
    struct v4l2_ctrl_mpeg2_sequence seq;
    struct v4l2_ctrl_mpeg2_quantisation quant;
    int width, height, have_seq_ext;
    double fps;
};
struct picture { size_t off, len; struct v4l2_ctrl_mpeg2_picture ctrl; };

static void load_matrix(struct bits *b, uint8_t *luma, uint8_t *chroma)
{
    for (int i = 0; i < 64; i++) luma[i] = get(b, 8);
    if (chroma) memcpy(chroma, luma, 64);
}

/* 次の開始コード 00 00 01 xx の位置。無ければ size */
static size_t find_start(const struct stream *s, size_t i)
{
    for (; i + 4 <= s->size; i++)
        if (s->data[i] == 0 && s->data[i + 1] == 0 && s->data[i + 2] == 1) return i;
    return s->size;
}

/* 次のピクチャーを 1 枚分読む。1 = あり、0 = 終端。対応していないものは die */
static int next_picture(struct stream *s, struct picture *pic)
{
    static const double rates[16] = { 0, 24000 / 1001., 24, 25, 30000 / 1001., 30, 50, 60000 / 1001., 60 };
    int have_header = 0, have_ext = 0;
    memset(pic, 0, sizeof *pic);

    for (size_t i = find_start(s, s->pos); i < s->size; i = find_start(s, i + 4)) {
        uint8_t code = s->data[i + 3];
        struct bits b = { s->data + i + 4, s->data + s->size, 0 };

        if (code == 0xb3) {                                     /* sequence_header */
            int w = get(&b, 12), h = get(&b, 12);
            get(&b, 4);
            s->fps = rates[get(&b, 4)];
            get(&b, 18 + 1);
            s->seq.vbv_buffer_size = get(&b, 10);
            get(&b, 1);
            if (s->width && (w != s->width || h != s->height)) die("途中で解像度が変わる動画には対応していません");
            s->width = w; s->height = h;
            memcpy(s->quant.intra_quantiser_matrix, default_intra, 64);
            memcpy(s->quant.chroma_intra_quantiser_matrix, default_intra, 64);
            memset(s->quant.non_intra_quantiser_matrix, 16, 64);
            memset(s->quant.chroma_non_intra_quantiser_matrix, 16, 64);
            if (get(&b, 1)) load_matrix(&b, s->quant.intra_quantiser_matrix, s->quant.chroma_intra_quantiser_matrix);
            if (get(&b, 1)) load_matrix(&b, s->quant.non_intra_quantiser_matrix, s->quant.chroma_non_intra_quantiser_matrix);
        } else if (code == 0xb5) {                              /* extension */
            int id = get(&b, 4);
            if (id == 1) {                                      /* sequence_extension */
                s->seq.profile_and_level_indication = get(&b, 8);
                s->seq.flags = get(&b, 1) ? V4L2_MPEG2_SEQ_FLAG_PROGRESSIVE : 0;
                s->seq.chroma_format = get(&b, 2);
                if (get(&b, 4)) die("解像度が大きすぎます");
                get(&b, 12 + 1);
                s->seq.vbv_buffer_size |= get(&b, 8) << 10;
                get(&b, 1);
                int n = get(&b, 2), d = get(&b, 5);
                s->fps = s->fps * (n + 1) / (d + 1);
                s->have_seq_ext = 1;
            } else if (id == 3) {                               /* quant_matrix_extension */
                if (get(&b, 1)) load_matrix(&b, s->quant.intra_quantiser_matrix, s->quant.chroma_intra_quantiser_matrix);
                if (get(&b, 1)) load_matrix(&b, s->quant.non_intra_quantiser_matrix, s->quant.chroma_non_intra_quantiser_matrix);
                if (get(&b, 1)) load_matrix(&b, s->quant.chroma_intra_quantiser_matrix, NULL);
                if (get(&b, 1)) load_matrix(&b, s->quant.chroma_non_intra_quantiser_matrix, NULL);
            } else if (id == 8) {                               /* picture_coding_extension */
                static const uint32_t flag[] = {
                    V4L2_MPEG2_PIC_FLAG_TOP_FIELD_FIRST, V4L2_MPEG2_PIC_FLAG_FRAME_PRED_DCT,
                    V4L2_MPEG2_PIC_FLAG_CONCEALMENT_MV, V4L2_MPEG2_PIC_FLAG_Q_SCALE_TYPE,
                    V4L2_MPEG2_PIC_FLAG_INTRA_VLC, V4L2_MPEG2_PIC_FLAG_ALT_SCAN,
                    V4L2_MPEG2_PIC_FLAG_REPEAT_FIRST, 0 /* chroma_420_type */,
                    V4L2_MPEG2_PIC_FLAG_PROGRESSIVE };
                for (int k = 0; k < 4; k++) pic->ctrl.f_code[k / 2][k % 2] = get(&b, 4);
                pic->ctrl.intra_dc_precision = get(&b, 2);
                pic->ctrl.picture_structure = get(&b, 2);
                pic->ctrl.flags = 0;
                for (unsigned k = 0; k < sizeof flag / sizeof *flag; k++) if (get(&b, 1)) pic->ctrl.flags |= flag[k];
                have_ext = 1;
            }
        } else if (code == 0x00) {                              /* picture_header */
            get(&b, 10);
            pic->ctrl.picture_coding_type = get(&b, 3);
            have_header = 1; have_ext = 0;
        } else if (code >= 0x01 && code <= 0xaf && have_header) { /* slice。後に続く slice もまとめて渡す */
            size_t e = i;
            do e = find_start(s, e + 4); while (e < s->size && s->data[e + 3] >= 0x01 && s->data[e + 3] <= 0xaf);
            if (!s->have_seq_ext || !have_ext) die("MPEG-1 の動画か、ヘッダーが欠けた動画です");
            if (s->seq.chroma_format != 1) die("4:2:0 だけに対応しています");
            if (s->width < 48 || s->height < 48 || s->width > 1920 || s->height > 1088) die("解像度 %dx%d には対応していません", s->width, s->height);
            if (!(s->fps >= 1 && s->fps <= 60)) die("フレームレートを読み取れません");
            if (pic->ctrl.picture_structure != V4L2_MPEG2_PIC_FRAME) die("フィールド構造のピクチャーには対応していません");
            if (pic->ctrl.picture_coding_type < 1 || pic->ctrl.picture_coding_type > 3) die("ピクチャータイプが不正です");
            s->seq.horizontal_size = s->width; s->seq.vertical_size = s->height;
            pic->off = i; pic->len = e - i;
            s->pos = e;
            return 1;
        }
    }
    s->pos = s->size;
    return 0;
}

/* ---------------------------------------------------------------- 2. V4L2 のデコーダー */

struct decoder {
    int video, media, request;
    void *in; size_t in_len;            /* 圧縮データを入れるバッファ（1 つを再利用する） */
    int w, h, pitch, lines;             /* CAPTURE バッファの形式。lines は色差が始まる行 */
    int dmabuf[NCAP];
    unsigned serial;
};

/* MPEG-2 のステートレスデコーダーを探す。デバイスの番号は起動のたびに変わることがあるので、決め打ちしない */
static void find_decoder(struct decoder *d)
{
    d->video = d->media = -1;
    for (int n = 0; n < 64; n++) {
        char path[96];
        snprintf(path, sizeof path, "/dev/video%d", n);
        int fd = open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK);
        if (fd < 0) continue;
        struct v4l2_fmtdesc f = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE };
        for (; !xioctl(fd, VIDIOC_ENUM_FMT, &f); f.index++) {
            if (f.pixelformat != V4L2_PIX_FMT_MPEG2_SLICE) continue;
            glob_t g;                   /* 対応する /dev/mediaN（リクエストの確保に使う） */
            snprintf(path, sizeof path, "/sys/class/video4linux/video%d/device/media*", n);
            if (glob(path, 0, NULL, &g)) break;
            snprintf(path, sizeof path, "/dev/%.32s", strrchr(g.gl_pathv[0], '/') + 1);
            globfree(&g);
            d->media = open(path, O_RDWR | O_CLOEXEC);
            if (d->media < 0) die("%s を開けません: %s", path, strerror(errno));
            d->video = fd;
            return;
        }
        close(fd);
    }
    die("MPEG-2 のデコーダーが見つかりません（カーネルが対応していないか、video グループに入っていません）");
}

static void open_decoder(struct decoder *d, const struct stream *s)
{
    find_decoder(d);
    /* 先に圧縮データ側（OUTPUT）、次にフレーム側（CAPTURE）の形式を決める */
    struct v4l2_format f = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE };
    f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_MPEG2_SLICE;
    f.fmt.pix_mp.width = s->width; f.fmt.pix_mp.height = s->height;
    f.fmt.pix_mp.num_planes = 1;
    f.fmt.pix_mp.plane_fmt[0].sizeimage = s->width * s->height;
    if (xioctl(d->video, VIDIOC_S_FMT, &f)) die("S_FMT(OUTPUT): %s", strerror(errno));

    /* ヘッダーの値を見てフレームの形式を決めるドライバーもあるので、ここで 1 度設定しておく */
    struct v4l2_ext_control c = { .id = V4L2_CID_STATELESS_MPEG2_SEQUENCE, .size = sizeof s->seq, .ptr = (void *)&s->seq };
    struct v4l2_ext_controls cs = { .which = V4L2_CTRL_WHICH_CUR_VAL, .count = 1, .controls = &c };
    if (xioctl(d->video, VIDIOC_S_EXT_CTRLS, &cs)) die("S_EXT_CTRLS: %s", strerror(errno));

    f = (struct v4l2_format){ .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE };
    if (xioctl(d->video, VIDIOC_G_FMT, &f)) die("G_FMT(CAPTURE): %s", strerror(errno));
    f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
    if (xioctl(d->video, VIDIOC_S_FMT, &f) || f.fmt.pix_mp.pixelformat != V4L2_PIX_FMT_NV12) die("NV12 で受け取れません");
    d->w = s->width; d->h = s->height;
    d->pitch = f.fmt.pix_mp.plane_fmt[0].bytesperline;
    d->lines = f.fmt.pix_mp.height;

    struct v4l2_requestbuffers r = { .count = 1, .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_MMAP };
    if (xioctl(d->video, VIDIOC_REQBUFS, &r) || r.count < 1) die("REQBUFS(OUTPUT): %s", strerror(errno));
    r = (struct v4l2_requestbuffers){ .count = NCAP, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .memory = V4L2_MEMORY_MMAP };
    if (xioctl(d->video, VIDIOC_REQBUFS, &r) || r.count < NCAP) die("CAPTURE バッファを確保できません（連続メモリの不足）: %s", strerror(errno));

    struct v4l2_plane p = { 0 };
    struct v4l2_buffer b = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = &p };
    if (xioctl(d->video, VIDIOC_QUERYBUF, &b)) die("QUERYBUF: %s", strerror(errno));
    d->in_len = p.length;
    d->in = mmap(NULL, p.length, PROT_READ | PROT_WRITE, MAP_SHARED, d->video, p.m.mem_offset);
    if (d->in == MAP_FAILED) die("mmap: %s", strerror(errno));

    for (int i = 0; i < NCAP; i++) {    /* バッファを dmabuf として取り出す。DRM へはこの fd を渡す */
        struct v4l2_exportbuffer e = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .index = i, .flags = O_RDWR | O_CLOEXEC };
        if (xioctl(d->video, VIDIOC_EXPBUF, &e)) die("EXPBUF: %s", strerror(errno));
        d->dmabuf[i] = e.fd;
    }
    if (xioctl(d->media, MEDIA_IOC_REQUEST_ALLOC, &d->request)) die("REQUEST_ALLOC: %s", strerror(errno));
    int t = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    if (xioctl(d->video, VIDIOC_STREAMON, &t)) die("STREAMON(OUTPUT): %s", strerror(errno));
    t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    if (xioctl(d->video, VIDIOC_STREAMON, &t)) die("STREAMON(CAPTURE): %s", strerror(errno));
}

/*
 * 1 フレームを CAPTURE バッファ cap へデコードし、終わるまで待つ。
 * 戻り値は、このフレームを参照するときに使うタイムスタンプ（ns）。
 * 参照フレームは、バッファ番号ではなく、デコード時に付けたタイムスタンプで指定する。
 */
static uint64_t decode(struct decoder *d, const struct stream *s, struct picture *pic, int cap, int *bad)
{
    if (pic->len > d->in_len) die("1 フレーム分のデータが大きすぎます");
    memcpy(d->in, s->data + pic->off, pic->len);

    struct v4l2_ext_control c[3] = {
        { .id = V4L2_CID_STATELESS_MPEG2_SEQUENCE,     .size = sizeof s->seq,     .ptr = (void *)&s->seq },
        { .id = V4L2_CID_STATELESS_MPEG2_PICTURE,      .size = sizeof pic->ctrl,  .ptr = &pic->ctrl },
        { .id = V4L2_CID_STATELESS_MPEG2_QUANTISATION, .size = sizeof s->quant,   .ptr = (void *)&s->quant },
    };
    struct v4l2_ext_controls cs = { .which = V4L2_CTRL_WHICH_REQUEST_VAL, .count = 3, .controls = c, .request_fd = d->request };
    if (xioctl(d->video, VIDIOC_S_EXT_CTRLS, &cs)) die("S_EXT_CTRLS: %s", strerror(errno));

    unsigned us = ++d->serial;          /* タイムスタンプは、フレームごとに違う値なら何でもよい。ここでは通し番号 */
    struct v4l2_plane po = { .bytesused = pic->len }, pc = { 0 };
    struct v4l2_buffer out = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = &po,
        .flags = V4L2_BUF_FLAG_REQUEST_FD, .request_fd = d->request };
    out.timestamp.tv_sec = us / 1000000; out.timestamp.tv_usec = us % 1000000;
    struct v4l2_buffer in = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = &pc, .index = cap };
    if (xioctl(d->video, VIDIOC_QBUF, &in)) die("QBUF(CAPTURE): %s", strerror(errno));
    if (xioctl(d->video, VIDIOC_QBUF, &out)) die("QBUF(OUTPUT): %s", strerror(errno));
    if (xioctl(d->request, MEDIA_REQUEST_IOC_QUEUE, NULL)) die("REQUEST_QUEUE: %s", strerror(errno));

    struct pollfd pf = { .fd = d->request, .events = POLLPRI };
    int r;
    do r = poll(&pf, 1, 3000); while (r < 0 && errno == EINTR);
    if (r <= 0) die("デコードが完了しません");
    out.flags = 0; out.request_fd = 0;
    if (xioctl(d->video, VIDIOC_DQBUF, &out)) die("DQBUF(OUTPUT): %s", strerror(errno));
    if (xioctl(d->video, VIDIOC_DQBUF, &in)) die("DQBUF(CAPTURE): %s", strerror(errno));
    *bad = !!(in.flags & V4L2_BUF_FLAG_ERROR);
    if (xioctl(d->request, MEDIA_REQUEST_IOC_REINIT, NULL)) die("REQUEST_REINIT: %s", strerror(errno));
    return us * 1000ULL;
}

/* ---------------------------------------------------------------- 3. DRM の 2 つのプレーン */

struct plane { uint32_t id, fb, crtc, sx, sy, sw, sh, cx, cy, cw, ch, blend; uint64_t premul; };
struct overlay { uint32_t fb; uint32_t *px; int stride; };
struct display {
    int fd; uint32_t crtc; int w, h;
    int64_t period;                     /* リフレッシュ 1 回の時間（ns）。60Hz と決め打ちしない */
    struct plane p0, p1;
    uint32_t movie[NCAP];
    struct overlay bar[2];
    int flipped;
};

static uint32_t prop(int fd, uint32_t plane, const char *name, uint64_t *value, const char *enum_name, uint64_t *enum_value)
{
    uint32_t id = 0;
    drmModeObjectProperties *ps = drmModeObjectGetProperties(fd, plane, DRM_MODE_OBJECT_PLANE);
    for (uint32_t i = 0; ps && i < ps->count_props; i++) {
        drmModePropertyRes *p = drmModeGetProperty(fd, ps->props[i]);
        if (p && !strcmp(p->name, name)) {
            id = p->prop_id;
            if (value) *value = ps->prop_values[i];
            for (int k = 0; enum_name && k < p->count_enums; k++)
                if (!strcmp(p->enums[k].name, enum_name)) *enum_value = p->enums[k].value;
        }
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(ps);
    return id;
}

static void open_plane(int fd, struct plane *p, uint32_t id)
{
    const struct { const char *name; uint32_t *to; } need[] = {
        { "FB_ID", &p->fb }, { "CRTC_ID", &p->crtc },
        { "SRC_X", &p->sx }, { "SRC_Y", &p->sy }, { "SRC_W", &p->sw }, { "SRC_H", &p->sh },
        { "CRTC_X", &p->cx }, { "CRTC_Y", &p->cy }, { "CRTC_W", &p->cw }, { "CRTC_H", &p->ch } };
    p->id = id;
    for (unsigned i = 0; i < sizeof need / sizeof *need; i++)
        if (!(*need[i].to = prop(fd, id, need[i].name, NULL, NULL, NULL))) die("プレーン %u に %s プロパティがありません", id, need[i].name);
    p->premul = UINT64_MAX;
    p->blend = prop(fd, id, "pixel blend mode", NULL, "Pre-multiplied", &p->premul);
    if (p->premul == UINT64_MAX) p->blend = 0;
}

static void open_display(struct display *s, const struct decoder *d)
{
    s->fd = drmOpen("rockchip", NULL);
    if (s->fd < 0) die("DRM デバイスを開けません");
    if (drmSetClientCap(s->fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) || drmSetClientCap(s->fd, DRM_CLIENT_CAP_ATOMIC, 1)) die("DRM の atomic API が使えません");
    if (!drmIsMaster(s->fd)) die("画面はほかのプログラムが使用中です（X11 を終了し、コンソールで実行してください）");

    /* 有効になっている画面と、その現在のモードをそのまま使う */
    drmModeRes *res = drmModeGetResources(s->fd);
    int index = -1;
    for (int i = 0; res && i < res->count_crtcs && index < 0; i++) {
        drmModeCrtc *c = drmModeGetCrtc(s->fd, res->crtcs[i]);
        if (c && c->mode_valid) {
            index = i; s->crtc = c->crtc_id; s->w = c->mode.hdisplay; s->h = c->mode.vdisplay;
            s->period = (int64_t)c->mode.htotal * c->mode.vtotal * 1000000 / c->mode.clock;
        }
        drmModeFreeCrtc(c);
    }
    drmModeFreeResources(res);
    if (index < 0) die("有効な画面がありません");

    /* プレーン 0 = PRIMARY で NV12 に対応するもの、プレーン 1 = それ以外で ARGB に対応するもの */
    uint32_t id0 = 0, id1 = 0;
    drmModePlaneRes *pr = drmModeGetPlaneResources(s->fd);
    for (uint32_t i = 0; pr && i < pr->count_planes; i++) {
        drmModePlane *p = drmModeGetPlane(s->fd, pr->planes[i]);
        uint64_t type = 0; int nv12 = 0, argb = 0;
        if (p && p->possible_crtcs & (1u << index)) {
            prop(s->fd, p->plane_id, "type", &type, NULL, NULL);
            for (uint32_t k = 0; k < p->count_formats; k++) {
                nv12 |= p->formats[k] == DRM_FORMAT_NV12;
                argb |= p->formats[k] == DRM_FORMAT_ARGB8888;
            }
            if (type == DRM_PLANE_TYPE_PRIMARY && nv12) id0 = p->plane_id;
            else if (type != DRM_PLANE_TYPE_PRIMARY && argb && !id1) id1 = p->plane_id;
        }
        drmModeFreePlane(p);
    }
    drmModeFreePlaneResources(pr);
    if (!id0 || !id1) die("使えるプレーンが 2 つありません");
    open_plane(s->fd, &s->p0, id0);
    open_plane(s->fd, &s->p1, id1);

    for (int i = 0; i < NCAP; i++) {    /* CAPTURE バッファを、コピーせずにそのまま DRM のフレームバッファにする */
        uint32_t h;
        if (drmPrimeFDToHandle(s->fd, d->dmabuf[i], &h)) die("dmabuf を取り込めません: %s（デコード先が連続メモリではないカーネルです）", strerror(errno));
        uint32_t hs[4] = { h, h }, ps[4] = { d->pitch, d->pitch }, os[4] = { 0, (uint32_t)d->pitch * d->lines };
        if (drmModeAddFB2(s->fd, d->w & ~1, d->h & ~1, DRM_FORMAT_NV12, hs, ps, os, &s->movie[i], 0)) die("AddFB2(NV12): %s", strerror(errno));
    }
    for (int i = 0; i < 2; i++) {       /* 自前の画像のバッファは 2 枚。表示していない方に描画してから切り替える */
        struct drm_mode_create_dumb c = { .width = s->w, .height = BAR_H, .bpp = 32 };
        if (drmIoctl(s->fd, DRM_IOCTL_MODE_CREATE_DUMB, &c)) die("CREATE_DUMB: %s", strerror(errno));
        struct drm_mode_map_dumb m = { .handle = c.handle };
        if (drmIoctl(s->fd, DRM_IOCTL_MODE_MAP_DUMB, &m)) die("MAP_DUMB: %s", strerror(errno));
        s->bar[i].px = mmap(NULL, c.size, PROT_READ | PROT_WRITE, MAP_SHARED, s->fd, m.offset);
        if (s->bar[i].px == MAP_FAILED) die("mmap: %s", strerror(errno));
        s->bar[i].stride = c.pitch / 4;
        uint32_t hs[4] = { c.handle }, ps[4] = { c.pitch }, os[4] = { 0 };
        if (drmModeAddFB2(s->fd, s->w, BAR_H, DRM_FORMAT_ARGB8888, hs, ps, os, &s->bar[i].fb, 0)) die("AddFB2(ARGB): %s", strerror(errno));
    }
}

static void put_plane(drmModeAtomicReq *r, const struct plane *p, uint32_t crtc, uint32_t fb, int sw, int sh, int x, int y, int w, int h)
{
    drmModeAtomicAddProperty(r, p->id, p->fb, fb);
    drmModeAtomicAddProperty(r, p->id, p->crtc, crtc);
    drmModeAtomicAddProperty(r, p->id, p->sx, 0);
    drmModeAtomicAddProperty(r, p->id, p->sy, 0);
    drmModeAtomicAddProperty(r, p->id, p->sw, (uint64_t)sw << 16);      /* SRC_* は 16.16 の固定小数点 */
    drmModeAtomicAddProperty(r, p->id, p->sh, (uint64_t)sh << 16);
    drmModeAtomicAddProperty(r, p->id, p->cx, x);
    drmModeAtomicAddProperty(r, p->id, p->cy, y);
    drmModeAtomicAddProperty(r, p->id, p->cw, w);
    drmModeAtomicAddProperty(r, p->id, p->ch, h);
    if (p->blend) drmModeAtomicAddProperty(r, p->id, p->blend, p->premul);
}

static void on_flip(int fd, unsigned seq, unsigned sec, unsigned usec, void *data)
{
    (void)fd; (void)seq; (void)sec; (void)usec;
    ((struct display *)data)->flipped = 1;
}

/* 次の vsync でフレームを切り替え、完了するまで待つ。bar が負なら、プレーン 1 は変更しない */
static void show(struct display *s, const struct decoder *d, int frame, int bar)
{
    int w = s->w, h = (int64_t)s->w * d->h / d->w;      /* 縦横比を保って、画面いっぱいに拡大・縮小する（処理は VOP が行う） */
    if (h > s->h) { h = s->h; w = (int64_t)s->h * d->w / d->h; }
    w &= ~1; h &= ~1;
    drmModeAtomicReq *r = drmModeAtomicAlloc();
    put_plane(r, &s->p0, s->crtc, s->movie[frame], d->w & ~1, d->h & ~1, (s->w - w) / 2, (s->h - h) / 2, w, h);
    if (bar >= 0) put_plane(r, &s->p1, s->crtc, s->bar[bar].fb, s->w, BAR_H, 0, s->h - BAR_H, s->w, BAR_H);
    s->flipped = 0;
    if (drmModeAtomicCommit(s->fd, r, DRM_MODE_ATOMIC_NONBLOCK | DRM_MODE_PAGE_FLIP_EVENT, s)) die("atomic commit: %s", strerror(errno));
    drmModeAtomicFree(r);
    drmEventContext ev = { .version = 2, .page_flip_handler = on_flip };
    while (!s->flipped) {
        struct pollfd pf = { .fd = s->fd, .events = POLLIN };
        int n = poll(&pf, 1, 1000);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) die("画面の切り替えが完了しません");
        drmHandleEvent(s->fd, &ev);
    }
}

/* ---------------------------------------------------------------- 4. オーバーレイバー（経過時間とプログレスバー） */

/*
 * 半透明の色の書き方は、カーネルによって違う。
 *   pixel blend mode プロパティがある: RGB にアルファ値を掛けた値を書く（DRM の標準）
 *   ない（RK3128 の標準のドライバー）: アルファ値を掛けていない RGB をそのまま書く
 */
static uint32_t argb(const struct plane *p, int a, int r, int g, int b)
{
    if (p->blend) { r = r * a / 255; g = g * a / 255; b = b * a / 255; }
    return (uint32_t)a << 24 | r << 16 | g << 8 | b;
}

static void draw_bar(const struct display *s, struct overlay *o, int sec, double done)
{
    /* 7 セグメントの数字。1 つの桁は 14x24 */
    static const uint8_t seg[10] = { 0x77, 0x24, 0x5d, 0x6d, 0x2e, 0x6b, 0x7b, 0x25, 0x7f, 0x6f };
    static const uint8_t box[7][4] = { {2,0,10,3}, {0,2,3,10}, {11,2,3,10}, {2,11,10,3}, {0,13,3,9}, {11,13,3,9}, {2,21,10,3} };
    uint32_t back = argb(&s->p1, 128, 0, 0, 0), dim = argb(&s->p1, 160, 90, 90, 110), lit = argb(&s->p1, 255, 255, 220, 120);
    int x0 = 120, x1 = s->w - 24, xd = x0 + (int)((x1 - x0) * done);
    int digit[4] = { sec / 600 % 10, sec / 60 % 10, sec % 60 / 10, sec % 10 };

    for (int y = 0; y < BAR_H; y++)
        for (int x = 0; x < s->w; x++)
            o->px[y * o->stride + x] = y >= 20 && y < 28 && x >= x0 && x < x1 ? (x < xd ? lit : dim) : back;
    for (int i = 0; i < 4; i++) {
        int dx = 20 + i * 20 + (i > 1) * 8;
        for (int k = 0; k < 7; k++)
            if (seg[digit[i]] >> k & 1)
                for (int y = 0; y < box[k][3]; y++)
                    for (int x = 0; x < box[k][2]; x++) o->px[(12 + box[k][1] + y) * o->stride + dx + box[k][0] + x] = lit;
    }
}

/* ---------------------------------------------------------------- 5. 再生処理 */

/* デコード順（I P B B P…）を表示順（I B B P…）に並べ替える。参照フレーム 2 枚もここで管理する */
struct order { int past, future; uint64_t past_ts, future_ts; char past_type, future_type; };

int main(int argc, char **argv)
{
    int dry = argc == 3 && !strcmp(argv[1], "-n");
    if (argc != 2 + dry) die("使い方: %s [-n] movie.m2v", argv[0]);

    /* 動画は、再生前にすべてメモリへ読み込む。SD カードの読み込みは、長く待たされることがある */
    int fd = open(argv[1 + dry], O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) die("%s: %s", argv[1 + dry], strerror(errno));
    if (st.st_size < 4 || st.st_size > 300 * 1024 * 1024) die("ファイルサイズが対応範囲外です");
    uint8_t *data = malloc(st.st_size);
    if (!data) die("メモリが足りません");
    for (off_t got = 0; got < st.st_size;) {
        ssize_t n = read(fd, data + got, st.st_size - got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) die("読み込みに失敗しました");
        got += n;
    }
    close(fd);

    struct stream s = { .data = data, .size = st.st_size };
    struct picture pic;
    if (dry) {
        char held = 0;
        int n = 0;
        for (; next_picture(&s, &pic); n++) {
            char t = " IPB"[pic.ctrl.picture_coding_type];
            if (t == 'B') putchar('B');
            else { if (held) putchar(held); held = t; }
        }
        if (held) putchar(held);
        printf("\n%dx%d %.3f fps %d フレーム\n", s.width, s.height, s.fps, n);
        free(data);
        return 0;
    }

    int total = 0;                      /* プログレスバーのために、先にフレーム数を数える */
    while (next_picture(&s, &pic)) total++;
    if (!total) die("フレームがありません");
    s.pos = 0;

    struct sigaction sa = { .sa_handler = on_signal };
    sigaction(SIGINT, &sa, NULL); sigaction(SIGTERM, &sa, NULL); sigaction(SIGHUP, &sa, NULL);

    struct decoder d;
    struct display v = { 0 };
    memset(&d, 0, sizeof d);
    if (!next_picture(&s, &pic)) die("フレームがありません");
    s.pos = 0;
    open_decoder(&d, &s);
    open_display(&v, &d);

    struct order o = { .past = -1, .future = -1 };
    int queue[AHEAD + 2], nq = 0;       /* 表示待ちのバッファ（表示順） */
    int on_screen = -1, eof = 0, frame = 0, shown = 0, dropped = 0, errors = 0, bar = 0, last_sec = -1;
    int64_t t0 = 0, step = (int64_t)(1e9 / s.fps);

    while (!quit) {
        while (!eof && nq < AHEAD && !quit) {   /* 先読み */
            if (!next_picture(&s, &pic)) {
                eof = 1;
                if (o.future >= 0) queue[nq++] = o.future;      /* 最後の参照フレーム */
                break;
            }
            int type = pic.ctrl.picture_coding_type, is_b = type == V4L2_MPEG2_PIC_CODING_TYPE_B, bad;
            if ((is_b && o.past < 0) || (type == V4L2_MPEG2_PIC_CODING_TYPE_P && o.future < 0)) continue;      /* 参照フレームがない */

            /* 空きバッファ = 表示中でも、表示待ちでも、参照中でもないバッファ。ここを間違えると、表示中の映像が壊れる */
            int cap = -1;
            for (int i = 0; i < NCAP && cap < 0; i++) {
                int busy = i == on_screen || i == o.past || i == o.future;
                for (int k = 0; k < nq; k++) busy |= queue[k] == i;
                if (!busy) cap = i;
            }
            if (cap < 0) die("空きバッファがありません");

            /* B は前後の 2 枚を、P は直前の I か P（まだ表示していない、後方の参照フレーム）を参照する */
            if (is_b) { pic.ctrl.forward_ref_ts = o.past_ts; pic.ctrl.backward_ref_ts = o.future_ts; }
            else if (type == V4L2_MPEG2_PIC_CODING_TYPE_P) pic.ctrl.forward_ref_ts = o.future_ts;
            uint64_t ts = decode(&d, &s, &pic, cap, &bad);
            errors += bad;
            if (is_b) queue[nq++] = cap;
            else {
                if (o.future >= 0) queue[nq++] = o.future;
                o.past = o.future; o.past_ts = o.future_ts;
                o.future = cap; o.future_ts = ts;
            }
        }
        if (!nq) { if (eof) break; continue; }

        if (!t0) t0 = now_ns() + v.period;
        /* 次のフレームの表示時刻になっていたら、遅れたフレームは破棄する。早送りで取り戻そうとしない */
        while (nq > 1 && t0 + (frame + 1) * step <= now_ns() + v.period / 2) {
            memmove(queue, queue + 1, --nq * sizeof *queue);
            frame++; dropped++;
        }
        int64_t until = t0 + frame * step - v.period;
        struct timespec ts = { until / 1000000000, until % 1000000000 };
        while (!quit && clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) ;
        if (quit) break;

        /* オーバーレイバーは、内容が変わるとき（1 秒に 1 回）だけ描画して切り替える */
        int sec = (int)(frame / s.fps), new_bar = -1;
        if (sec != last_sec) { new_bar = bar ^= 1; last_sec = sec; draw_bar(&v, &v.bar[bar], sec, (double)frame / total); }
        show(&v, &d, queue[0], new_bar);
        on_screen = queue[0];           /* 切り替えが完了したので、前のバッファはここで空く */
        memmove(queue, queue + 1, --nq * sizeof *queue);
        frame++; shown++;
    }
    fprintf(stderr, "表示 %d フレーム、破棄 %d フレーム、デコードエラー %d フレーム\n", shown, dropped, errors);
    free(data);
    return 0;                   /* プレーンとデコーダーは fd が閉じると解放され、コンソールの画面に戻る */
}
