#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Book mode stage 3 checks (docs/FDTP_装丁本_設計.md 5, 11): the layout
(src/book_layout.c). Builds tests/book_layout_harness.c with make (once
plainly with -Werror, once under ASan/UBSan) and checks, on books made here
(short texts written for the test, small PNGs written by this script) and
on the readers' test data (tests/data/book):

  - no line starts with a character that may not start one, none ends with
    one that may not end one (except 、。，． hanging one character past it)
  - a ruby group is never cut by a line
  - every character of every paragraph and heading is on exactly one line
    of one page, and the drawing finds the same lines as the pagination
  - book_pages_find gives, for any character, the page that holds it, at
    every size (16..24) and both orientations; book_pages_block finds the
    page of a chapter and of a picture
  - the front matter in the order of a light novel (cover, blank,
    frontispiece, spread, frontispiece, title, the first chapter on a right
    page); vertical pictures only on left pages
  - spreads drawn on the paper (OUTDIR/spread-*.ppm)

  check_book_layout.py --build BUILD --font FONT [--art DIR] [--no-sanitize]

--font is required and must exist (no search, no skipping)."""
import argparse
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import zipfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / 'tests' / 'data' / 'book'
SANITIZE = '-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined'
SIZES = [16, 18, 20, 22, 24]
K = {'title': 0, 'author': 1, 'blurb': 2, 'chapter': 3, 'episode': 4, 'para': 5, 'scene': 6, 'quote': 7,
     'image': 8, 'footnote': 9, 'pagebreak': 10, 'meta': 11}
TEXT_KINDS = {K['para'], K['quote'], K['episode'], K['blurb'], K['footnote'], K['author']}

# Written here from JIS X 4051, not copied from the C table.
START_NG = set('、。，．」』）】〉》〕］｝〙〗〟’”»・ー－‐゠–〜～！？‼⁉⁇⁈…‥々〻ゝゞヽヾ：；'
               'ぁぃぅぇぉっゃゅょゎゕゖァィゥェォッャュョヮヵヶ)]},.!?:;')
END_NG = set('「『（【〈《〔［｛〘〖〝‘“«([{')
HANG = set('、。，．')


class Failure(Exception):
    pass


def require(cond, msg):
    if not cond:
        raise Failure(msg)


# ---- books made here --------------------------------------------------------
def png(path, w, h, rgb):
    raw = b''.join(b'\0' + bytes(rgb) * w for _ in range(h))
    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff)
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) +
                     chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b''))


TRAPS = ['。', '」', '』', '）', 'っ', 'ゃ', 'ー', '、', '。」', '」。', '！？', '…', '……', '・', '々', 'ァ',
         '「あ」', '『い』', '（う）', '!?', '――']
FILL = 'かきくけこさしすせそたちつてと'


def kinsoku_paragraphs():
    out = []
    for k in range(0, 46):
        for trap in TRAPS:
            out.append('　' + 'あ' * k + trap + FILL)
    for k in range(0, 40, 1):
        out.append('　' + 'あ' * k + '｜漢字《かんじ》' + 'いろはにほへと' + '東京《とうきょう》の空')
        out.append('　' + 'い' * k + '｜字《じじじじじじ》は長いルビ、' + '《《傍点》》' + 'も' + FILL)
        out.append('　' + 'う' * k + '昭和20年、ABCとHello worldの!?' + FILL)
        out.append('　' + 'え' * k + '「' + FILL + '」と言った。')
    return out


def layout_book(directory):
    """Front matter, chapters, pictures, footnotes, and the kinsoku traps."""
    img = directory / 'img'
    img.mkdir(parents=True, exist_ok=True)
    png(img / 'front1.png', 60, 90, (200, 60, 60))
    png(img / 'front2.png', 60, 90, (60, 60, 200))
    png(img / 'spread.png', 120, 90, (60, 160, 60))
    png(img / 'inline1.png', 40, 60, (90, 90, 90))
    png(img / 'wide.png', 90, 60, (40, 40, 40))
    paras = kinsoku_paragraphs()
    lines = ['---', 'title: 試験の本', 'author: 試験の作者', '---',
             '![](img/front1.png)', '![見開きの口絵](img/spread.png "見開き")', '![](img/front2.png)', '',
             '##第一章　港', '']
    pictures = ['![挿絵一](img/inline1.png)', '![横長の挿絵](img/wide.png)']
    for n, p in enumerate(paras):
        if n and n % 150 == 0:
            lines += ['', f'##第{n // 150 + 1}章　丘', '']
        if n % 37 == 0:
            lines += ['', f'###第{n // 37 + 1}話　見出しの「試し」', '']
        if n % 53 == 20:
            lines.append(pictures[(n // 53) % 2])
        if n % 91 == 45:
            lines.append('---')
        if n % 211 == 100:
            lines.append('［＃改ページ］')
        lines.append(p)
    lines += ['　注の参照[^1]。', '', '[^1]: 注の文。']
    path = directory / 'layout.md'
    path.write_text('\n'.join(lines) + '\n', encoding='utf-8')
    plain = directory / 'plain.md'
    plain.write_text('#題だけの本\n##章\n　本文の一行目。\n', encoding='utf-8')
    return path, plain


def kakuyomu_zip(directory):
    path = directory / 'kakuyomu.zip'
    with zipfile.ZipFile(path, 'w') as z:
        for f in sorted((DATA / 'kakuyomu').iterdir()):
            z.write(f, f.name)
    return path


# ---- running ----------------------------------------------------------------
def harness_run(exe, book, font, out, args, env):
    out.mkdir(parents=True, exist_ok=True)
    p = subprocess.run([str(exe), str(book), str(font), str(out)] + [str(a) for a in args], capture_output=True,
                       env=env, timeout=600)
    require(not p.stderr.strip(), f'{book}: stderr: {p.stderr.decode(errors="replace")[-3000:]}')
    require(p.returncode == 0, f'{book}: exit {p.returncode}: {p.stdout.decode(errors="replace")[-2000:]}')
    return [json.loads(line) for line in p.stdout.decode('utf-8').splitlines() if line.strip()]


def geom_args(sizes=SIZES):
    a = []
    for s in sizes:
        a += ['--geom', s, 'v', '--geom', s, 'h']
    return a


def check_geometry(name, d, expect_hang=False):
    tag = f'{name} {d["px"]}{"v" if d["vertical"] else "h"}'
    require(not d['overflow'], f'{tag}: a page drawn longer than paginated')
    require(d['find_bad'] == 0, f'{tag}: book_pages_find missed {d["find_bad"]} of {d["find_checked"]}')
    require(d['block_bad'] == 0, f'{tag}: book_pages_block missed {d["block_bad"]}')
    require(d['ruby_split'] == 0, f'{tag}: {d["ruby_split"]} ruby groups cut by a line')
    pages, blocks = d['pages'], d['blocks']
    lines = [ln for ln in d['lines'] if 'p' in ln]
    kinds = [p[0] for p in pages]
    # ranges of the body only grow
    body = next((k for k, x in enumerate(kinds) if x in ('chapter', 'text', 'image', 'footnotes')), len(pages))
    for k in range(body + 1, len(pages)):
        require(pages[k][1:3] >= pages[k - 1][1:3] and pages[k][3:5] >= pages[k - 1][3:5],
                f'{tag}: page {k} range goes back')
    # every character on exactly one line; lines in page order
    seen = {}
    hangs = 0
    for ln in lines:
        b = ln['b']
        if ln['t'] in ('text', 'head') and b >= 0:
            seen.setdefault(b, []).append((ln['c0'], ln['c1'], ln['p']))
        if ln['t'] not in ('text', 'head'):
            continue
        ch = lambda c: chr(c) if c >= 0 else ''
        blen = blocks[b][1] if b >= 0 else None
        if ln['hang']:
            hangs += 1
            require(ln['len'] > ln['cap'] and ln['len'] - ln['cap'] <= ln['s'] and ch(ln['last']) in HANG,
                    f'{tag}: bad hanging line {ln}')
        else:
            require(ln['len'] <= ln['cap'], f'{tag}: line longer than the box {ln}')
        if b >= 0 and ln['c0'] > 0:
            require(ch(ln['first']) not in START_NG, f'{tag}: line starts with {ch(ln["first"])!r}: {ln}')
        if b >= 0 and blen is not None and ln['c1'] < blen:
            require(ch(ln['last']) not in END_NG, f'{tag}: line ends with {ch(ln["last"])!r}: {ln}')
    if expect_hang:
        require(hangs > 0, f'{tag}: no 、。 ever hung (the traps did not reach a line end)')
    for i, (kind, length, _role) in enumerate(blocks):
        if kind not in TEXT_KINDS or length == 0:
            continue
        spans = sorted(seen.get(i, []))
        if not spans:
            continue   # blank (spaces only) or hidden notation only
        require(spans[0][0] == 0 and spans[-1][1] == length, f'{tag}: block {i} covered {spans[0][0]}..{spans[-1][1]} of {length}')
        for a, b in zip(spans, spans[1:]):
            require(a[1] == b[0], f'{tag}: block {i}: lines {a} and {b} overlap or leave a gap')
            require(a[2] <= b[2], f'{tag}: block {i}: lines out of page order')
    # chapters: one page each; pictures: one page (or two halves, or a line)
    for i, (kind, _length, role) in enumerate(blocks):
        if kind == K['chapter']:
            require(sum(1 for p in pages if p[0] == 'chapter' and p[5] == i) == 1, f'{tag}: chapter block {i} pages')
        if kind == K['image']:
            own = [k for k, p in enumerate(pages) if p[0] in ('front', 'image', 'spread') and p[5] == i]
            inline = [ln for ln in lines if ln['t'] == 'image' and ln['b'] == i]
            require(len(own) + len(inline) == (2 if role == 1 else 1), f'{tag}: picture block {i}: pages {own} lines {len(inline)}')
    if d['vertical']:
        pitch = d['px'] * 7 // 4
        across = 300 // pitch * pitch
        used, head = {}, {}
        for ln in lines:
            used[ln['p']] = max(used.get(ln['p'], 0), ln['used'] + ln['pitch'])
            head.setdefault(ln['p'], ln['t'])
        for k, p in enumerate(pages):
            if p[0] == 'image':
                require(k % 2 == 0, f'{tag}: picture on page {k}, a right page')
                # the right page facing it is filled with text, not cut at the mark
                # (a page that ends before a heading kept with its next line is short by design)
                if pages[k - 1][0] == 'text' and k + 1 < len(pages) and pages[k + 1][0] == 'text' and head.get(k + 1) == 'text':
                    require(used.get(k - 1, 0) + pitch > across, f'{tag}: page {k - 1} cut short before picture {k}')
    first = next((k for k, x in enumerate(kinds) if x in ('chapter', 'text')), None)
    if first is not None:
        require(first % 2 == 1, f'{tag}: the body begins on page {first}, not the first page of a spread')
    return len(lines)


def run_all(exe, font, art, build, label):
    env = dict(os.environ, FDTP_LANGUAGE='ja', FDTP_BOOK_ART=str(art), TMPDIR=str(build / 'tmp'),
               UBSAN_OPTIONS='print_stacktrace=1:halt_on_error=1',
               ASAN_OPTIONS='abort_on_error=0:detect_leaks=' + ('1' if sys.platform != 'darwin' else '0'))
    work = build / ('book-layout-' + label)
    data = work / 'data'
    data.mkdir(parents=True, exist_ok=True)
    book, plain = layout_book(data)
    total = 0
    # The book made here: every size, both ways, lines and finds.
    for d in harness_run(exe, book, font, work, geom_args() + ['--lines', '--draw', 0, '--draw', 3, '--draw', 7, '--draw', 12],
                         env):
        total += check_geometry('layout.md', d, expect_hang=True)
        kinds = [p[0] for p in d['pages']]
        require(kinds[:8] == ['cover', 'blank', 'front', 'spread', 'spread', 'front', 'title', 'chapter'],
                f'layout.md {d["px"]}: front matter {kinds[:8]}')
        sides = [p[6] for p in d['pages'][3:5]]
        require(sides == ([1, 0] if d['vertical'] else [0, 1]), f'layout.md {d["px"]}: spread halves {sides}')
        require(kinds[-1] == 'footnotes', f'layout.md: the notes are not last: {kinds[-3:]}')
        if d['vertical']:
            require('image' in kinds, 'layout.md: no illustration page')
        else:
            require('image' not in kinds, 'layout.md: horizontal illustrations get no page of their own')
        for out in d['drawn']:
            p = Path(out['path'])
            require(p.is_file() and p.stat().st_size == len(b'P6\n1024 600\n255\n') + 1024 * 600 * 3, f'{out}: not 1024x600')
        print(f'  {label} layout.md {d["px"]}{"v" if d["vertical"] else "h"}: {d["n"]} pages, {d["ms"]:.2f} ms')
    for d in harness_run(exe, plain, font, work, ['--geom', 20, 'v', '--geom', 20, 'h', '--lines'], env):
        check_geometry('plain.md', d)
        kinds = [p[0] for p in d['pages']]
        require(kinds == ['cover', 'blank', 'title', 'chapter', 'text'], f'plain.md: {kinds}')
    # Two-line titles: cut after a particle, a comma, a change of the kind of
    # character, near the middle; never inside a word; else the nearest to the
    # middle that does not put ー or a small kana at the head of a line nor cut
    # a katakana or Latin word ('' : no such place, draw_centred tries a
    # smaller size).
    for text, want in [('真夏日和遊覧船、静寂港町スケッチ帖', '真夏日和遊覧船、'),
                       ('眠れる図書館はローカル線の旅を夢見る', '眠れる図書館は'),
                       ('魔法少女、あるいは忙しい日々のスケッチ集', '魔法少女、あるいは'),
                       ('スーパーウルトラハイパーミラクルロマンス', ''),
                       ('ABCDEFGHIJKLMNOPQRSTUVWXYZABCDEFGHIJ', ''),
                       ('あいうえおかきくけこーしすせそたちつてと', 'あいうえおかきくけこー'),
                       ('あいうえおかきくけこっしすせそたちつてと', 'あいうえおかきくけこっ'),
                       ('東京特許許可局長期休暇申請書類一式控', '東京特許許可局長期'),
                       ('ギルド受付嬢アイリスの冒険日誌です', 'ギルド受付嬢アイリスの')]:
        p = subprocess.run([str(exe), '--split', text, '32', '468'], capture_output=True, env=env, timeout=60)
        require(p.returncode == 0 and not p.stderr.strip(), f'--split {text}: {p.stderr.decode(errors="replace")}')
        r = json.loads(p.stdout)
        require(r['lines'] == 2 and text[:r['at']] == want and (r['cut'] == 0) == (want == ''),
                f'title {text}: cut as {text[:r["at"]]!r}, want {want!r}')
    # The readers' test data: generic checks at two sizes.
    others = [DATA / n for n in ('markdown.md', 'critic.md', 'aozora.txt', 'front.txt', 'front_title.txt',
                                 'front_noheading.txt', 'yaml.md', 'yaml_list.md', 'headings.md')]
    others += [kakuyomu_zip(data), DATA / 'diary' / 'Pomera_memo']
    for book in others:
        for d in harness_run(exe, book, font, work, geom_args([16, 24]) + ['--lines', '--draw', 3], env):
            total += check_geometry(book.name, d)
    aoz = harness_run(exe, DATA / 'aozora.txt', font, work, ['--geom', 20, 'v'], env)[0]
    require([p[0] for p in aoz['pages']][:4] == ['cover', 'blank', 'title', 'text'], f'aozora.txt: {aoz["pages"][:4]}')
    return total


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build', type=Path, required=True)
    ap.add_argument('--font', type=Path, required=True)
    ap.add_argument('--art', type=Path, default=next((d for d in (ROOT / 'book' / 'art', ROOT / 'data' / 'book' / 'art') if d.is_dir()),
                                                       ROOT / 'book' / 'art'))  # data/book/art: the public tree
    ap.add_argument('--no-sanitize', action='store_true')
    args = ap.parse_args()
    if not args.font.is_file():
        print(f'FAIL: the font {args.font} is not there (pass --font; the checks do not skip)', file=sys.stderr)
        return 1
    if not (args.art / 'page_plain_left.rgba').is_file():
        print(f'FAIL: no pictures in {args.art} (run tools/gen_book_art.py)', file=sys.stderr)
        return 1
    build = args.build.resolve()
    (build / 'tmp').mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, TMPDIR=str(build / 'tmp'))
    runs = [(build, 'CFLAGS=-Werror', None, 'plain')]
    if not args.no_sanitize:
        runs.append((build / 'asan-layout', 'CFLAGS=-Werror -O1 -g -DBOOK_FONT_CACHE_MAX=8 ' + SANITIZE, 'LDFLAGS=' + SANITIZE,
                     'asan'))
    try:
        for target, cflags, ldflags, label in runs:
            command = ['make', '-s', '-C', str(ROOT), 'book-layout-harness', cflags, 'BUILD=' + str(target)]
            subprocess.run(command + ([ldflags] if ldflags else []), check=True, env=env, stdout=subprocess.DEVNULL)
            lines = run_all(target / 'book-layout-harness', args.font.resolve(), args.art.resolve(), build, label)
            print(f'PASS book-layout {label}: {lines} lines checked')
    except (Failure, OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired, json.JSONDecodeError) as error:
        print(f'FAIL: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
