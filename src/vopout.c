// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "vopout.h"
#include "rmp_input.h"
#include "vop.h"
#include "fill.h"
#include <xf86drm.h>
#include <linux/input-event-codes.h>
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define BUFFERS 2
#define ROWS_MAX CANVAS_H_MAX
#define FLIP_TIMEOUT 3.0
typedef struct {
    struct vop_buf buf;
    /* What is older than the canvas: columns from[y] .. to[y] of row y. */
    short from[ROWS_MAX], to[ROWS_MAX];
} Buffer;
static struct {
    struct vop *vop;
    int active, landed, shown, check, w, h;
    unsigned long fault, frames_shown;   /* $FDTP_DISPLAY_FAULT: fail after so many frames (gate.sh) */
    Buffer b[BUFFERS];
    double queued;
    unsigned long frames, wrong;
    struct termios terminal;
    int terminal_saved;
} V;

static void on_signal(int sig) { (void)sig; rmp_request_quit(); }
static void terminal_setup(void)
{
    if (!isatty(STDIN_FILENO) || tcgetattr(STDIN_FILENO, &V.terminal) < 0) return;
    struct termios t = V.terminal;
    t.c_lflag &= (tcflag_t)~(ICANON | ECHO);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    V.terminal_saved = tcsetattr(STDIN_FILENO, TCSANOW, &t) == 0;
}
static void terminal_restore(void)
{
    if (!V.terminal_saved) return;
    tcflush(STDIN_FILENO, TCIFLUSH);   /* keys typed meanwhile do not reach the shell */
    int rc;
    do { rc = tcsetattr(STDIN_FILENO, TCSANOW, &V.terminal); } while (rc < 0 && errno == EINTR);
    V.terminal_saved = 0;
}

/* ---- the display ---------------------------------------------------------- */
static void stale(Buffer *b, const FDRect *r)
{
    int x0 = r->x < 0 ? 0 : r->x, x1 = r->x + r->w > V.w ? V.w : r->x + r->w;
    int y0 = r->y < 0 ? 0 : r->y, y1 = r->y + r->h > V.h ? V.h : r->y + r->h;
    if (x0 >= x1) return;
    for (int y = y0; y < y1; ++y) {
        if (b->from[y] >= b->to[y]) { b->from[y] = (short)x0; b->to[y] = (short)x1; continue; }
        if (x0 < b->from[y]) b->from[y] = (short)x0;
        if (x1 > b->to[y]) b->to[y] = (short)x1;
    }
}
static void release(void)
{
    if (V.vop) {
        vop_restore(V.vop);   /* the console's picture first: the screen never goes black */
        for (int i = 0; i < BUFFERS; ++i) vop_buf_free(V.vop, &V.b[i].buf);
        vop_close(V.vop);
    }
    V.vop = NULL;
    V.active = 0;
}
static int is_rockchip(int fd)
{
    drmVersion *v = drmGetVersion(fd);
    int yes = v && v->name && !strcmp(v->name, "rockchip");
    drmFreeVersion(v);
    return yes;
}
int vo_open(int w, int h)
{
    const char *display = getenv("FDTP_DISPLAY"), *check = getenv("FDTP_DISPLAY_CHECK");
    if (display && !strcmp(display, "gl")) return -1;
    if (V.active) return 0;
    memset(&V, 0, sizeof V);
    V.check = check && *check;
    const char *fault = getenv("FDTP_DISPLAY_FAULT");
    V.fault = fault ? strtoul(fault, NULL, 10) : 0;
    int e = vop_open(&V.vop, -1);
    if (e < 0) { V.vop = NULL; goto fail; }
    if (!is_rockchip(vop_fd(V.vop)) && !(display && !strcmp(display, "vop"))) { release(); return -1; }
    V.w = vop_width(V.vop); V.h = vop_height(V.vop);
    if (V.w != w || V.h != h || V.h > ROWS_MAX) { release(); return -1; }   /* GL scales it */
    /* The canvas's bytes R G B 255 are XBGR8888: no conversion. */
    for (int i = 0; i < BUFFERS; ++i) {
        if ((e = vop_buf_new(V.vop, V.w, V.h, DRM_FORMAT_XBGR8888, &V.b[i].buf)) < 0) goto fail;
        stale(&V.b[i], &(FDRect){ 0, 0, V.w, V.h });
    }
    /* The ground's navy until the first frame; it also shows that this works. */
    const CanvasPixel navy = canvas_pixel(0x000055);
    for (int y = 0; y < V.h; ++y) {
        CanvasPixel *p = (CanvasPixel *)(void *)(V.b[0].buf.map + (size_t)y * V.b[0].buf.pitch[0]);
        for (int x = 0; x < V.w; ++x) p[x] = navy;
        fill_pause();
    }
    if ((e = vop_plane(V.vop, 0, &V.b[0].buf, NULL, NULL)) < 0 || (e = vop_commit(V.vop)) < 0 || (e = vop_wait(V.vop, 1000)) < 0) goto fail;
    V.active = 1;
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    const int signals[] = { SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGPIPE };
    for (size_t i = 0; i < sizeof signals / sizeof signals[0]; ++i) sigaction(signals[i], &sa, NULL);
    static int registered;
    if (!registered && !atexit(vo_close)) registered = 1;
    terminal_setup();
    rmp_input_open(1, rmp_now_seconds());
    fprintf(stderr, "vop: %dx%d XBGR8888 at %.3f Hz, no GL\n", V.w, V.h, vop_hz(V.vop));
    return 0;
fail:
    fprintf(stderr, "vop: %s; GL instead\n", strerror(-e));
    release();
    return -1;
}
void vo_close(void)
{
    if (!V.active) return;
    if (V.check) fprintf(stderr, "vop: checked %lu frames, %lu differ from the canvas\n", V.frames, V.wrong);
    rmp_input_close();
    release();
    terminal_restore();
}
int vo_active(void) { return V.active; }
void vo_size(int *w, int *h) { *w = V.w; *h = V.h; }

