/* SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include "vop.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>

enum { FB_ID, CRTC_ID, SRC_X, SRC_Y, SRC_W, SRC_H, CRTC_X, CRTC_Y, CRTC_W, CRTC_H, NPROP };
static const char *const pname[NPROP] = {
	"FB_ID", "CRTC_ID", "SRC_X", "SRC_Y", "SRC_W", "SRC_H", "CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H"
};
struct pstate { uint64_t v[NPROP]; };

struct vop {
	int fd, own_fd, own_master;
	uint32_t crtc, conn, plane[2], pid[2][NPROP];
	uint32_t p_mode, p_active, p_conn_crtc;	/* CRTC・コネクタの属性の番号 */
	struct pstate orig[2], next[2], cur[2], sent[2];	/* 起動時・次に出す・出ている・出す途中 */
	drmModeModeInfo mode, orig_mode, want_mode;
	int lit;		/* 今 CRTC が点いているか */
	int mode_dirty, mode_changed, pending;
	uint32_t p_enc, p_range;	/* YUV の種類。カーネルに無ければ 0 */
	uint64_t e601, e709, r_lim, r_full, enc, range;
	int yuv_dirty;
	uint32_t p_blend;	/* 面 1 の透明の数え方。カーネルに無ければ 0（掛けていない形に固定） */
	uint64_t b_cover, b_premul, blend;
	int blend_dirty;	/* 1: 送る。2: 次に面を送る時に一緒に送る（これだけでは commit しない）。yuv_dirty も同じ */
	uint32_t seq;
	int64_t us;
	struct { uint32_t fb, handle; } fbs[64];	/* 作った面とそのメモリ。溢れた分は、番号だけで比べる */
	struct { uint32_t handle; int n; } imp[32];	/* 同じ dmabuf は同じハンドルになるので、閉じる前に数える */
};

static uint32_t find_prop(int fd, uint32_t obj, uint32_t type, const char *name, uint64_t *val)
{
	drmModeObjectProperties *ps = drmModeObjectGetProperties(fd, obj, type);
	uint32_t id = 0;

	for (uint32_t i = 0; ps && i < ps->count_props && !id; i++) {
		drmModePropertyRes *p = drmModeGetProperty(fd, ps->props[i]);
		if (p && !strcmp(p->name, name)) {
			id = p->prop_id;
			if (val) *val = ps->prop_values[i];
		}
		drmModeFreeProperty(p);
	}
	drmModeFreeObjectProperties(ps);
	return id;
}

static uint32_t find_enum(int fd, uint32_t obj, const char *name, const char *a, uint64_t *va, const char *b, uint64_t *vb)
{
	uint32_t id = find_prop(fd, obj, DRM_MODE_OBJECT_PLANE, name, NULL);
	drmModePropertyRes *p = id ? drmModeGetProperty(fd, id) : NULL;
	int n = 0;

	for (int i = 0; p && i < p->count_enums; i++) {
		if (!strcmp(p->enums[i].name, a)) { *va = p->enums[i].value; n |= 1; }
		if (!strcmp(p->enums[i].name, b)) { *vb = p->enums[i].value; n |= 2; }
	}
	drmModeFreeProperty(p);
	return n == 3 ? id : 0;
}

static int open_card(void)
{
	/* card0・card1 のうち、画面を持つ方（もう一方は GPU の lima） */
	for (int i = 0; i < 4; i++) {
		char n[32];
		snprintf(n, sizeof n, "/dev/dri/card%d", i);
		int fd = open(n, O_RDWR | O_CLOEXEC);
		if (fd < 0) {
			if (errno == ENOENT) continue;
			return -errno;
		}
		drmModeRes *r = drmModeGetResources(fd);
		int ok = r && r->count_crtcs > 0 && r->count_connectors > 0;
		drmModeFreeResources(r);
		if (ok) return fd;
		close(fd);
	}
	return -ENODEV;
}

static void ride(struct vop *v)
{
	if (v->p_blend) v->blend_dirty = 2;
	if (v->p_enc && v->p_range) v->yuv_dirty = 2;
}

