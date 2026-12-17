#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Book mode stage 4 checks (docs/FDTP_装丁本_設計.md 6, 7, 11): the book's
screen (src/bookview.c) and its entrance (C-b in the filer), through the
headless runner (fdtp-preview on the Mac, fdtp --headless on Linux) and its
snapshots (.ppm, .cells), with $FDTP_BOOK_DEBUG (one JSON line per drawing
of the book: the spread, the pages' ranges, the mode, the bookmarks).

  - C-b opens the book under the cursor: one frame of Now Loading, then the
    cover; turning gives [blank | title] and the first chapter on a right page
    (the arrows follow the hand turning the page: vertical → is next,
    horizontal ← is next; Space PgDn PgUp); the closed book lies with its
    spine on the fold (vertical: on the left page's place, horizontal: the right)
  - Tab and the menu key: the table of contents, ↑↓ Enter Esc; ↓ ↑ to the
    next and previous episode, Shift+↓ ↑ to the chapters
  - C-t, + and - keep the same character on the screen (and the key that
    comes before the next frame cuts the pages at once)
  - b puts in a bookmark (the ribbon is drawn), n p, Shift+b's list, Del;
    closing and opening again brings back the place and the bookmarks;
    book-state is written 2 seconds after the last change (not on each key),
    and its parser survives broken lines, and keeps at most 500 books
  - Home End; g: a page; in a diary a date, and the next written day with the message
    when that day has nothing; another year; a diary with no days at all
  - h the help, c the high contrast, e x for the next version
  - cover-image in the front matter: that picture is the cover, as it is
  - a Kakuyomu zip (made here from tests/data/book/kakuyomu): the table of
    contents and the cover coloured by イメージカラー; BOOK_DRAFTS; BOOK_FONT
  - no font: the box, the filer stays; not a book (a plain directory, a zip
    that is not Kakuyomu's): 「本として開けません」

The books are written here or come from tests/data/book (no one's novel).

  check_book_view.py --build BUILD --font FONT

--font is required and must exist (no search, no skipping)."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

from check import notice, popup_text, require

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / 'tests' / 'data' / 'book'
# The pictures: book/art here, data/book/art in the public tree (tools/make_public.sh).
ART = next((d for d in (ROOT / 'book' / 'art', ROOT / 'data' / 'book' / 'art') if d.is_dir()), ROOT / 'book' / 'art')
GROUND = (0x1E, 0x17, 0x14)
WIDGET_NONE, WIDGET_NOTICE, WIDGET_CONFIRM, WIDGET_INPUT, WIDGET_CHOICE, WIDGET_INFO, WIDGET_ERROR = 0, 1, 2, 3, 4, 5, 6
PG = {'cover': 0, 'blank': 1, 'front': 2, 'spread': 3, 'title': 4, 'blurb': 5, 'chapter': 6, 'text': 7, 'image': 8,
      'notes': 9}
MODE_READ, MODE_TOC, MODE_MARKS, MODE_HELP, MODE_SHELF = 0, 1, 2, 3, 4


def write_book(path):
    """Two chapters of three episodes, enough text for some spreads each."""
    lines = ['# 試しの本', '']
    for c, chapter in enumerate(['第一章　霧', '第二章　光']):
        lines.append(f'## {chapter}')
        for e in range(3):
            n = c * 3 + e + 1
            lines.append(f'### 第{n}話　港の朝')
            for i in range(24):
                lines.append(f'　{n}の{i}。霧の港に朝が来た。灯台の光は細く、波の音だけが続いていた。')
    path.write_text('\n'.join(lines) + '\n', encoding='utf-8')


class Snap:
    def __init__(self, cells_path):
        self.cells = json.loads(cells_path.read_text())   # the book has no navy margins (check_snapshot)
        data = cells_path.with_suffix('.ppm').read_bytes()
        head = b'P6\n1024 600\n255\n'
        require(data.startswith(head), f'{cells_path}: a 1024x600 snapshot')
        self.rgb = data[len(head):]
        self.debug = None

    def px(self, x, y):
        i = (y * 1024 + x) * 3
        return tuple(self.rgb[i:i + 3])

    def widget(self):
        return self.cells['widget']

    def box_text(self):
        return popup_text(self.cells)


class Runner:
    def __init__(self, build, font):
        self.build = build
        self.font = font
        self.base = build / 'book-view-fixture'
        if self.base.exists():
            shutil.rmtree(self.base)
        self.base.mkdir(parents=True)
        if (build / 'fdtp-preview').exists():
            self.cmd = [str(build / 'fdtp-preview'), '--headless']
        else:
            self.cmd = [str(build / 'fdtp'), '--headless']
        self.cases = self.snaps = 0

    def run(self, name, steps, start, home=None, env=None, rc=None, state=None):
        """steps: (keys, 'book' | 'filer') pairs, each ending in one SNAP. A
        'book' snapshot gets the debug line of its drawing."""
        home = home or self.base / ('home-' + name)
        home.mkdir(exist_ok=True)
        out = self.base / 'snaps' / name
        if out.exists():
            shutil.rmtree(out)
        out.mkdir(parents=True)
        debug = out / 'debug.jsonl'
        e = dict(os.environ)
        for key in ('FDTP_LANGUAGE', 'FDTP_TEST_KEYS', 'FDTP_RC_USER', 'FDTP_BOOK_FONT', 'FDTP_BOOK_STATE', 'LANG', 'LC_ALL'):
            e.pop(key, None)
        e.update(HOME=str(home), TMPDIR=str(self.build / 'tmp'), FDTP_LANGUAGE='ja', FDTP_RC_SYSTEM='', TZ='UTC',
                 FDTP_BOOK_FONT=str(self.font), FDTP_BOOK_DEBUG=str(debug), FDTP_BOOK_ART=str(ART))
        if state is not None:
            e['FDTP_BOOK_STATE'] = str(state)
        if rc is not None:
            (home / '.fdtprc').write_text(rc)
        for k, v in (env or {}).items():
            if v is None:
                e.pop(k, None)
            else:
                e[k] = v
        keys = ' '.join(k for k, _ in steps)
        p = subprocess.run(self.cmd + ['--keys', keys, '--out', str(out / 's'), '--time', '1700000000', str(start)],
                           env=e, capture_output=True, text=True)
        require(p.returncode == 0, f'{name}: exit {p.returncode}: {p.stderr[-2000:]}')
        files = sorted(out.glob('s-*.cells'))
        require(len(files) == len(steps), f'{name}: {len(files)} snapshots for {len(steps)} steps')
        lines = [json.loads(l) for l in debug.read_text().splitlines()] if debug.exists() else []
        books = [i for i, (_, kind) in enumerate(steps) if kind == 'book']
        require(len(lines) == len(books), f'{name}: {len(lines)} drawings of the book for {len(books)} book snapshots')
        snaps = [Snap(f) for f in files]
        for i, line in zip(books, lines):
            snaps[i].debug = line
        for s, (_, kind) in zip(snaps, steps):
            want = {'filer': 1, 'book': 2, 'editor': 3}[kind]
            require(s.cells['depth'] == want, f'{name}: the {kind} on top ({s.cells["depth"]})')
        self.cases += 1
        self.snaps += len(snaps)
        return snaps, p.stderr


def opened(name):
    """The filer's cursor to name, C-b, the Now Loading frame, the book."""
    return [(f'C-s "{name}" RET C-b SNAP', 'book'), ('WAIT:0.2 SNAP', 'book')]


def opened_shelf(name):
    """C-b on a diary of several years: its bookshelf (one frame; nothing more is
    drawn until a key)."""
    return [(f'C-s "{name}" RET C-b SNAP', 'book')]


def spread(d):
    return {p[0]: p for p in d['spread']}


def ground(rgb):
    return all(abs(a - b) <= 2 for a, b in zip(rgb, GROUND))


def check_open_turn(r, d):
    s, err = r.run('open', opened('book.md') + [('RIGHT SNAP', 'book'), ('RIGHT SNAP', 'book'), ('SPC SNAP', 'book'),
                                                  ('PGUP SNAP', 'book'), ('LEFT SNAP', 'book'), ('ESC SNAP', 'filer')], d)
    load, cover = s[0], s[1]
    require(load.debug['ready'] == 0, 'open: the first frame is Now Loading')
    gold = sum(1 for x in range(300, 724, 2) for y in range(255, 300, 2) if load.px(x, y)[0] > 200 and load.px(x, y)[1] > 160)
    require(gold > 30 and ground(load.px(100, 100)) and ground(load.px(900, 500)), f'open: Now Loading in gold on the ground ({gold})')
    require('bookview:' in err and 'pages in' in err, 'open: the time of the pagination is logged')
    require(cover.debug['ready'] == 1 and cover.debug['cur'] == 0 and cover.debug['n'] > 10, f'open: the cover first {cover.debug}')
    require(not ground(cover.px(200, 300)) and ground(cover.px(612, 300)), 'open: vertical, the cover on the left page\'s place, nothing on the right')
    require(cover.debug['spread'][0][1] == PG['cover'], 'open: page 0 is the cover')
    a = spread(s[2].debug)
    require(s[2].debug['cur'] == 1 and a[1][1] == PG['blank'] and a[1][7] == 1 and a[2][1] == PG['title'] and a[2][7] == 0,
            f'open: [blank | title] after the cover (right | left) {s[2].debug["spread"]}')
    b = spread(s[3].debug)
    require(s[3].debug['cur'] == 3 and b[3][1] == PG['chapter'] and b[3][7] == 1, f'open: the first chapter on a right page {s[3].debug["spread"]}')
    require(s[4].debug['cur'] == 5 and s[5].debug['cur'] == 3 and s[6].debug['cur'] == 1, 'open: Space next, PgUp and ← back (vertical)')
    require(s[7].widget() == WIDGET_NONE, 'open: Esc back to the filer')


def check_horizontal(r, d):
    s, _ = r.run('horizontal', opened('book.md') + [('C-t SNAP', 'book'), ('WAIT:0.2 SNAP', 'book'), ('LEFT SNAP', 'book'),
                                                       ('LEFT SNAP', 'book'), ('RIGHT SNAP', 'book'), ('PGDN SNAP', 'book')], d)
    require(s[2].debug['ready'] == 0 and s[3].debug['ready'] == 1 and s[3].debug['vertical'] == 0, 'horizontal: C-t, Now Loading, then horizontal')
    require(s[3].debug['cur'] == 0 and not ground(s[3].px(612, 300)) and ground(s[3].px(200, 300)), 'horizontal: the cover on the right page\'s place')
    a = spread(s[4].debug)
    require(s[4].debug['cur'] == 1 and a[1][7] == 0 and a[2][7] == 1, f'horizontal: ← is next, page 1 on the left {s[4].debug["spread"]}')
    require(s[5].debug['cur'] == 3 and s[6].debug['cur'] == 1 and s[7].debug['cur'] == 3, 'horizontal: ← next, → back, PgDn next')


def check_toc(r, d):
    s, _ = r.run('toc', opened('book.md') + [
        ('RIGHT RIGHT SNAP', 'book'), ('DOWN SNAP', 'book'), ('DOWN SNAP', 'book'), ('UP SNAP', 'book'), ('S-DOWN SNAP', 'book'),
        ('S-UP SNAP', 'book'), ('TAB SNAP', 'book'), ('DOWN DOWN SNAP', 'book'), ('RET SNAP', 'book'), ('MENU SNAP', 'book'),
        ('ESC SNAP', 'book')], d)
    toc = s[2].debug['toc']
    require([t[0] for t in toc] == [1, 0, 0, 0, 1, 0, 0, 0], f'toc: two chapters of three episodes {toc}')
    sp = lambda p: p if p & 1 else p - 1
    require(s[2].debug['cur'] == 3 and s[2].debug['current'] == 1, f'toc: the first episode is being read {s[2].debug["current"]}')
    require(s[3].debug['cur'] == sp(toc[2][2]) and s[3].debug['current'] == 2, '↓: the second episode')
    require(s[4].debug['cur'] == sp(toc[3][2]) and s[4].debug['current'] == 3, '↓: the third episode')
    require(s[5].debug['cur'] == sp(toc[2][2]), '↑: back to the second episode')
    require(s[6].debug['cur'] == sp(toc[4][2]), f'Shift+↓: the second chapter {s[6].debug["cur"]}')
    require(s[7].debug['cur'] == sp(toc[0][2]), f'Shift+↑: back to the first chapter {s[7].debug["cur"]}')
    require(s[8].debug['mode'] == MODE_TOC and s[8].debug['toc_sel'] == 1, 'Tab: the table, at the episode being read')
    require(any(s[8].px(x, 31)[0] > 190 for x in range(818, 1020)), 'Tab: the frame round the table')
    require(s[9].debug['toc_sel'] == 3, 'toc: ↓↓ choose')
    require(s[10].debug['mode'] == MODE_READ and s[10].debug['cur'] == sp(toc[3][2]), 'toc: Enter goes there')
    require(s[11].debug['mode'] == MODE_TOC and s[12].debug['mode'] == MODE_READ, 'the menu key opens the table, Esc closes it')
    # The red dot by the episode being read.
    red = [(x, y) for x in range(820, 830) for y in range(34, 330) if s[2].px(x, y)[0] > 200 and s[2].px(x, y)[1] < 80]
    require(red, 'toc: the red dot by the episode being read')


def contains(d, pos):
    """pos (block, ch) is on the spread shown (from the first page's start to the last page's end)."""
    pages = [p for p in d['spread'] if p[1] in (PG['text'], PG['chapter'], PG['notes'])]
    if not pages:
        return False
    lo = (pages[0][2], pages[0][3])
    hi = (pages[-1][4], pages[-1][5])
    return lo <= tuple(pos) < hi


def check_relayout(r, d):
    s, _ = r.run('relayout', opened('book.md') + [
        ('PGDN ' * 12 + 'SNAP', 'book'), ('+ SNAP', 'book'), ('WAIT:0.2 SNAP', 'book'), ('+ + SNAP', 'book'),
        ('- - - SNAP', 'book'), ('WAIT:0.2 SNAP', 'book'), ('C-t SNAP', 'book'), ('WAIT:0.2 SNAP', 'book'),
        ('C-t - SNAP', 'book'), ('WAIT:0.2 SNAP', 'book'), ('= SNAP', 'book'), ('_ RIGHT SNAP', 'book')], d)
    first = [p for p in s[2].debug['spread'] if p[1] == PG['text']][0]
    anchor = (first[2], first[3])
    require(s[2].debug['cur'] == 23 and s[2].debug['px'] == 20, f'relayout: on page 23 at 20 dots ({s[2].debug["cur"]})')
    for i in (3, 6, 8, 10, 12):
        require(s[i].debug['ready'] == 0, f'relayout {i}: Now Loading first')
    # 5: the second + came before a frame: the pages were cut at once (24 is the largest).
    for i, px, vertical in ((4, 22, 1), (5, 24, 1), (7, 18, 1), (9, 18, 0), (11, 16, 1)):
        dd = s[i].debug
        require(dd['ready'] == 1 and dd['px'] == px and dd['vertical'] == vertical, f'relayout {i}: {px} dots, vertical {vertical}: {dd["px"]} {dd["vertical"]}')
        require(contains(dd, anchor), f'relayout {i}: the same character {anchor} still on the screen {dd["spread"]}')
    require(s[12].debug['px'] == 18, '= is +')
    require(s[13].debug['ready'] == 1 and s[13].debug['px'] == 16, '_ is -, and the key after it cuts the pages at once')


def check_marks(r, d):
    home = r.base / 'home-marks'
    s, _ = r.run('marks', opened('book.md') + [
        ('PGDN PGDN PGDN b SNAP', 'book'), ('PGDN PGDN b SNAP', 'book'), ('n SNAP', 'book'), ('ESC p SNAP', 'book'),
        ('B SNAP', 'book'), ('DOWN SNAP', 'book'), ('ESC SNAP', 'book'), ('ESC SNAP', 'filer')], d, home=home)
    m1, m2 = s[2].debug, s[3].debug
    require(m1['cur'] == 5 and len(m1['marks']) == 1 and m1['marks'][0][2] == 1, f'b: a bookmark of the first colour {m1["marks"]}')
    ribbon = [y for y in range(50, 550, 10) if s[2].px(430, y)[0] > 120 and s[2].px(430, y)[0] > s[2].px(430, y)[1] + 50]
    require(len(ribbon) > 30, f'b: the ribbon hangs by the fold ({len(ribbon)})')
    require(len(m2['marks']) == 2 and m2['marks'][1][2] == 2 and m2['cur'] == 9, f'b: a second one, the next colour {m2["marks"]}')
    require(s[4].widget() == WIDGET_INFO and '後ろに栞はありません' in s[4].box_text(), f'n: none after the last ({s[4].box_text()})')
    require(s[5].debug['cur'] == 5, 'p: back to the first bookmark')
    require(s[6].debug['mode'] == MODE_MARKS and s[7].debug['mark_sel'] == 1, 'Shift+b: the list, ↓')
    require(s[8].debug['mode'] == MODE_READ, 'Esc closes the list')
    state = (home / '.fdtp' / 'book-state').read_text()
    line = [l for l in state.splitlines() if l.endswith(str((d / 'book.md').resolve()))]
    require(len(line) == 1 and line[0].split('\t')[3] != 'c' and line[0].split('\t')[4].count(',') == 1,
            f'book-state: one line with two bookmarks {line}')
    # Open it again: the place and the bookmarks come back.
    t, _ = r.run('marks-again', opened('book.md') + [('B SNAP', 'book'), ('DEL SNAP', 'book'), ('ESC SNAP', 'book')], d, home=home)
    require(t[1].debug['cur'] == 5 and [m[:3] for m in t[1].debug['marks']] == [m[:3] for m in s[7].debug['marks']],
            f'reopened: the place and the bookmarks {t[1].debug["cur"]} {t[1].debug["marks"]}')
    require(t[2].debug['mode'] == MODE_MARKS and len(t[3].debug['marks']) == 1 and t[4].debug['mode'] == MODE_READ,
            'Shift+b, Del takes one out')


def check_save_later(r, d):
    s, _ = r.run('save-later', opened('book.md') + [('RIGHT SNAP', 'book'), ('WAIT:1 c c SNAP', 'book'), ('WAIT:1.5 c c SNAP', 'book')], d)
    require(s[2].debug['dirty'] == 1 and s[3].debug['dirty'] == 1, 'book-state: not written on the key nor a second later')
    require(s[4].debug['dirty'] == 0, 'book-state: written 2 seconds after the last change')
    require((r.base / 'home-save-later' / '.fdtp' / 'book-state').exists(), 'book-state: the file is there')


def check_state_file(r, d):
    """The parser of book-state on broken lines, and its 500 books."""
    home = r.base / 'home-state'
    home.mkdir(exist_ok=True)
    state = home / 'state'
    book = str((d / 'book.md').resolve())
    lines = [f'B1\tv\t20\t3.0\t-\t/elsewhere/book{i}.md' for i in range(600)]
    lines += ['garbage', 'B1\t', 'B1\tv\t20', 'B1\tx\tx\tx\tx', '', '\t\t\t\t\t' + book, 'B1\th\t30\t99999999.5\t4.0.1,5.x.2,6.0.9\t' + book]
    state.write_text('\n'.join(lines) + '\n')
    s, _ = r.run('state', opened('book.md') + [('PGDN SNAP', 'book'), ('ESC SNAP', 'filer')], d, home=home, state=state)
    dd = s[1].debug
    require(dd['vertical'] == 0 and dd['px'] == 20, f'state: h read, px 30 refused ({dd["vertical"]} {dd["px"]})')
    require([m[:3] for m in dd['marks']] == [[4, 0, 1]], f'state: the bookmarks up to the broken one {dd["marks"]}')
    require(dd['cur'] > 0 and dd['cur'] < dd['n'], 'state: a block past the end goes to the last page')
    out = state.read_text().splitlines()
    require(len(out) == 500 and out[-1].endswith('\t' + book) and out[-2].endswith('/elsewhere/book599.md'),
            f'state: 500 books kept, this one last ({len(out)})')
    require(not any(l.startswith('garbage') for l in out), 'state: lines that are not ours are dropped')


def check_goto(r, d):
    s, _ = r.run('goto', opened('book.md') + [
        ('g SNAP', 'book'), ('"7" RET SNAP', 'book'), ('g "99999" RET SNAP', 'book'), ('ESC g "x" RET SNAP', 'book'),
        ('ESC g ESC SNAP', 'book'), ('END SNAP', 'book'), ('HOME SNAP', 'book')], d)
    require(s[2].debug['ask'] == 1 and s[2].widget() == WIDGET_INPUT, 'g: the page box')
    require(s[3].debug['cur'] == 7 and s[3].widget() == WIDGET_NONE, 'g 7: page 7')
    require(s[4].widget() == WIDGET_INFO and 'ページは 1〜' in s[4].box_text(), f'g 99999: out of the book ({s[4].box_text()})')
    require(s[5].widget() == WIDGET_INFO and '数字' in s[5].box_text(), 'g x: not a number')
    require(s[6].widget() == WIDGET_NONE and s[6].debug['ask'] == 0 and s[6].debug['cur'] == 7, 'g Esc: nothing')
    n = s[7].debug['n']
    require(s[7].debug['cur'] == ((n - 1) if (n - 1) & 1 else n - 2) and s[8].debug['cur'] == 0, 'End: the last spread, Home: the cover')


def check_help_contrast(r, d):
    s, _ = r.run('help', opened('book.md') + [
        ('RIGHT RIGHT h SNAP', 'book'), ('h SNAP', 'book'), ('c SNAP', 'book'), ('c SNAP', 'book'), ('q SNAP', 'filer')], d)
    require(s[2].debug['mode'] == MODE_HELP and s[3].debug['mode'] == MODE_READ, 'h opens and closes the help')
    require(s[4].debug['contrast'] == 1 and s[4].px(612, 590) == (255, 255, 255), f'c: white paper ({s[4].px(612, 590)})')
    require(s[5].debug['contrast'] == 0 and s[5].px(612, 590) != (255, 255, 255), 'c again: the paper')
    require(s[6].widget() == WIDGET_NONE, 'q closes the book')


def write_png(path, w, h, rgb):
    import struct
    import zlib
    raw = b''.join(b'\x00' + bytes(rgb) * w for _ in range(h))
    chunk = lambda t, b: struct.pack('>I', len(b)) + t + b + struct.pack('>I', zlib.crc32(t + b) & 0xffffffff)
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                     chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))


def check_own_cover(r, d):
    """cover-image in the front matter: that picture is the cover, as it is."""
    (d / 'img').mkdir(exist_ok=True)
    write_png(d / 'img' / 'cover.png', 400, 600, (20, 60, 200))
    (d / 'covered.md').write_text('---\ntitle: "表紙のある本"\ncover-image: img/cover.png\n---\n## 章\n　本文。\n', encoding='utf-8')
    s, _ = r.run('own-cover', opened('covered.md'), d)
    require(s[1].debug['cur'] == 0, 'own cover: the cover first')
    # A vertical book: the cover lies on the left page's place (x 12 .. 412).
    require(s[1].px(212, 300) == (20, 60, 200) and s[1].px(212, 130) == (20, 60, 200),
            f'own cover: the picture, nothing drawn on it ({s[1].px(212, 300)} {s[1].px(212, 130)})')


def check_short_episodes(r, d):
    """Episodes shorter than a page: ↓ and ↑ always leave the spread."""
    lines = ['# 短い話の本', '## 章']
    for n in range(1, 13):
        lines.append(f'### 第{n}話')
        lines += [f'　{n}話の{i}行目。灯台の光は細い。' for i in range(5)]
    (d / 'short.md').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    s, _ = r.run('short', opened('short.md') + [('RIGHT RIGHT SNAP', 'book'), ('DOWN SNAP', 'book'), ('DOWN SNAP', 'book'),
                                                ('UP SNAP', 'book'), ('UP SNAP', 'book')], d)
    cur = [x.debug['cur'] for x in s[2:]]
    require(cur[1] > cur[0] and cur[2] > cur[1] and cur[3] < cur[2] and cur[4] < cur[3], f'short episodes: ↓↓↑↑ move every time {cur}')
    pages = [t[2] for t in s[2].debug['toc'] if t[0] == 0]
    require(len(pages) > len(set(pages)) or any(pages[i] + 1 == pages[i + 1] for i in range(len(pages) - 1)),
            f'short episodes: some share a spread {pages}')


def check_frontispiece(r, d):
    """A bookmark on [blank | frontispiece] stays there, and comes back."""
    (d / 'img').mkdir(exist_ok=True)
    for name, rgb in (('k1', (200, 40, 40)), ('k2', (40, 160, 40)), ('k3', (40, 40, 200))):
        write_png(d / 'img' / f'{name}.png', 60, 90 if name != 'k2' else 45, rgb)
    body = '\n'.join(f'　{i}行目。霧の港に朝が来た。' for i in range(40))
    (d / 'kuchie.md').write_text('# 口絵のある本\n![](img/k1.png)\n![](img/k2.png "見開き")\n![](img/k3.png)\n## 第一章\n'
                                 + body + '\n', encoding='utf-8')
    home = r.base / 'home-kuchie'
    s, _ = r.run('kuchie', opened('kuchie.md') + [('RIGHT SNAP', 'book'), ('b SNAP', 'book'), ('b SNAP', 'book'), ('b SNAP', 'book')],
                 d, home=home)
    a = spread(s[2].debug)
    require(s[2].debug['cur'] == 1 and a[1][1] == PG['blank'] and a[2][1] == PG['front'], f'kuchie: [blank | frontispiece] {s[2].debug["spread"]}')
    require(len(s[3].debug['marks']) == 1 and s[3].debug['marks'][0][3] in (1, 2), f'kuchie: the bookmark on this spread {s[3].debug["marks"]}')
    require(len(s[4].debug['marks']) == 0, 'kuchie: b again takes it out (not a second one)')
    t, _ = r.run('kuchie-again', opened('kuchie.md'), d, home=home)
    require(t[1].debug['cur'] == 1 and len(t[1].debug['marks']) == 1, f'kuchie: reopened on the same spread {t[1].debug["cur"]}')


def make_kakuyomu(d):
    z = d / 'kakuyomu.zip'
    with zipfile.ZipFile(z, 'w', zipfile.ZIP_DEFLATED) as f:
        for src in sorted((DATA / 'kakuyomu').iterdir()):
            f.write(src, src.name)
    return z


def check_kakuyomu(r, d):
    s, _ = r.run('kakuyomu', opened('kakuyomu.zip') + [('TAB SNAP', 'book')], d, rc='BOOK_DRAFTS=0\n')
    dd = s[1].debug
    require(dd['source'] == 1 and [t[0] for t in dd['toc']] == [1, 0, 1, 0, 0], f'kakuyomu: chapter, episode, chapter, two episodes (the draft left out) {dd["toc"]}')
    # イメージカラー #1A2B3C: the leather turns blue (a vertical book: the cover on the left
    # page's place, x 12 .. 412, its leather mirrored).
    r_, g_, b_ = [sum(s[1].px(x, y)[k] for x in range(304, 354) for y in range(330, 360)) for k in range(3)]
    require(b_ > r_, f'kakuyomu: the cover in the book\'s colour (r {r_} b {b_})')
    t, _ = r.run('kakuyomu-drafts', opened('kakuyomu.zip'), d)
    require(len(t[1].debug['toc']) > len(dd['toc']), 'BOOK_DRAFTS (default 1): the draft episodes too')
    u, _ = r.run('book-font', opened('kakuyomu.zip'), d, rc=f'BOOK_FONT={r.font}\n', env={'FDTP_BOOK_FONT': None})
    require(u[1].debug['ready'] == 1, 'BOOK_FONT in ~/.fdtprc')


def check_diary(r, base):
    d = base / 'diary1'
    shutil.copytree(DATA / 'diary', d)
    # Two years (2024, 2026): the bookshelf first, Enter opens the newest.
    s, _ = r.run('diary', opened_shelf('Pomera_memo') + [
        ('RET SNAP', 'book'), ('WAIT:0.2 SNAP', 'book'),
        ('g "1218" RET SNAP', 'book'), ('ESC g "1217" RET SNAP', 'book'), ('g "20240229" RET SNAP', 'book'),
        ('WAIT:0.2 SNAP', 'book'), ('g "20991231" RET SNAP', 'book')], d)
    s = [None] + s   # the indices as with opened()
    require(s[1].debug['mode'] == MODE_SHELF and s[1].debug['shelf'] == 1, f'diary: the bookshelf first ({s[1].debug["mode"]})')
    require(s[1].debug['years'] == [[2026, 3], [2024, 1]], f'diary: the years and their days {s[1].debug["years"]}')
    require(s[2].debug['ready'] == 0, 'Enter on the shelf: Now Loading')
    dd = s[3].debug
    require(dd['mode'] == MODE_READ and dd['source'] == 2 and dd['year'] == 2026 and dd['ready'] == 1, f'diary: the latest year ({dd["year"]})')
    text = s[4].box_text()
    require(s[4].widget() == WIDGET_INFO and '12月18日は書いていません' in text and '次の 12月31日' in text, f'diary g 1218: {text}')
    toc = s[4].debug['toc']
    sp = lambda p: p if p & 1 else p - 1
    require(s[4].debug['cur'] == sp(toc[-1][2]), 'diary g 1218: the 31st shown')
    require(s[5].widget() == WIDGET_NONE and s[5].debug['cur'] == sp(toc[-2][2]), 'diary g 1217: that day, no box')
    require(s[6].debug['ready'] == 0 and s[7].debug['year'] == 2024 and s[7].debug['cur'] > 0, 'diary g 20240229: the book of 2024')
    require(s[8].widget() == WIDGET_INFO and '2099' in s[8].box_text(), 'diary: a year with no diary')
    # C-b on ".." inside Pomera_memo opens it; on a month's directory: that year, no bookshelf.
    u, _ = r.run('diary-inside', [('C-b SNAP', 'book'), ('RET SNAP', 'book'), ('WAIT:0.2 SNAP', 'book')], d / 'Pomera_memo')
    require(u[2].debug['source'] == 2 and u[2].debug['year'] == 2026, f'diary: C-b on ".." in Pomera_memo ({u[2].debug["year"]})')
    w, _ = r.run('diary-month', opened('202612') + [('g "20240229" RET SNAP', 'book'), ('WAIT:0.2 SNAP', 'book'), ('ESC SNAP', 'filer')],
                 d / 'Pomera_memo')
    require(w[1].debug['source'] == 2 and w[1].debug['year'] == 2026 and w[1].debug['shelf'] == 0, f'diary: C-b on a month ({w[1].debug["year"]})')
    require(w[3].debug['year'] == 2024 or (w[2].widget() == WIDGET_INFO and '2024' in w[2].box_text()),
            f'diary from a month: g to another year ({w[3].debug["year"]})')
    require(w[4].widget() == WIDGET_NONE, 'diary from a month: Esc closes it (no bookshelf)')
    e = base / 'diary0'
    (e / 'Pomera_memo' / '202208').mkdir(parents=True)
    t, _ = r.run('diary-empty', opened('Pomera_memo') + [('RIGHT RIGHT SNAP', 'book'), ('g "1218" RET SNAP', 'book')], e)
    require(t[1].debug['ready'] == 1 and t[1].debug['n'] >= 3 and t[1].debug['shelf'] == 0, 'diary with no days: a book of its own')
    require(t[3].widget() == WIDGET_INFO and 'まだ日記がありません' in t[3].box_text(), 'diary with no days: g says so')
    # One year: no bookshelf, Esc closes the book.
    o = base / 'diary-one'
    shutil.copytree(DATA / 'diary', o)
    shutil.rmtree(o / 'Pomera_memo' / '202402')
    v, _ = r.run('diary-one', opened('Pomera_memo') + [('ESC SNAP', 'filer')], o)
    require(v[1].debug['shelf'] == 0 and v[1].debug['mode'] == MODE_READ and v[1].debug['ready'] == 1, 'diary of one year: the book at once')
    require(v[2].widget() == WIDGET_NONE, 'diary of one year: Esc closes it')


def check_shelf(r, base):
    """The bookshelf: ← → choose (the newest on the right), Enter opens, Esc back from the book, Esc closes."""
    d = base / 'diary-shelf'
    shutil.copytree(DATA / 'diary', d)
    for ym, day in (('202301', '20230105'), ('202512', '20251224')):
        (d / 'Pomera_memo' / ym).mkdir()
        (d / 'Pomera_memo' / ym / f'{day}.txt').write_bytes('﻿一行。\r\n'.encode('utf-8'))
    s, _ = r.run('shelf', opened_shelf('Pomera_memo') + [
        ('LEFT SNAP', 'book'), ('LEFT LEFT LEFT SNAP', 'book'), ('RET SNAP', 'book'), ('WAIT:0.2 SNAP', 'book'),
        ('ESC SNAP', 'book'), ('RIGHT RIGHT RIGHT RET SNAP', 'book'), ('WAIT:0.2 q SNAP', 'book'), ('ESC SNAP', 'filer')], d)
    s = [None] + s
    first = s[1].debug
    require([y for y, _ in first['years']] == [2026, 2025, 2024, 2023] and first['shelf_sel'] == 0,
            f'shelf: four years, the newest chosen {first["years"]}')
    require(s[2].debug['shelf_sel'] == 1 and s[3].debug['shelf_sel'] == 3, '← goes to older years, stops at the oldest')
    require(s[4].debug['mode'] == MODE_READ and s[5].debug['year'] == 2023 and s[5].debug['ready'] == 1, 'Enter opens 2023')
    require(s[6].debug['mode'] == MODE_SHELF and s[6].debug['shelf_sel'] == 3, 'Esc in the book: back to the shelf, on its year')
    require(s[7].debug['year'] == 2026 and s[8].debug['mode'] == MODE_SHELF, '→→→ Enter: 2026; q also goes back to the shelf')
    require(s[9].widget() == WIDGET_NONE, 'Esc on the shelf closes it')
    # The picture: four spines on the shelf, the chosen one lifted with a gold frame.
    snap = s[1]
    spines = [x for x in range(80, 944) if not ground(snap.px(x, 300))]
    require(len(spines) > 4 * 40, f'shelf: spines drawn ({len(spines)} columns)')
    board = snap.px(512, 552)
    require(not ground(board), 'shelf: the board')
    gold = sum(1 for x in range(80, 944) for y in (91, 92, 93, 94) if snap.px(x, y)[0] > 200 and snap.px(x, y)[1] > 160)
    require(gold > 20, f'shelf: the chosen book lifted, framed in gold ({gold})')
    return s


def check_calendar(r, base):
    """The diary's table of contents is a month's calendar (the stock calendar's keys)."""
    d = base / 'diary-cal'
    shutil.copytree(DATA / 'diary', d)
    shutil.rmtree(d / 'Pomera_memo' / '202402')   # one year: no bookshelf
    s, _ = r.run('calendar', opened('Pomera_memo') + [
        ('g "1217" RET SNAP', 'book'), ('TAB SNAP', 'book'), ('RIGHT SNAP', 'book'), ('DOWN SNAP', 'book'), ('UP UP SNAP', 'book'),
        ('F1 SNAP', 'book'), ('F2 F2 SNAP', 'book'), ('F5 SNAP', 'book'), ('RET SNAP', 'book'), ('TAB LEFT LEFT RET SNAP', 'book'),
        ('ESC TAB F2 F2 F2 F2 SNAP', 'book'), ('ESC RIGHT RIGHT RIGHT F5 SNAP', 'book')], d)
    read = s[2].debug
    require(read['mode'] == MODE_READ and read['ntoc'] == 4, f'calendar: one month, three days {read["toc"]}')
    t = s[3].debug
    require(t['mode'] == MODE_TOC and t['cal'] == [12, 17], f'Tab: the calendar at the day being read {t["cal"]}')
    require(s[4].debug['cal'] == [12, 18] and s[5].debug['cal'] == [12, 25] and s[6].debug['cal'] == [12, 11], '→ ↓ ↑: a day, a week')
    require(s[7].debug['cal'] == [11, 11] and s[8].debug['cal'] == [12, 11], 'F1 F2: the previous and the next month (stops at December)')
    require(s[9].debug['cal'] == [12, 1], f'F5: the written day nearest today (2023-11-14) {s[9].debug["cal"]}')
    toc = s[10].debug['toc']
    day1 = [e for e in toc if e[0] == 0][0]
    sp = lambda p: p if p & 1 else p - 1
    require(s[10].debug['mode'] == MODE_READ and s[10].debug['cur'] == sp(day1[2]), 'Enter on a written day goes there')
    # The 1st and the 17th share a spread: the day being read is the later one.
    require(s[11].debug['mode'] == MODE_TOC and s[11].debug['cal'] == [12, 15], f'Enter on a day without a diary: nothing {s[11].debug["cal"]}')
    require(s[12].debug['cal'] == [12, 17], 'F2 stops at December')
    require(s[13].debug['mode'] == MODE_READ and s[13].debug['cur'] == sp(day1[2]), 'F5 in the book: the nearest day')
    # The picture: rings round the written days, the red dot, the day chosen reversed.
    cal = s[3]
    gold = sum(1 for x in range(820, 1020) for y in range(84, 270) if cal.px(x, y)[0] > 200 and cal.px(x, y)[1] > 160 and cal.px(x, y)[2] < 160)
    red = sum(1 for x in range(820, 1020) for y in range(84, 270) if cal.px(x, y)[0] > 200 and cal.px(x, y)[1] < 80)
    require(gold > 60 and red > 5, f'calendar: rings ({gold}) and the red dot ({red})')
    return s


def check_export(r, d):
    """x: Word for publishers (y/n for the format, Esc), Markdown (not for a Markdown book), the overwrite box."""
    home = r.base / 'home-export'
    docx = d / 'book.docx'
    s, _ = r.run('export', opened('book.md') + [('x SNAP', 'book'), ('RET SNAP', 'book'), ('n SNAP', 'book')], d, home=home)
    require(s[2].widget() == WIDGET_CHOICE and 'Markdown' not in s[2].box_text(), f'x on a Markdown book: Word only ({s[2].box_text()})')
    require(s[3].widget() == WIDGET_CONFIRM and '整形' in s[3].box_text(), 'x: asks about the format')
    require(docx.exists() and '整形なし' in notice(s[4].cells), f'n: written without the format ({notice(s[4].cells)})')
    first = docx.read_bytes()
    s, _ = r.run('export-again', opened('book.md') + [('x RET y SNAP', 'book'), ('y SNAP', 'book')], d, home=home)
    require(s[2].widget() == WIDGET_CONFIRM and '上書き' in s[2].box_text(), 'y: the file is there, overwrite?')
    require('整形' in notice(s[3].cells) and '整形なし' not in notice(s[3].cells) and docx.read_bytes() != first,
            f'y: written again, formatted ({notice(s[3].cells)})')
    second = docx.read_bytes()
    s, _ = r.run('export-cancel', opened('book.md') + [('x RET ESC SNAP', 'book'), ('x RET y n SNAP', 'book')], d, home=home)
    require(s[2].widget() == WIDGET_NONE and s[2].debug['ask'] == 0, 'Esc at the format: nothing')
    require(s[3].widget() == WIDGET_NONE and docx.read_bytes() == second, 'n at the overwrite: nothing written')
    log = home / '.fdtp' / 'format.log'
    require(log.exists(), 'the format logged as the editor logs it')
    # The Kakuyomu zip: Markdown beside it, read back as the same book.
    t, _ = r.run('export-md', opened('kakuyomu.zip') + [('x SNAP', 'book'), ('DOWN RET SNAP', 'book'), ('ESC SNAP', 'filer')], d)
    require('Markdown' in t[2].box_text(), 'x on a zip: Word and Markdown')
    md = d / 'kakuyomu.md'
    require(md.exists() and md.read_text(encoding='utf-8').startswith('---\ntitle:'), 'the Markdown beside the zip')
    require('kakuyomu.md' in notice(t[3].cells), f'the notice names it ({notice(t[3].cells)})')
    u, _ = r.run('export-md-open', opened('kakuyomu.md'), d)
    zt, mt = t[1].debug['toc'], u[1].debug['toc']
    require([e[0] for e in zt] == [e[0] for e in mt] and u[1].debug['source'] == 0, f'the Markdown opens as the same contents {zt} {mt}')
    r_, g_, b_ = [sum(u[1].px(x, y)[k] for x in range(304, 354) for y in range(330, 360)) for k in range(3)]
    require(b_ > r_, 'the Markdown keeps the cover colour (the about memo)')


def check_edit(r, d):
    """e: the novel editor at the line of the spread; back in the book on the same spread, read again."""
    s, _ = r.run('edit', opened('book.md') + [
        ('RIGHT RIGHT DOWN DOWN DOWN DOWN b SNAP', 'book'), ('UP SNAP', 'book'), ('e SNAP', 'editor'), ('"ZZ" RET C-s ESC SNAP', 'book'),
        ('WAIT:0.2 SNAP', 'book'), ('ESC SNAP', 'filer')], d)
    marked, before, back, after = s[2].debug, s[3].debug, s[5].debug, s[6].debug
    require(back['ready'] == 0, 'back from the editor: Now Loading (read again)')
    require(after['ready'] == 1 and after['cur'] == before['cur'], f'back on the same spread ({before["cur"]} -> {after["cur"]})')
    # The bookmark after the edited line: its block moved by one, its spread kept.
    mp = lambda m: m[3] if m[3] & 1 else m[3] - 1
    require(len(after['marks']) == 1 and mp(after['marks'][0]) == marked['cur'] and after['marks'][0][0] == marked['marks'][0][0] + 1,
            f'the bookmark found again by its line {marked["marks"]} -> {after["marks"]}')
    lines = (d / 'book.md').read_text(encoding='utf-8').splitlines()
    z = [i for i, l in enumerate(lines) if l == 'ZZ']
    require(len(z) == 1, f'the editor wrote ZZ on a line of its own {z}')
    require(lines[z[0] + 1].startswith('### ') or lines[z[0] + 1].startswith('　'), f'at the line of the spread: {lines[z[0] + 1]!r}')
    require(after['n'] >= before['n'], 'the book was cut again')
    # From the cover: line 1, and back on the cover.
    c, _ = r.run('edit-cover', opened('book.md') + [('e SNAP', 'editor'), ('ESC SNAP', 'book'), ('WAIT:0.2 SNAP', 'book')], d)
    require(c[3].debug['ready'] == 0 and c[4].debug['ready'] == 1 and c[4].debug['cur'] == 0, 'e on the cover: back on the cover')
    # The zip cannot be edited.
    t, _ = r.run('edit-zip', opened('kakuyomu.zip') + [('RIGHT e SNAP', 'book')], d)
    require(t[2].widget() == WIDGET_INFO and 'zip は直せません' in t[2].box_text(), f'e on a zip: the box ({t[2].box_text()})')


def check_edit_diary(r, base):
    """e in a diary: the day's file, kept in the stock form (BOM, CRLF)."""
    d = base / 'diary-edit'
    m = d / 'Pomera_memo' / '202612'
    m.mkdir(parents=True)
    (m / '20261201.txt').write_bytes('﻿一日目の一行目。\r\n二行目。\r\n'.encode('utf-8'))
    (m / '20261202.txt').write_bytes('﻿改行の無い一行'.encode('utf-8'))
    (m / '20261203.txt').write_bytes(b'')
    s, _ = r.run('edit-diary', opened('Pomera_memo') + [
        ('g "1201" RET e SNAP', 'editor'), ('"A" C-s ESC SNAP', 'book'), ('WAIT:0.2 SNAP', 'book'),
        ('g "1202" RET e C-END RET "B" C-s ESC SNAP', 'book'), ('WAIT:0.2 g "1203" RET e "C" C-s ESC SNAP', 'book'),
        ('WAIT:0.2 SNAP', 'book')], d)
    one = (m / '20261201.txt').read_bytes()
    require(one == '﻿A一日目の一行目。\r\n二行目。\r\n'.encode('utf-8'), f'diary: BOM and CRLF kept {one!r}')
    two = (m / '20261202.txt').read_bytes()
    require(two == '﻿改行の無い一行\r\nB'.encode('utf-8'), f'diary: a day of one line gets CRLF {two!r}')
    three = (m / '20261203.txt').read_bytes()
    require(three == '﻿C'.encode('utf-8'), f'diary: an empty day gets the BOM {three!r}')
    require(s[3].debug['ready'] == 0 and s[4].debug['ready'] == 1 and s[4].debug['year'] == 2026 and s[4].debug['mode'] == MODE_READ,
            'diary: back in the book, read again')
    dd = s[7].debug
    day3 = [e for e in dd['toc'] if e[0] == 0][2]
    sp = lambda p: p if p & 1 else p - 1
    require(dd['cur'] == sp(day3[2]), f'diary: back on the day edited ({dd["cur"]})')


def check_refused(r, d):
    s, _ = r.run('no-font', [('C-s "book.md" RET C-b SNAP', 'filer')], d, env={'FDTP_BOOK_FONT': str(r.base / 'none.ttc')})
    require(s[0].widget() == WIDGET_INFO and 'フォントが見つかりません' in s[0].box_text(), f'no font: the box ({s[0].box_text()})')
    s, _ = r.run('not-book', [('C-s "plain_dir" RET C-b SNAP', 'filer'), ('ESC C-s "other.zip" RET C-b SNAP', 'filer')], d)
    for snap, what in zip(s, ('a directory', 'a zip not Kakuyomu\'s')):
        require(snap.widget() == WIDGET_INFO and '本として開けません' in snap.box_text(), f'{what}: 本として開けません')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build', type=Path, required=True)
    ap.add_argument('--font', type=Path, required=True)
    args = ap.parse_args()
    if not args.font.is_file():
        print(f'FAIL: the font {args.font} is not there (pass --font; the checks do not skip)', file=sys.stderr)
        return 1
    build = args.build.resolve()
    (build / 'tmp').mkdir(parents=True, exist_ok=True)
    r = Runner(build, args.font.resolve())
    d = r.base / 'books'
    d.mkdir()
    write_book(d / 'book.md')
    make_kakuyomu(d)
    (d / 'plain_dir').mkdir()
    with zipfile.ZipFile(d / 'other.zip', 'w') as f:
        f.writestr('readme.txt', 'not a book')
    for check in (check_open_turn, check_horizontal, check_toc, check_relayout, check_marks, check_save_later,
                  check_state_file, check_goto, check_help_contrast, check_own_cover, check_short_episodes,
                  check_frontispiece, check_kakuyomu, check_refused, check_export, check_edit):
        check(r, d)
    for check in (check_diary, check_shelf, check_calendar, check_edit_diary):
        check(r, r.base)
    print(f'check_book_view: OK ({r.cases} runs, {r.snaps} snapshots)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
