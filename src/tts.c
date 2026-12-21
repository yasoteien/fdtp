// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
/* Reading aloud (tts.h, docs/FDTP_TTS.md). One reading at a time, owned by
 * the screen that started it; all state is here. The parts that need Linux
 * (keeping the children off CPU0, the ALSA cards in /proc/asound) are small
 * islands under __linux__; the rest is POSIX, so that the Mac's headless
 * tests run it with the tests' synthesiser and player. */
#ifdef __linux__
#define _GNU_SOURCE
#else
#define _XOPEN_SOURCE 700
#define _DARWIN_C_SOURCE
#endif
#include "tts.h"
#include "i18n.h"
#include "novel_ruby.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sched.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#define PIECE_CHARS 60      /* a synthesis piece (docs/FDTP_TTS.md 3) */
#define PIECE_MIN 20        /* a cut at 、 is taken from here ... */
#define PIECE_MAX 90        /* ... to here */
#define AHEAD_PIECES 4      /* WAVs made and not yet played (2.3) */
#define AHEAD_SECONDS 60.0
#define SYNTHS 2            /* syntheses at the same time */
#define QUEUE 8
#define WARM_TEXT "\xe3\x81\x82"   /* あ */
#define DEFAULT_DIC "/var/lib/mecab/dic/open-jtalk/naist-jdic"
#define BT_WAIT 5.0         /* seconds for the Bluetooth output to appear */

static const char *const voice_files[TTS_VOICES] = {"mei_normal.htsvoice", "takumi_normal.htsvoice"};

/* ---- small helpers ------------------------------------------------------------- */
static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}
static int is_file(const char *p) { struct stat st; return p && !stat(p, &st) && S_ISREG(st.st_mode); }
static int is_dir(const char *p) { struct stat st; return p && !stat(p, &st) && S_ISDIR(st.st_mode); }
static int executable(const char *p) { return is_file(p) && !access(p, X_OK); }
/* name as execv takes it: itself when it has a /, else found on the PATH. */
static int find_program(const char *name, char *out, size_t cap)
{
    if (!name || !*name) return 0;
    if (strchr(name, '/')) {
        if (!executable(name) || strlen(name) >= cap) return 0;
        strcpy(out, name);
        return 1;
    }
    const char *path = getenv("PATH");
    if (!path) path = "/usr/bin:/bin";
    for (const char *p = path; *p;) {
        const char *e = strchr(p, ':');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n && n + strlen(name) + 2 <= cap) {
            memcpy(out, p, n);
            out[n] = '/';
            strcpy(out + n + 1, name);
            if (executable(out)) return 1;
        }
        p += n;
        if (*p == ':') ++p;
    }
    return 0;
}
static size_t utf8_put(uint32_t c, char *o)
{
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xc0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xe0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xf0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}
static int pos_eq(TtsPos x, TtsPos y) { return x.a == y.a && x.b == y.b; }

/* ---- the sentences (docs/FDTP_TTS.md 3) ---------------------------------------------- */
static int terminator(uint32_t c) { return c == 0x3002 || c == 0xff01 || c == 0xff1f || c == '!' || c == '?' || c == 0xff0e; }
static int closer(uint32_t c) { return c == 0x300d || c == 0x300f || c == 0xff09 || c == ')' || c == 0x3011 || c == 0x3009 || c == 0x300b; }
static int space(uint32_t c) { return c == ' ' || c == '\t' || c == 0x3000; }
/* Something to say: a letter, a digit, kana or a kanji (not punctuation,
 * brackets, spaces or marks alone). */
static int sayable(uint32_t c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0xc0 && c <= 0x24f && c != 0xd7 && c != 0xf7) ||
           (c >= 0x391 && c <= 0x3c9) || (c >= 0x401 && c <= 0x451) || (c >= 0x3041 && c <= 0x3096) || (c >= 0x30a1 && c <= 0x30fa) ||
           c == 0x3005 || c == 0x3006 || c == 0x30f6 || (c >= 0x3400 && c <= 0x4dbf) || (c >= 0x4e00 && c <= 0x9fff) ||
           (c >= 0xf900 && c <= 0xfaff) || (c >= 0xff10 && c <= 0xff19) || (c >= 0xff21 && c <= 0xff3a) || (c >= 0xff41 && c <= 0xff5a) ||
           (c >= 0xff66 && c <= 0xff9d) || (c >= 0x20000 && c <= 0x3134f);
}
/* ［＃…］ (an Aozora Bunko note) at i: the index after its ］, else i. */
static size_t note_end(const uint32_t *cp, size_t n, size_t i)
{
    if (i + 1 >= n || cp[i] != 0xff3b || cp[i + 1] != 0xff03) return i;
    for (size_t j = i + 2; j < n; ++j) if (cp[j] == 0xff3d) return j + 1;
    return i;
}

typedef struct {
    TtsRead read;
    void *ctx;
    TtsPos next;
    int ended;
    uint32_t *cp; TtsPos *pos; size_t n, cap, i;   /* the paragraph (a copy) */
    NRuby *sp; size_t nsp, spcap, si;
    uint32_t *rt; size_t rn, rcap, at;              /* the sentence as read, the next piece's start */
    TtsPos s0, s1;
    unsigned sentence;
} Gen;

