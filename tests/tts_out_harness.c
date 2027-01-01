// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* Reading aloud when the sound's output does not open, stops answering or
 * comes back (tests/check_tts_out.py): calls src/tts.c as a screen does and
 * measures how long each call keeps the caller.
 *   tts-out-harness SECONDS [stop:T] [start:T] [output:0|1|2]
 * reads a fixed text, polled every 20 ms; stop:T and start:T stop and start
 * the reading T seconds after the beginning. One line per event (seconds,
 * name, text) and at the end "max poll|stop|start|reap MILLISECONDS". */
#define _POSIX_C_SOURCE 200809L
#include "tts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const uint32_t text[] = {0x4e00, 0x3002, 0x4e8c, 0x3002, 0x4e09, 0x3002, 0x56db, 0x3002, 0x4e94, 0x3002, 0x516d, 0x3002};
#define N (sizeof text / sizeof *text)
static TtsPos pos[N + 1];
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static int read_text(void *ctx, TtsPos at, const uint32_t **cp, const TtsPos **p, size_t *n, TtsPos *next)
{
    (void)ctx;
    if (at.a || at.b >= N) return 0;
    for (size_t i = 0; i <= N; ++i) pos[i] = (TtsPos){0, i};
    *cp = text + at.b; *p = pos + at.b; *n = N - at.b; *next = (TtsPos){1, 0};
    return 1;
}
int main(int argc, char **argv)
{
    static int owner;
    double longest[4] = {0}, t0 = now(), at[32], seconds = argc > 1 ? atof(argv[1]) : 1;
    int what[32], n = 0;
    AppSettings s;
    memset(&s, 0, sizeof s);
    s.tts_speed = TTS_SPEED_DEFAULT;
    for (int i = 2; i < argc && n < 32; ++i) {
        const char *v = strchr(argv[i], ':');
        if (!v) return 2;
        if (!strncmp(argv[i], "output:", 7)) s.tts_output = atoi(v + 1);
        else { what[n] = !strncmp(argv[i], "start:", 6); at[n++] = atof(v + 1); }
    }
    char band[256] = "";
    int done = 0, begin = 1;
    setvbuf(stdout, NULL, _IOLBF, 0);
    for (;;) {
        double t = now() - t0, a;
        if (t >= seconds) break;
        int start = begin;
        begin = 0;
        if (done < n && t >= at[done]) {
            if (what[done++]) start = 1;
            else {
                a = now(); tts_stop(&owner); a = now() - a;
                if (a > longest[1]) longest[1] = a;
                printf("%.2f stop took=%.0f\n", now() - t0, a * 1000);
            }
        }
        if (start) {
            a = now(); int r = tts_start(&s, &owner, read_text, NULL, (TtsPos){0, 0}); a = now() - a;
            if (a > longest[2]) longest[2] = a;
            printf("%.2f start %d took=%.0f %s\n", now() - t0, r, a * 1000, r ? tts_message() : "");
        }
        if (tts_active(&owner)) {
            TtsPos b, e;
            a = now(); int ev = tts_poll(&owner, &b, &e); a = now() - a;
            if (a > longest[0]) longest[0] = a;
            if (ev == TTS_SENTENCE) printf("%.2f sentence %d\n", now() - t0, (int)b.b / 2 + 1);
            if (ev == TTS_END) printf("%.2f end\n", now() - t0);
            if (ev == TTS_ERROR) printf("%.2f error %s\n", now() - t0, tts_message());
            if (tts_active(&owner) && strcmp(band, tts_band())) {
                snprintf(band, sizeof band, "%s", tts_band());
                printf("%.2f band%s %s\n", now() - t0, ev == TTS_NOTHING && t > 0.1 ? "(untold)" : "", band);
            }
        } else {
            a = now(); tts_reap(); a = now() - a;
            if (a > longest[3]) longest[3] = a;
        }
        struct timespec w = {0, 20000000};
        nanosleep(&w, NULL);
    }
    tts_stop(&owner);
    static const char *const names[] = {"poll", "stop", "start", "reap"};
    for (int i = 0; i < 4; ++i) printf("max %s %.0f\n", names[i], longest[i] * 1000);
    return 0;
}
