#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""The video player's reading of files (docs/hwaccel/FDTP.md 6): check_video.py --build DIR [--count N] [--sanitize KIND]

Linux with ffmpeg (libx264, libx265); otherwise says so and passes. The
VPU is a stand-in (tests/video_harness.cpp), so no picture is right, but all
that a file can make the program do before the VPU is done.
  1. Good files: H.264 and H.265, with B pictures, a rotation mark, sound;
     one picture, all at the same time; what is refused: 10 bit, over
     1920x1080, fragmented, HDR, other formats, sound only, thousands of tracks.
  2. N (400) damaged copies: cut short, bytes changed in the tables or in
     the pictures, sizes and counts forged. None may crash or hang.
Everything is under DIR/video-check. --sanitize address,undefined or thread
builds the harness so in DIR (give it a DIR of its own)."""
import argparse
import os
from pathlib import Path
import random
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
FORMAT, FRAGMENTED, BROKEN, UNREADABLE, NO_PICTURE = 21, 22, 23, 28, 29


class Failure(Exception):
    pass


def require(condition, message):
    if not condition:
        raise Failure(message)


def ffmpeg(*args):
    subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', *map(str, args)], check=True, stdin=subprocess.DEVNULL)


def box(data, path, start=0, end=None):
    """The place (body start, end) of the first box at path, e.g. 'moov/trak/tkhd'."""
    end = len(data) if end is None else end
    name, _, rest = path.partition('/')
    while start + 8 <= end:
        size = struct.unpack('>I', data[start:start + 4])[0] or end - start
        if data[start + 4:start + 8] == name.encode():
            return box(data, rest, start + 8, start + size) if rest else (start + 8, start + size)
        if size < 8:
            break
        start += size
    raise Failure(f'no {path}')


def make(d):
    src = ['-f', 'lavfi', '-i', 'testsrc2=s=640x360:r=30:d=2']
    ffmpeg(*src, '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-bf', '2', '-g', '15', d / 'h264.mp4')
    ffmpeg(*src, '-c:v', 'libx265', '-x265-params', 'log-level=none:keyint=20', '-pix_fmt', 'yuv420p', d / 'h265.mp4')
    ffmpeg(*src, '-f', 'lavfi', '-i', 'sine=d=2', '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-c:a', 'aac', d / 'sound.mov')
    ffmpeg(*src, '-c:v', 'libx264', '-pix_fmt', 'yuv420p10le', d / 'ten.mp4')
    ffmpeg(*src, '-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-movflags', 'frag_keyframe+empty_moov', d / 'fragmented.mp4')
    ffmpeg(*src, '-c:v', 'mpeg4', d / 'mpeg4.mp4')
    ffmpeg('-f', 'lavfi', '-i', 'testsrc2=s=2560x1440:r=5:d=1', '-c:v', 'libx264', '-pix_fmt', 'yuv420p', d / 'large.mp4')
    ffmpeg(*src, '-c:v', 'libx265', '-x265-params', 'log-level=none:transfer=arib-std-b67:colorprim=bt2020:colormatrix=bt2020nc',
           '-pix_fmt', 'yuv420p', d / 'hdr.mp4')
    for name, matrix in (('turn90', (0, 1, -1, 0)), ('turn180', (-1, 0, 0, -1)), ('turn270', (0, -1, 1, 0))):
        data = bytearray((d / 'h264.mp4').read_bytes())
        at = box(data, 'moov/trak/tkhd')[0] + 40
        a, b, c, e = (x * 0x10000 for x in matrix)
        data[at:at + 36] = struct.pack('>9i', a, b, 0, c, e, 0, 0, 0, 0x40000000)
        (d / f'{name}.mp4').write_bytes(data)
    ffmpeg('-f', 'lavfi', '-i', 'sine=d=1', '-c:a', 'aac', d / 'sound-only.mov')
    ffmpeg('-f', 'lavfi', '-i', 'testsrc=s=64x48:r=1', '-frames:v', '1', '-c:v', 'libx264', '-pix_fmt', 'yuv420p', d / 'one.mp4')
    ffmpeg('-f', 'lavfi', '-i', 'testsrc=s=320x240:r=60:d=1', '-c:v', 'libx264', '-pix_fmt', 'yuv420p', d / 'fast.mp4')
    # Every picture at the same time.
    data = bytearray((d / 'h264.mp4').read_bytes())
    at = box(data, 'moov/trak/mdia/minf/stbl/stts')[0]
    data[at + 12:at + 16] = bytes(4)
    (d / 'same-time.mp4').write_bytes(data)
    # Thousands of tracks that announce two million samples each and have none.
    def b(name, *body):
        body = b''.join(body)
        return struct.pack('>I', len(body) + 8) + name.encode() + body
    start, end = box(data, 'moov/trak/mdia/minf/stbl/stsd')
    n32 = lambda *v: struct.pack(f'>{len(v)}I', *v)
    trak = b('trak', b('mdia', b('mdhd', n32(0, 0, 0, 1000, 0, 0)), b('hdlr', n32(0, 0), b'vide', bytes(13)),
                       b('minf', b('stbl', b('stsd', data[start:end]), b('stsz', n32(0, 1, 2000000))))))
    many = b('ftyp', b'isom', bytes(4)) + b('mdat', bytes(2000000)) + b('moov', b('mvhd', bytes(100)), trak * 5000)
    (d / 'many-tracks.mp4').write_bytes(many)
    (d / 'empty.mp4').write_bytes(b'')
    (d / 'text.mp4').write_bytes(b'not a video\n' * 50)


WANT = {'h264.mp4': (0, 'turn=0 sound=0'), 'h265.mp4': (0, 'turn=0 sound=0'), 'sound.mov': (0, 'sound=1'), 'turn90.mp4': (0, 'turn=90'),
        'turn180.mp4': (0, 'turn=180'), 'turn270.mp4': (0, 'turn=270'), 'ten.mp4': (FORMAT, ''), 'fragmented.mp4': (FRAGMENTED, ''),
        'mpeg4.mp4': (FORMAT, ''), 'large.mp4': (FORMAT, ''), 'hdr.mp4': (FORMAT, 'HDR'), 'empty.mp4': (BROKEN, ''), 'text.mp4': (BROKEN, ''),
        'missing.mp4': (UNREADABLE, ''), 'sound-only.mov': (NO_PICTURE, ''), 'one.mp4': (0, ''), 'fast.mp4': (0, ''),
        'same-time.mp4': (0, ''), 'many-tracks.mp4': (BROKEN, 'no sample data')}


def damage(r, data):
    data = bytearray(data)
    start, end = box(data, 'moov')
    kind = r.randrange(6)
    if kind == 0:      # cut short
        return data[:r.randrange(1, len(data))]
    if kind == 1:      # any bytes of the tables
        for _ in range(r.choice([1, 3, 20])):
            data[r.randrange(start, end)] = r.randrange(256)
    elif kind == 2:    # forged 32-bit numbers in the tables
        for _ in range(r.choice([1, 2, 6])):
            at = r.randrange(start, end - 4)
            data[at:at + 4] = struct.pack('>I', r.choice([0, 1, 2, 0x7fffffff, 0x80000000, 0xffffffff, 0xfffffff0, r.randrange(1 << 32)]))
    elif kind == 3:    # the sample tables
        table = r.choice(['stsz', 'stsc', 'stco', 'stts', 'stsd', 'stss', 'ctts'])
        try:
            a, b = box(data, f'moov/trak/mdia/minf/stbl/{table}')
        except Failure:
            return data
        for _ in range(r.choice([1, 2, 8])):
            at = a + 4 * r.randrange((b - a) // 4)
            data[at:at + 4] = struct.pack('>I', r.choice([0, 1, 0xffffffff, len(data), r.randrange(1 << 32), r.randrange(1 << 16)]))
    else:              # the pictures
        a, b = box(data, 'mdat')
        for _ in range(r.choice([1, 20, 300, 3000])):
            data[r.randrange(a, b)] ^= 1 << r.randrange(8)
        if kind == 5:
            at = r.randrange(a, b)
            n = min(b - at, r.randrange(1, 60000))
            data[at:at + n] = bytes(n) if r.random() < .5 else r.randbytes(n)
    return data


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--count', type=int, default=400)
    parser.add_argument('--sanitize')
    args = parser.parse_args()
    if not sys.platform.startswith('linux') or not shutil.which('ffmpeg'):
        print('video: not checked (needs Linux and ffmpeg)')
        return
    build = args.build.resolve()
    flags = [f'CFLAGS=-g -fsanitize={args.sanitize} -fno-sanitize-recover=all'] if args.sanitize else []
    subprocess.run(['make', '-s', '-C', str(ROOT), f'BUILD={build}', *flags, str(build / 'video-harness')], check=True)
    exe, d = str(build / 'video-harness'), build / 'video-check'
    shutil.rmtree(d, ignore_errors=True)
    (d / 'bad').mkdir(parents=True)
    make(d)
    names = list(WANT)
    r = subprocess.run([exe] + [str(d / n) for n in names], capture_output=True, text=True, timeout=600)
    require(r.returncode == 0, f'good files: exit {r.returncode}\n{r.stderr[-4000:]}')
    for name, line in zip(names, r.stdout.splitlines()):
        code, word = WANT[name]
        require(line.startswith(f'{code} ') and word in line and ('OUT-OF-ORDER' not in line or name == 'same-time.mp4'), f'{name}: {line}')
        require(code or int(line.split('pictures=')[1].split()[0]) > (0 if name == 'one.mp4' else 20), f'{name}: {line}')
    print('video: good and refused files ok')
    rng = random.Random(7)
    sources = [(d / n).read_bytes() for n in ('h264.mp4', 'h265.mp4', 'sound.mov')]
    codes = {}
    for first in range(0, args.count, 50):
        files = []
        for i in range(first, min(first + 50, args.count)):
            f = d / 'bad' / f'{i:05}.mp4'
            f.write_bytes(damage(rng, sources[i % len(sources)]))
            files.append(str(f))
        r = subprocess.run([exe] + files, capture_output=True, text=True, timeout=900)
        lines = r.stdout.splitlines()
        require(r.returncode == 0 and len(lines) == len(files),
                f'{files[min(len(lines), len(files) - 1)]}: exit {r.returncode}\n{r.stderr[-4000:]}')
        for line in lines:
            codes[line.split()[0]] = codes.get(line.split()[0], 0) + 1
        for f in files:
            os.unlink(f)
    print(f'video: {args.count} damaged files ok, exit codes {dict(sorted(codes.items()))}')


if __name__ == '__main__':
    try:
        main()
    except (Failure, OSError, subprocess.SubprocessError) as error:
        print(f'FAIL: {error}', file=sys.stderr)
        sys.exit(1)