static void gen_free(Gen *g)
{
    free(g->cp); free(g->pos); free(g->sp); free(g->rt);
    memset(g, 0, sizeof *g);
}
static void gen_init(Gen *g, TtsRead read, void *ctx, TtsPos from)
{
    gen_free(g);
    g->read = read; g->ctx = ctx; g->next = from;
}
static int rt_add(Gen *g, uint32_t c)
{
    if (c < 32 && c != '\t') return 0;
    if (c == '\t') c = ' ';
    if (g->rn == g->rcap) {
        size_t cap = g->rcap ? g->rcap * 2 : 256;
        uint32_t *p = realloc(g->rt, cap * sizeof *p);
        if (!p) return -1;
        g->rt = p; g->rcap = cap;
    }
    g->rt[g->rn++] = c;
    return 0;
}
static int load_paragraph(Gen *g)
{
    const uint32_t *cp; const TtsPos *pos; size_t n; TtsPos next;
    TtsPos at = g->next;
    if (g->ended || !g->read(g->ctx, at, &cp, &pos, &n, &next)) { g->ended = 1; return 0; }
    if (pos_eq(next, at)) g->ended = 1;   /* no progress: the reader's last paragraph */
    g->next = next;
    if (n + 1 > g->cap) {
        uint32_t *c = realloc(g->cp, (n + 1) * sizeof *c);
        if (c) g->cp = c;
        TtsPos *p = realloc(g->pos, (n + 1) * sizeof *p);
        if (p) g->pos = p;
        if (!c || !p) { g->ended = 1; return 0; }
        g->cap = n + 1;
    }
    memcpy(g->cp, cp, n * sizeof *cp);
    memcpy(g->pos, pos, (n + 1) * sizeof *pos);
    g->n = n; g->i = 0; g->si = 0;
    size_t k = n ? novel_ruby_parse(g->cp, n, &g->sp, &g->spcap) : 0;
    g->nsp = k == (size_t)-1 ? 0 : k;
    return 1;
}
/* The next sentence into rt (reading), s0 and s1 (places). 0 at the end. */
static int next_sentence(Gen *g)
{
    for (;;) {
        while (g->i >= g->n) if (!load_paragraph(g)) return 0;
        size_t i0 = g->i, j = i0;
        while (g->si < g->nsp && g->sp[g->si].start < i0) ++g->si;
        size_t si = g->si;
        /* The end: after a terminator and what closes after it; never inside ruby. */
        while (j < g->n) {
            while (si < g->nsp && g->sp[si].start < j) ++si;
            if (si < g->nsp && g->sp[si].start == j) { j = g->sp[si].end; ++si; continue; }
            size_t e = note_end(g->cp, g->n, j);
            if (e != j) { j = e; continue; }
            uint32_t c = g->cp[j++];
            if (terminator(c)) {
                while (j < g->n && (closer(g->cp[j]) || terminator(g->cp[j]))) ++j;
                break;
            }
        }
        g->i = j;
        /* What is read: ruby for its base, the base of emphasis and escapes. */
        g->rn = 0; g->at = 0;
        int say = 0;
        size_t first = (size_t)-1;
        for (size_t k = i0; k < j;) {
            while (g->si < g->nsp && g->sp[g->si].start < k) ++g->si;
            if (g->si < g->nsp && g->sp[g->si].start == k) {
                const NRuby *r = &g->sp[g->si++];
                size_t from = r->kind == NR_EMPHASIS || r->kind == NR_ESCAPE ? r->base : r->ruby;
                size_t to = r->kind == NR_EMPHASIS || r->kind == NR_ESCAPE ? r->base_end : r->ruby_end;
                for (size_t q = from; q < to; ++q) { say |= sayable(g->cp[q]); if (rt_add(g, g->cp[q])) return 0; }
                if (first == (size_t)-1) first = k;
                k = r->end;
                continue;
            }
            size_t e = note_end(g->cp, g->n, k);
            if (e != k) { k = e; continue; }
            uint32_t c = g->cp[k];
            if (first == (size_t)-1 && !space(c)) first = k;
            say |= sayable(c);
            if (rt_add(g, c)) return 0;
            ++k;
        }
        if (!say) continue;
        g->s0 = g->pos[first == (size_t)-1 ? i0 : first];
        g->s1 = g->pos[j];
        ++g->sentence;
        return 1;
    }
}
/* The next synthesis piece as UTF-8 (malloc'd). 0 at the end. */
static int next_piece(Gen *g, char **text, int *first)
{
    if (g->at >= g->rn) { if (!next_sentence(g)) return 0; }
    *first = g->at == 0;
    size_t left = g->rn - g->at, cut = left;
    if (left > PIECE_CHARS) {
        /* Nearest to PIECE_CHARS: 、 (or ，,), else another break, else PIECE_CHARS. */
        long best = -1, best_d = LONG_MAX;
        for (int pass = 0; pass < 2 && best < 0; ++pass)
            for (size_t k = PIECE_MIN; k <= PIECE_MAX && k <= left; ++k) {
                uint32_t c = g->rt[g->at + k - 1];
                int ok = pass == 0 ? (c == 0x3001 || c == 0xff0c || c == ',')
                                   : (space(c) || c == 0x30fb || c == 0x2026 || c == 0x2015 || closer(c) || c == 0x300c || c == 0xff1a || c == 0xff1b);
                long d = labs((long)k - PIECE_CHARS);
                if (ok && d < best_d) { best = (long)k; best_d = d; }
            }
        cut = best > 0 ? (size_t)best : PIECE_CHARS;
        /* Not a piece of nothing but the sentence's last bracket. */
        if (left - cut < 3) cut = left;
    }
    char *out = malloc(cut * 4 + 1);
    if (!out) return 0;
    size_t n = 0;
    for (size_t k = 0; k < cut; ++k) n += utf8_put(g->rt[g->at + k], out + n);
    out[n] = 0;
    g->at += cut;
    *text = out;
    return 1;
}