/* ---- the loop --------------------------------------------------------------- */
static int dispatch(void)
{
    int n = vop_dispatch(V.vop);
    if (n > 0) V.landed = 1;
    return n;
}
int vo_ready(void) { return dispatch() >= 0 && !vop_pending(V.vop); }
int vo_wait(double max_seconds, int want)
{
    double now = rmp_now_seconds(), limit = now + max_seconds;
    for (;; now = rmp_now_seconds()) {
        if (dispatch() < 0) return -1;
        int pending = vop_pending(V.vop);
        if (pending && now - V.queued > FLIP_TIMEOUT) { fprintf(stderr, "vop: a page flip did not finish\n"); return -1; }
        if (rmp_input_pending() || rmp_quit_requested() || now >= limit) return 0;
        if (V.landed || (want && !pending)) { V.landed = 0; return 0; }
        struct pollfd fds[3] = { { pending ? vop_fd(V.vop) : -1, POLLIN, 0 }, { rmp_input_fd(), POLLIN, 0 },
                                 { rmp_input_extra_fd(), POLLIN, 0 } };
        int n = poll(fds, 3, (int)ceil((limit - now) * 1000));
        if (n < 0 && errno != EINTR) return -1;
        if (n > 0 && ((fds[1].revents | fds[2].revents) & (POLLIN | POLLERR | POLLHUP))) return 0;
    }
}
int vo_poll_keys(rmp_key_event *out, int max)
{
    double now = rmp_now_seconds();
    int n = 0;
    /* One at a time, for the Ctrl state at each (Ctrl+C: the terminal never sees it). */
    while (n < max && rmp_input_poll(out + n, 1, now) == 1) {
        if (out[n].code == KEY_C && out[n].value == 1 && rmp_input_key_down(KEY_LEFTCTRL)) rmp_request_quit();
        out[n++].window = 0;
    }
    return n;
}
int vo_show(const Canvas *c, const FDRect *rects, int n)
{
    if (V.fault && V.frames_shown++ >= V.fault) { fprintf(stderr, "vop: the failure asked for\n"); return -1; }
    if (!V.active || vop_pending(V.vop) || c->w != V.w || c->h != V.h) return -1;
    for (int i = 0; i < n; ++i) for (int k = 0; k < BUFFERS; ++k) stale(&V.b[k], &rects[i]);
    int back = (V.shown + 1) % BUFFERS;
    Buffer *b = &V.b[back];
    const size_t pitch = b->buf.pitch[0];
    for (int y = 0; y < V.h; ++y) {
        if (b->from[y] >= b->to[y]) continue;
        memcpy(b->buf.map + (size_t)y * pitch + (size_t)b->from[y] * 4, CANVAS_PX(c, b->from[y], y), (size_t)(b->to[y] - b->from[y]) * 4);
        b->from[y] = b->to[y] = 0;
    }
    if (V.check) {
        int bad = 0;
        for (int y = 0; y < V.h; ++y) bad |= memcmp(b->buf.map + (size_t)y * pitch, CANVAS_ROW(c, y), (size_t)V.w * 4);
        ++V.frames; V.wrong += bad != 0;
    }
    int e = vop_plane(V.vop, 0, &b->buf, NULL, NULL);
    if (e >= 0) e = vop_commit(V.vop);
    if (e < 0) { fprintf(stderr, "vop: page flip: %s\n", strerror(-e)); return -1; }
    V.shown = back; V.queued = rmp_now_seconds();
    return 0;
}
