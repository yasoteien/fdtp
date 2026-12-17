#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Makes the book mode's pictures (docs/FDTP_装丁本_設計.md 9) at the Pomera's
size from the PNGs in book/art-src, as raw RGBA in book/art (src/book_art.h:
"FDBZ", width and height as 32-bit little endian, then the w*h*4 bytes, straight
(zlib-compressed; the reader also takes "FDBK" with the bytes raw)
alpha). Run on the Mac before the build; the Pomera never decodes PNG here.

  gen_book_art.py [--src DIR] [--out DIR] [--copy-from DIR ...]

--copy-from copies the PNGs it finds there (Muse's result folders) into
--src first; without it the PNGs already in --src are used, so the script
can be run again at any time. Needs Pillow.
"""
import argparse
from collections import deque
from pathlib import Path
import shutil
import struct
import zlib
import sys

from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
PAGE_W, PAGE_H = 400, 600
SPINE = 21            # the band of the spine on the binding side of a page, cut off
SPIN_W, SPIN_H = 20, 600
TAB_W, TAB_H = 56, 28
PAGES = ['page_plain_left', 'page_plain_right', 'page_left', 'page_right']
COVERS = ['cover_blank', 'cover_blank_open']
SPINS = ['spin', 'spin_pink']
TABS = [f'tab_{i}' for i in range(1, 6)]
SOURCES = PAGES + COVERS + SPINS + TABS


def write_rgba(path, im):
    im = im.convert('RGBA')
    w, h = im.size
    data = b'FDBZ' + struct.pack('<II', w, h) + zlib.compress(im.tobytes(), 9)
    tmp = path.with_suffix('.tmp')
    tmp.write_bytes(data)
    tmp.replace(path)
    return w, h


def is_magenta(p):
    return p[0] > 170 and p[2] > 170 and p[1] < 100


def cut_ground(im):
    """Magenta ground connected to the outer edge -> transparent (flood fill,
    4-connected, at the source resolution). Magenta inside the picture (the
    heart's facets) is not reached, so it stays. The edge pixels next to the
    cut lose the magenta mixed into them (alpha unmixing against #FF00FF)."""
    im = im.convert('RGBA')
    w, h = im.size
    px = im.load()
    seen = bytearray(w * h)
    q = deque()
    for x in range(w):
        for y in (0, h - 1):
            if is_magenta(px[x, y]) and not seen[y * w + x]:
                seen[y * w + x] = 1
                q.append((x, y))
    for y in range(h):
        for x in (0, w - 1):
            if is_magenta(px[x, y]) and not seen[y * w + x]:
                seen[y * w + x] = 1
                q.append((x, y))
    while q:
        x, y = q.popleft()
        px[x, y] = (0, 0, 0, 0)
        for nx, ny in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
            if 0 <= nx < w and 0 <= ny < h and not seen[ny * w + nx] and is_magenta(px[nx, ny]):
                seen[ny * w + nx] = 1
                q.append((nx, ny))
    # The fringe: within 2 pixels of the cut ground.
    for y in range(h):
        for x in range(w):
            if seen[y * w + x]:
                continue
            near = any(0 <= x + dx < w and 0 <= y + dy < h and seen[(y + dy) * w + x + dx]
                       for dy in range(-2, 3) for dx in range(-2, 3))
            if not near:
                continue
            r, g, b, _ = px[x, y]
            excess = max(0, min(r, b) - g)       # how much #FF00FF is mixed in
            if not excess:
                continue
            a = max(0.0, 1.0 - excess / 255.0)
            if a < 0.05:
                px[x, y] = (0, 0, 0, 0)
                continue
            un = [min(255, max(0, round((c - (1 - a) * k) / a))) for c, k in ((r, 255), (g, 0), (b, 255))]
            px[x, y] = (un[0], un[1], un[2], round(a * 255))
    return im


def resize_alpha(im, size):
    """The colour: Lanczos on premultiplied alpha, so the cut ground does not
    bleed in. The alpha: the area average (BOX). Lanczos on the alpha rings
    at the hard edges: a faint line one pixel outside the outline and
    see-through rows inside the ribbon (seen on tab_1 and spin, 2026-12-17)."""
    lanczos = im.convert('RGBa').resize(size, Image.LANCZOS).convert('RGBA')
    box = im.convert('RGBa').resize(size, Image.BOX).convert('RGBA')
    alpha = im.getchannel('A').resize(size, Image.BOX)
    out = Image.new('RGBA', size)
    lp, bp, ap, op = lanczos.load(), box.load(), alpha.load(), out.load()
    for y in range(size[1]):
        for x in range(size[0]):
            a = ap[x, y]
            if not a:
                op[x, y] = (0, 0, 0, 0)
                continue
            # Where Lanczos left (almost) nothing, its colour is not reliable.
            r, g, b, la = lp[x, y]
            if la < 32:
                r, g, b, _ = bp[x, y]
            op[x, y] = (r, g, b, a)
    return out


def charm_start(im):
    """The row where the plain ribbon of a spin picture ends and the charm
    (gold cap, heart, tassel) begins: the ribbon's width stops matching."""
    w, h = im.size
    alpha = im.getchannel('A').load()
    widths = []
    for y in range(h):
        xs = [x for x in range(w) if alpha[x, y] > 128]
        widths.append(xs[-1] - xs[0] + 1 if xs else 0)
    body = sorted(widths[h // 8: h // 2])
    median = body[len(body) // 2]
    for y in range(h // 2, h):
        if abs(widths[y] - median) > 3:
            return max(h // 2, y - 8)
    return h


def make_spin(im):
    """Width 20, height 600: the ribbon is stretched to fill, the charm at the
    bottom keeps its aspect. The screen shows as much of the top as it needs
    (the top runs off the page)."""
    im = cut_ground(im)
    w, h = im.size
    cut = charm_start(im)
    charm = im.crop((0, cut, w, h))
    charm_h = max(1, round(charm.size[1] * SPIN_W / w))
    ribbon = resize_alpha(im.crop((0, 0, w, cut)), (SPIN_W, SPIN_H - charm_h))
    out = Image.new('RGBA', (SPIN_W, SPIN_H), (0, 0, 0, 0))
    out.paste(ribbon, (0, 0))
    out.paste(resize_alpha(charm, (SPIN_W, charm_h)), (0, SPIN_H - charm_h))
    return out, cut


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--src', type=Path, default=ROOT / 'book' / 'art-src')
    ap.add_argument('--out', type=Path, default=ROOT / 'book' / 'art')
    ap.add_argument('--copy-from', type=Path, action='append', default=[])
    args = ap.parse_args()
    args.src.mkdir(parents=True, exist_ok=True)
    args.out.mkdir(parents=True, exist_ok=True)
    for d in args.copy_from:
        for name in SOURCES:
            p = d / f'{name}.png'
            if p.is_file():
                shutil.copyfile(p, args.src / p.name)
                print(f'copied {p.name}')
    missing = [n for n in SOURCES if not (args.src / f'{n}.png').is_file()]
    if missing:
        sys.exit(f'gen_book_art: missing in {args.src}: {", ".join(missing)}')

    for name in PAGES:
        im = Image.open(args.src / f'{name}.png').convert('RGB').resize((PAGE_W, PAGE_H), Image.LANCZOS)
        # The spine's band is on the binding side: the left of a right page.
        box = (SPINE, 0, PAGE_W, PAGE_H) if name.endswith('_right') else (0, 0, PAGE_W - SPINE, PAGE_H)
        print(name, *write_rgba(args.out / f'{name}.rgba', im.crop(box)))
    for name in COVERS:
        im = Image.open(args.src / f'{name}.png').convert('RGB')
        w = round(im.size[0] * PAGE_H / im.size[1])
        print(name, *write_rgba(args.out / f'{name}.rgba', im.resize((w, PAGE_H), Image.LANCZOS)))
    for name in SPINS:
        out, cut = make_spin(Image.open(args.src / f'{name}.png'))
        print(name, *write_rgba(args.out / f'{name}.rgba', out), f'(charm from source row {cut})')
    for name in TABS:
        im = cut_ground(Image.open(args.src / f'{name}.png'))
        print(name, *write_rgba(args.out / f'{name}.rgba', resize_alpha(im, (TAB_W, TAB_H))))


if __name__ == '__main__':
    main()