size_t tts_test_pieces(TtsRead read, void *ctx, TtsPos from,
                       void (*emit)(void *arg, TtsPos start, TtsPos end, const char *text, int first), void *arg)
{
    Gen g = {0};
    gen_init(&g, read, ctx, from);
    size_t count = 0;
    char *text;
    int first;
    while (next_piece(&g, &text, &first)) {
        emit(arg, g.s0, g.s1, text, first);
        free(text);
        ++count;
    }
    gen_free(&g);
    return count;
}

/* ---- where things are --------------------------------------------------------------- */
typedef struct {
    char synth[PATH_MAX], dic[PATH_MAX], voice[PATH_MAX], dir[PATH_MAX];
} Setup;

/* The prefix of this program: PREFIX/bin/fdtp -> PREFIX (also the tree:
 * fdtp/build/fdtp -> fdtp). */
static int prefix_of_program(char *out, size_t cap)
{
    char exe[PATH_MAX];
    int found = 0;
#ifdef __APPLE__
    uint32_t size = sizeof exe;
    found = _NSGetExecutablePath(exe, &size) == 0;
#else
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n > 0) { exe[n] = 0; found = 1; }
#endif
    if (!found) return 0;
    char real[PATH_MAX];
    if (realpath(exe, real)) snprintf(exe, sizeof exe, "%s", real);
    for (int i = 0; i < 2; ++i) {
        char *slash = strrchr(exe, '/');
        if (!slash) return 0;
        *slash = 0;
    }
    if (strlen(exe) >= cap) return 0;
    strcpy(out, exe);
    return 1;
}
static int find_voice(int voice, char *out, size_t cap)
{
    const char *file = voice_files[voice >= 0 && voice < TTS_VOICES ? voice : 0];
    char dirs[5][PATH_MAX];
    int nd = 0;
    const char *env = getenv("FDTP_TTS_VOICES");
    if (env && *env) snprintf(dirs[nd++], PATH_MAX, "%s", env);
    else {
        snprintf(dirs[nd++], PATH_MAX, "/usr/share/fdtp/voices");
        char prefix[PATH_MAX];
        if (prefix_of_program(prefix, sizeof prefix)) {
            /* make install; ~/.fdtp (tools/deploy.sh) and this tree; the public tree */
            static const char *const under[] = {"share/fdtp/voices", "share/voices", "data/voices"};
            for (int i = 0; i < 3; ++i)
                if ((size_t)snprintf(dirs[nd], PATH_MAX, "%s/%s", prefix, under[i]) < PATH_MAX) ++nd;
        }
    }
    for (int i = 0; i < nd; ++i) {
        if ((size_t)snprintf(out, cap, "%s/%s", dirs[i], file) >= cap) continue;
        if (is_file(out)) return 1;
    }
    return 0;
}
/* $XDG_RUNTIME_DIR, else /dev/shm: a tmpfs (never the SD card). base only
 * names the parent; dir is ours inside it. */
static int runtime_dir(char *dir, size_t cap)
{
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    if (xdg && *xdg && is_dir(xdg) && !access(xdg, W_OK)) return (size_t)snprintf(dir, cap, "%s/fdtp-tts", xdg) < cap;
    if (is_dir("/dev/shm") && !access("/dev/shm", W_OK)) return (size_t)snprintf(dir, cap, "/dev/shm/fdtp-tts-%u", (unsigned)getuid()) < cap;
    return 0;
}
static int setup(const AppSettings *s, Setup *u)
{
    memset(u, 0, sizeof *u);
    const char *synth = getenv("FDTP_TTS_SYNTH");
    /* Set but empty: none (the tests that are not about reading aloud). */
    if (synth && !*synth) return 0;
#ifdef __APPLE__
    /* The Mac never reads aloud but in the tests. */
    if (!synth) return 0;
#endif
    if (!find_program(synth && *synth ? synth : "open_jtalk", u->synth, sizeof u->synth)) return 0;
    const char *dic = getenv("FDTP_TTS_DIC");
    snprintf(u->dic, sizeof u->dic, "%s", dic && *dic ? dic : DEFAULT_DIC);
    if (!is_dir(u->dic)) return 0;
    if (!find_voice(s ? s->tts_voice : 0, u->voice, sizeof u->voice)) return 0;
    return runtime_dir(u->dir, sizeof u->dir);
}
int tts_available(const AppSettings *s)
{
    Setup u;
    return setup(s, &u);
}
/* Our directory, made 0700 and checked to be ours. Files of a run that
 * ended without cleaning up (its process gone) are removed. */
