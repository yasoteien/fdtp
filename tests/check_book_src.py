#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""The book mode's reader (src/book_src.c, src/book_md.c; docs/FDTP_装丁本_設計.md 3):
check_book_src.py [--build DIR] [--no-sanitize] [--works ZIP TXT]

Links tests/book_src_harness.c with book_src, book_md, novel_doc, jis,
zipfile and i18n only (not the rest of FDTP), with AddressSanitizer and
UBSan unless --no-sanitize, and checks the blocks it reads from the short
texts in tests/data/book/: Markdown, YAML front matter, Aozora Bunko notes,
CriticMarkup, the posting sites' front matter (UTF-8 with BOM and CRLF, and
Shift_JIS), a Kakuyomu export zip made here from tests/data/book/kakuyomu/,
and diaries made here from tests/data/book/diary/ (BOM, CRLF, an empty month,
no diary at all).

--works ZIP TXT (or FDTP_BOOK_WORKS_ZIP / FDTP_BOOK_WORKS_TXT) also opens a
real Kakuyomu zip and a real text and prints what was read; nothing from
them is written outside DIR.
"""
import argparse
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parent.parent
TESTS = ROOT / 'tests'
DATA = TESTS / 'data' / 'book'
K = {'title': 0, 'author': 1, 'blurb': 2, 'chapter': 3, 'episode': 4, 'para': 5, 'scene': 6, 'quote': 7,
     'image': 8, 'footnote': 9, 'pagebreak': 10, 'meta': 11}
ST_BOLD, ST_DOT, ST_INS, ST_DEL, ST_TCY = 1, 2, 4, 8, 16
IMG_INLINE, IMG_SPREAD = 0, 1


class Failure(Exception):
    pass


def require(cond, msg):
    if not cond:
        raise Failure(msg)


def build(directory, sanitize):
    directory.mkdir(parents=True, exist_ok=True)
    (directory / 'tmp').mkdir(exist_ok=True)
    env = dict(os.environ, TMPDIR=str(directory / 'tmp'))
    subprocess.run(['make', '-s', '-C', str(ROOT), f'BUILD={directory}', str(directory / 'i18n_en.inc'),
                    str(directory / 'jis0208.inc')], check=True, env=env)
    flags = ['-std=c11', '-D_DEFAULT_SOURCE', '-D_FILE_OFFSET_BITS=64', '-Wall', '-Wextra', '-Werror']
    flags += ['-O1', '-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer'] if sanitize else ['-O2']
    sources = [ROOT / 'src' / f'{n}.c' for n in ('book_src', 'book_md', 'novel_doc', 'jis', 'zipfile', 'i18n')]
    exe = directory / 'book-src-harness'
    cc = shlex.split(os.environ.get('CC', 'cc'))
    subprocess.run(cc + flags + ['-I' + str(ROOT / 'src'), '-I' + str(directory)] + [str(s) for s in sources] +
                   [str(TESTS / 'book_src_harness.c'), '-lz', '-o', str(exe)] +
                   (['-fsanitize=address,undefined'] if sanitize else []), check=True, env=env)
    return exe


class Harness:
    def __init__(self, exe):
        self.exe = exe

    def run(self, path, *args, ok=True, env=None):
        p = subprocess.run([str(self.exe), str(path)] + [str(a) for a in args], capture_output=True,
                           env=dict(os.environ, **(env or {})))
        require(not p.stderr.strip(), f'{path}: stderr: {p.stderr.decode(errors="replace")[:2000]}')
        out = json.loads(p.stdout.decode('utf-8'))
        if ok:
            require(p.returncode == 0 and 'error' not in out, f'{path}: {out.get("error")}')
        return out


def kinds(book):
    return [b['k'] for b in book['blocks']]


def texts(book, kind):
    return [b['text'] for b in book['blocks'] if b['k'] == kind]


def styled(block, mask):
    """The characters of block whose style has mask."""
    t = block['text']
    out = ''
    for start, n, m in block['style']:
        if m & mask:
            out += t[start:start + n]
    return out


def find(book, kind, text):
    for b in book['blocks']:
        if b['k'] == kind and b['text'] == text:
            return b
    raise Failure(f'no {kind} {text!r}')


def crlf_bom(text, bom=True):
    return (b'\xef\xbb\xbf' if bom else b'') + text.replace('\n', '\r\n').encode('utf-8')


# ---- the checks ----------------------------------------------------------------------
def check_markdown(h, work):
    b = h.run(DATA / 'markdown.md')
    require(b['source'] == 0 and b['title'] == '灯台守の手紙' and b['cover_path'] is None, 'markdown: title')
    require(texts(b, 'title') == ['灯台守の手紙'], 'markdown: # without a space is the title')
    require(texts(b, 'chapter') == ['第一章　霧の港'] and texts(b, 'episode') == ['一　朝'], 'markdown: ## and ###')
    p = find(b, 'para', '　太字の朝と傍点の霧と下線の傍点が並ぶ。')
    require(styled(p, ST_BOLD) == '太字の朝' and styled(p, ST_DOT) == '傍点の霧下線の傍点', f'markdown: emphasis {p}')
    p = find(b, 'para', '　地の文の 5 * 3 = 15 と a_b_c と * 星 * はそのまま。')
    require(not p['style'], 'markdown: * and _ in plain text are kept')
    p = find(b, 'para', '　太字で傍点も読む。')
    require(styled(p, ST_BOLD) == '太字で傍点' and styled(p, ST_DOT) == '太字で傍点', 'markdown: ***')
    find(b, 'para', '　ルビは｜灯台《とうだい》のまま残す。')
    find(b, 'para', '　逃がした *星* も残す。')
    find(b, 'para', '　注の参照[^1]は本文に残る。')
    require(kinds(b).count('scene') == 3, 'markdown: ---, *** and ___ are scene breaks')
    q = texts(b, 'quote')
    require(q == ['引用の段落。強い言葉。', '引用の二行目。'], f'markdown: quotes {q}')
    imgs = [x for x in b['blocks'] if x['k'] == 'image']
    require(len(imgs) == 2, 'markdown: images alone on a line')
    require(imgs[0]['path'] == str(DATA / 'img' / 'lighthouse.png') and imgs[0]['caption'] == '灯台の絵' and
            imgs[0]['role'] == IMG_INLINE, f'markdown: image 1 {imgs[0]}')
    require(imgs[1]['path'] == str(DATA / 'img' / 'sea wide.png') and imgs[1]['role'] == IMG_SPREAD, f'markdown: image 2 {imgs[1]}')
    find(b, 'para', '　文中の ![絵](x.png) は字のまま。')
    metas = texts(b, 'meta')
    require(metas == ['一行のメモ', '複数行の\nメモ', '行の中のメモ'], f'markdown: comments {metas}')
    find(b, 'para', '　メモの後の続き。')
    find(b, 'para', '####四つは字のまま')
    find(b, 'para', '<!-- 閉じないメモは字のまま')
    notes = [x for x in b['blocks'] if x['k'] == 'footnote']
    require(kinds(b)[-2:] == ['footnote', 'footnote'], 'markdown: footnotes at the end')
    require([(n['caption'], n['text']) for n in notes] == [('1', '注の文は本の終わりへ。'), ('注2', '二つ目の注。')],
            f'markdown: footnotes {notes}')
    require(styled(notes[0], ST_BOLD) == '本の終わり', 'markdown: marks in footnotes')
    # One line one paragraph; the empty lines stay; a line of comments only is no paragraph.
    lines = (DATA / 'markdown.md').read_text().split('\n')
    require(find(b, 'title', '灯台守の手紙')['line'] == 1 and find(b, 'para', '　最後の段落。')['line'] == lines.index('　最後の段落。') + 1,
            'markdown: source lines')
    require(not any(x['k'] == 'para' and x['line'] == 2 for x in b['blocks']), 'markdown: a comment line is no paragraph')
    require(sum(1 for x in b['blocks'] if x['k'] == 'para' and x['text'] == '') == 6, 'markdown: empty lines')
    print('ok markdown')


def check_yaml(h):
    b = h.run(DATA / 'yaml.md')
    require(b['title'] == '冒頭の題' and b['author'] == '冒頭の作者', f'yaml: title and author win {b["title"]} {b["author"]}')
    require(b['cover_path'] == str(DATA / 'img' / 'cover.png'), f'yaml: cover {b["cover_path"]}')
    require(b['blocks'][0]['k'] == 'meta' and b['blocks'][0]['text'] == 'yaml\nlang: ja\nkeywords:\n  - 灯台\n  - 霧',
            f'yaml: the other keys {b["blocks"][0]}')
    require(kinds(b) == ['meta', 'title', 'chapter', 'para', 'scene', 'para'], f'yaml: blocks {kinds(b)}')
    require(find(b, 'title', '本文の題')['line'] == 10, 'yaml: lines after the YAML')
    # Without the YAML the # title is the book's title (markdown.md), and a
    # --- that is not on the first line is a scene break (above).
    l = h.run(DATA / 'yaml_list.md')
    require(l['title'] == '一覧の作者の本' and l['author'] is None and
            l['blocks'][0]['text'] == 'yaml\nauthor:\n  - 一人目\n  - 二人目', f'yaml: a list value is kept {l["blocks"][0]}')
    print('ok yaml')


def check_headings(h, work):
    b = h.run(DATA / 'headings.md')
    require([(x['k'], x['text']) for x in b['blocks']] ==
            [('title', '空白のある題'), ('chapter', '空白のある章'), ('episode', 'タブの後の話'), ('para', '#'),
             ('para', '## '), ('title', '題#')], f'headings: {[(x["k"], x["text"]) for x in b["blocks"]]}')
    require(b['title'] == '空白のある題', 'headings: the first # is the title')
    # The front matter without a ## after it is ordinary text; 【あらすじ】 ends at a # line.
    n = h.run(DATA / 'front_noheading.txt')
    require(kinds(n) == ['para'] * 6 and n['title'] is None and texts(n, 'para')[0] == '【作品タイトル】', f'front: no ## {kinds(n)}')
    t = h.run(DATA / 'front_title.txt')
    require(kinds(t) == ['blurb', 'title', 'para', 'chapter', 'para'] and texts(t, 'blurb') == ['　紹介の一行。'],
            f'front: 【あらすじ】 ends at # {kinds(t)}')
    # Not text at all: read without crashing (the sanitizers watch).
    bin_ = work / 'binary.dat'
    bin_.write_bytes(bytes(range(256)) * 64 + b'\0\xff\xfe' * 100)
    require(h.run(bin_, '--detect')['detect'] == 0, 'binary: detect')
    h.run(bin_)
    print('ok headings, front matter edges, binary')


def check_aozora(h, work):
    b = h.run(DATA / 'aozora.txt')
    require(kinds(b) == ['para', 'pagebreak', 'para', 'para', 'para', 'para', 'para', 'para', 'para'], f'aozora: {kinds(b)}')
    ind = {x['text']: x['indent'] for x in b['blocks'] if x['k'] == 'para'}
    require(ind['　字下げの中の段落。'] == 2 and ind['一行だけ三字下げ。'] == 3 and ind['　字下げの外。'] == 0 and
            ind['　十二字。'] == 12, f'aozora: indents {ind}')
    require(styled(find(b, 'para', '　霧の港を見た。'), ST_DOT) == '霧の港', 'aozora: 傍点')
    require(styled(find(b, 'para', '　昭和20年の夏。'), ST_TCY) == '20', 'aozora: 縦中横')
    find(b, 'para', '　知らない注記は消える。')
    # The same text in Shift_JIS and in EUC-JP.
    text = (DATA / 'aozora.txt').read_text()
    for enc in ('shift_jis', 'euc_jp'):
        p = work / f'aozora_{enc}.txt'
        p.write_bytes(text.replace('\n', '\r\n').encode(enc))
        c = h.run(p)
        require([(x['k'], x['text'], x['style'], x['indent']) for x in c['blocks']] ==
                [(x['k'], x['text'], x['style'], x['indent']) for x in b['blocks']], f'aozora: {enc}')
    print('ok aozora (UTF-8, Shift_JIS, EUC-JP)')


def check_critic(h):
    b = h.run(DATA / 'critic.md')
    p = find(b, 'para', '　朱入れを足した文と消した文。')
    require(styled(p, ST_INS) == 'を足した' and styled(p, ST_DEL) == '消した', 'critic: {++ ++} {-- --}')
    require(kinds(b)[1:3] == ['para', 'meta'] and b['blocks'][2]['text'] == 'ここは直す', 'critic: {>> <<} after its paragraph')
    p = find(b, 'para', '　太字の挿入も読む。')
    require(styled(p, ST_INS) == '太字の挿入' and styled(p, ST_BOLD) == '太字の挿入', 'critic: marks inside')
    find(b, 'para', '　閉じない{++挿入は字のまま。')
    print('ok critic')


def check_front(h, work):
    p = work / 'front.txt'
    p.write_bytes(crlf_bom((DATA / 'front.txt').read_text()))
    b = h.run(p)
    require(b['title'] == '霧の港の物語' and b['author'] == '試しの作者', 'front: title and author')
    require(kinds(b) == ['meta', 'title', 'author', 'blurb', 'blurb', 'blurb', 'chapter', 'para'], f'front: {kinds(b)}')
    require(texts(b, 'blurb') == ['　霧の港で灯台守が手紙を書く。', '', '　二段目のあらすじ。'], 'front: blurb')
    require(texts(b, 'meta') == ['タイトル＆あらすじ'], 'front: the label line')
    print('ok front matter (BOM, CRLF)')


def make_kakuyomu(work, name='kakuyomu.zip', drop=()):
    z = work / name
    with zipfile.ZipFile(z, 'w', zipfile.ZIP_DEFLATED) as f:
        for src in sorted((DATA / 'kakuyomu').iterdir()):
            if src.name in drop:
                continue
            f.writestr(src.name, crlf_bom(src.read_text(), bom=False))
    return z


def check_kakuyomu(h, work):
    z = make_kakuyomu(work)
    require(h.run(z, '--detect')['detect'] == 1, 'kakuyomu: detect')
    b = h.run(z)
    require(b['source'] == 1 and b['title'] == '霧の港の物語' and b['author'] == '試しの作者', 'kakuyomu: title, author (@ removed)')
    require(b['catch_copy'] == '灯台の光は手紙になる' and b['has_color'] == 1 and b['color'] == 0x1A2B3C, 'kakuyomu: catch copy, colour')
    require(texts(b, 'blurb') == ['　一行目の紹介。', '', '　三行目の紹介。'], f'kakuyomu: 紹介文（3行） {texts(b, "blurb")}')
    require(texts(b, 'chapter') == ['第一章　霧', '第二章　光'], f'kakuyomu: chapters (the drafts-only one left out) {texts(b, "chapter")}')
    require(texts(b, 'episode') == ['第1話　朝の霧', '第3話　灯台の光', '第5話　目次に無い話'], f'kakuyomu: episodes {texts(b, "episode")}')
    metas = texts(b, 'meta')
    require(metas[0].startswith('kakuyomu:about\n【タイトル】\n霧の港の物語\n') and '【未知の項目】\nなにか' in metas[0] and
            metas[0].endswith('§ 下書きだけの章\n  4. 第4話　未公開'), f'kakuyomu: about meta {metas[0]!r}')
    require(metas[1] == 'kakuyomu:episode file=episode_0001.txt\n【タイトル】\n第1話　朝の霧\n\n【公開状態】\n公開済\n\n'
            '【公開日時】\n2026-01-02 03:04:05（+09:00）\n\n【文字数】\n20文字', f'kakuyomu: episode meta {metas[1]!r}')
    ep1 = [x for x in b['blocks'] if x['file'] == 1]
    require([(x['k'], x['text']) for x in ep1 if x['k'] == 'para'] ==
            [('para', '　霧の朝。'), ('para', ''), ('para', '【見出しのような本文の行】')], f'kakuyomu: 本文（3行） {ep1}')
    require(find(b, 'para', '　霧の朝。')['line'] == 14, 'kakuyomu: body lines')
    require(texts(b, 'para')[-3:] == ['　光の一行目。', '　光の二行目。', '　目次に無い。'], 'kakuyomu: N lines that do not fit')
    require(b['blocks'][-1]['k'] == 'footnote' and b['blocks'][-1]['caption'] == 'a' and b['blocks'][-1]['file'] == 3,
            'kakuyomu: footnotes at the end of the book, after the last episode')
    require(not any(x['draft'] for x in b['blocks']), 'kakuyomu: no drafts')
    d = h.run(z, '--drafts')
    require(texts(d, 'episode') == ['第1話　朝の霧', '第2話　下書きの話', '第3話　灯台の光', '第4話　未公開',
                                    '第5話　目次に無い話'], 'kakuyomu: --drafts')
    require(texts(d, 'chapter') == ['第一章　霧', '第二章　光', '下書きだけの章'], 'kakuyomu: --drafts chapters')
    require(all(x['draft'] == 1 for x in d['blocks'] if x['file'] in (2, 4)) and
            all(x['draft'] == 0 for x in d['blocks'] if x['file'] in (1, 3, 5)), 'kakuyomu: draft marks')
    # No table of contents: the episodes in number order.
    about = (DATA / 'kakuyomu' / 'about.txt').read_text().split('【目次】')[0]
    z2 = work / 'kakuyomu_notoc.zip'
    with zipfile.ZipFile(z2, 'w') as f:
        f.writestr('about.txt', about)
        for n in (3, 1):
            f.writestr(f'episode_{n:04d}.txt', (DATA / 'kakuyomu' / f'episode_{n:04d}.txt').read_text())
    c = h.run(z2)
    require(texts(c, 'episode') == ['第1話　朝の霧', '第3話　灯台の光'] and not texts(c, 'chapter'), 'kakuyomu: without 目次')
    # A zip that is not Kakuyomu's.
    z3 = work / 'other.zip'
    with zipfile.ZipFile(z3, 'w') as f:
        f.writestr('readme.txt', 'x')
    require(h.run(z3, '--detect')['detect'] == -1, 'other zip: detect -1')
    e = h.run(z3, ok=False)
    require('error' in e and e['error'], 'other zip: an error message')
    # The Markdown form of the zip keeps the colour in its memo.
    md = work / 'from_zip.md'
    md.write_text('#霧の港の物語\n<!-- ' + metas[0] + '\n-->\n##第一章\n')
    m = h.run(md)
    require(m['has_color'] == 1 and m['color'] == 0x1A2B3C and m['catch_copy'] == '灯台の光は手紙になる' and
            m['author'] == '試しの作者', 'markdown: <!-- kakuyomu:about --> is read')
    # The memo in the form of the requirements ("項目: 値").
    md2 = work / 'memo_colon.md'
    md2.write_text('#霧の港の物語\n<!-- kakuyomu:about\n作者名: 試しの作者（@test_writer）\nイメージカラー: #EE2323\n'
                   'キャッチコピー: 港の光\n-->\n##第一章\n###第1話　朝\n'
                   '<!-- kakuyomu:episode file=episode_0001.txt 公開日時=2026-01-02 03:04:05（+09:00） 文字数=20文字 -->\n　本文。\n')
    m2 = h.run(md2)
    require(m2['has_color'] == 1 and m2['color'] == 0xEE2323 and m2['author'] == '試しの作者' and m2['catch_copy'] == '港の光',
            f'markdown: the "項目: 値" memo {m2["author"]} {m2["color"]}')
    print('ok kakuyomu')


def make_diary(work):
    root = work / 'diary' / 'Pomera_memo'
    if root.exists():
        shutil.rmtree(root)
    for src in (DATA / 'diary' / 'Pomera_memo').rglob('*.txt'):
        dst = root / src.relative_to(DATA / 'diary' / 'Pomera_memo')
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_bytes(crlf_bom(src.read_text()))
    (root / '202208').mkdir()                         # an empty month
    (root / '202612' / '._20261210.txt').write_bytes(b'\0\0')  # macOS resource fork
    (root / '202612' / '20261220.TXT').write_bytes(crlf_bom('　大文字の名前。\n'))
    (root / '202612' / '20261225.txt').mkdir()        # a directory, not a day
    return root


def check_diary(h, work):
    root = make_diary(work)
    require(h.run(root, '--detect')['detect'] == 2 and h.run(root / '202612', '--detect')['detect'] == 2, 'diary: detect')
    require(h.run(root, '--years')['years'] == [2026, 2024], 'diary: years (empty months and bad dates not counted)')
    b = h.run(root, '--find', 2026, 12, 17, '--find', 2026, 12, 18, '--find', 2027, 1, 1, '--find', 2026, 1, 1)
    require(b['source'] == 2 and b['year'] == 2026 and b['title'] == '2026 年の日記', 'diary: the latest year')
    require(texts(b, 'title') == ['2026 年の日記'] and texts(b, 'chapter') == ['12 月'], 'diary: title, months')
    require(texts(b, 'episode') == ['12 月 1 日（火）', '12 月 17 日（木）', '12 月 20 日（日）', '12 月 31 日（木）'],
            f'diary: days with weekdays {texts(b, "episode")}')
    lazy = [x for x in b['blocks'] if x['k'] == 'para']
    require(len(lazy) == 4 and all(x['text'] is None and x['path'] for x in lazy), 'diary: lazy days')
    f = b['finds']
    require(f[0]['exact'] == 1 and f[0]['text'] == '12 月 17 日（木）', 'diary: find the day')
    require(f[1]['exact'] == 0 and f[1]['text'] == '12 月 20 日（日）', 'diary: find the next day after')
    require(f[2]['exact'] == 0 and f[2]['text'] == '12 月 31 日（木）', 'diary: find the day before when none after')
    require(f[3]['exact'] == 0 and f[3]['text'] == '12 月 1 日（火）', 'diary: find from before the year')
    l = h.run(root, '--load-all')
    require(l['load_fail'] == 0, 'diary: load')
    paras = [(x['text'], x['line']) for x in l['blocks'] if x['k'] == 'para']
    require(paras == [('', 1), ('　木曜日の日記。', 1), ('', 2), ('　二段目。', 3), ('　大文字の名前。', 1),
                      ('　月末。', 1)], f'diary: loaded lines {paras}')
    require(all(x['path'] for x in l['blocks'] if x['k'] == 'para'), 'diary: loaded lines keep their file')
    # Finding a day after the days were loaded (indices moved).
    idx = [i for i, x in enumerate(l['blocks']) if x['k'] == 'episode']
    l2 = h.run(root, '--load-all', '--find', 2026, 12, 31)
    require(l2['finds'][0]['text'] == '12 月 31 日（木）' and l2['finds'][0]['index'] == len(l2['blocks']) - 2,
            'diary: find after loading (indices moved)')
    require(idx[-1] == len(l['blocks']) - 2, 'diary: the last day moved by the loaded lines')
    y = h.run(root, '--year', 2024, '--load-all')
    require(texts(y, 'episode') == ['2 月 29 日（木）'] and texts(y, 'para') == ['　閏日の日記。'], 'diary: 2024-02-29 is Thursday')
    m = h.run(root / '202402')
    require(m['year'] == 2024, 'diary: a month directory opens its year')
    e = h.run(root, '--year', 2025)
    require(texts(e, 'episode') == [] and len(texts(e, 'para')) == 1 and e['title'] == '2025 年の日記', 'diary: a year without days')
    en = h.run(root, env={'FDTP_LANGUAGE': 'en'})
    require(en['title'] == 'Diary 2026' and texts(en, 'episode')[1] == '12/17 (Thu)', f'diary: English {texts(en, "episode")}')
    # No diary written: no Pomera_memo, an empty one, only empty months.
    guide = 'まだ日記がありません。ポメラ本体のツール → カレンダーで書くと、ここに 1 年ごとの本になって並びます'
    none = work / 'nodiary'
    if none.exists():
        shutil.rmtree(none)
    none.mkdir()
    cases = [none / 'Pomera_memo']
    (none / 'empty' / 'Pomera_memo').mkdir(parents=True)
    cases.append(none / 'empty' / 'Pomera_memo')
    for ym in ('202208', '202301'):
        (none / 'months' / 'Pomera_memo' / ym).mkdir(parents=True)
    (none / 'months' / 'Pomera_memo' / '202301' / 'memo.txt').write_text('x')
    cases.append(none / 'months' / 'Pomera_memo')
    for c in cases:
        require(h.run(c, '--detect')['detect'] == 2 and h.run(c, '--years')['years'] == [], f'no diary: {c}')
        b = h.run(c, '--find', 2026, 12, 17, '--load-all')
        require(kinds(b) == ['title', 'para'] and texts(b, 'para') == [guide] and b['title'].endswith(' 年の日記') and
                b['finds'][0]['index'] == -1 and b['load_fail'] == 0, f'no diary: {c} {b}')
    print('ok diary (and no diary: missing, empty, empty months)')


def chars(s):
    return sum(1 for ch in s if not ch.isspace())


def check_works(h, zpath, tpath):
    """The user's own works, read only; prints what the book holds."""
    for path in (zpath, tpath):
        b = h.run(path, '--summary')
        c, n = b['count'], b['chars']
        body = n['para'] + n['quote']
        visible = sum(v for k, v in c.items() if k not in ('image', 'meta'))
        print(f'work {Path(path).suffix}: title={b["title"]} author={b["author"]} chapters={c["chapter"]} '
              f'episodes={c["episode"]} body_chars={body} all_chars={sum(n[k] for k in n if k != "meta")} '
              f'blocks={b["n"]} blocks_without_image_meta={visible} ms={b["ms"]}')
    # The same counts from the sources in Python.
    with zipfile.ZipFile(zpath) as z:
        body = 0
        for name in sorted(z.namelist()):
            if not name.startswith('episode_'):
                continue
            lines = z.read(name).decode('utf-8').splitlines()
            for i, l in enumerate(lines):
                if l.startswith('【本文（'):
                    k = int(l[4:l.index('行')])
                    body += sum(chars(x) for x in lines[i + 1:i + 1 + k])
    b = h.run(zpath, '--summary')
    require(b['chars']['para'] == body, f'works zip: body {b["chars"]["para"]} != {body}')
    require(b['count']['chapter'] == 8 and b['count']['episode'] == 41, 'works zip: 8 chapters, 41 episodes')
    total = chars(Path(tpath).read_bytes().decode('utf-8-sig'))
    t = h.run(tpath, '--summary')
    # Marks that the reader removes: # ## and the three 【】 headings of the front matter.
    removed = 1 + 2 * t['count']['chapter'] + chars('【作品タイトル】【ペンネーム】【あらすじ】')
    got = sum(t['chars'].values())
    require(got + removed == total, f'works txt: {got} + {removed} != {total}')
    print(f'ok works: zip body {body} chars (Python agrees); txt {got} + {removed} marks = {total} (Python)')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--build', default=str(ROOT / 'build' / 'book-src-check'))
    ap.add_argument('--no-sanitize', action='store_true')
    ap.add_argument('--works', nargs=2, metavar=('ZIP', 'TXT'))
    args = ap.parse_args()
    directory = Path(args.build).resolve()
    exe = build(directory, not args.no_sanitize)
    work = directory / 'data'
    work.mkdir(parents=True, exist_ok=True)
    h = Harness(exe)
    try:
        check_markdown(h, work)
        check_yaml(h)
        check_headings(h, work)
        check_aozora(h, work)
        check_critic(h)
        check_front(h, work)
        check_kakuyomu(h, work)
        check_diary(h, work)
        works = args.works or (os.environ.get('FDTP_BOOK_WORKS_ZIP'), os.environ.get('FDTP_BOOK_WORKS_TXT'))
        if all(works):
            check_works(h, *works)
    except Failure as e:
        print(f'FAIL: {e}', file=sys.stderr)
        return 1
    print('all ok')
    return 0


if __name__ == '__main__':
    sys.exit(main())
