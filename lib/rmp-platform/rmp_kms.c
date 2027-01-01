// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#define _POSIX_C_SOURCE 200809L
#include "rmp_kms.h"

#include <errno.h>
#include <fcntl.h>
#include <gbm.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>
#include <drm_mode.h>

#define FLIP_TIMEOUT_MS 3000
#define FLIP_RECORDS 64

struct Fb {
    int fd;
    uint32_t id;
};

enum { PL_FB, PL_CRTC, PL_SX, PL_SY, PL_SW, PL_SH, PL_X, PL_Y, PL_W, PL_H, PL_PROPS };
static const char *const plane_prop_names[PL_PROPS] = {
    "FB_ID", "CRTC_ID", "SRC_X", "SRC_Y", "SRC_W", "SRC_H", "CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H"
};
struct Plane { uint32_t id, prop[PL_PROPS]; };
struct Hold { void (*release)(void *); void *hold; };

struct RmpKms {
    int fd;
    bool changed, pending;
    uint32_t connector, crtc, format;
    uint32_t vblank_crtc;          /* drmWaitVBlank type bits of the CRTC's index */
    drmModeModeInfo mode, own_mode;
    bool remode;                   /* mode changed, not set yet */
    drmModeCrtc *original;
    uint32_t *original_connectors;
    int original_connector_count;
    struct gbm_device *gbm;
    struct gbm_surface *surface;
    /* front: on screen. next: queued by a pending pageflip (becomes front
     * when the flip event arrives; the old front is released then). */
    struct gbm_bo *front, *next;
    /* The planes (rmp_kms_planes_ready). front_hold / next_hold go with front
     * / next: a frame of the planes has a hold, a GL frame a bo. */
    int planes_state;              /* 0 not tried, 1 usable, -1 not */
    bool planes_on;                /* the last queued frame used them */
    struct Plane video, overlay;
    uint32_t color_encoding;       /* property; 0: always BT.601 */
    uint64_t bt601, bt709;
    uint32_t blend_mode;           /* property of plane 1; 0: the kernel has only one mode */
    uint64_t coverage;
    struct Hold front_hold, next_hold;
    /* Completed flips: vblank timestamps (s) and sequence numbers. */
    unsigned long flips;
    double flip_time[FLIP_RECORDS];
    unsigned flip_sequence[FLIP_RECORDS];
};

static void report(const char *operation)
{
    fprintf(stderr, "kms: %s: %s\n", operation, strerror(errno));
}

static int choose_crtc(int fd, const drmModeRes *res,
                       const drmModeConnector *connector, uint32_t *id)
{
    /* Prefer the connector's current routing to avoid touching another CRTC. */
    if (connector->encoder_id) {
        drmModeEncoder *enc = drmModeGetEncoder(fd, connector->encoder_id);
        if (enc) {
            if (enc->crtc_id) {
                *id = enc->crtc_id;
                drmModeFreeEncoder(enc);
                return 0;
            }
            drmModeFreeEncoder(enc);
        }
    }
    for (int e = 0; e < connector->count_encoders; ++e) {
        drmModeEncoder *enc = drmModeGetEncoder(fd, connector->encoders[e]);
        if (!enc) continue;
        for (int c = 0; c < res->count_crtcs && c < 32; ++c) {
            if (enc->possible_crtcs & (1u << c)) {
                *id = res->crtcs[c];
                drmModeFreeEncoder(enc);
                return 0;
            }
        }
        drmModeFreeEncoder(enc);
    }
    return -1;
}