static int make_dir(const char *dir)
{
    if (mkdir(dir, 0700) && errno != EEXIST) return -1;
    struct stat st;
    if (lstat(dir, &st) || !S_ISDIR(st.st_mode) || st.st_uid != getuid() || (st.st_mode & 077)) return -1;
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        char *end;
        long pid = strtol(e->d_name, &end, 10);
        if (end == e->d_name || *end != '-' || pid <= 0 || pid == (long)getpid()) continue;
        if (kill((pid_t)pid, 0) == 0 || errno != ESRCH) continue;
        char path[PATH_MAX];
        if ((size_t)snprintf(path, sizeof path, "%s/%s", dir, e->d_name) < sizeof path) unlink(path);
    }
    closedir(d);
    return 0;
}

/* ---- children ------------------------------------------------------------------------- */
/* The child's side before exec: the signals back to their defaults, CPU1..
 * (not CPU0, which takes the USB interrupts; POMERA_SOFTWARE_RULES.md 2),
 * the niceness, stdin/stdout/stderr on /dev/null (or out for stdout) and
 * every other descriptor closed (the DRM and input devices stay ours).
 * Only async-signal-safe calls: the path is resolved before fork. */
static int pin_children = 1;
static long cpus = 1;
static void child_side(int niceness, int out)
{
    static const int sigs[] = {SIGINT, SIGQUIT, SIGTERM, SIGHUP, SIGPIPE, SIGCHLD};
    struct sigaction def;
    memset(&def, 0, sizeof def);
    sigemptyset(&def.sa_mask);
    def.sa_handler = SIG_DFL;
    for (size_t i = 0; i < sizeof sigs / sizeof *sigs; ++i) sigaction(sigs[i], &def, NULL);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
#ifdef __linux__
    if (pin_children && cpus > 1) {
        cpu_set_t set;
        CPU_ZERO(&set);
        for (long c = 1; c < cpus && c < CPU_SETSIZE; ++c) CPU_SET((int)c, &set);
        sched_setaffinity(0, sizeof set, &set);   /* failing is harmless */
    }
#endif
    if (niceness) setpriority(PRIO_PROCESS, 0, niceness);
    int null = open("/dev/null", O_RDWR);
    if (null >= 0) {
        dup2(null, 0);
        dup2(out >= 0 ? out : null, 1);
        dup2(null, 2);
    }
    for (int fd = 3; fd < 4096; ++fd) close(fd);
}
static pid_t spawn(char *const argv[], int niceness)
{
    pid_t p = fork();
    if (p == 0) {
        child_side(niceness, -1);
        execv(argv[0], argv);
        _exit(127);
    }
    return p;
}
/* Runs argv to its end (at most timeout seconds) with its output in out.
 * The exit status, or -1. For the short questions to pw-cli and bluetoothctl. */
static int run_capture(char *const argv[], char *out, size_t cap, double timeout)
{
    char path[PATH_MAX];
    if (cap) *out = 0;
    if (!find_program(argv[0], path, sizeof path)) return -1;
    int p[2];
    if (pipe(p)) return -1;
    pid_t child = fork();
    if (child < 0) { close(p[0]); close(p[1]); return -1; }
    if (child == 0) {
        child_side(0, p[1]);
        execv(path, argv);
        _exit(127);
    }
    close(p[1]);
    size_t n = 0;
    double end = now_s() + timeout;
    int timed_out = 0;
    for (;;) {
        double left = end - now_s();
        if (left <= 0) { timed_out = 1; break; }
        struct pollfd pf = {p[0], POLLIN, 0};
        int r = poll(&pf, 1, (int)(left * 1000) + 1);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) { timed_out = r == 0; break; }
        char buf[4096];
        ssize_t k = read(p[0], buf, sizeof buf);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) break;
        if (cap && n + 1 < cap) {
            size_t take = (size_t)k < cap - 1 - n ? (size_t)k : cap - 1 - n;
            memcpy(out + n, buf, take);
            n += take;
            out[n] = 0;
        }
    }
    close(p[0]);
    if (timed_out) kill(child, SIGKILL);
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    return timed_out ? -1 : WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
/* Stops and reaps one child: SIGTERM, a moment, then SIGKILL. */
static void finish(pid_t pid)
{
    if (pid <= 0) return;
    kill(pid, SIGTERM);
    for (int i = 0; i < 30; ++i) {
        pid_t r = waitpid(pid, NULL, WNOHANG);
        if (r == pid || (r < 0 && errno != EINTR)) return;
        struct timespec t = {0, 10000000};
        nanosleep(&t, NULL);
    }
    kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}
/* 1 with *status when pid has ended (reaped), 0 while it runs. A child
 * reaped elsewhere (ECHILD) counts as ended with status 0: the caller looks
 * at the WAV file itself. */
static int ended(pid_t pid, int *status)
{
    int st = 0;
    pid_t r = waitpid(pid, &st, WNOHANG);
    if (r == 0 || (r < 0 && errno == EINTR)) return 0;
    *status = r == pid ? (WIFEXITED(st) ? WEXITSTATUS(st) : 128) : 0;
    return 1;
}

