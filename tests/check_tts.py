#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reading aloud (docs/FDTP_TTS.md, revision 1 §17): check_tts.py --build DIR [--font FONT]

  1. The sentences and synthesis pieces (tests/tts_harness.c): 。！？!? with
     the closing brackets after them, the line's end, ruby read by its ruby
     (｜親《ルビ》, 漢字《ルビ》, 漢字（かな）), emphasis and Aozora notes, nothing
     read for spaces and marks alone, pieces of about 60 characters cut at 、
     (boundaries 60, 61, 62, 63 characters), a start in the middle of a line.
  2. The novel editor (tests/novel_harness.c, REALWAIT): F4 reads from the
     cursor, the sentence is shown as a selection and the cursor goes to its
     start, a sentence off the screen comes to the second row, any key stops
     it and does nothing else, F4 goes on from the cursor; the help's F4
     rows and the gate (no synthesiser: F4 does nothing); the queue (two
     syntheses at a time, four pieces or 60 seconds ahead, played in order,
     FDTP_TTS_LOG); a failed synthesis stops it with a message.
  3. The text viewer (fdtp --headless / fdtp-preview): r, the reversed
     sentence, the band, the scroll to the second row, any key stops, r
     goes on from where it stopped.
  4. The book mode (with --font): r on the cover reads the body and turns
     to the sentence's spread, the tint, any key stops, r goes on from where
     it stopped while that spread is shown, else from the spread's first
     sentence; e opens the editor at the line of the sentence read.

