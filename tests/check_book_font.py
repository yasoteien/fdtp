#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Book mode stage 1 checks (docs/FDTP_装丁本_設計.md 11): the outline font
(src/book_font.c) and the pictures (src/book_art.c). Builds the harness
(tests/book_font_harness.c) with make, runs it once plainly and once under
ASan/UBSan with a cache of 8 bitmaps (BUILD/asan-book, the eviction path).

  check_book_font.py --build BUILD --font FONT [--art DIR] [--harness EXE] [--no-sanitize]

--font is required and must exist: the checks never search for a font or
skip without one. --art defaults to book/art (tools/gen_book_art.py).
--harness runs a harness built elsewhere (e.g. cross-built) instead."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
SANITIZE = '-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined'
# The checks the harness must report as ok (at least these names).
EXPECTED = [
    'open-missing', 'open-bad-path', 'default-path-setting', 'open',
    'upright 国 keeps its glyph', 'vertical advance is one em downwards',
    'ink-position 国', 'ink-position 。', 'ink-position ー', 'ink-position っ', 'ink-position horizontal ー',
    'cache-churn same pixels', 'art-load pages', 'art-load cover', 'art-load spin',
    'spin transparent around, opaque ribbon', 'art-missing', 'art-broken', 'image-load fits and is opaque',
    'fill half alpha', 'gutter darker towards the fold', 'tint turns the red leather', 'tint keeps the gold', 'tint #EE2323 keeps the deep leather', 'tint black darkens, white does not lighten', 'ui text width',
    'sample written',
] + [f'tab_{i} transparency' for i in range(1, 6)]
VERTICAL = ['ー', 'っ', 'ゃ', '、', '。', '（', '）', '「', '」', '…', '—']


def run(harness, font, art, out, env):
    out.mkdir(parents=True, exist_ok=True)
    result = subprocess.run([str(harness), str(font), str(out)], env=dict(env, FDTP_BOOK_ART=str(art)),
                            capture_output=True, text=True, timeout=300)
    lines = result.stdout.splitlines()
    failures = [line for line in lines if line.startswith('FAIL')]
    if result.returncode or failures or result.stderr.strip():
        raise AssertionError(f'{harness}: exit {result.returncode}\n' + '\n'.join(failures) + '\n' + result.stderr[-3000:])
    ok = {line[3:] for line in lines if line.startswith('ok ')}
    missing = [name for name in EXPECTED if name not in ok]
    missing += [ch for ch in VERTICAL if not any(name.startswith(f'vertical-form {ch} ') for name in ok)]
    if missing:
        raise AssertionError(f'{harness}: not reported ok: {missing}')
    sample = out / 'book-sample.ppm'
    if not sample.is_file() or sample.stat().st_size != len(b'P6\n1024 600\n255\n') + 1024 * 600 * 3:
        raise AssertionError(f'{sample}: missing or not 1024x600')
    for line in lines:
        if line.startswith('ink '):
            print('  ' + line)
    return len(ok), sample


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build', type=Path, required=True)
    ap.add_argument('--font', type=Path, required=True)
    ap.add_argument('--art', type=Path, default=next((d for d in (ROOT / 'book' / 'art', ROOT / 'data' / 'book' / 'art') if d.is_dir()),
                                                       ROOT / 'book' / 'art'))  # data/book/art: the public tree
    ap.add_argument('--harness', type=Path)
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
    env = dict(os.environ, FDTP_LANGUAGE='ja', TMPDIR=str(build / 'tmp'), UBSAN_OPTIONS='print_stacktrace=1:halt_on_error=1',
               ASAN_OPTIONS='abort_on_error=0:detect_leaks=' + ('1' if sys.platform != 'darwin' else '0'))
    try:
        if args.harness:
            count, sample = run(args.harness.resolve(), args.font.resolve(), args.art.resolve(), build / 'book-check', env)
            print(f'PASS book-check: {count} checks; sample {sample}')
            return 0
        runs = [(build, 'CFLAGS=-Werror', None, 'book-check')]
        if not args.no_sanitize:
            runs.append((build / 'asan-book', 'CFLAGS=-Werror -O1 -g -DBOOK_FONT_CACHE_MAX=8 ' + SANITIZE,
                         'LDFLAGS=' + SANITIZE, 'book-check-asan'))
        for target, cflags, ldflags, name in runs:
            command = ['make', '-s', '-C', str(ROOT), 'book-font-harness', cflags, 'BUILD=' + str(target)]
            subprocess.run(command + ([ldflags] if ldflags else []), check=True, env=env, stdout=subprocess.DEVNULL)
            count, sample = run(target / 'book-font-harness', args.font.resolve(), args.art.resolve(), build / name, env)
            print(f'PASS {name}: {count} checks; sample {sample}')
    except (AssertionError, OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as error:
        print(f'FAIL: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