/* ---- the reading ---------------------------------------------------------------------- */
enum { P_SYNTH, P_READY, P_PLAYING };
typedef struct {
    int state, first;
    pid_t pid;
    unsigned id, sentence;
    double secs, t0;
    TtsPos s0, s1;
    char wav[PATH_MAX], txt[PATH_MAX];
} Piece;

static struct {
    void *owner;
    Setup u;
    char speed[16];
    Gen gen;
    int gen_end;
    Piece q[QUEUE];
    int head, count;     /* the queue in reading order; q[head] plays first */
    pid_t player;
    char *pargv[8];      /* the player; NULL where the WAV goes is pargv[wav_at] */
    char pstore[6][PATH_MAX];
    int wav_at;
    int connecting;      /* Bluetooth: waiting for the output after bluetoothctl connect */
    double connect_end, next_look;
    pid_t connect_pid;
    unsigned serial;
    int voice, output;
    char band[256], message[256];
    FILE *log;
    int log_tried;
    pid_t warm_pid;
    int warmed;
    char warm_txt[PATH_MAX];
} R;

static void logf_(const char *fmt, ...)
{
    if (!R.log_tried) {
        R.log_tried = 1;
        const char *p = getenv("FDTP_TTS_LOG");
        if (p && *p) R.log = fopen(p, "a");
    }
    if (!R.log) return;
    fprintf(R.log, "%.3f ", now_s());
    va_list ap;
    va_start(ap, fmt);
    vfprintf(R.log, fmt, ap);
    va_end(ap);
    fputc('\n', R.log);
    fflush(R.log);
}
static void message(const char *m) { snprintf(R.message, sizeof R.message, "%s", m); }
const char *tts_message(void) { return R.message; }
const char *tts_band(void) { return R.band; }
const char *tts_voice_name(int voice) { return voice == TTS_VOICE_TAKUMI ? T("タクミ") : "Mei"; }
static Piece *at(int k) { return &R.q[(R.head + k) % QUEUE]; }
static void drop(Piece *p)
{
    if (p->pid > 0) finish(p->pid);
    p->pid = 0;
    if (p->wav[0]) unlink(p->wav);
    if (p->txt[0]) unlink(p->txt);
    p->wav[0] = p->txt[0] = 0;
}
static void reset(void)
{
    if (R.player > 0) finish(R.player);
    R.player = 0;
    for (int k = 0; k < R.count; ++k) drop(at(k));
    R.count = 0; R.head = 0;
    if (R.connect_pid > 0) finish(R.connect_pid);
    R.connect_pid = 0;
    R.connecting = 0;
    gen_free(&R.gen);
    R.gen_end = 0;
    R.owner = NULL;
}
static void fail(const char *m)
{
    logf_("error %s", m);
    message(m);
    reset();
}