The synthesiser and the player are the tests' own (tests/tts_fake_synth.py,
tests/tts_fake_player.sh, FDTP_TTS_SYNTH / FDTP_TTS_PLAYER); nothing is
played. Everything is written under DIR/tts-check."""
import argparse
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
TESTS = ROOT / 'tests'
BG, WHITE = 0, 2
WIDGET_NONE, WIDGET_NOTICE, WIDGET_HELP = 0, 1, 7


class Failure(Exception):
    pass


def require(condition, message):
    if not condition:
        raise Failure(message)


# ---- 1. sentences ------------------------------------------------------------
def pieces(harness, work, name, text, start=None):
    f = work / f'{name}.txt'
    f.write_text(text, encoding='utf-8')
    r = subprocess.run([str(harness), str(f)] + ([str(start[0]), str(start[1])] if start else []),
                       capture_output=True, text=True, check=True)
    return [json.loads(l) for l in r.stdout.splitlines()]


def check_sentences(harness, work):
    p = pieces(harness, work, 'basic', '一文目です。二文目は｜漢字《かんじ》です！「三つ目？」と言った。\n\n　　\n四行目、短い\n')
    require([x['text'] for x in p] == ['一文目です。', '二文目はかんじです！', '「三つ目？」', 'と言った。', '四行目、短い'],
            f'basic: {[x["text"] for x in p]}')
    require([x['s'] for x in p] == [[0, 0], [0, 6], [0, 21], [0, 27], [3, 0]] and [x['e'] for x in p] == [[0, 6], [0, 21], [0, 27], [0, 32], [3, 6]],
            f'basic: places {[(x["s"], x["e"]) for x in p]}')
    require(all(x['first'] for x in p), 'basic: one piece each')
    # Ruby of every form, emphasis, an Aozora note, the closing brackets.
    p = pieces(harness, work, 'ruby', '漢字《かんじ》と東京（とうきょう）と《《傍点》》。｜《括弧》も。［＃改ページ］本当！？」次。\n')
    require([x['text'] for x in p] == ['かんじととうきょうと傍点。', '《括弧》も。', '本当！？」', '次。'], f'ruby: {[x["text"] for x in p]}')
    require(p[2]['s'] == [0, 39], f'ruby: the note is not where the sentence begins {p[2]["s"]}')
    # Nothing to say: spaces, brackets and marks alone are not read.
    p = pieces(harness, work, 'marks', '……。「」　。！\n　　\n――\n読む。\n')
    require([x['text'] for x in p] == ['読む。'], f'marks: {[x["text"] for x in p]}')
    # Indentation is read but the sentence (the selection) starts after it.
    p = pieces(harness, work, 'indent', '　字下げ。\n')
    require(p[0]['s'] == [0, 1] and p[0]['e'] == [0, 5], f'indent: {p}')
    # A start in the middle of a line.
    p = pieces(harness, work, 'middle', '一文目です。二文目です。\n三。\n', start=(0, 6))
    require([x['text'] for x in p] == ['二文目です。', '三。'], f'middle: {[x["text"] for x in p]}')
    # Pieces: 、 near 60; the boundaries of the length.
    long = 'あ' * 54 + '、' + 'い' * 50 + '、' + 'う' * 30 + '。'
    p = pieces(harness, work, 'long', long + '\n')
    require([len(x['text']) for x in p] == [55, 51, 31] and [x['first'] for x in p] == [1, 0, 0], f'long: {[len(x["text"]) for x in p]}')
    require(all(x['s'] == [0, 0] and x['e'] == [0, len(long)] for x in p), 'long: the pieces share the sentence')
    require(''.join(x['text'] for x in p) == long, 'long: nothing lost')
    for n, want in ((60, [60]), (61, [61]), (62, [62]), (63, [60, 3]), (125, [60, 60, 5])):
        p = pieces(harness, work, f'len{n}', 'あ' * n + '\n')
        require([len(x['text']) for x in p] == want, f'{n} characters: {[len(x["text"]) for x in p]} (want {want})')
    # No 、 near: another break (a space, ・, a bracket) before 60 plain characters.
    p = pieces(harness, work, 'space', 'え' * 40 + '　' + 'お' * 40 + '\n')
    require([len(x['text']) for x in p] == [41, 40], f'space: {[len(x["text"]) for x in p]}')
    print('sentences: ok')


# ---- the environment of the fakes ----------------------------------------------
class Env:
    def __init__(self, work, name, **extra):
        self.dir = work / name
        if self.dir.exists():
            shutil.rmtree(self.dir)
        (self.dir / 'run').mkdir(parents=True)
        os.chmod(self.dir / 'run', 0o700)
        (self.dir / 'dic').mkdir()
        (self.dir / 'voices').mkdir()
        for v in ('mei_normal', 'takumi_normal'):
            (self.dir / 'voices' / f'{v}.htsvoice').write_bytes(b'fake')
        (self.dir / 'home').mkdir()
        self.log = self.dir / 'tts.log'
        self.synth_log = self.dir / 'synth.log'
        self.play_log = self.dir / 'play.log'
        self.env = dict(os.environ)
        for k in list(self.env):
            if k.startswith(('FDTP_TTS', 'FDTP_FAKE')) or k in ('FDTP_TEST_KEYS', 'FDTP_RC_USER', 'LANG', 'LC_ALL'):
                self.env.pop(k)
        self.env.update(FDTP_LANGUAGE='ja', HOME=str(self.dir / 'home'), TMPDIR=str(work / 'tmp'), TZ='UTC', FDTP_RC_SYSTEM='',
                        FDTP_TTS_SYNTH=str(TESTS / 'tts_fake_synth.py'), FDTP_TTS_PLAYER=str(TESTS / 'tts_fake_player.sh'),
                        FDTP_TTS_DIC=str(self.dir / 'dic'), FDTP_TTS_VOICES=str(self.dir / 'voices'),
                        XDG_RUNTIME_DIR=str(self.dir / 'run'), FDTP_TTS_LOG=str(self.log),
                        FDTP_FAKE_SYNTH_LOG=str(self.synth_log), FDTP_FAKE_PLAY_LOG=str(self.play_log),
                        FDTP_NOVEL_AUTOSAVE=str(self.dir / 'autosave'), FDTP_NOVEL_BACKUP=str(self.dir / 'backup'),
                        FDTP_NOVEL_STATE=str(self.dir / 'novel-state'), FDTP_DICT_HELPER='')
        for k, v in extra.items():
            if v is None:
                self.env.pop(k, None)
            else:
                self.env[k] = v

    def events(self):
        if not self.log.exists():
            return []
        out = []
        for line in self.log.read_text().splitlines():
            t, ev, *rest = line.split()
            out.append((float(t), ev, dict(x.split('=', 1) for x in rest if '=' in x)))
        return out

    def leftovers(self):
        return sorted(p.name for p in (self.dir / 'run').rglob('*') if p.is_file())


def check_queue(env, label, ahead=4):
    """In each reading (from its start to its end or stop): two syntheses at
    most at a time, at most ahead pieces made and not played, played in the
    order made."""
    runs = []
    for _, ev, a in env.events():
        if ev == 'start':
            runs.append({'running': set(), 'made': [], 'played': []})
        if not runs:
            continue
        r = runs[-1]
        if ev == 'synth-start':
            r['running'].add(a['piece']); r['made'].append(int(a['piece']))
            require(len(r['running']) <= 2, f'{label}: {len(r["running"])} syntheses at once')
            require(len(r['made']) - len(r['played']) <= ahead + 1, f'{label}: {len(r["made"]) - len(r["played"])} pieces ahead')
        elif ev == 'synth-end':
            r['running'].discard(a['piece'])
        elif ev == 'play-start':
            r['played'].append(int(a['piece']))
    for r in runs:
        require(r['played'] == r['made'][:len(r['played'])], f'{label}: played in order {r["played"]} (made {r["made"]})')
    require(runs, f'{label}: no reading in the log')
    return sum((r['made'] for r in runs), []), sum((r['played'] for r in runs), [])


# ---- 2. the novel editor ----------------------------------------------------------
def build_novel(build):
    env = dict(os.environ, FDTP_LANGUAGE='ja', TMPDIR=str(build / 'tmp'))
    make = ['make', '-s', '-C', str(ROOT), f'BUILD={build}', 'CFLAGS=-Werror']
    info = subprocess.run(make + ['novel-link-info'], check=True, env=env, capture_output=True, text=True).stdout
    objects = libraries = None
    for line in info.splitlines():
        if line.startswith('OBJS '):
            objects = line[5:].split()
        elif line.startswith('LIBS '):
            libraries = shlex.split(line[5:])
    require(objects and libraries is not None, 'novel-link-info')
    cc = shlex.split(os.environ.get('CC', 'cc'))
    harness = build / 'tts-novel-harness'
    subprocess.run(cc + ['-std=c11', '-Wall', '-Wextra', '-Werror', '-I' + str(ROOT / 'src'), '-I' + str(build),
                         str(TESTS / 'novel_harness.c')] + objects + ['-o', str(harness)] + libraries, check=True, env=env)
    return harness


def novel(harness, env, name, text, keys):
    f = env.dir / f'{name}.txt'
    f.write_text(text, encoding='utf-8')
    script = env.dir / f'{name}.keys'
    script.write_text(keys + '\n')
    r = subprocess.run([str(harness), str(f), str(script), str(env.dir / name)], capture_output=True, text=True,
                       env=env.env, timeout=120)
    require(r.returncode == 0, f'{name}: exit {r.returncode}\n{r.stderr[-2000:]}')
    return [json.loads(l) for l in r.stdout.splitlines() if l.strip()]


def lit(snap):
    """The glyphs drawn reversed (as a selection)."""
    return [g for g in snap['state']['glyphs'] if g[6] == 2]


def check_novel(harness, work):
    e = Env(work, 'novel')
    first = '一文目です。二文目は｜漢字《かんじ》です！'
    text = first + '\n' + '\n' * 30 + '三文目、遠くの行。\n四文目。\n'
    s = novel(harness, e, 'read', text, 'F4 REALWAIT:0.5 SNAP REALWAIT:1.1 SNAP REALWAIT:1.1 SNAP x SNAP F4 REALWAIT:0.5 SNAP REALWAIT:3 SNAP')
    one, two, far, stopped, again, done = (x['state'] for x in s)
    require(one['reading'] == [1, 0, 0, 0, 18] and [one['line'], one['off']] == [0, 0], f'first sentence: {one["reading"]}')
    require(len(lit(s[0])) == 6, f'first sentence shown as a selection: {len(lit(s[0]))} glyphs')
    require(two['reading'] == [1, 0, 18, 0, len(first.encode())] and [two['line'], two['off']] == [0, 18], f'second: {two["reading"]}')
    require(len(lit(s[1])) == 9, f'second sentence: the ruby\'s base and the rest ({len(lit(s[1]))} glyphs)')
    require(far['reading'][:3] == [1, 31, 0] and far['line'] == 31 and far['top'] == [30, 0],
            f'off the screen: the sentence on the second row (top {far["top"]}, {far["reading"]})')
    require(stopped['reading'][0] == 0 and stopped['text'] == text and [stopped['line'], stopped['off']] == [31, 0],
            f'a key stops it and types nothing (cursor {stopped["line"]},{stopped["off"]})')
    require(not lit(s[3]), 'stopped: no selection')
    require(again['reading'][:3] == [1, 31, 0], f'F4 goes on from the cursor: {again["reading"]}')
    require(done['reading'][0] == 0 and [done['line'], done['off']] == [32, 0], f'read to the end: {done["reading"]} at {done["line"]}')
    order, played = check_queue(e, 'novel')
    synths = [l.split('\t', 1)[1] for l in e.synth_log.read_text(encoding='utf-8').splitlines()]
    evs = [ev for _, ev, _ in e.events()]
    require(synths.count('あ') == 1 and evs.index('warm-start') < evs.index('start') and 'warm-end' in evs,
            f'the dictionary is read once when the editor opens (the warm-up): {evs[:4]}')
    require(any('-ow /dev/null' in l for l in e.synth_log.read_text(encoding='utf-8').splitlines() if l.endswith('\tあ')),
            'the warm-up throws its output away')
    require('二文目はかんじです！' in synths and '三文目、遠くの行。' in synths, f'what was synthesised: {synths}')
    require(not e.leftovers(), f'no WAV left behind: {e.leftovers()}')
    print(f'novel: reading ok ({len(played)} pieces played)')

    # The help: the F4 rows only when reading aloud can be used; the gate.
    h = novel(harness, e, 'help', '本文。\n', 'F1 SNAP')[0]
    require(h['widget'] == WIDGET_HELP and any(r[0] == 'F4' for r in h['widget_rows']), 'help: F4 shown')
    g = Env(work, 'novel-gate', FDTP_TTS_SYNTH=str(work / 'no-such-program'))
    gs = novel(harness, g, 'gate', '本文。\n', 'F4 REALWAIT:0.3 SNAP F1 SNAP')
    require(gs[0]['state']['reading'][0] == 0 and gs[0]['widget'] == WIDGET_NONE and not g.log.exists(), 'gate: F4 does nothing')
    require(not any(r[0] == 'F4' for r in gs[1]['widget_rows']), 'gate: no F4 in the help')
    g = Env(work, 'novel-novoice', FDTP_TTS_VOICES=str(work / 'no-voices'))
    require(novel(harness, g, 'gate', '本文。\n', 'F4 REALWAIT:0.3 SNAP')[0]['state']['reading'][0] == 0, 'gate: no voice, nothing')
    g = Env(work, 'novel-nodic', FDTP_TTS_DIC=str(work / 'no-dic'))
    require(novel(harness, g, 'gate', '本文。\n', 'F4 REALWAIT:0.3 SNAP')[0]['state']['reading'][0] == 0, 'gate: no dictionary, nothing')
    print('novel: help and gate ok')

    # The queue: four pieces ahead of the one playing; or 60 seconds.
    q = Env(work, 'novel-queue')
    novel(harness, q, 'queue', 'あ。' * 20 + '\n', 'F4 REALWAIT:0.8 SNAP x SNAP')
    starts = [a for _, ev, a in q.events() if ev == 'synth-start']
    require(len(starts) == 5, f'queue: 1 playing and 4 ahead ({len(starts)} made)')
    check_queue(q, 'queue')
    require(not q.leftovers(), f'queue: stopped, nothing left {q.leftovers()}')
    q = Env(work, 'novel-60s', FDTP_FAKE_SECONDS_PER_CHAR='40')
    novel(harness, q, 'queue', 'あ。' * 20 + '\n', 'F4 REALWAIT:0.8 SNAP x SNAP')
    starts = [a for _, ev, a in q.events() if ev == 'synth-start']
    require(2 <= len(starts) <= 3, f'queue: 80 seconds a piece, no more after 60 seconds ahead ({len(starts)} made)')
    print('novel: queue ok')

    # A synthesis that fails: stopped, with the message.
    f = Env(work, 'novel-fail', FDTP_FAKE_SYNTH_FAIL='二文目')
    s = novel(harness, f, 'fail', '一文目。二文目。三文目。\n', 'F4 REALWAIT:0.6 SNAP')[0]
    require(s['state']['reading'][0] == 0 and '読み上げの合成に失敗しました' in s['notice'], f'failure: {s["notice"]!r}')
    require(not f.leftovers(), f'failure: nothing left {f.leftovers()}')
    print('novel: failure ok')


# ---- 3. the text viewer -----------------------------------------------------------
def headless(build):
    exe = build / 'fdtp-preview'
    return [str(exe)] if exe.exists() else [str(build / 'fdtp'), '--headless']


def run_headless(build, env, name, keys, directory, extra=()):
    out = env.dir / 'snaps' / name
    out.mkdir(parents=True, exist_ok=True)
    r = subprocess.run(headless(build) + list(extra) + ['--keys', keys, '--out', str(out / 's'), '--time', '1700000000', str(directory)],
                       capture_output=True, text=True, env=env.env, timeout=120)
    require(r.returncode == 0, f'{name}: exit {r.returncode}\n{r.stderr[-2000:]}')
    return [json.loads(p.read_text()) for p in sorted(out.glob('s-*.cells'))], r.stderr


def row_text(snap, row):
    return ''.join(chr(c[0]) for c in snap['rows'][row] if c[3] != 2)


def reversed_text(snap):
    return ''.join(chr(c[0]) for row in snap['rows'][1:22] for c in row if c[3] != 2 and c[2] == WHITE and c[1] == BG)


def check_textview(build, work):
    e = Env(work, 'text')
    d = e.dir / 'files'
    d.mkdir()
    (d / 't.txt').write_text('最初の文です。次の文。\n' + '\n' * 30 + '遠くの文です。\n最後。\n', encoding='utf-8')
    keys = ('C-s "t.txt" ESC v r REALWAIT:0.5 SNAP REALWAIT:1.1 SNAP REALWAIT:1.1 SNAP x SNAP '
            'r REALWAIT:0.5 SNAP x SNAP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP UP r REALWAIT:0.5 SNAP x SNAP')
    s, _ = run_headless(build, e, 'text', keys, d)
    require(len(s) == 8, f'text: {len(s)} snapshots')
    one, two, far, stopped, again, _, top, _ = s
    require(one['depth'] == 2 and reversed_text(one) == '最初の文です。', f'text: first sentence reversed {reversed_text(one)!r}')
    require('読み上げ中（Mei・自動）' in row_text(one, 23), f'text: the band {row_text(one, 23)!r}')
    require(reversed_text(two) == '次の文。', f'text: second {reversed_text(two)!r}')
    require(reversed_text(far) == '遠くの文です。' and '遠くの文です。' in row_text(far, 2) and row_text(far, 2).strip().startswith('32'),
            f'text: off the screen, on the second row ({row_text(far, 1)!r} / {row_text(far, 2)!r})')
    require(not reversed_text(stopped) and stopped['depth'] == 2 and '読み上げ中' not in row_text(stopped, 23),
            'text: a key stops it (and does nothing else)')
    require(reversed_text(again) == '遠くの文です。', f'text: r goes on from where it stopped {reversed_text(again)!r}')
    require(reversed_text(top) == '最初の文です。', f'text: scrolled away, r reads from the top row {reversed_text(top)!r}')
    check_queue(e, 'text')
    require(not e.leftovers(), f'text: nothing left {e.leftovers()}')
    print('text viewer: ok')


# ---- the settings ------------------------------------------------------------------
def check_settings(build, work):
    """TTS_VOICE, TTS_SPEED and TTS_OUTPUT from ~/.fdtprc (invalid lines
    skipped), on the band and in the synthesiser's arguments; RET in the
    customizer turns the voice and the output round."""
    e = Env(work, 'settings')
    d = e.dir / 'files'
    d.mkdir()
    (d / 't.txt').write_text('設定の文。\n', encoding='utf-8')
    rc = e.dir / 'fdtprc'
    rc.write_text('TTS_VOICE=takumi\nTTS_SPEED=1.25\nTTS_OUTPUT=USB\nTTS_SPEED=2.5\nTTS_VOICE=NOBODY\nTTS_OUTPUT=HDMI\n')
    e.env['FDTP_RC_USER'] = str(rc)
    s, _ = run_headless(build, e, 'rc', 'SNAP C-s "t.txt" ESC v r REALWAIT:0.4 SNAP x', d)
    require('3 行を読み飛ばしました' in row_text(s[0], 23),
            f'settings: invalid lines skipped {row_text(s[0], 23)!r}')
    require('読み上げ中（タクミ・USB）' in row_text(s[1], 23), f'settings: the band {row_text(s[1], 23)!r}')
    args = [l.split('\t')[0] for l in e.synth_log.read_text(encoding='utf-8').splitlines() if l.endswith('設定の文。')]
    require(args and '-r 1.25' in args[0] and 'takumi_normal.htsvoice' in args[0], f'settings: synthesised with {args}')
    # TTS_SPEED's bounds: 0.5 and 2.0 taken; 0.49, 2.01 and odd forms not.
    for lines, skipped, want in (('TTS_SPEED=0.5\n', 0, '-r 0.50'),
                                 ('TTS_SPEED=0.49\nTTS_SPEED=2.01\nTTS_SPEED=1.\nTTS_SPEED=.5\nTTS_SPEED=1.234\nTTS_SPEED=-1\nTTS_SPEED=2.0\n', 6, '-r 2.00')):
        rc.write_text(lines)
        e.synth_log.unlink(missing_ok=True)
        s, _ = run_headless(build, e, 'speed', 'SNAP C-s "t.txt" ESC v r REALWAIT:0.4 SNAP x', d)
        require(not skipped or f'{skipped} 行を読み飛ばしました' in row_text(s[0], 23), f'settings: {skipped} speeds refused {row_text(s[0], 23)!r}')
        args = [l.split('\t')[0] for l in e.synth_log.read_text(encoding='utf-8').splitlines() if l.endswith('設定の文。')]
        require(args and want in args[0], f'settings: speed {want}: {args}')
    # The customizer: from the end, TTS_VOICE is 8 rows up, TTS_OUTPUT 6.
    rc.write_text('')
    keys = 'z END UP UP UP UP UP UP RET RET UP UP RET SNAP ESC y SNAP'
    s, _ = run_headless(build, e, 'customize', keys, d)
    text = rc.read_text()
    require('TTS_VOICE=TAKUMI' in text and 'TTS_OUTPUT=BLUETOOTH' in text, f'settings: written by the customizer {text!r}')
    print('settings: ok')


# ---- 4. the book mode -------------------------------------------------------------
def check_book(build, work, font):
    e = Env(work, 'book', FDTP_BOOK_FONT=str(font))
    art = next((p for p in (ROOT / 'book' / 'art', ROOT / 'data' / 'book' / 'art') if p.is_dir()), None)
    if art:
        e.env['FDTP_BOOK_ART'] = str(art)
    debug = e.dir / 'book-debug.jsonl'
    e.env['FDTP_BOOK_DEBUG'] = str(debug)
    d = e.dir / 'files'
    d.mkdir()
    lines = ['# 読む本', '', '## 第一章　霧', '']
    for i in range(40):
        lines.append(f'　{i}の段。霧の港に朝が来た。灯台の光は細く、波の音だけが続いていた。')
    (d / 'book.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    keys = ('C-s "book.md" RET C-b SNAP WAIT:0.2 SNAP '            # Now Loading, the cover
            'r REALWAIT:0.5 SNAP REALWAIT:1.1 SNAP x SNAP '        # the heading, the next; stopped
            'r REALWAIT:0.5 SNAP x SNAP '                          # from where it stopped
            'SPC SPC SNAP r REALWAIT:0.5 SNAP x SNAP '             # another spread: its first sentence
            'e SNAP '                                              # the editor at that sentence's line
            'ESC SNAP r REALWAIT:0.5 SNAP x SNAP')                 # back: read again, from that place
    s, err = run_headless(build, e, 'book', keys, d)
    dbg = [json.loads(l) for l in debug.read_text().splitlines()]
    require(len(s) == 14 and len(dbg) == 13, f'book: {len(s)} snapshots, {len(dbg)} drawings\n{err[-1000:]}')
    cover, heading, nxt, stopped, again, stopped2, turned, other, stopped3 = dbg[1:10]
    require(cover['cur'] == 0 and cover['reading'][0] == 0, 'book: the cover')
    r = heading['reading']
    require(r[0] == 1 and heading['cur'] > 0, f'book: r on the cover reads the body and turns to it ({r}, spread {heading["cur"]})')

    def shown(d, b, c):
        return any((p[2], p[3]) <= (b, c) < (p[4], p[5]) or (p[1] == 6 and p[6] == b) for p in d['spread'])
    require(shown(heading, r[1], r[2]), f'book: the sentence is on the spread shown {r} {heading["spread"]}')
    n = nxt['reading']
    require(n[0] == 1 and (n[1], n[2]) > (r[1], r[2]) and shown(nxt, n[1], n[2]), f'book: the next sentence {n}')
    st = stopped['reading']
    require(st[0] == 0 and st[5] == 1 and st[6:8] == n[1:3] and stopped['cur'] == nxt['cur'],
            f'book: a key stops it, kept where it stopped {st}')
    require(again['reading'][:3] == [1] + st[6:8], f'book: r goes on from there {again["reading"]}')
    require(stopped2['reading'][0] == 0 and turned['cur'] > stopped2['cur'], 'book: turned')
    o = other['reading']
    first_page = min((p[2], p[3]) for p in turned['spread'] if p[1] == 7)
    require(o[0] == 1 and (o[1], o[2]) >= tuple(first_page) and shown(other, o[1], o[2]) and other['cur'] == turned['cur'],
            f'book: another spread, its first sentence {o} (spread from {first_page})')
    require(stopped3['reading'][5:8] == [1, o[1], o[2]], f'book: kept {stopped3["reading"]}')
    # e: the editor at the line of that sentence (paragraph k is line 5 + k).
    ed = s[10]
    m = re.search(r'行 (\d+)', ''.join(row_text(ed, y) for y in range(25)))
    require(ed['depth'] == 3 and m and int(m.group(1)) == 5 + o[1] - n[1], f'book: e opens the editor at line {5 + o[1] - n[1]} ({m and m.group(0)})')
    synths = [l.split('\t', 1)[1] for l in e.synth_log.read_text(encoding='utf-8').splitlines()]
    # Back from the editor the book is read again (its blocks may move):
    # r starts at the place the editor was opened at, not an old place.
    back, reread, stopped4 = dbg[10:13]
    require(back['ready'] == 0 and back['reading'][5] == 0, f'book: back from the editor, read again {back["reading"]}')
    require(reread['reading'][:3] == [1, o[1], o[2]] and stopped4['reading'][0] == 0, f'book: r after the editor {reread["reading"]}')
    # Two syntheses start together: their log lines come in either order.
    require(synths.count('あ') == 1 and '第一章　霧' in [t for t in synths if t != 'あ'][:2], f'book: the warm-up, then the chapter heading {synths[:3]}')
    check_queue(e, 'book')
    print(f'book: ok ({len(synths)} pieces synthesised, editor at {m.group(0)})')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--font', type=Path, help='the book mode part (as check_book_view.py); left out without it')
    args = parser.parse_args()
    build = args.build.resolve()
    (build / 'tmp').mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, FDTP_LANGUAGE='ja', TMPDIR=str(build / 'tmp'))
    make = ['make', '-s', '-C', str(ROOT), f'BUILD={build}', 'CFLAGS=-Werror']
    subprocess.run(make + ['all', 'tts-harness'], check=True, env=env)
    work = build / 'tts-check'
    if work.exists():
        shutil.rmtree(work)
    (work / 'tmp').mkdir(parents=True)
    check_sentences(build / 'tts-harness', work)
    check_novel(build_novel(build), work)
    check_textview(build, work)
    check_settings(build, work)
    if args.font:
        require(args.font.exists(), f'{args.font}: no such font')
        check_book(build, work, args.font)
    else:
        print('book: not checked (no --font)')
    print('reading aloud checks passed')


if __name__ == '__main__':
    try:
        main()
    except (Failure, OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as error:
        print(f'FAIL: {error}', file=sys.stderr)
        sys.exit(1)