static int choose_output(RmpKms *k)
{
    drmModeRes *res = drmModeGetResources(k->fd);
    if (!res) return -1;
    bool found = false;
    for (int i = 0; i < res->count_connectors && !found; ++i) {
        drmModeConnector *conn = drmModeGetConnector(k->fd, res->connectors[i]);
        if (!conn) continue;
        if (conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0 &&
            choose_crtc(k->fd, res, conn, &k->crtc) == 0) {
            int selected = 0;
            for (int m = 0; m < conn->count_modes; ++m) {
                if (conn->modes[m].type & DRM_MODE_TYPE_PREFERRED) {
                    selected = m;
                    break;
                }
            }
            k->connector = conn->connector_id;
            k->mode = conn->modes[selected];
            found = true;
        }
        drmModeFreeConnector(conn);
    }
    if (!found) {
        errno = ENODEV;
        drmModeFreeResources(res);
        return -1;
    }
    /* drmWaitVBlank names the CRTC by its index in the resources. */
    for (int c = 0; c < res->count_crtcs; ++c) {
        if (res->crtcs[c] != k->crtc) continue;
        k->vblank_crtc = c == 0 ? 0u
                       : c == 1 ? (uint32_t)DRM_VBLANK_SECONDARY
                       : ((uint32_t)c << DRM_VBLANK_HIGH_CRTC_SHIFT) & (uint32_t)DRM_VBLANK_HIGH_CRTC_MASK;
        break;
    }
    k->original = drmModeGetCrtc(k->fd, k->crtc);
    if (!k->original) {
        drmModeFreeResources(res);
        return -1;
    }
    /* Save every connector routed to this CRTC, including clones. Connection
     * status alone is insufficient: it does not describe the original route. */
    k->original_connectors = calloc((size_t)res->count_connectors,
                                    sizeof(*k->original_connectors));
    if (!k->original_connectors && res->count_connectors) {
        drmModeFreeResources(res);
        return -1;
    }
    for (int i = 0; i < res->count_connectors; ++i) {
        drmModeConnector *conn = drmModeGetConnector(k->fd, res->connectors[i]);
        if (!conn) {
            drmModeFreeResources(res);
            return -1;
        }
        if (conn->encoder_id) {
            drmModeEncoder *enc = drmModeGetEncoder(k->fd, conn->encoder_id);
            if (!enc) {
                drmModeFreeConnector(conn);
                drmModeFreeResources(res);
                return -1;
            }
            if (enc->crtc_id == k->crtc)
                k->original_connectors[k->original_connector_count++] = conn->connector_id;
            drmModeFreeEncoder(enc);
        }
        drmModeFreeConnector(conn);
    }
    drmModeFreeResources(res);
    return 0;
}

static void fb_destroy(struct gbm_bo *bo, void *data)
{
    (void)bo;
    struct Fb *fb = data;
    if (fb) {
        if (fb->fd >= 0 && fb->id) drmModeRmFB(fb->fd, fb->id);
        free(fb);
    }
}

static uint32_t bo_fb(RmpKms *k, struct gbm_bo *bo)
{
    struct Fb *fb = gbm_bo_get_user_data(bo);
    if (fb) return fb->id;
    fb = calloc(1, sizeof(*fb));
    if (!fb) return 0;
    fb->fd = k->fd;
    uint32_t handles[4] = {gbm_bo_get_handle(bo).u32, 0, 0, 0};
    uint32_t strides[4] = {gbm_bo_get_stride(bo), 0, 0, 0};
    uint32_t offsets[4] = {0};
    if (drmModeAddFB2(k->fd, gbm_bo_get_width(bo), gbm_bo_get_height(bo),
                      gbm_bo_get_format(bo), handles, strides, offsets,
                      &fb->id, 0) < 0) {
        free(fb);
        return 0;
    }
    gbm_bo_set_user_data(bo, fb, fb_destroy);
    return fb->id;
}

static void drop_hold(struct Hold *h)
{
    struct Hold old = *h;
    h->release = NULL;
    h->hold = NULL;
    if (old.release) old.release(old.hold);
}

static void flip_done(int fd, unsigned sequence, unsigned sec,
                      unsigned usec, void *data)
{
    (void)fd;
    RmpKms *k = data;
    if (!k->pending) return;
    k->pending = false;
    /* The previous front left scanout at this vblank: now reusable. */
    if (k->front) gbm_surface_release_buffer(k->surface, k->front);
    k->front = k->next;
    k->next = NULL;
    drop_hold(&k->front_hold);
    k->front_hold = k->next_hold;
    k->next_hold.release = NULL;
    k->next_hold.hold = NULL;
    unsigned slot = (unsigned)(k->flips % FLIP_RECORDS);
    k->flip_time[slot] = (double)sec + (double)usec / 1e6;
    k->flip_sequence[slot] = sequence;
    k->flips++;
}

