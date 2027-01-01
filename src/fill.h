// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_FILL_H
#define FDTP_FILL_H
/* Filling much memory with one colour. A Cortex-A7 that only writes does so
 * at 1.9 GB/s, and the Pomera's display controller, which has no higher
 * priority on the bus, then misses lines: the picture is out of place for a
 * moment (docs/hwaccel/COMMON.md 12). A pause of a microsecond after every
 * 4 KB lets it read. Copying from a small place (one row, all in the cache)
 * is such a fill; copying a picture from memory is not.
 * vop_fill (vop.h) does the same for one byte value; this is for the code
 * that is also built without vop.c. */
#include <stddef.h>
#include <string.h>
#include <time.h>
#define FILL_STEP 4096
#define FILL_LARGE (64 * 1024)   /* smaller fills go without pauses */

static inline void fill_pause(void)
{
    struct timespec a, b;
    __sync_synchronize();   /* counted from when the writes are done */
    clock_gettime(CLOCK_MONOTONIC, &a);
    do clock_gettime(CLOCK_MONOTONIC, &b);
    while ((b.tv_sec - a.tv_sec) * 1000000000LL + b.tv_nsec - a.tv_nsec < 1000);
}
/* memset. */
static inline void fill_bytes(void *dst, int byte, size_t size)
{
    unsigned char *d = dst;
    if (size >= FILL_LARGE)
        for (; size > FILL_STEP; d += FILL_STEP, size -= FILL_STEP) { memset(d, byte, FILL_STEP); fill_pause(); }
    memset(d, byte, size);
}
#endif
