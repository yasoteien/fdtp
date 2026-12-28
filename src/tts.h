// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef FDTP_TTS_H
#define FDTP_TTS_H
/* Reading aloud for proofreading (docs/FDTP_TTS.md, revision 1 §17): the
 * novel editor (F4), the book mode (r) and the text viewer (r) read their
 * text sentence by sentence. Synthesis is the outside program open_jtalk,
 * playback pw-play (PipeWire) or aplay (ALSA plughw); both run as child
 * processes, never linked. No thread: the screen's tick calls tts_poll,
 * which looks at the children with waitpid(WNOHANG). No call here waits for
 * a child (tts_stop: 20 ms at most), as a USB device that does not answer
 * can keep a player in the kernel for many seconds.
 *
 * An output that does not open, stops taking the sound or goes away does
 * not end the reading: the band says so, and the piece is played again
 * after 2, 4, 8 and then every 10 seconds until a key stops it.
 *
 * The text comes from the caller through a TtsRead: one paragraph (a line,
 * a block) at a time, each code point with the caller's own place (two
 * opaque numbers). Sentences end at 。！？!? (with the closing brackets after
 * them) and at the paragraph's end; ruby notation is read by its ruby;
 * a sentence longer than 60 characters is synthesised in pieces of about
 * 60 (cut at 、 when there is one near), but is shown and stopped at as one.
 *
 * Gate (docs/FDTP_TTS.md 7): the synthesiser on the PATH, its dictionary
 * and the chosen voice file, and a tmpfs for the WAV files
 * ($XDG_RUNTIME_DIR, else /dev/shm). The macOS version never reads aloud,
 * except under the tests' FDTP_TTS_SYNTH.
 *
 * Environment: FDTP_TTS_SYNTH (the synthesiser, called as open_jtalk; set
 * but empty: no reading aloud, for the tests of other things),
 * FDTP_TTS_PLAYER (the player, called with the WAV file only; no search for
 * the output then), FDTP_TTS_DIC, FDTP_TTS_VOICES (the dictionary and the
 * voices' directory), FDTP_TTS_NO_PIN=1 (children not kept off CPU0),
 * FDTP_TTS_ASOUND=DIR (for /proc/asound),
 * FDTP_TTS_LOG=FILE (one line per synthesis and playback start and end, to
 * measure the gaps between sentences). */
#include <stddef.h>
#include <stdint.h>
#include "app.h"

typedef struct { uint64_t a, b; } TtsPos;

/* The text from at to the end of its paragraph: n code points in *cp, the
 * place of cp[i] in (*pos)[i] and the end of the paragraph's text in
 * (*pos)[n]; *next is where the next paragraph begins. Returns 1, or 0 when
 * there is no text at or after at. The arrays are the reader's until its
 * next call. */
typedef int (*TtsRead)(void *ctx, TtsPos at, const uint32_t **cp, const TtsPos **pos, size_t *n, TtsPos *next);

enum { TTS_VOICE_MEI, TTS_VOICE_TAKUMI, TTS_VOICES };
enum { TTS_OUTPUT_AUTO, TTS_OUTPUT_USB, TTS_OUTPUT_BLUETOOTH, TTS_OUTPUTS };
#define TTS_SPEED_DEFAULT 100   /* hundredths (open_jtalk -r 1.00) */
#define TTS_SPEED_MIN 50
#define TTS_SPEED_MAX 200

/* 1 when reading aloud can be used with these settings (the gate above). */
int tts_available(const AppSettings *s);
/* The dictionary read once in the background (docs/FDTP_TTS.md 2.3): a
 * short synthesis whose output is thrown away, at most once per process,
 * only when tts_available. Called when a reading screen opens. */
void tts_warm(const AppSettings *s);
/* Starts reading at from for owner. 0, or -1 with the reason in
 * tts_message() (the caller shows it). Another owner's reading stops. */
int tts_start(const AppSettings *s, void *owner, TtsRead read, void *ctx, TtsPos from);
/* 1 while owner is reading (synthesising, playing or connecting). */
int tts_active(const void *owner);
/* Stops owner's reading (nothing when owner is not reading): the children
 * are told to stop, the WAV files removed. Those that do not end at once are
 * reaped later by tts_poll and tts_reap. */
void tts_stop(const void *owner);
enum { TTS_NOTHING, TTS_SENTENCE, TTS_BAND, TTS_END, TTS_ERROR };
/* From the screen's tick: moves the reading on. TTS_SENTENCE: a sentence
 * began to play, [*start, *end) in the reader's places; TTS_END: the text
 * has been read to its end; TTS_ERROR: stopped, tts_message() says why;
 * TTS_BAND: only the band changed (connecting, no sound, playing again).
 * TTS_NOTHING otherwise (and for another owner). */
int tts_poll(void *owner, TtsPos *start, TtsPos *end);
/* Reaps finished children (the warm-up, stopped ones) while no screen polls; from the
 * main loop. */
void tts_reap(void);
/* The last error, or the band while reading: 「読み上げ中（声・出力先）  何かキーで止める」. */
const char *tts_message(void);
const char *tts_band(void);
/* The voice's and output's names for the band and the customizer. */
const char *tts_voice_name(int voice);

/* For the tests (tests/tts_harness.c): the sentences and synthesis pieces
 * read from from, without synthesising: emit gets each piece in order, its
 * sentence's places, the piece's UTF-8 text and 1 for a sentence's first
 * piece. Returns the number of pieces. */
size_t tts_test_pieces(TtsRead read, void *ctx, TtsPos from,
                       void (*emit)(void *arg, TtsPos start, TtsPos end, const char *text, int first), void *arg);
#endif