static int64_t monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return -1;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Handle pending DRM events without blocking. */
static int dispatch(RmpKms *k)
{
    drmEventContext ev = {0};
    ev.version = DRM_EVENT_CONTEXT_VERSION;
    ev.page_flip_handler = flip_done;
    while (k->pending) {
        struct pollfd pfd = {k->fd, POLLIN, 0};
        int ret = poll(&pfd, 1, 0);
        if (ret < 0 && errno == EINTR) continue;
        if (ret < 0) return -1;
        if (ret == 0) return 0;
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) { errno = EIO; return -1; }
        if (!(pfd.revents & POLLIN)) return 0;
        if (drmHandleEvent(k->fd, &ev) != 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            return -1;
        }
    }
    return 0;
}

static int wait_flip(RmpKms *k)
{
    drmEventContext ev = {0};
    ev.version = DRM_EVENT_CONTEXT_VERSION;
    ev.page_flip_handler = flip_done;
    int64_t start = monotonic_ms();
    if (start < 0) return -1;
    while (k->pending) {
        int64_t now = monotonic_ms();
        if (now < 0) return -1;
        int64_t remaining = FLIP_TIMEOUT_MS - (now - start);
        if (remaining <= 0) { errno = ETIMEDOUT; return -1; }
        struct pollfd pfd = {k->fd, POLLIN, 0};
        int ret = poll(&pfd, 1, (int)remaining);
        if (ret < 0 && errno == EINTR) continue;
        if (ret < 0) return -1;
        if (ret == 0) { errno = ETIMEDOUT; return -1; }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            errno = EIO;
            return -1;
        }
        if ((pfd.revents & POLLIN) && drmHandleEvent(k->fd, &ev) != 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            return -1;
        }
    }
    return 0;
}

static void add_plane(drmModeAtomicReq *req, const struct Plane *p, uint32_t crtc, uint32_t fb,
                      RmpKmsRect src, RmpKmsRect dst)
{
    const uint64_t v[PL_PROPS] = {
        fb, fb ? crtc : 0, (uint64_t)src.x << 16, (uint64_t)src.y << 16, (uint64_t)src.w << 16, (uint64_t)src.h << 16,
        (uint64_t)(int64_t)dst.x, (uint64_t)(int64_t)dst.y, (uint64_t)dst.w, (uint64_t)dst.h
    };
    for (int i = 0; i < PL_PROPS; ++i) drmModeAtomicAddProperty(req, p->id, p->prop[i], v[i]);
}

/* Both planes in one commit, on the next vblank, with a flip event. */
static int commit_planes(RmpKms *k, uint32_t fb, RmpKmsRect src, RmpKmsRect dst, const RmpKmsPlanes *p)
{
    drmModeAtomicReq *req = drmModeAtomicAlloc();
    if (!req) return -1;
    const RmpKmsRect none = {0, 0, 0, 0};
    add_plane(req, &k->video, k->crtc, fb, src, dst);
    if (k->color_encoding)
        drmModeAtomicAddProperty(req, k->video.id, k->color_encoding, p && p->bt709 ? k->bt709 : k->bt601);
    if (p && p->overlay_fb) {
        const RmpKmsRect at = {p->overlay_x, p->overlay_y, p->overlay_src.w, p->overlay_src.h};
        add_plane(req, &k->overlay, k->crtc, p->overlay_fb, p->overlay_src, at);
        if (k->blend_mode) drmModeAtomicAddProperty(req, k->overlay.id, k->blend_mode, k->coverage);
    } else add_plane(req, &k->overlay, k->crtc, 0, none, none);
    int ret = drmModeAtomicCommit(k->fd, req, DRM_MODE_PAGE_FLIP_EVENT | DRM_MODE_ATOMIC_NONBLOCK, k);
    int saved = errno;
    drmModeAtomicFree(req);
    errno = saved;
    return ret == 0 ? 0 : -1;
}

/* Returns 1 after a modeset (fb is on screen now), 0 after queueing a
 * vsync-aligned pageflip (no ASYNC flag, no tearing), -1 on error. Only a
 * still-pending previous flip makes this wait. */
