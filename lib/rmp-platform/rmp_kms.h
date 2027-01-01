// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* DRM/KMS + GBM scanout (internal to the platform).
 * From poc/pomera-scope src/kms.c; the CPU (dumb buffer) mode is removed.
 *
 * All calls belong on the display thread. Presenting never waits for the
 * flip it queues: it waits only while the PREVIOUS flip is still pending.
 * Flips are vsync-aligned (DRM_MODE_PAGE_FLIP_EVENT, never ASYNC); the old
 * front buffer is released when the completion event is handled.
 * Frame: rmp_kms_wait_free_buffer() -> draw -> eglSwapBuffers() ->
 * rmp_kms_present_gl(). Restore scanout with rmp_kms_restore() (waits for a
 * pending flip first), then destroy EGL, then rmp_kms_close(). */
#ifndef RMP_KMS_H
#define RMP_KMS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct gbm_device;
struct gbm_surface;
typedef struct RmpKms RmpKms;

/* card: NULL = "/dev/dri/card0". */
RmpKms *rmp_kms_open(const char *card);
int rmp_kms_fd(const RmpKms *kms);
int rmp_kms_width(const RmpKms *kms);
int rmp_kms_height(const RmpKms *kms);
struct gbm_device *rmp_kms_gbm_device(RmpKms *kms);
struct gbm_surface *rmp_kms_gbm_surface(RmpKms *kms);
uint32_t rmp_kms_format(const RmpKms *kms);
int rmp_kms_present_gl(RmpKms *kms);
/* Handle completed flips without blocking. */
int rmp_kms_dispatch(RmpKms *kms);
/* 1 when GBM has a buffer that is neither shown nor queued. */
int rmp_kms_has_free_buffer(RmpKms *kms);
/* Block until GBM has a buffer that is neither shown nor queued. */
int rmp_kms_wait_free_buffer(RmpKms *kms);
bool rmp_kms_flip_pending(const RmpKms *kms);
/* Blocks until the CRTC's vblank counter reaches `sequence` (the counter the
 * flip records use); returns at once when it already has. A page flip
 * queued after this returns cannot latch before vblank sequence + 1.
 * 0 on success, -1 (errno set) when the driver cannot wait for vblanks. */
int rmp_kms_wait_vblank(RmpKms *kms, unsigned sequence);
/* Nominal frame period of the mode, seconds. */
double rmp_kms_refresh_period(const RmpKms *kms);
/* The refresh period (seconds) of the first active CRTC on `card` (NULL:
 * /dev/dri/card0), read without becoming DRM master (for X11, where the X
 * server owns the display). 0 if it cannot be read. */
double rmp_kms_active_refresh_period(const char *card);
/* The panel's refresh rate, from the next frame on (a modeset: the panel
 * blinks). hz 0: its own. The pixel clock stays; the blanking changes.
 * 1 changed, 0 as it was, -1 not possible. */
int rmp_kms_set_refresh(RmpKms *kms, double hz);
/* Completed flips (vblank time in CLOCK_MONOTONIC seconds, vblank sequence).
 * Records older than the last 64 return -1. */
unsigned long rmp_kms_flip_count(const RmpKms *kms);
int rmp_kms_flip_record(const RmpKms *kms, unsigned long index, double *time, unsigned *sequence);
/* ---- Two planes without the GPU (atomic; used only when asked for) --------
 * Plane 0 shows an NV12 buffer, scaled and converted by the display
 * controller; plane 1 an RGBA buffer, unscaled, with straight alpha (the VOP multiplies
 * the colour itself, seen on the panel 2026-12-28). The
 * atomic API is switched on by the first rmp_kms_planes_ready: a program that
 * never calls it keeps the legacy calls only. */
typedef struct {
    uint32_t fb;
    uint32_t handle;            /* 0: imported, no handle kept */
    int width, height, stride;
    size_t cbcr_offset, size;   /* cbcr_offset: NV12 */
    uint8_t *pixels;            /* write-combined: write only, whole rows. NULL: imported */
} RmpKmsBuffer;
typedef struct { int x, y, w, h; } RmpKmsRect;
typedef struct {
    uint32_t video_fb;
    RmpKmsRect src, dst;        /* of the video; src even */
    int bt709;                  /* the matrix; 0: BT.601 (limited range both) */
    uint32_t overlay_fb;        /* 0: plane 1 off */
    RmpKmsRect overlay_src;     /* shown 1:1 at overlay_x, overlay_y */
    int overlay_x, overlay_y;
    void (*release)(void *);    /* when it has left the screen (display thread) */
    void *hold;
} RmpKmsPlanes;
/* 1: both planes can be used and the matrix chosen (bt709). */
int rmp_kms_planes_ready(RmpKms *kms, int bt709);
/* rgb: opaque, 24 bits (bytes R, G, B), for plane 0. */
enum { RMP_KMS_RGBA, RMP_KMS_NV12, RMP_KMS_RGB };
int rmp_kms_buffer_create(RmpKms *kms, RmpKmsBuffer *b, int w, int h, int kind);
/* An NV12 dma-buf (contiguous memory: the VOP has no IOMMU). fd stays the caller's. */
int rmp_kms_buffer_import(RmpKms *kms, RmpKmsBuffer *b, int fd, int w, int h, int stride, size_t cbcr_offset);
/* A new dma-buf fd of a created buffer, the caller's to close; -1. */
int rmp_kms_buffer_export(RmpKms *kms, const RmpKmsBuffer *b);
void rmp_kms_buffer_destroy(RmpKms *kms, RmpKmsBuffer *b);
/* Queues the planes for the next vblank, like rmp_kms_present_gl (whose next
 * call goes back to the GL buffer in the same way, on a page flip). -1: not
 * queued, the release is still the caller's. */
int rmp_kms_present_planes(RmpKms *kms, const RmpKmsPlanes *p);
/* 0: original CRTC restored (or safely disabled after restore failed).
 * -1: scanout may still reference buffers; keep EGL/GBM alive until exit. */
int rmp_kms_restore(RmpKms *kms);
void rmp_kms_close(RmpKms *kms);

#endif