/* The output (docs/FDTP_TTS.md 5): the player's command into pargv. */
static void player_set(int n, ...)
{
    va_list ap;
    va_start(ap, n);
    int k = 0;
    R.wav_at = -1;
    for (int i = 0; i < n && k < 6; ++i) {
        const char *s = va_arg(ap, const char *);
        if (!s) { R.wav_at = k; R.pargv[k++] = NULL; continue; }
        snprintf(R.pstore[k], PATH_MAX, "%s", s);
        R.pargv[k] = R.pstore[k];
        ++k;
    }
    va_end(ap);
    R.pargv[k] = NULL;
    if (R.wav_at < 0) R.wav_at = k;   /* never: every command has the file */
}
static int pipewire(void)
{
    char *argv[] = {"pw-cli", "info", "0", NULL};
    char out[256];
    return run_capture(argv, out, sizeof out, 2.0) == 0;
}
/* The first PipeWire sink whose node.name starts with prefix (pw-cli ls Node). */
static int pw_sink(const char *prefix, char *name, size_t cap)
{
    char *argv[] = {"pw-cli", "ls", "Node", NULL};
    static char out[65536];
    if (run_capture(argv, out, sizeof out, 2.0) != 0) return 0;
    char node[256] = "";
    int sink = 0;
    for (char *line = out; line && *line;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        const char *t = line;
        while (*t == ' ' || *t == '\t') ++t;
        if (!strncmp(t, "id ", 3)) {
            if (sink && !strncmp(node, prefix, strlen(prefix))) { snprintf(name, cap, "%s", node); return 1; }
            node[0] = 0; sink = 0;
        } else {
            const char *q;
            if ((q = strstr(t, "node.name = \""))) {
                q += 13;
                const char *e = strchr(q, '"');
                if (e && (size_t)(e - q) < sizeof node) { memcpy(node, q, (size_t)(e - q)); node[e - q] = 0; }
            } else if ((q = strstr(t, "media.class = \""))) sink = !strncmp(q + 15, "Audio/Sink\"", 11);
        }
        line = nl ? nl + 1 : NULL;
    }
    if (sink && !strncmp(node, prefix, strlen(prefix))) { snprintf(name, cap, "%s", node); return 1; }
    return 0;
}
/* The first USB card that can play (it has a pcm*p and a usbid). */
static int usb_card(char *id, size_t cap)
{
#ifdef __linux__
    for (int n = 0; n < 32; ++n) {
        char path[128];
        snprintf(path, sizeof path, "/proc/asound/card%d/usbid", n);
        if (!is_file(path)) continue;
        snprintf(path, sizeof path, "/proc/asound/card%d", n);
        DIR *d = opendir(path);
        if (!d) continue;
        int play = 0;
        struct dirent *e;
        while ((e = readdir(d)))
            if (!strncmp(e->d_name, "pcm", 3) && e->d_name[strlen(e->d_name) - 1] == 'p') play = 1;
        closedir(d);
        if (!play) continue;
        snprintf(path, sizeof path, "/proc/asound/card%d/id", n);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        char line[64] = "";
        int got = fgets(line, sizeof line, f) != NULL;
        fclose(f);
        line[strcspn(line, "\r\n")] = 0;
        if (got && *line) { snprintf(id, cap, "%s", line); return 1; }
    }
#else
    (void)id; (void)cap;
#endif
    return 0;
}
/* A paired audio sink to connect to (bluetoothctl). */
static int bt_device(char *mac, size_t cap)
{
    char *argv[] = {"bluetoothctl", "devices", "Paired", NULL};
    static char out[16384], info[16384];
    if (run_capture(argv, out, sizeof out, 3.0) != 0) return 0;
    for (char *line = out; line && *line;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char m[32];
        if (sscanf(line, "Device %31s", m) == 1) {
            char *iv[] = {"bluetoothctl", "info", m, NULL};
            if (run_capture(iv, info, sizeof info, 3.0) == 0 && strstr(info, "Audio Sink")) { snprintf(mac, cap, "%s", m); return 1; }
        }
        line = nl ? nl + 1 : NULL;
    }
    return 0;
}
static const char *output_name(int output)
{
    return output == TTS_OUTPUT_USB ? "USB" : output == TTS_OUTPUT_BLUETOOTH ? "Bluetooth" : T("自動");
}
/* 0: the player is set; 1: Bluetooth is being connected; -1: no output. */
static int choose_output(int output)
{
    const char *fake = getenv("FDTP_TTS_PLAYER");
    char path[PATH_MAX];
    if (fake && *fake) {
        if (!find_program(fake, path, sizeof path)) { message(T("読み上げの再生の命令がありません")); return -1; }
        player_set(2, path, NULL);
        return 0;
    }
    char name[256], card[64];
    int pw = pipewire();
    if (output == TTS_OUTPUT_BLUETOOTH) {
        if (!pw) { message(T("Bluetooth で聞くには PipeWire が要ります")); return -1; }
        if (!find_program("pw-play", path, sizeof path)) { message(T("pw-play がありません（pipewire-bin を入れてください）")); return -1; }
        if (pw_sink("bluez_output.", name, sizeof name)) { player_set(4, path, "--target", name, NULL); return 0; }
        char mac[32], bt[PATH_MAX];
        if (!find_program("bluetoothctl", bt, sizeof bt) || !bt_device(mac, sizeof mac)) {
            message(T("Bluetooth の出力先が見つかりません"));
            return -1;
        }
        char *argv[] = {bt, "connect", mac, NULL};
        R.connect_pid = spawn(argv, 0);
        R.connecting = 1;
        R.connect_end = now_s() + BT_WAIT;
        R.next_look = now_s() + 0.5;
        logf_("bluetooth connect %s", mac);
        return 1;
    }
    if (output == TTS_OUTPUT_AUTO && pw) {
        if (!find_program("pw-play", path, sizeof path)) { message(T("pw-play がありません（pipewire-bin を入れてください）")); return -1; }
        player_set(2, path, NULL);
        return 0;
    }
    if (!usb_card(card, sizeof card)) { message(T("USB オーディオの出力先が見つかりません")); return -1; }
    if (pw) {
        if (!find_program("pw-play", path, sizeof path)) { message(T("pw-play がありません（pipewire-bin を入れてください）")); return -1; }
        if (!pw_sink("alsa_output.usb-", name, sizeof name)) { message(T("USB オーディオの出力先が見つかりません")); return -1; }
        player_set(4, path, "--target", name, NULL);
        return 0;
    }
    if (!find_program("aplay", path, sizeof path)) { message(T("aplay がありません（alsa-utils を入れてください）")); return -1; }
    char device[96];
    snprintf(device, sizeof device, "plughw:CARD=%s", card);
    player_set(5, path, "-q", "-D", device, NULL);
    return 0;
}