static int present(RmpKms *k, uint32_t fb)
{
    if (!k->changed || k->remode) {
        if (k->pending && wait_flip(k) != 0) return -1;
        if (k->planes_on) drmModeSetPlane(k->fd, k->overlay.id, k->crtc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
        if (drmModeSetCrtc(k->fd, k->crtc, fb, 0, 0, &k->connector, 1, &k->mode) != 0) {
            if (!k->remode) return -1;
            report("refresh rate, back to the panel's own");
            k->mode = k->own_mode;
            if (drmModeSetCrtc(k->fd, k->crtc, fb, 0, 0, &k->connector, 1, &k->mode) != 0) return -1;
        }
        k->changed = true;
        k->remode = false;
        k->planes_on = false;
        return 1;
    }
    /* SIGINT/SIGTERM only set the main-loop flag. Keep queued buffers alive
     * until completion even when poll is interrupted; close handles failure. */
    if (k->pending && wait_flip(k) != 0) return -1;
    if (k->planes_on) {   /* back from the planes: another format and size */
        const RmpKmsRect all = {0, 0, k->mode.hdisplay, k->mode.vdisplay};
        if (commit_planes(k, fb, all, all, NULL) != 0) return -1;
        k->planes_on = false;
    } else if (drmModePageFlip(k->fd, k->crtc, fb, DRM_MODE_PAGE_FLIP_EVENT, k) != 0)
        return -1;
    k->pending = true;
    return 0;
}

RmpKms *rmp_kms_open(const char *card)
{
    RmpKms *k = calloc(1, sizeof(*k));
    if (!k) return NULL;
    k->fd = -1;
    k->format = DRM_FORMAT_XRGB8888;
    k->fd = open(card ? card : "/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (k->fd < 0) goto fail;
    if (choose_output(k) < 0) goto fail;
    k->own_mode = k->mode;
    /* rockchip card0 is the display device; Mesa kmsro routes rendering to
     * lima. GBM and EGL must both use this device, not renderD128 directly.
     * Linear, single-plane 32-bit RGB scanout is assumed. Surface creation
     * is the format fallback point; AddFB2/SetCrtc verify actual scanout
     * support when the first frame is presented. */
    k->gbm = gbm_create_device(k->fd);
    if (!k->gbm) goto fail;
    k->surface = gbm_surface_create(k->gbm, k->mode.hdisplay, k->mode.vdisplay,
                                     k->format, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
    if (!k->surface) {
        k->format = DRM_FORMAT_ARGB8888;
        k->surface = gbm_surface_create(k->gbm, k->mode.hdisplay, k->mode.vdisplay,
                                         k->format, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
    }
    if (!k->surface) goto fail;
    fprintf(stderr, "kms: %s connector %u CRTC %u %ux%u %s\n", card ? card : "card0",
            k->connector, k->crtc, k->mode.hdisplay, k->mode.vdisplay,
            k->format == DRM_FORMAT_XRGB8888 ? "GBM XRGB8888" : "GBM ARGB8888");
    return k;
fail:
    report("initialization");
    rmp_kms_close(k);
    return NULL;
}

int rmp_kms_fd(const RmpKms *k) { return k ? k->fd : -1; }
int rmp_kms_width(const RmpKms *k) { return k ? k->mode.hdisplay : 0; }
int rmp_kms_height(const RmpKms *k) { return k ? k->mode.vdisplay : 0; }
struct gbm_device *rmp_kms_gbm_device(RmpKms *k) { return k ? k->gbm : NULL; }
struct gbm_surface *rmp_kms_gbm_surface(RmpKms *k) { return k ? k->surface : NULL; }
uint32_t rmp_kms_format(const RmpKms *k) { return k ? k->format : 0; }

double rmp_kms_refresh_period(const RmpKms *k)
{
    if (!k || !k->mode.clock || !k->mode.htotal || !k->mode.vtotal) return 1.0 / 60;
    return (double)k->mode.htotal * k->mode.vtotal / ((double)k->mode.clock * 1000.0);
}

int rmp_kms_set_refresh(RmpKms *k, double hz)
{
    if (!k) return -1;
    drmModeModeInfo m = k->own_mode;
    if (hz > 0) {
        const int vback = m.vtotal - m.vsync_start, vsync = m.vsync_end - m.vsync_start;
        const int hback = m.htotal - m.hsync_start, hsync = m.hsync_end - m.hsync_start;
        const int vmin = m.vdisplay + vback + 3, hmin = m.hdisplay + hback + 3;   /* front porches of 3 at least */
        const double clock = m.clock * 1000.0;
        int vt = (int)(clock / (m.htotal * hz) + 0.5), ht = m.htotal;
        if (vt < vmin) {
            vt = vmin;
            ht = (int)(clock / (vt * hz) + 0.5);
        }
        if (ht < hmin || vt > 4095) return -1;
        m.vtotal = (uint16_t)vt;
        m.vsync_start = (uint16_t)(vt - vback);
        m.vsync_end = (uint16_t)(m.vsync_start + vsync);
        m.htotal = (uint16_t)ht;
        m.hsync_start = (uint16_t)(ht - hback);
        m.hsync_end = (uint16_t)(m.hsync_start + hsync);
        m.vrefresh = (uint32_t)(hz + 0.5);
        m.type = DRM_MODE_TYPE_USERDEF;
        snprintf(m.name, sizeof m.name, "%ux%u@%.2f", m.hdisplay, m.vdisplay, hz);
    }
    if (m.htotal == k->mode.htotal && m.vtotal == k->mode.vtotal) return 0;
    k->mode = m;
    k->remode = true;
    fprintf(stderr, "kms: %.3f Hz\n", 1.0 / rmp_kms_refresh_period(k));
    return 1;
}

double rmp_kms_active_refresh_period(const char *card)
{
    int fd = open(card ? card : "/dev/dri/card0", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    double period = 0;
    drmModeRes *res = drmModeGetResources(fd);
    for (int i = 0; res && i < res->count_crtcs && period == 0; i++) {
        drmModeCrtc *c = drmModeGetCrtc(fd, res->crtcs[i]);
        if (c && c->mode_valid && c->mode.clock && c->mode.htotal && c->mode.vtotal)
            period = (double)c->mode.htotal * c->mode.vtotal / ((double)c->mode.clock * 1000.0);
        drmModeFreeCrtc(c);
    }
    drmModeFreeResources(res);
    close(fd);
    return period;
}

unsigned long rmp_kms_flip_count(const RmpKms *k) { return k ? k->flips : 0; }

int rmp_kms_flip_record(const RmpKms *k, unsigned long index, double *time, unsigned *sequence)
{
    if (!k || index >= k->flips || k->flips - index > FLIP_RECORDS) return -1;
    unsigned slot = (unsigned)(index % FLIP_RECORDS);
    if (time) *time = k->flip_time[slot];
    if (sequence) *sequence = k->flip_sequence[slot];
    return 0;
}

bool rmp_kms_flip_pending(const RmpKms *k) { return k && k->pending; }

int rmp_kms_dispatch(RmpKms *k)
{
    if (!k) { errno = EINVAL; return -1; }
    if (dispatch(k) != 0) { report("pageflip event"); return -1; }
    return 0;
}

int rmp_kms_wait_vblank(RmpKms *k, unsigned sequence)
{
    if (!k) { errno = EINVAL; return -1; }
    drmVBlank vbl;
    memset(&vbl, 0, sizeof vbl);
    /* Absolute: the kernel returns at once when the counter is already past
     * (it widens the 32-bit value around its current count). libdrm retries
     * EINTR; the kernel gives up after 3 s (CRTC off). */
    vbl.request.type = (drmVBlankSeqType)(DRM_VBLANK_ABSOLUTE | k->vblank_crtc);
    vbl.request.sequence = sequence;
    return drmWaitVBlank(k->fd, &vbl) == 0 ? 0 : -1;
}

int rmp_kms_has_free_buffer(RmpKms *k)
{
    return k && k->surface && gbm_surface_has_free_buffers(k->surface);
}

int rmp_kms_wait_free_buffer(RmpKms *k)
{
    if (!k) { errno = EINVAL; return -1; }
    if (dispatch(k) != 0) { report("pageflip event"); return -1; }
    /* Block only when every GBM buffer is on screen, queued or in flight. */
    while (!gbm_surface_has_free_buffers(k->surface)) {
        if (!k->pending) { errno = ENOBUFS; report("no free GBM buffer"); return -1; }
        if (wait_flip(k) != 0) { report("wait for pageflip"); return -1; }
    }
    return 0;
}

int rmp_kms_present_gl(RmpKms *k)
{
    if (!k || (k->next && !k->pending)) { errno = EINVAL; return -1; }
    struct gbm_bo *bo = gbm_surface_lock_front_buffer(k->surface);
    if (!bo) { report("lock front buffer"); return -1; }
    uint32_t fb = bo_fb(k, bo);
    int ret = fb ? present(k, fb) : -1;
    if (ret < 0) {
        report("GL present");
        /* Not referenced by the kernel: a failed flip never queues bo. */
        gbm_surface_release_buffer(k->surface, bo);
        return -1;
    }
    if (ret == 1) {
        if (k->front) gbm_surface_release_buffer(k->surface, k->front);
        drop_hold(&k->front_hold);
        k->front = bo;
    } else {
        k->next = bo;
    }
    return 0;
}

/* ---- planes -------------------------------------------------------------- */
static uint32_t find_prop(int fd, uint32_t plane, const char *name, uint64_t *value,
                          const char *const *names, uint64_t *const *values)
{
    uint32_t id = 0;
    drmModeObjectProperties *list = drmModeObjectGetProperties(fd, plane, DRM_MODE_OBJECT_PLANE);
    for (uint32_t i = 0; list && i < list->count_props && !id; ++i) {
        drmModePropertyRes *p = drmModeGetProperty(fd, list->props[i]);
        if (p && !strcmp(p->name, name)) {
            id = p->prop_id;
            if (value) *value = list->prop_values[i];
            for (int e = 0; names && e < p->count_enums; ++e)
                for (int n = 0; names[n]; ++n)
                    if (!strcmp(p->enums[e].name, names[n])) *values[n] = p->enums[e].value;
        }
        drmModeFreeProperty(p);
    }
    drmModeFreeObjectProperties(list);
    return id;
}

static bool plane_has(const drmModePlane *p, uint32_t format)
{
    for (uint32_t i = 0; i < p->count_formats; ++i) if (p->formats[i] == format) return true;
    return false;
}

static int planes_open(RmpKms *k)
{
    if (drmSetClientCap(k->fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) != 0 ||
        drmSetClientCap(k->fd, DRM_CLIENT_CAP_ATOMIC, 1) != 0) return -1;
    drmModeRes *res = drmModeGetResources(k->fd);
    uint32_t bit = 0;
    for (int c = 0; res && c < res->count_crtcs && c < 32; ++c) if (res->crtcs[c] == k->crtc) bit = 1u << c;
    drmModeFreeResources(res);
    drmModePlaneRes *list = drmModeGetPlaneResources(k->fd);
    for (uint32_t i = 0; list && i < list->count_planes; ++i) {
        drmModePlane *p = drmModeGetPlane(k->fd, list->planes[i]);
        uint64_t type = DRM_PLANE_TYPE_OVERLAY;
        if (p && (p->possible_crtcs & bit)) {
            find_prop(k->fd, p->plane_id, "type", &type, NULL, NULL);
            if (type == DRM_PLANE_TYPE_PRIMARY && plane_has(p, DRM_FORMAT_NV12)) k->video.id = p->plane_id;
            else if (type != DRM_PLANE_TYPE_PRIMARY && plane_has(p, DRM_FORMAT_ABGR8888)) k->overlay.id = p->plane_id;
        }
        drmModeFreePlane(p);
    }
    drmModeFreePlaneResources(list);
    if (!k->video.id || !k->overlay.id) { errno = ENOTSUP; return -1; }
    for (int i = 0; i < PL_PROPS; ++i) {
        k->video.prop[i] = find_prop(k->fd, k->video.id, plane_prop_names[i], NULL, NULL, NULL);
        k->overlay.prop[i] = find_prop(k->fd, k->overlay.id, plane_prop_names[i], NULL, NULL, NULL);
        if (!k->video.prop[i] || !k->overlay.prop[i]) { errno = ENOTSUP; return -1; }
    }
    static const char *const names[] = {"ITU-R BT.601 YCbCr", "ITU-R BT.709 YCbCr", NULL};
    uint64_t *const values[] = {&k->bt601, &k->bt709};
    k->bt601 = k->bt709 = UINT64_MAX;
    k->color_encoding = find_prop(k->fd, k->video.id, "COLOR_ENCODING", NULL, names, values);
    if (k->bt601 == UINT64_MAX || k->bt709 == UINT64_MAX) k->color_encoding = 0;
    static const char *const modes[] = {"Coverage", NULL};
    uint64_t *const mode[] = {&k->coverage};
    k->coverage = UINT64_MAX;
    k->blend_mode = find_prop(k->fd, k->overlay.id, "pixel blend mode", NULL, modes, mode);
    if (k->coverage == UINT64_MAX) k->blend_mode = 0;
    return 0;
}

int rmp_kms_planes_ready(RmpKms *k, int bt709)
{
    if (!k) return 0;
    if (!k->planes_state) {
        k->planes_state = planes_open(k) == 0 ? 1 : -1;
        fprintf(stderr, "kms: planes %s%s\n", k->planes_state > 0 ? "NV12 + RGBA" : "not usable",
                k->planes_state < 0 ? "" : k->color_encoding ? ", BT.601 and BT.709" : ", BT.601 only");
    }
    /* A new mode is set with a GL frame or over one. */
    if (k->remode && !k->front) return 0;
    return k->planes_state > 0 && (!bt709 || k->color_encoding);
}

static int add_fb(RmpKms *k, RmpKmsBuffer *b, uint32_t handle, uint32_t format)
{
    const bool nv12 = format == DRM_FORMAT_NV12;
    const uint32_t handles[4] = {handle, nv12 ? handle : 0, 0, 0};
    const uint32_t pitches[4] = {(uint32_t)b->stride, nv12 ? (uint32_t)b->stride : 0, 0, 0};
    const uint32_t offsets[4] = {0, nv12 ? (uint32_t)b->cbcr_offset : 0, 0, 0};
    return drmModeAddFB2(k->fd, (uint32_t)b->width, (uint32_t)b->height, format, handles, pitches, offsets, &b->fb, 0);
}

int rmp_kms_buffer_create(RmpKms *k, RmpKmsBuffer *b, int w, int h, int kind)
{
    const bool nv12 = kind == RMP_KMS_NV12;
    memset(b, 0, sizeof *b);
    if (!k || w < 1 || h < 1) { errno = EINVAL; return -1; }
    struct drm_mode_create_dumb c;
    memset(&c, 0, sizeof c);
    c.width = (uint32_t)w;
    c.height = (uint32_t)(nv12 ? h + (h + 1) / 2 : h);
    c.bpp = nv12 ? 8 : kind == RMP_KMS_RGB ? 24 : 32;
    if (drmIoctl(k->fd, DRM_IOCTL_MODE_CREATE_DUMB, &c) != 0) return -1;
    b->handle = c.handle;
    b->width = w;
    b->height = h;
    b->stride = (int)c.pitch;
    b->size = (size_t)c.size;
    b->cbcr_offset = nv12 ? (size_t)c.pitch * (size_t)h : 0;
    struct drm_mode_map_dumb m;
    memset(&m, 0, sizeof m);
    m.handle = b->handle;
    if (add_fb(k, b, b->handle, nv12 ? DRM_FORMAT_NV12 : kind == RMP_KMS_RGB ? DRM_FORMAT_BGR888 : DRM_FORMAT_ABGR8888) == 0 &&
        drmIoctl(k->fd, DRM_IOCTL_MODE_MAP_DUMB, &m) == 0) {
        void *p = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, k->fd, (off_t)m.offset);
        if (p != MAP_FAILED) {
            b->pixels = p;
            return 0;
        }
    }
    int saved = errno;
    rmp_kms_buffer_destroy(k, b);
    errno = saved;
    return -1;
}

int rmp_kms_buffer_import(RmpKms *k, RmpKmsBuffer *b, int fd, int w, int h, int stride, size_t cbcr_offset)
{
    memset(b, 0, sizeof *b);
    uint32_t handle = 0;
    if (!k || drmPrimeFDToHandle(k->fd, fd, &handle) != 0) return -1;
    b->width = w;
    b->height = h;
    b->stride = stride;
    b->cbcr_offset = cbcr_offset;
    int ret = add_fb(k, b, handle, DRM_FORMAT_NV12), saved = errno;
    /* The framebuffer keeps the memory. */
    struct drm_gem_close gem;
    memset(&gem, 0, sizeof gem);
    gem.handle = handle;
    drmIoctl(k->fd, DRM_IOCTL_GEM_CLOSE, &gem);
    errno = saved;
    return ret == 0 ? 0 : -1;
}

int rmp_kms_buffer_export(RmpKms *k, const RmpKmsBuffer *b)
{
    int fd = -1;
    // Writable: the RGA writes into it, and its driver refuses a read-only dma-buf (EACCES).
    if (!k || !b->handle || drmPrimeHandleToFD(k->fd, b->handle, DRM_CLOEXEC | DRM_RDWR, &fd) != 0) return -1;
    return fd;
}

void rmp_kms_buffer_destroy(RmpKms *k, RmpKmsBuffer *b)
{
    if (!k || !b) return;
    if (b->pixels) munmap(b->pixels, b->size);
    if (b->fb) drmModeRmFB(k->fd, b->fb);
    if (b->handle) {
        struct drm_mode_destroy_dumb d;
        memset(&d, 0, sizeof d);
        d.handle = b->handle;
        drmIoctl(k->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &d);
    }
    memset(b, 0, sizeof *b);
}

int rmp_kms_present_planes(RmpKms *k, const RmpKmsPlanes *p)
{
    if (!k || !p || !k->changed || !rmp_kms_planes_ready(k, 0)) { errno = EINVAL; return -1; }
    if (k->pending && wait_flip(k) != 0) { report("wait for pageflip"); return -1; }
    if (k->remode && k->front) {   /* with what is on the screen */
        const struct Fb *fb = gbm_bo_get_user_data(k->front);
        if (drmModeSetCrtc(k->fd, k->crtc, fb->id, 0, 0, &k->connector, 1, &k->mode) != 0) { report("mode"); return -1; }   /* GL takes over and sets it */
        k->remode = false;
    }
    if (commit_planes(k, p->video_fb, p->src, p->dst, p) != 0) { report("planes"); return -1; }
    k->planes_on = true;
    k->pending = true;
    k->next_hold.release = p->release;
    k->next_hold.hold = p->hold;
    return 0;
}

int rmp_kms_restore(RmpKms *k)
{
    if (!k || !k->changed) return 0;
    /* Restore BEFORE EGL destroys buffers. A successful legacy modeset retires
     * an outstanding pageflip; no more events are dispatched after restore. */
    if (k->pending && wait_flip(k) != 0)
        report("wait for pageflip before restore");
    /* After a failed wait the queued buffer stays locked (k->next) and is
     * only released by rmp_kms_close after the CRTC no longer scans it out. */
    if (k->planes_state > 0 && (k->planes_on || k->front_hold.release || k->next_hold.release))
        drmModeSetPlane(k->fd, k->overlay.id, k->crtc, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
    drmModeCrtc *o = k->original;
    int ret = drmModeSetCrtc(k->fd, o->crtc_id, o->buffer_id, o->x, o->y,
                              o->mode_valid ? k->original_connectors : NULL,
                              o->mode_valid ? k->original_connector_count : 0,
                              o->mode_valid ? &o->mode : NULL);
    if (ret != 0) {
        report("restore original CRTC");
        /* The original framebuffer may have disappeared. Disable scanout so
         * freeing our buffers is safe, while explicitly reporting lost state. */
        if (drmModeSetCrtc(k->fd, k->crtc, 0, 0, 0, NULL, 0, NULL) != 0) {
            report("disable CRTC after failed restore");
            return -1;
        }
    }
    k->changed = false;
    k->pending = false;
    return 0;
}

void rmp_kms_close(RmpKms *k)
{
    if (!k) return;
    if (rmp_kms_restore(k) != 0) {
        /* Exceptional driver failure: keep storage alive until process exit
         * rather than unmap buffers still used by scanout. */
        fprintf(stderr, "kms: retaining scanout resources until process exit\n");
        return;
    }
    drop_hold(&k->front_hold);
    drop_hold(&k->next_hold);
    if (k->surface) {
        if (k->next) gbm_surface_release_buffer(k->surface, k->next);
        if (k->front) gbm_surface_release_buffer(k->surface, k->front);
        gbm_surface_destroy(k->surface);
    }
    if (k->gbm) gbm_device_destroy(k->gbm);
    if (k->original) drmModeFreeCrtc(k->original);
    free(k->original_connectors);
    if (k->fd >= 0) close(k->fd);
    free(k);
}
