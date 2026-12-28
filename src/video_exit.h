// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_VIDEO_EXIT_H
#define FDTP_VIDEO_EXIT_H
/* How fdtp-video (video/player.cpp) tells FDTP why it did not play: its exit
 * status. launcher.c has the texts. */
enum {
    VIDEO_OK = 0,
    VIDEO_NO_DECODER = 20,   /* no video decoder in this kernel, or none for this format */
    VIDEO_FORMAT,            /* not H.264 or H.265, 10 bit, HDR, too large */
    VIDEO_FRAGMENTED,
    VIDEO_BROKEN,            /* the file makes no sense as an MP4 */
    VIDEO_LARGE,             /* no room in the address space for the file */
    VIDEO_MEMORY,            /* not enough contiguous memory */
    VIDEO_DISPLAY,           /* the display belongs to another program */
    VIDEO_STOPPED,           /* the decoder stopped while playing */
    VIDEO_UNREADABLE,        /* the file cannot be opened */
    VIDEO_NO_PICTURE,        /* sound only */
    VIDEO_CODES_END
};
#endif