/* The seconds of a WAV file (its fmt and data chunks); -1 when unreadable. */
static double wav_seconds(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    unsigned char h[12];
    double secs = -1;
    unsigned rate = 0, channels = 0, bits = 0;
    if (fread(h, 1, 12, f) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4)) {
        unsigned char c[8];
        while (fread(c, 1, 8, f) == 8) {
            unsigned long size = c[4] | (unsigned long)c[5] << 8 | (unsigned long)c[6] << 16 | (unsigned long)c[7] << 24;
            if (!memcmp(c, "fmt ", 4) && size >= 16) {
                unsigned char m[16];
                if (fread(m, 1, 16, f) != 16) break;
                channels = m[2] | m[3] << 8;
                rate = m[4] | m[5] << 8 | (unsigned)m[6] << 16 | (unsigned)m[7] << 24;
                bits = m[14] | m[15] << 8;
                if (fseek(f, (long)(size - 16 + (size & 1)), SEEK_CUR)) break;
            } else if (!memcmp(c, "data", 4)) {
                if (rate && channels && bits) secs = (double)size / ((double)rate * channels * (bits / 8 ? bits / 8 : 1));
                break;
            } else if (fseek(f, (long)(size + (size & 1)), SEEK_CUR)) break;
        }
    }
    fclose(f);
    return secs;
}

static int start_synth(void)
{
    char *text = NULL;
    int first = 0;
    if (R.gen_end || !next_piece(&R.gen, &text, &first)) { R.gen_end = 1; return 0; }
    Piece *p = at(R.count);
    memset(p, 0, sizeof *p);
    p->id = ++R.serial;
    p->first = first;
    p->sentence = R.gen.sentence;
    p->s0 = R.gen.s0; p->s1 = R.gen.s1;
    if ((size_t)snprintf(p->txt, sizeof p->txt, "%s/%ld-%u.txt", R.u.dir, (long)getpid(), p->id) >= sizeof p->txt ||
        (size_t)snprintf(p->wav, sizeof p->wav, "%s/%ld-%u.wav", R.u.dir, (long)getpid(), p->id) >= sizeof p->wav) {
        free(text);
        p->txt[0] = p->wav[0] = 0;
        fail(T("読み上げの一時ファイルを書けません"));
        return -1;
    }
    FILE *f = fopen(p->txt, "w");
    int ok = f && fputs(text, f) >= 0 && fputc('\n', f) != EOF;
    if (f && fclose(f)) ok = 0;
    size_t chars = 0;
    for (const char *s = text; *s; ++s) chars += ((unsigned char)*s & 0xc0) != 0x80;
    free(text);
    if (!ok) { unlink(p->txt); p->txt[0] = p->wav[0] = 0; fail(T("読み上げの一時ファイルを書けません")); return -1; }
    char *argv[] = {R.u.synth, "-x", R.u.dic, "-m", R.u.voice, "-r", R.speed, "-ow", p->wav, p->txt, NULL};
    p->pid = spawn(argv, 5);
    if (p->pid < 0) { p->pid = 0; drop(p); fail(T("読み上げの合成を始められません")); return -1; }
    p->state = P_SYNTH;
    p->t0 = now_s();
    ++R.count;
    logf_("synth-start piece=%u sentence=%u chars=%zu", p->id, p->sentence, chars);
    return 1;
}
/* Makes more pieces while there is room (docs/FDTP_TTS.md 2.3). */
static int fill(void)
{
    for (;;) {
        int synths = 0, ahead = 0;
        double secs = 0;
        for (int k = 0; k < R.count; ++k) {
            const Piece *p = at(k);
            if (p->state == P_SYNTH) ++synths;
            if (p->state != P_PLAYING) ++ahead;
            if (p->state == P_READY) secs += p->secs;
        }
        if (R.gen_end || synths >= SYNTHS || ahead >= AHEAD_PIECES || secs >= AHEAD_SECONDS || R.count >= QUEUE) return 0;
        int r = start_synth();
        if (r <= 0) return r;
    }
}

int tts_start(const AppSettings *s, void *owner, TtsRead read, void *ctx, TtsPos from)
{
    if (R.owner) reset();
    R.message[0] = 0;
    if (!setup(s, &R.u)) { message(T("読み上げは使えません（open_jtalk・辞書・声のどれかがありません）")); return -1; }
    if (make_dir(R.u.dir)) { message(T("読み上げの一時ファイルの置き場を作れません")); return -1; }
    const char *no_pin = getenv("FDTP_TTS_NO_PIN");
    pin_children = !(no_pin && !strcmp(no_pin, "1"));
    cpus = sysconf(_SC_NPROCESSORS_ONLN);
    R.voice = s->tts_voice;
    R.output = s->tts_output;
    int speed = s->tts_speed >= TTS_SPEED_MIN && s->tts_speed <= TTS_SPEED_MAX ? s->tts_speed : TTS_SPEED_DEFAULT;
    snprintf(R.speed, sizeof R.speed, "%d.%02d", speed / 100, speed % 100);
    R.owner = owner;
    int out = choose_output(R.output);
    if (out < 0) { R.owner = NULL; logf_("error %s", R.message); return -1; }
    gen_init(&R.gen, read, ctx, from);
    snprintf(R.band, sizeof R.band, out == 1 ? T("Bluetooth につないでいます（%s）  何かキーで止める") : T("読み上げ中（%s・%s）  何かキーで止める"),
             tts_voice_name(R.voice), output_name(R.output));
    logf_("start voice=%d output=%d speed=%s", R.voice, R.output, R.speed);
    if (fill() < 0) return -1;
    if (!R.count && R.gen_end) { message(T("読み上げる文がありません")); reset(); return -1; }
    return 0;
}
int tts_active(const void *owner) { return owner && R.owner == owner; }
void tts_stop(const void *owner)
{
    if (!owner || R.owner != owner) return;
    logf_("stop");
    reset();
}

