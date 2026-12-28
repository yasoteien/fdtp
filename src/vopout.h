// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_VOPOUT_H
#define FDTP_VOPOUT_H
/* The canvas straight to the display controller (docs/hwaccel/FDTP.md): two
 * plain framebuffers (vop.h, the common part of port/hwaccel, copied here
 * unchanged) in the canvas's own pixel order, the changed
 * pixels copied into the one not shown, then a page flip at the vblank. No
 * GL and no GPU. Used on the Pomera's own screen when the canvas is as large
 * as the panel; otherwise the caller goes on with rmp_platform (GL, X11).
 * The keyboard is rmp_platform's (rmp_input.h). */
#include "canvas.h"
#include "rmp_platform.h"
/* Takes the console's screen, the keyboard and the signals over, as
 * rmp_platform_init does on KMS, for a canvas of w x h. 0, or -1 with everything as it was: no
 * such display (or not of that size; only the Rockchip one, unless $FDTP_DISPLAY is "vop"; "gl"
 * refuses always), or another program has it. */
int  vo_open(int w, int h);
/* The original screen and the terminal back. Idempotent; also at exit. */
void vo_close(void);
int  vo_active(void);
void vo_size(int *w, int *h);
/* Sleeps until a key, a finished flip, max_seconds, or, with want set, until
 * a frame may be shown. -1 on error, otherwise 0. */
int  vo_wait(double max_seconds, int want);
/* 1 when no flip is under way: a frame may be shown. */
int  vo_ready(void);
int  vo_poll_keys(rmp_key_event *out, int max);
/* Shows the canvas, of which only the rectangles differ from the last time.
 * Call it when vo_ready. Never waits for its flip. 0, or -1. */
int  vo_show(const Canvas *c, const FDRect *rects, int n);
#endif