int vop_open(struct vop **out, int fd)
{
	struct vop *v = calloc(1, sizeof *v);
	drmModeRes *res = NULL;
	drmModePlaneRes *pr = NULL;
	drmModeCrtc *c = NULL;
	int err;

	*out = NULL;
	if (!v) return -ENOMEM;
	v->own_fd = fd < 0;
	v->fd = fd < 0 ? open_card() : fd;
	if (v->fd < 0) { err = v->fd; free(v); return err; }
	if (!drmIsMaster(v->fd)) {
		if (drmSetMaster(v->fd)) { err = -errno; goto fail; }
		v->own_master = 1;
	} else {
		v->own_master = v->own_fd;
	}
	if (drmSetClientCap(v->fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) || drmSetClientCap(v->fd, DRM_CLIENT_CAP_ATOMIC, 1)) {
		err = -errno; goto fail;
	}
	err = -ENODEV;
	res = drmModeGetResources(v->fd);
	pr = drmModeGetPlaneResources(v->fd);
	if (!res || !pr || res->count_crtcs < 1) goto fail;
	v->crtc = res->crtcs[0];
	for (int i = 0; i < res->count_connectors && !v->conn; i++) {
		drmModeConnector *k = drmModeGetConnectorCurrent(v->fd, res->connectors[i]);
		if (k && k->connection == DRM_MODE_CONNECTED && k->count_modes > 0) {
			v->conn = k->connector_id;
			v->mode = k->modes[0];
		}
		drmModeFreeConnector(k);
	}
	if (!v->conn) goto fail;
	for (uint32_t i = 0; i < pr->count_planes; i++) {
		uint64_t t = 99;
		find_prop(v->fd, pr->planes[i], DRM_MODE_OBJECT_PLANE, "type", &t);
		if (t == DRM_PLANE_TYPE_PRIMARY && !v->plane[0]) v->plane[0] = pr->planes[i];
		else if (t != DRM_PLANE_TYPE_PRIMARY && !v->plane[1]) v->plane[1] = pr->planes[i];
	}
	if (!v->plane[0] || !v->plane[1]) goto fail;
	for (int p = 0; p < 2; p++)
		for (int k = 0; k < NPROP; k++)
			if (!(v->pid[p][k] = find_prop(v->fd, v->plane[p], DRM_MODE_OBJECT_PLANE, pname[k], &v->orig[p].v[k]))) goto fail;
	v->p_enc = find_enum(v->fd, v->plane[0], "COLOR_ENCODING", "ITU-R BT.601 YCbCr", &v->e601, "ITU-R BT.709 YCbCr", &v->e709);
	v->p_range = find_enum(v->fd, v->plane[0], "COLOR_RANGE", "YCbCr limited range", &v->r_lim, "YCbCr full range", &v->r_full);
	if (v->p_enc && v->p_range) vop_yuv(v, 0, 0);	/* 前のプログラムの設定を持ち越さない */
	v->p_blend = find_enum(v->fd, v->plane[1], "pixel blend mode", "Coverage", &v->b_cover, "Pre-multiplied", &v->b_premul);
	if (v->p_blend) vop_alpha(v, 0);
	ride(v);
	v->p_mode = find_prop(v->fd, v->crtc, DRM_MODE_OBJECT_CRTC, "MODE_ID", NULL);
	v->p_active = find_prop(v->fd, v->crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE", NULL);
	v->p_conn_crtc = find_prop(v->fd, v->conn, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", NULL);
	if (!v->p_mode || !v->p_active || !v->p_conn_crtc) goto fail;

	c = drmModeGetCrtc(v->fd, v->crtc);
	if (c && c->mode_valid) { v->mode = c->mode; v->lit = 1; }
	v->orig_mode = v->want_mode = v->mode;
	v->mode_dirty = !v->lit;	/* 消えていたら最初の commit で点ける */
	memcpy(v->cur, v->orig, sizeof v->cur);
	memcpy(v->next, v->orig, sizeof v->next);
	drmModeFreeCrtc(c);
	drmModeFreePlaneResources(pr);
	drmModeFreeResources(res);
	*out = v;
	return 0;
fail:
	drmModeFreePlaneResources(pr);
	drmModeFreeResources(res);
	if (v->own_master) drmDropMaster(v->fd);
	if (v->own_fd) close(v->fd);
	free(v);
	return err;
}

int vop_fd(const struct vop *v) { return v->fd; }
int vop_width(const struct vop *v) { return v->mode.hdisplay; }
int vop_height(const struct vop *v) { return v->mode.vdisplay; }
double vop_hz(const struct vop *v) { return v->mode.clock * 1000.0 / ((double)v->mode.htotal * v->mode.vtotal); }

int vop_set_hz(struct vop *v, double hz)
{
	const drmModeModeInfo *b = &v->orig_mode;
	drmModeModeInfo m = *b;

	if (hz > 0) {	/* 同期の幅と後ろのポーチは変えず、前のポーチ（最低 3）で合わせる */
		int vback = b->vtotal - b->vsync_start, vsw = b->vsync_end - b->vsync_start;
		int hback = b->htotal - b->hsync_start, hsw = b->hsync_end - b->hsync_start;
		int vmin = b->vdisplay + vback + 3, hmin = b->hdisplay + hback + 3;
		int vt = (int)(b->clock * 1000.0 / (b->htotal * hz) + 0.5), ht = b->htotal;

		if (vt < vmin) {
			vt = vmin;
			ht = (int)(b->clock * 1000.0 / (vt * hz) + 0.5);
			if (ht < hmin) return -ERANGE;
		}
		if (vt > 0x1fff) return -ERANGE;
		m.vtotal = vt; m.vsync_start = vt - vback; m.vsync_end = m.vsync_start + vsw;
		m.htotal = ht; m.hsync_start = ht - hback; m.hsync_end = m.hsync_start + hsw;
		m.vrefresh = (uint32_t)(hz + 0.5); m.type = DRM_MODE_TYPE_USERDEF;
		snprintf(m.name, sizeof m.name, "%ux%u@%.2f", m.hdisplay, m.vdisplay, hz);
	} else if (hz < 0) {
		return -EINVAL;
	}
	v->want_mode = m;
	v->mode_dirty = !v->lit || memcmp(&m, &v->mode, sizeof m);
	return 0;
}

static int two_planes(uint32_t f)
{
	return f == DRM_FORMAT_NV12 || f == DRM_FORMAT_NV21 || f == DRM_FORMAT_NV16 || f == DRM_FORMAT_NV61 ||
	       f == DRM_FORMAT_NV24 || f == DRM_FORMAT_NV42;
}

static int bpp_of(uint32_t f)
{
	switch (f) {
	case DRM_FORMAT_XRGB8888: case DRM_FORMAT_ARGB8888: case DRM_FORMAT_XBGR8888: case DRM_FORMAT_ABGR8888: return 32;
	case DRM_FORMAT_RGB888: case DRM_FORMAT_BGR888: return 24;
	case DRM_FORMAT_RGB565: case DRM_FORMAT_BGR565: return 16;
	default: return two_planes(f) ? 8 : 0;
	}
}

static int add_fb(struct vop *v, struct vop_buf *b)
{
	uint32_t h[4] = { b->handle }, p[4] = { b->pitch[0] }, o[4] = { b->offset[0] };

	if (two_planes(b->fourcc)) { h[1] = b->handle; p[1] = b->pitch[1]; o[1] = b->offset[1]; }
	if (drmModeAddFB2(v->fd, b->w, b->h, b->fourcc, h, p, o, &b->fb, 0)) return -errno;
	for (size_t i = 0; i < sizeof v->fbs / sizeof v->fbs[0]; i++)
		if (!v->fbs[i].fb) { v->fbs[i].fb = b->fb; v->fbs[i].handle = b->handle; break; }
	return 0;
}

static void forget_fb(struct vop *v, uint32_t fb)
{
	for (size_t i = 0; i < sizeof v->fbs / sizeof v->fbs[0]; i++)
		if (v->fbs[i].fb == fb) memset(&v->fbs[i], 0, sizeof v->fbs[i]);
}

static void close_handle(struct vop *v, uint32_t h)
{
	struct drm_gem_close c = { .handle = h };
	drmIoctl(v->fd, DRM_IOCTL_GEM_CLOSE, &c);
}

int vop_buf_new(struct vop *v, int w, int h, uint32_t fourcc, struct vop_buf *b)
{
	int bpp = bpp_of(fourcc), err, rows = h;

	memset(b, 0, sizeof *b);
	if (!bpp || w <= 0 || h <= 0) return -EINVAL;
	if (fourcc == DRM_FORMAT_NV12 || fourcc == DRM_FORMAT_NV21) {
		if ((w | h) & 1) return -EINVAL;
		rows = h * 3 / 2;
	} else if (two_planes(fourcc)) {
		return -EINVAL;	/* NV16・NV24 は取り込みだけ */
	}
	struct drm_mode_create_dumb c = { .width = (uint32_t)w, .height = (uint32_t)rows, .bpp = (uint32_t)bpp };
	if (drmIoctl(v->fd, DRM_IOCTL_MODE_CREATE_DUMB, &c)) return -errno;
	b->w = w; b->h = h; b->fourcc = fourcc; b->handle = c.handle; b->size = c.size; b->owned = 1;
	b->pitch[0] = c.pitch;
	if (rows != h) { b->pitch[1] = c.pitch; b->offset[1] = c.pitch * (uint32_t)h; }
	if ((err = add_fb(v, b))) goto fail;
	struct drm_mode_map_dumb m = { .handle = b->handle };
	if (drmIoctl(v->fd, DRM_IOCTL_MODE_MAP_DUMB, &m)) { err = -errno; goto fail; }
	b->map = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, v->fd, (off_t)m.offset);
	if (b->map == MAP_FAILED) { b->map = NULL; err = -errno; goto fail; }
	return 0;
fail:
	if (b->fb) { forget_fb(v, b->fb); drmModeRmFB(v->fd, b->fb); }
	close_handle(v, b->handle);
	memset(b, 0, sizeof *b);
	return err;
}

int vop_buf_wrap(struct vop *v, uint32_t handle, int w, int h, uint32_t fourcc,
		 const uint32_t pitch[2], const uint32_t offset[2], struct vop_buf *b)
{
	int err;

	memset(b, 0, sizeof *b);
	if (!bpp_of(fourcc)) return -EINVAL;
	b->w = w; b->h = h; b->fourcc = fourcc; b->handle = handle;
	b->pitch[0] = pitch[0];
	b->offset[0] = offset ? offset[0] : 0;
	if (two_planes(fourcc)) {
		b->pitch[1] = pitch[1] ? pitch[1] : pitch[0];
		b->offset[1] = offset && offset[1] ? offset[1] : b->offset[0] + pitch[0] * (uint32_t)h;
	}
	if ((err = add_fb(v, b))) memset(b, 0, sizeof *b);
	return err;
}

int vop_buf_import(struct vop *v, int dfd, int w, int h, uint32_t fourcc,
		   const uint32_t pitch[2], const uint32_t offset[2], struct vop_buf *b)
{
	const int n = (int)(sizeof v->imp / sizeof v->imp[0]);
	uint32_t handle;
	int err, i, k = -1;

	memset(b, 0, sizeof *b);
	if (drmPrimeFDToHandle(v->fd, dfd, &handle)) return -errno;
	for (i = 0; i < n; i++) {
		if (v->imp[i].n && v->imp[i].handle == handle) { k = i; break; }
		if (!v->imp[i].n && k < 0) k = i;
	}
	if (k < 0) { close_handle(v, handle); return -ENOSPC; }
	v->imp[k].handle = handle;
	v->imp[k].n++;
	err = vop_buf_wrap(v, handle, w, h, fourcc, pitch, offset, b);
	if (err) {
		if (!--v->imp[k].n) close_handle(v, handle);
		return err;
	}
	b->owned = 2;
	return 0;
}

void vop_fill(void *dst, int byte, uint64_t size)
{
	uint8_t *d = dst;
	struct timespec a, b;

	while (size > 4096) {
		memset(d, byte, 4096);
		d += 4096; size -= 4096;
		__sync_synchronize();	/* 書き終わるのを待ってから数える */
		clock_gettime(CLOCK_MONOTONIC, &a);
		do clock_gettime(CLOCK_MONOTONIC, &b);
		while ((b.tv_sec - a.tv_sec) * 1000000000L + b.tv_nsec - a.tv_nsec < 1000);
	}
	memset(d, byte, size);
}

int vop_buf_export(struct vop *v, const struct vop_buf *b)
{
	int fd;
	return drmPrimeHandleToFD(v->fd, b->handle, DRM_CLOEXEC | DRM_RDWR, &fd) ? -errno : fd;
}

void vop_buf_free(struct vop *v, struct vop_buf *b)
{
	if (!b->fb) return;
	if (v->pending) vop_wait(v, 1000);
	for (int p = 0; p < 2; p++) {	/* 消す面を次の commit に残さない */
		if (v->cur[p].v[FB_ID] == b->fb) memset(&v->cur[p], 0, sizeof v->cur[p]);	/* RmFB がカーネルの側で消す */
		if (v->next[p].v[FB_ID] == b->fb) v->next[p] = v->cur[p];
	}
	if (b->map) munmap(b->map, b->size);
	forget_fb(v, b->fb);
	drmModeRmFB(v->fd, b->fb);
	if (b->owned == 1) {
		close_handle(v, b->handle);
	} else if (b->owned == 2) {
		for (size_t i = 0; i < sizeof v->imp / sizeof v->imp[0]; i++)
			if (v->imp[i].n && v->imp[i].handle == b->handle) {
				if (!--v->imp[i].n) close_handle(v, b->handle);
				break;
			}
	}
	memset(b, 0, sizeof *b);
}

/* 面の番号でなく、中身のメモリ（GEM ハンドル）で比べる。同じ dmabuf を 2 度取り込むと、番号は別でもメモリは同じ */
static uint32_t mem_of(const struct vop *v, uint64_t fb)
{
	for (size_t i = 0; i < sizeof v->fbs / sizeof v->fbs[0]; i++)
		if (fb && v->fbs[i].fb == fb) return v->fbs[i].handle;
	return 0;
}

int vop_buf_busy(const struct vop *v, const struct vop_buf *b)
{
	if (!b->fb) return 0;
	for (int p = 0; p < 2; p++) {
		const uint64_t f[3] = { v->cur[p].v[FB_ID], v->next[p].v[FB_ID], v->pending ? v->sent[p].v[FB_ID] : 0 };
		for (int k = 0; k < 3; k++)
			if (f[k] == b->fb || (f[k] && mem_of(v, f[k]) == b->handle)) return 1;
	}
	return 0;
}

int vop_plane(struct vop *v, int plane, const struct vop_buf *b, const struct vop_rect *src, const struct vop_rect *dst)
{
	struct vop_rect s = { 0, 0, b->w, b->h }, d = { 0, 0, v->mode.hdisplay, v->mode.vdisplay };
	uint64_t *n;

	if (plane < 0 || plane > 1 || !b->fb) return -EINVAL;
	if (src) s = *src;
	if (dst) d = *dst;
	else if (plane == 1) { d.w = s.w; d.h = s.h; }
	if (s.x < 0 || s.y < 0 || s.w <= 0 || s.h <= 0 || s.x + s.w > b->w || s.y + s.h > b->h || d.w <= 0 || d.h <= 0) return -EINVAL;
	if (plane == 1 && (s.w != d.w || s.h != d.h || two_planes(b->fourcc))) return -EINVAL;
	if (two_planes(b->fourcc) && ((s.x | s.y) & 1)) return -EINVAL;
	n = v->next[plane].v;
	n[FB_ID] = b->fb; n[CRTC_ID] = v->crtc;
	n[SRC_X] = (uint64_t)s.x << 16; n[SRC_Y] = (uint64_t)s.y << 16;
	n[SRC_W] = (uint64_t)s.w << 16; n[SRC_H] = (uint64_t)s.h << 16;
	n[CRTC_X] = (uint64_t)(int64_t)d.x; n[CRTC_Y] = (uint64_t)(int64_t)d.y;
	n[CRTC_W] = (uint64_t)d.w; n[CRTC_H] = (uint64_t)d.h;
	return 0;
}

int vop_plane_off(struct vop *v, int plane)
{
	if (plane < 0 || plane > 1) return -EINVAL;
	memset(&v->next[plane], 0, sizeof v->next[plane]);
	return 0;
}

int vop_alpha(struct vop *v, int premul)
{
	if (!v->p_blend) return premul ? -ENOTSUP : 0;
	v->blend = premul ? v->b_premul : v->b_cover;
	v->blend_dirty = 1;
	return 0;
}

int vop_yuv(struct vop *v, int bt709, int full)
{
	if (!v->p_enc || !v->p_range) return bt709 || full ? -ENOTSUP : 0;
	v->enc = bt709 ? v->e709 : v->e601;
	v->range = full ? v->r_full : v->r_lim;
	v->yuv_dirty = 1;
	return 0;
}

static void on_flip(int fd, unsigned seq, unsigned s, unsigned us, void *data)
{
	struct vop *v = data;

	(void)fd;
	memcpy(v->cur, v->sent, sizeof v->cur);
	v->pending = 0;
	v->seq = seq;
	v->us = (int64_t)s * 1000000 + us;
}

int vop_commit(struct vop *v)
{
	drmModeAtomicReq *r;
	uint32_t blob = 0, flags = DRM_MODE_PAGE_FLIP_EVENT | DRM_MODE_ATOMIC_NONBLOCK;
	int err = 0;

	if (v->pending) return -EBUSY;
	if (!v->mode_dirty && v->yuv_dirty != 1 && v->blend_dirty != 1 && !memcmp(v->next, v->cur, sizeof v->next)) return 0;
	if (!(r = drmModeAtomicAlloc())) return -ENOMEM;
	for (int p = 0; p < 2; p++)
		for (int k = 0; k < NPROP; k++)
			if (v->mode_dirty || v->next[p].v[k] != v->cur[p].v[k])
				if (drmModeAtomicAddProperty(r, v->plane[p], v->pid[p][k], v->next[p].v[k]) < 0) err = -ENOMEM;
	if (v->blend_dirty) drmModeAtomicAddProperty(r, v->plane[1], v->p_blend, v->blend);
	if (v->yuv_dirty) {
		drmModeAtomicAddProperty(r, v->plane[0], v->p_enc, v->enc);
		drmModeAtomicAddProperty(r, v->plane[0], v->p_range, v->range);
	}
	if (v->mode_dirty) {
		if (!err && drmModeCreatePropertyBlob(v->fd, &v->want_mode, sizeof v->want_mode, &blob)) err = -errno;
		drmModeAtomicAddProperty(r, v->conn, v->p_conn_crtc, v->crtc);
		drmModeAtomicAddProperty(r, v->crtc, v->p_mode, blob);
		drmModeAtomicAddProperty(r, v->crtc, v->p_active, 1);
		flags = DRM_MODE_PAGE_FLIP_EVENT | DRM_MODE_ATOMIC_ALLOW_MODESET;
	}
	memcpy(v->sent, v->next, sizeof v->sent);
	if (!err && drmModeAtomicCommit(v->fd, r, flags, v)) err = -errno;
	if (blob) drmModeDestroyPropertyBlob(v->fd, blob);
	drmModeAtomicFree(r);
	if (err) {
		memcpy(v->next, v->cur, sizeof v->next);
		return err;
	}
	v->yuv_dirty = v->blend_dirty = 0;
	if (v->mode_dirty) {
		v->mode = v->want_mode;
		v->mode_dirty = 0;
		v->lit = 1;
		v->mode_changed = 1;
	}
	v->pending = 1;
	return 0;
}

int vop_pending(const struct vop *v) { return v->pending; }

int vop_dispatch(struct vop *v)
{
	struct pollfd p = { v->fd, POLLIN, 0 };
	drmEventContext ev = { .version = 2, .page_flip_handler = on_flip };
	int was = v->pending;

	if (poll(&p, 1, 0) <= 0) return 0;
	if (drmHandleEvent(v->fd, &ev)) return -errno;
	return was && !v->pending;
}

static int64_t now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int vop_wait(struct vop *v, int timeout_ms)
{
	drmEventContext ev = { .version = 2, .page_flip_handler = on_flip };
	int64_t end = 0;

	while (v->pending) {
		struct pollfd p = { v->fd, POLLIN, 0 };
		int n = poll(&p, 1, timeout_ms);

		if (n > 0) {
			if (drmHandleEvent(v->fd, &ev)) return -errno;
			continue;
		}
		if (n < 0 && errno != EINTR) return -errno;
		if (n < 0) {	/* シグナルで起きた時だけ残り時間を計算し直す */
			if (!end) end = now_ms() + timeout_ms;
			else if ((timeout_ms = (int)(end - now_ms())) < 0) timeout_ms = 0;
			continue;
		}
		return -ETIMEDOUT;
	}
	return 0;
}

void vop_last_flip(const struct vop *v, uint32_t *seq, int64_t *us)
{
	if (seq) *seq = v->seq;
	if (us) *us = v->us;
}

struct vop_rect vop_fit(const struct vop *v, int sw, int sh)
{
	int W = v->mode.hdisplay, H = v->mode.vdisplay;
	struct vop_rect r = { 0, 0, W, (int)((int64_t)sh * W / sw) };

	if (r.h > H) { r.h = H; r.w = (int)((int64_t)sw * H / sh); }
	r.w &= ~1; r.h &= ~1;
	r.x = (W - r.w) / 2; r.y = (H - r.h) / 2;
	return r;
}

static int restore(struct vop *v)
{
	int e = vop_wait(v, 1000);

	if (e) return e;
	memcpy(v->next, v->orig, sizeof v->next);
	if (v->mode_changed) { v->want_mode = v->orig_mode; v->mode_dirty = 1; }
	if (!v->orig[0].v[FB_ID]) {	/* 元の絵が無い: fd を閉じた時にカーネルが端末の画面へ戻す */
		memcpy(v->next, v->cur, sizeof v->next);
		v->mode_dirty = 0;
	}
	if ((e = vop_commit(v))) return e;
	if (v->orig[0].v[FB_ID]) v->mode_changed = 0;
	return vop_wait(v, 1000);
}

/* 透明の数え方と YUV の種類もカーネルの初めの値に戻す。戻さないと、次のプログラム（X のカーソルなど）に残る */
int vop_restore(struct vop *v)
{
	uint64_t b = v->blend, c = v->enc, g = v->range;
	int e;

	if (v->p_blend) vop_alpha(v, 1);
	if (v->p_enc && v->p_range) vop_yuv(v, 0, 0);
	e = restore(v);
	v->blend = b; v->enc = c; v->range = g;	/* resume で掛け直す */
	ride(v);
	return e;
}

int vop_suspend(struct vop *v)
{
	drmModeModeInfo m = v->mode;
	int e = vop_restore(v);

	v->want_mode = m;	/* resume で掛け直す */
	return drmDropMaster(v->fd) ? -errno : e;
}

int vop_resume(struct vop *v)
{
	drmModeCrtc *c;

	if (drmSetMaster(v->fd)) return -errno;
	c = drmModeGetCrtc(v->fd, v->crtc);
	if (c && c->mode_valid) v->mode = c->mode;
	drmModeFreeCrtc(c);
	memset(v->cur, 0xff, sizeof v->cur);	/* 何が出ているか分からないので、次の commit で全部送る */
	memset(v->next, 0, sizeof v->next);
	v->mode_dirty = 1;
	return 0;
}

void vop_close(struct vop *v)
{
	int e;

	if (!v) return;
	if (drmIsMaster(v->fd) && (e = vop_restore(v)))
		fprintf(stderr, "vop_close: 元の画面に戻せません: %s\n", strerror(-e));
	if (v->own_master) drmDropMaster(v->fd);
	if (v->own_fd) close(v->fd);
	free(v);
}
