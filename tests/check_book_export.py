#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""The book mode's exports (src/book_export.c; docs/FDTP_装丁本_設計.md 8):
check_book_export.py [--build DIR] [--no-sanitize] [--works ZIP]

Links tests/book_export_harness.c with book_export, book_src, book_md,
novel_doc, novel_format, novel_docx, novel_ruby, statefile, jis, zipfile and
i18n only, with AddressSanitizer and UBSan unless --no-sanitize, and checks:

  - the Markdown round trip: a book written as Markdown and opened again
    (book_open) has the same blocks (kind, text, style, indent, picture,
    caption) but the memos and the author's block, the same title, author
    and cover colour; for the Kakuyomu zip of tests/data/book/kakuyomu (with
    and without the drafts), a zip of awkward lines written here (marks
    that must stay text, CriticMarkup, ruby, a scene break), a diary made
    from tests/data/book/diary, and every Markdown text of tests/data/book
    (their synopsis, which only Kakuyomu's memo carries, left out)
  - the memos: about.txt as it is, one line per episode with its fields
  - the manuscript for Word: headings as lines (not indented by the
    publisher format), the scene break kept as an empty line with and
    without the format, no memo, author or synopsis, ruby notation kept,
    the notes last; the .docx's paragraphs (word/document.xml)
  - where the exports go (a zip without .zip, a diary with its year), and
    that the source is never the destination

--works ZIP (or FDTP_BOOK_WORKS_ZIP) also exports a real Kakuyomu zip:
it is copied into DIR first (the exports go beside it) and only counts are
printed; nothing is written outside DIR.
"""
import argparse
import json
import os
from pathlib import Path
import re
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
    names = ('book_export', 'book_src', 'book_md', 'novel_doc', 'novel_format', 'novel_docx', 'novel_ruby', 'statefile',
             'jis', 'zipfile', 'i18n')
    exe = directory / 'book-export-harness'
    cc = shlex.split(os.environ.get('CC', 'cc'))
    subprocess.run(cc + flags + ['-I' + str(ROOT / 'src'), '-I' + str(directory)] + [str(ROOT / 'src' / f'{n}.c') for n in names] +
                   [str(TESTS / 'book_export_harness.c'), '-lz', '-o', str(exe)] +
                   (['-fsanitize=address,undefined'] if sanitize else []), check=True, env=env)
    return exe


class Harness:
    def __init__(self, exe):
        self.exe = exe

    def run(self, src, *args, ok=True):
        p = subprocess.run([str(self.exe), str(src)] + [str(a) for a in args], capture_output=True)
        require(not p.stderr.strip(), f'{src} {args}: stderr: {p.stderr.decode(errors="replace")[:2000]}')
        out = json.loads(p.stdout.decode('utf-8'))
        if ok:
            require(p.returncode == 0 and not out.get('error'), f'{src} {args}: {out.get("error")}')
        return out

    def dump(self, src, *args):
        return self.run(src, '--dump', *args)


def body(book, drop=(K['meta'], K['author'])):
    """The blocks a reader sees: (kind, text, style, indent, role, caption, picture path)."""
    return [(b[0], b[1], b[2], b[3], b[4] if b[0] == K['image'] else 0, b[5], b[6] if b[0] == K['image'] else '')
            for b in book['blocks'] if b[0] not in drop]


def diff(a, b):
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            return f'block {i}: {x!r} != {y!r}'
    return f'{len(a)} blocks != {len(b)}'


def round_trip(h, src, out, tag, drop=(K['meta'], K['author']), args=()):
    before = h.dump(src, *args)
    r = h.run(src, '--md', out, *args)
    require(r['ok'] == 1, f'{tag}: written')
    after = h.dump(out)
    a, b = body(before, drop), body(after, drop)
    require(a == b, f'{tag}: the blocks differ after the round trip: {diff(a, b)}')
    for key in ('title', 'author', 'has_color', 'color', 'cover'):
        require(before[key] == after[key], f'{tag}: {key} {before[key]!r} != {after[key]!r}')
    return before, after


def make_zip(directory, name, files):
    z = directory / name
    with zipfile.ZipFile(z, 'w', zipfile.ZIP_DEFLATED) as f:
        for n, text in files.items():
            f.writestr(n, text.replace('\n', '\r\n'))
    return z


def episode(title, lines, state='公開済'):
    return (f'【タイトル】\n{title}\n\n【公開状態】\n{state}\n\n【公開日時】\n2026-01-02 03:04:05（+09:00）\n\n'
            f'【文字数】\n1,234文字\n\n【本文（{len(lines)}行）】\n' + '\n'.join(lines) + '\n')


AWKWARD = [
    r'\# 見出しではない行',
    r'\> 引用ではない行',
    r'\--- は区切りではない',
    r'　\- - -',
    r'a \*星\* b と 5 \* 3 = 15',
    'x_y_z と snake_case_name',
    r'<\!-- コメントではない -->',
    r'\{++ 朱ではない ++}',
    r'\![絵ではない](x.png)',
    r'\[^9]: 注ではない',
    r'C:\\path\\to と \\ 一つ',
    '**太字** と *傍点* と _下線の傍点_',
    '{++足した++}と{--消した--}',
    '｜漢字《かんじ》と山《やま》と《《傍点》》',
    '***',
    '　場面転換の後。',
    '',
    '空行の後の段落。',
    '`code` と ** 開かない',
    'ハッシュ#が途中の行 #',
]


def check_round_trips(h, w):
    kk = make_zip(w, 'kk.zip', {p.name: p.read_text(encoding='utf-8') for p in sorted((DATA / 'kakuyomu').iterdir())})
    before, after = round_trip(h, kk, w / 'kk-out.md', 'kakuyomu')
    require(any(b[0] == K['blurb'] for b in before['blocks']), 'kakuyomu: the zip has a synopsis')
    require(before['has_color'] == 1, 'kakuyomu: the colour from about.txt')
    round_trip(h, kk, w / 'kk-drafts.md', 'kakuyomu with drafts', args=('--drafts',))
    text = (w / 'kk-out.md').read_text(encoding='utf-8')
    require(text.startswith('---\ntitle: "霧の港の物語"\nauthor: "試しの作者"\n---\n# 霧の港の物語\n<!-- kakuyomu:about\n【タイトル】\n'),
            f'kakuyomu: the front matter, the title, the about memo {text[:160]!r}')
    require('\n-->\n## 第一章　霧\n### 第1話　朝の霧\n<!-- kakuyomu:episode file=episode_0001.txt 公開状態=公開済 '
            '公開日時=2026-01-02 03:04:05（+09:00） 文字数=20文字 -->\n' in text, 'kakuyomu: the episode memo, one line')
    require('\n\n\n' not in text and '\n\n#' not in text, 'kakuyomu: no empty line added')
    about = (DATA / 'kakuyomu' / 'about.txt').read_text(encoding='utf-8').replace('\r\n', '\n').strip('\n')
    require(about in text, 'kakuyomu: about.txt as it is in the memo')
    # Awkward lines in a zip of their own.
    aw = make_zip(w, 'awkward.zip', {
        'about.txt': '【タイトル】\n記号の本\n\n【作者名】\n試し（@t）\n\n【紹介文（1行）】\n紹介。\n\n【目次】\n§ 章\n  1. 第1話\n',
        'episode_0001.txt': episode('第1話　記号の *話*', AWKWARD)})
    before, after = round_trip(h, aw, w / 'awkward.md', 'awkward')
    kinds = [b[0] for b in before['blocks']]
    require(kinds.count(K['scene']) == 1 and kinds.count(K['para']) == len(AWKWARD) - 1,
            f'awkward: one scene break, the rest paragraphs {kinds}')
    styles = {b[1]: b[2] for b in before['blocks'] if b[0] == K['para']}
    require('1' in styles['太字 と 傍点 と 下線の傍点'] and '2' in styles['太字 と 傍点 と 下線の傍点'],
            'awkward: bold and emphasis read')
    require('4' in styles['足したと消した'] and '8' in styles['足したと消した'], 'awkward: CriticMarkup read')
    lit = [b[1] for b in after['blocks'] if b[0] == K['para']]
    for want in ('# 見出しではない行', '> 引用ではない行', 'a *星* b と 5 * 3 = 15', '<!-- コメントではない -->',
                 '{++ 朱ではない ++}', '![絵ではない](x.png)', '[^9]: 注ではない', r'C:\path\to と \ 一つ',
                 'ハッシュ#が途中の行 #', 'x_y_z と snake_case_name'):
        require(want in lit, f'awkward: {want!r} stays text after the round trip')
    # A diary.
    d = w / 'diary'
    shutil.copytree(DATA / 'diary', d)
    before, after = round_trip(h, d / 'Pomera_memo', w / 'diary.md', 'diary')
    text = (w / 'diary.md').read_text(encoding='utf-8')
    require('### 12 月 17 日（木）\n<!-- pomera:diary file=20261217.txt -->\n' in text, 'diary: the day and its file')
    # Every Markdown text of the test data (exported by the harness only: the
    # view offers Word alone for them). Their synopsis lives in 【あらすじ】,
    # which the export does not write.
    count = 0
    for p in sorted(DATA.iterdir()):
        if p.is_file():
            round_trip(h, p, w / ('md-' + p.stem + '.md'), p.name, drop=(K['meta'], K['author'], K['blurb']))
            count += 1
    require(count >= 8, f'{count} Markdown texts')
    # Pictures and the cover: paths relative to the new file.
    (w / 'pics' / 'img').mkdir(parents=True, exist_ok=True)
    (w / 'pics' / 'img' / 'a b.png').write_bytes(b'')
    (w / 'pics' / 'img' / 'c%.png').write_bytes(b'')
    (w / 'pics' / 'book.md').write_text('---\ntitle: 絵\ncover-image: img/c%25.png\n---\n# 絵\n![説明](<img/a b.png>)\n'
                                        '![](img/c%25.png "見開き")\n## 章\n　本文。\n', encoding='utf-8')
    (w / 'pics' / 'out').mkdir(exist_ok=True)
    round_trip(h, w / 'pics' / 'book.md', w / 'pics' / 'out' / 'book2.md', 'pictures')
    text = (w / 'pics' / 'out' / 'book2.md').read_text(encoding='utf-8')
    require('cover-image: ../img/c%25.png' in text and '![説明](<../img/a b.png>)' in text and
            '![](../img/c%25.png "見開き")' in text, f'pictures: relative paths {text!r}')


def check_dest(h, w):
    kk = w / 'kk.zip'
    require(h.run(kk, '--dest', '.md')['dest'] == str((w / 'kk.md').resolve()), 'dest: the zip without .zip')
    require(h.run(kk, '--dest', '.docx')['dest'] == str((w / 'kk.docx').resolve()), 'dest: .docx')
    require(h.run(w / 'diary' / 'Pomera_memo', '--dest', '.md')['dest'] == str((w / 'diary' / 'Pomera_memo_2026.md').resolve()),
            'dest: the diary with its year')
    md = w / 'pics' / 'book.md'
    require(h.run(md, '--dest', '.docx')['dest'] == str((w / 'pics' / 'book.docx').resolve()), 'dest: a Markdown file')
    r = h.run(md, '--md', md, ok=False)
    require(r['ok'] == 0 and '元のファイル' in r['error'], 'the source is never the destination')
    require('cover-image' in md.read_text(encoding='utf-8'), 'the source is unchanged')


def paragraphs(docx):
    with zipfile.ZipFile(docx) as z:
        xml = z.read('word/document.xml').decode('utf-8')
    body = xml[xml.index('<w:body>'):xml.rindex('<w:sectPr')]
    out = []
    for p in re.findall(r'<w:p[ >].*?</w:p>|<w:p/>', body, re.S):
        out.append(''.join(re.findall(r'<w:t[^>]*>([^<]*)</w:t>', p)))
    return out


def check_word(h, w):
    sc = make_zip(w, 'scene.zip', {
        'about.txt': '【タイトル】\n区切りの本\n\n【作者名】\n試し\n\n【紹介文（1行）】\n紹介文の行。\n\n【目次】\n§ 第一章\n  1. 第1話　始まり\n',
        'episode_0001.txt': episode('第1話　始まり', ['　前の段落。', '---', '　後の段落・・・', '｜漢字《かんじ》の行。', '[^n]: 注の文。'])})
    plain = h.run(sc, '--doc')['lines']
    require(plain == ['区切りの本', '第一章', '　前の段落。', '', '', '　後の段落・・・', '｜漢字《かんじ》の行。', '注n　注の文。'],
            f'doc: the lines without the format {plain}')
    fmt = h.run(sc, '--doc', '--format')
    lines = fmt['lines']
    require(lines[:2] == ['区切りの本', '第一章'] and lines[2] == '　前の段落。',
            f'doc --format: headings not indented {lines[:3]}')
    i = lines.index('　前の段落。')
    require(lines[i + 1] == '' and lines[i + 2].startswith('　後の段落……'), f'doc --format: the scene break is one empty line {lines}')
    require(fmt['changes'] > 0, 'doc --format: changes logged')
    require(not any('紹介文' in l or '試し' == l or 'kakuyomu' in l for l in lines), 'doc: no synopsis, author or memo')
    for args in ((), ('--format',)):
        out = w / ('scene' + ''.join(args) + '.docx')
        r = h.run(sc, '--word', out, *args)
        require(r['ok'] == 1 and out.exists(), f'word {args}: written')
        ps = paragraphs(out)
        want = h.run(sc, '--doc', *args)['lines']
        require(ps == want, f'word {args}: one paragraph a line {ps} != {want}')
    # A title in the YAML front matter alone heads the manuscript.
    (w / 'yamlonly.md').write_text('---\ntitle: 題だけの本\n---\n## 章\n　本文。\n', encoding='utf-8')
    lines = h.run(w / 'yamlonly.md', '--doc')['lines']
    require(lines == ['題だけの本', '章', '　本文。'], f'doc: the YAML title first {lines}')
    # The whole test book: every episode in the order of the table of contents.
    kk = w / 'kk.zip'
    out = w / 'kk.docx'
    h.run(kk, '--word', out)
    ps = paragraphs(out)
    blocks = h.dump(kk)['blocks']
    heads = [b[1] for b in blocks if b[0] in (K['title'], K['chapter'])]
    pos = [ps.index(t) for t in heads]
    require(pos == sorted(pos), f'word: the headings in the book\'s order {heads}')
    # Episodes: no Web titles; ◇ between episodes of a chapter (BOOK_EPISODE_MARK's default).
    eps = [b[1] for b in blocks if b[0] == K['episode']]
    require(not any(t in ps for t in eps), 'word: no episode titles from a Kakuyomu zip')
    kinds = [b[0] for b in blocks if b[0] in (K['chapter'], K['episode'])]
    marks = sum(1 for a, b in zip(kinds, kinds[1:]) if a == K['episode'] and b == K['episode'])
    require(ps.count('\u3000\u25c7') == marks, f'word: ◇ between episodes ({ps.count(chr(0x3000) + chr(0x25c7))} != {marks})')


def check_works(h, w, src):
    """A real Kakuyomu zip: counts only."""
    d = w / 'works'
    d.mkdir(exist_ok=True)
    z = d / src.name
    shutil.copyfile(src, z)
    md, docx = z.with_suffix('.md'), z.with_suffix('.docx')
    before = h.dump(z)
    require(h.run(z, '--md', md)['ok'] == 1 and h.run(z, '--word', docx)['ok'] == 1, 'works: exported')
    after = h.dump(md)
    count = lambda b, kinds: sum(len(re.sub(r'[\s\u3000]', '', x[1])) for x in b['blocks'] if x[0] in kinds)
    shown = (K['title'], K['chapter'], K['episode'], K['para'], K['quote'], K['footnote'], K['scene'])
    nums = {k: sum(1 for x in before['blocks'] if x[0] == v) for k, v in K.items()}
    ok = body(before) == body(after)
    print(f'works: blocks {nums}')
    print(f'works: characters without spaces: zip {count(before, shown)}, Markdown again {count(after, shown)} '
          f'(paragraphs only: {count(before, (K["para"],))} / {count(after, (K["para"],))}); same blocks: {ok}')
    print(f'works: Word paragraphs {len(paragraphs(docx))}; Markdown {md.stat().st_size} bytes')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build', type=Path, default=ROOT / 'build' / 'book-export-check')
    ap.add_argument('--no-sanitize', action='store_true')
    ap.add_argument('--works', type=Path, default=os.environ.get('FDTP_BOOK_WORKS_ZIP'))
    args = ap.parse_args()
    build_dir = args.build.resolve()
    h = Harness(build(build_dir, not args.no_sanitize))
    w = build_dir / 'work'
    if w.exists():
        shutil.rmtree(w)
    w.mkdir(parents=True)
    try:
        check_round_trips(h, w)
        check_dest(h, w)
        check_word(h, w)
        if args.works:
            check_works(h, w, Path(args.works))
    except Failure as e:
        print(f'FAIL: {e}', file=sys.stderr)
        return 1
    print('check_book_export: OK')
    return 0


if __name__ == '__main__':
    sys.exit(main())