static void reap_warm(void)
{
    int st = 0;
    if (R.warm_pid > 0 && ended(R.warm_pid, &st)) {
        logf_("warm-end rc=%d", st);
        R.warm_pid = 0;
        if (R.warm_txt[0]) unlink(R.warm_txt);
        R.warm_txt[0] = 0;
    }
}
void tts_reap(void) { reap_warm(); }
void tts_warm(const AppSettings *s)
{
    if (R.warmed) { reap_warm(); return; }
    Setup u;
    if (!setup(s, &u) || make_dir(u.dir)) return;
    R.warmed = 1;
    const char *no_pin = getenv("FDTP_TTS_NO_PIN");
    pin_children = !(no_pin && !strcmp(no_pin, "1"));
    cpus = sysconf(_SC_NPROCESSORS_ONLN);
    if ((size_t)snprintf(R.warm_txt, sizeof R.warm_txt, "%s/%ld-warm.txt", u.dir, (long)getpid()) >= sizeof R.warm_txt) {
        R.warm_txt[0] = 0;
        return;
    }
    FILE *f = fopen(R.warm_txt, "w");
    int ok = f && fputs(WARM_TEXT "\n", f) >= 0;
    if (f && fclose(f)) ok = 0;
    if (!ok) { unlink(R.warm_txt); R.warm_txt[0] = 0; return; }
    char *argv[] = {u.synth, "-x", u.dic, "-m", u.voice, "-ow", "/dev/null", R.warm_txt, NULL};
    R.warm_pid = spawn(argv, 19);
    if (R.warm_pid < 0) { R.warm_pid = 0; unlink(R.warm_txt); R.warm_txt[0] = 0; return; }
    logf_("warm-start");
}

int tts_poll(void *owner, TtsPos *start, TtsPos *end)
{
    reap_warm();
    if (!owner || R.owner != owner) return TTS_NOTHING;
    int event = TTS_NOTHING, st = 0;
    if (R.connect_pid > 0 && ended(R.connect_pid, &st)) R.connect_pid = 0;   /* bluetoothctl connect */
    if (R.connecting) {
        double t = now_s();
        if (t < R.next_look) return TTS_NOTHING;
        char path[PATH_MAX], name[256];
        if (pw_sink("bluez_output.", name, sizeof name) && find_program("pw-play", path, sizeof path)) {
            player_set(4, path, "--target", name, NULL);
            R.connecting = 0;
            snprintf(R.band, sizeof R.band, T("読み上げ中（%s・%s）  何かキーで止める"), tts_voice_name(R.voice), output_name(R.output));
            logf_("bluetooth ready %s", name);
            event = TTS_BAND;   /* the band changed */
        } else if (t >= R.connect_end) {
            fail(T("Bluetooth の出力先が見つかりません"));
            return TTS_ERROR;
        } else {
            R.next_look = t + 0.5;
            return TTS_NOTHING;
        }
    }
    /* Syntheses that ended. */
    for (int k = 0; k < R.count; ++k) {
        Piece *p = at(k);
        if (p->state != P_SYNTH || !ended(p->pid, &st)) continue;
        p->pid = 0;
        if (p->txt[0]) { unlink(p->txt); p->txt[0] = 0; }
        double secs = wav_seconds(p->wav);
        logf_("synth-end piece=%u rc=%d audio=%.2f took=%.2f", p->id, st, secs, now_s() - p->t0);
        if (st != 0 || secs < 0) { fail(T("読み上げの合成に失敗しました")); return TTS_ERROR; }
        p->secs = secs;
        p->state = P_READY;
    }
    /* The piece that played. */
    if (R.player > 0 && ended(R.player, &st)) {
        Piece *p = at(0);
        /* ran - audio: what the player took beyond the sound, with the
         * wait for this poll (the main loop ticks every 0.1 s). */
        logf_("play-end piece=%u rc=%d audio=%.2f ran=%.2f", p->id, st, p->secs, now_s() - p->t0);
        R.player = 0;
        if (st != 0) { fail(T("読み上げの再生に失敗しました")); return TTS_ERROR; }
        drop(p);
        R.head = (R.head + 1) % QUEUE;
        --R.count;
    }
    /* The next one, strictly in order. */
    if (R.player <= 0 && R.count && at(0)->state == P_READY) {
        Piece *p = at(0);
        R.pargv[R.wav_at] = p->wav;
        R.player = spawn(R.pargv, 0);
        R.pargv[R.wav_at] = NULL;
        if (R.player < 0) { R.player = 0; fail(T("読み上げの再生を始められません")); return TTS_ERROR; }
        p->state = P_PLAYING;
        p->t0 = now_s();
        logf_("play-start piece=%u sentence=%u first=%d", p->id, p->sentence, p->first);
        if (p->first) {
            event = TTS_SENTENCE;
            if (start) *start = p->s0;
            if (end) *end = p->s1;
        }
    }
    if (fill() < 0) return TTS_ERROR;
    if (!R.count && R.gen_end) {
        logf_("end");
        reset();
        return TTS_END;
    }
    return event;
}
