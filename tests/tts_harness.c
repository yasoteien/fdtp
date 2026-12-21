// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* The sentences and synthesis pieces of reading aloud (src/tts.c), without
 * synthesising (tests/check_tts.py):
 *   tts-harness FILE [LINE CHAR]
 * FILE's lines (UTF-8) are the paragraphs; the places are (line, code
 * point), from LINE CHAR (0 0). One JSON line per piece:
 *   {"s":[line,char],"e":[line,char],"first":0|1,"text":"..."} */
#define _POSIX_C_SOURCE 200809L
#include "tts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint32_t *cp; size_t n; } Line;
static Line *lines;
static size_t nlines;
static TtsPos pos[1 << 16];

static size_t decode(const unsigned char *s, size_t n, uint32_t *out)
{
    size_t k = 0;
    for (size_t i = 0; i < n;) {
        unsigned c = s[i];
        int len = c < 0x80 ? 1 : c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
        uint32_t v = len == 1 ? c : len == 2 ? c & 0x1f : len == 3 ? c & 0x0f : c & 0x07;
        for (int j = 1; j < len && i + j < n; ++j) v = v << 6 | (s[i + j] & 0x3f);
        out[k++] = v;
        i += (size_t)len;
    }
    return k;
}
static int read_line(void *ctx, TtsPos at, const uint32_t **cp, const TtsPos **p, size_t *n, TtsPos *next)
{
    (void)ctx;
    if (at.a >= nlines) return 0;
    const Line *l = &lines[at.a];
    size_t from = at.b <= l->n ? (size_t)at.b : l->n;
    for (size_t i = from; i <= l->n && i - from < sizeof pos / sizeof *pos; ++i) pos[i - from] = (TtsPos){at.a, i};
    *cp = l->cp + from;
    *p = pos;
    *n = l->n - from;
    *next = (TtsPos){at.a + 1, 0};
    return 1;
}
static void emit(void *arg, TtsPos s, TtsPos e, const char *text, int first)
{
    (void)arg;
    printf("{\"s\":[%llu,%llu],\"e\":[%llu,%llu],\"first\":%d,\"text\":\"", (unsigned long long)s.a, (unsigned long long)s.b,
           (unsigned long long)e.a, (unsigned long long)e.b, first);
    for (const char *c = text; *c; ++c) {
        if (*c == '"' || *c == '\\') printf("\\%c", *c);
        else if ((unsigned char)*c < 32) printf("\\u%04x", (unsigned char)*c);
        else putchar(*c);
    }
    printf("\"}\n");
}
int main(int argc, char **argv)
{
    if (argc != 2 && argc != 4) { fprintf(stderr, "usage: %s FILE [LINE CHAR]\n", argv[0]); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 2; }
    static unsigned char text[1 << 20];
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    lines = calloc(n + 1, sizeof *lines);
    if (!lines) return 2;
    for (size_t i = 0; i <= n;) {
        size_t j = i;
        while (j < n && text[j] != '\n') ++j;
        if (j == n && i == n) break;
        Line *l = &lines[nlines++];
        l->cp = malloc((j - i + 1) * sizeof *l->cp);
        if (!l->cp) return 2;
        l->n = decode(text + i, j - i, l->cp);
        i = j + 1;
    }
    TtsPos from = {argc == 4 ? strtoull(argv[2], NULL, 10) : 0, argc == 4 ? strtoull(argv[3], NULL, 10) : 0};
    tts_test_pieces(read_line, NULL, from, emit, NULL);
    return 0;
}
