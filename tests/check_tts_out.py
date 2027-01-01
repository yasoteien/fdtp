#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2027 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reading aloud when the sound's output fails (docs/FDTP_TTS.md 5.1):
check_tts_out.py --build DIR [--frozen]

The output is the tests' own (tests/tts_fake_out.sh); nothing is played.
  1. does not open: told, tried again after 2, 4, 8 and 10 seconds, then
     comes back: the same piece is played, every sentence told once;
  2. stops in the middle: told 3 seconds after the sound should have ended,
     given up at 10, comes back;
  3. a stop while the player does not end: the call takes no time, and a new
     reading waits for the old player;
  4. PipeWire (false pw-cli, pw-play, bluetoothctl first on the PATH) does
     not answer, has no sink, gets it back; Bluetooth connects;
  5. the novel editor: with a player that does not end, a key stops the
     reading and the next one types at once;
  --frozen (Linux, sudo): 2 and 3 with a player in the kernel (state D) on a
     frozen loop file system of this test's own, out of SIGKILL's reach.
No call may take longer than LIMIT. Everything is under DIR/tts-out."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

import check_tts
from check_tts import Failure, require, TESTS

LIMIT = 40   # milliseconds: reset waits for 20, and the machine may be busy


class Run:
    def __init__(self, harness, work, name, mode, args, during=(), path=None, player=True):
        self.name = name
        self.env = check_tts.Env(work, name)
        self.out = self.env.dir / 'out'
        (self.out / 'frozen').mkdir(parents=True)
        e = self.env.env
        e['FDTP_FAKE_OUT'] = str(self.out)
        if player:
            e['FDTP_TTS_PLAYER'] = str(TESTS / 'tts_fake_out.sh')
        else:
            e.pop('FDTP_TTS_PLAYER')
            bin_ = self.env.dir / 'bin'
            bin_.mkdir()
            for prog, text in path.items():
                (bin_ / prog).write_text('#!/bin/sh\n' + text)
                (bin_ / prog).chmod(0o755)
            e['PATH'] = f'{bin_}:{e["PATH"]}'
        self.harness, self.args, self.during = harness, args, during
        self.mode(mode)

    def mode(self, m):
        (self.out / 'mode.new').write_text(m)
        (self.out / 'mode.new').rename(self.out / 'mode')

    def run(self):
        t0 = time.monotonic()
        p = subprocess.Popen([str(self.harness)] + self.args, stdout=subprocess.PIPE, text=True, env=self.env.env)
        for at, act in self.during:
            time.sleep(max(0, t0 + at - time.monotonic()))
            act(self)
        text = p.communicate(timeout=120)[0]
        require(p.returncode == 0, f'{self.name}: exit {p.returncode}')
        self.ev, self.max = [], {}
        for l in text.splitlines():
            if l.startswith('max '):
                self.max[l.split()[1]] = int(l.split()[2])
            else:
                t, ev, *rest = l.split(' ', 2)
                self.ev.append((float(t), ev, rest[0] if rest else ''))
        print(f'---- {self.name}\n{text}', end='')
        require(max(self.max.values()) <= LIMIT, f'{self.name}: a call took too long {self.max}')
        require(not any(ev == 'band(untold)' for _, ev, _ in self.ev), f'{self.name}: the band changed without TTS_BAND')
        return self

    def sentences(self):
        return [int(x) for _, ev, x in self.ev if ev == 'sentence']

    def band(self, word, after=0):
        return next((t for t, ev, x in self.ev if ev == 'band' and word in x and t >= after), None)

    def lost(self):
        """Seconds from each loss to the next try."""
        ev = [(t, e) for t, e, _ in self.env.events() if e in ('lost', 'try-again')]
        return [b[0] - a[0] for a, b in zip(ev, ev[1:]) if a[1] == 'lost' and b[1] == 'try-again']

    def plays(self):
        f = self.out / 'played'
        return [(float(l.split()[0]), int(l.split()[1]), l.split()[2]) for l in f.read_text().splitlines()] if f.exists() else []

    def clean(self):
        alive = subprocess.run(['pgrep', '-f', f'{self.env.dir}/'], capture_output=True, text=True).stdout.split()
        require(not alive, f'{self.name}: processes left {alive}')
        require(not self.env.leftovers(), f'{self.name}: files left {self.env.leftovers()}')


ALL = [1, 2, 3, 4, 5, 6]


def not_opening(h, w):
    r = Run(h, w, 'not-opening', 'fail', ['32'], [(20, lambda r: r.mode('ok'))]).run()
    waits = r.lost()
    require(len(waits) == 4 and all(abs(a - b) < 0.3 for a, b in zip(waits, (2, 4, 8, 10))), f'{r.name}: waits {waits}')
    require(r.sentences() == ALL, f'{r.name}: sentences {r.sentences()}')
    require(r.band('音が出ません') < 1 and r.band('もう一度') and r.band('読み上げ中', 25), f'{r.name}: bands')
    require(r.ev[-1][1] == 'end', f'{r.name}: read to the end')
    r.clean()


def stopping(h, w, mode='hang', thaw=None):
    during = [(0.6, lambda r: r.mode(mode)), (15 if thaw is None else 20, lambda r: r.mode('ok'))]
    if thaw:
        during.append((20.5, thaw))
    r = Run(h, w, f'stopping-{mode}', 'ok', ['30'], during).run()
    k = [t for t, _, m in r.plays() if m == mode]
    require(len(k) >= 1, f'{r.name}: never {mode}')
    told = r.band('音が出ません')
    require(told and 3 < told < 5.5, f'{r.name}: told at {told}')
    require(r.sentences() == ALL and r.ev[-1][1] == 'end', f'{r.name}: {r.sentences()}')
    if thaw:
        require(len(k) == 1, f'{r.name}: another player beside the one in the kernel ({len(k)})')
    r.clean()


def stop_and_start(h, w, mode='hang', thaw=None):
    during = [(1.5, lambda r: r.mode('ok'))] + ([(6, thaw)] if thaw else [])
    r = Run(h, w, f'stop-{mode}', mode, ['11', 'stop:1', 'start:1.6'], during).run()
    p = r.plays()
    require(r.sentences() == [1] + ALL and p[0][2] == mode and p[1][2] == 'ok', f'{r.name}: {r.sentences()} {p}')
    if thaw:
        require(p[1][0] - p[0][0] > 4.5 and r.band('音が出ません'), f'{r.name}: did not wait for the old player')
    require(r.ev[-1][1] == 'end', f'{r.name}: read to the end')
    r.clean()


PLAY = 'exec sleep 0.2\n'


def pipewire(h, w):
    node = '\tid 40, type PipeWire:Interface:Node/3\n \t\tnode.name = "%s"\n \t\tmedia.class = "Audio/Sink"\n'
    cli = ('case "$(cat $FDTP_FAKE_OUT/mode) $1" in\nhang*) exec sleep 30;;\n*info) exit 0;;\n'
           'ok*) printf \'%s\' "$(cat $FDTP_FAKE_OUT/sinks)";;\n*) exit 0;;\nesac\n')
    bt = ('case "$1" in\ndevices) echo "Device 00:00:00:00:00:01 A"; echo "Device 00:00:00:00:00:02 B";;\n'
          'info) [ "$2" = 00:00:00:00:00:02 ] && echo "UUID: Audio Sink";;\nconnect) echo "$2" > $FDTP_FAKE_OUT/connected;;\nesac\n')
    none = {'pw-cli': 'exit 1\n', 'pw-play': PLAY, 'bluetoothctl': 'exit 0\n', 'aplay': PLAY}
    r = Run(h, w, 'pw-no-answer', 'hang', ['9'], [(1, lambda r: r.mode('ok'))],
            path={**none, 'pw-cli': cli}, player=False).run()
    require(r.band('音が出ません') and r.sentences() == ALL and r.ev[-1][1] == 'end', f'{r.name}: {r.ev}')
    r.clean()
    r = Run(h, w, 'pw-bluetooth', 'none', ['8', 'output:2'], path={**none, 'pw-cli': cli, 'bluetoothctl': bt}, player=False,
            during=[(0, lambda r: (r.out / 'sinks').write_text(node % 'bluez_output.00_02.1')), (1.5, lambda r: r.mode('ok'))]).run()
    require(r.band('Bluetooth につないで') is not None and r.band('読み上げ中', 1) and r.sentences() == ALL, f'{r.name}: {r.ev}')
    require((r.out / 'connected').read_text().strip().endswith(':02'), f'{r.name}: the audio device')
    r.clean()
    r = Run(h, w, 'pw-none', 'ok', ['2', 'output:2'], path=none, player=False).run()
    require(r.ev[-1][1:] == ('error', 'Bluetooth で聞くには PipeWire が要ります'), f'{r.name}: {r.ev}')
    r.clean()


def usb(h, w):
    """TTS_OUTPUT=USB with a false /proc/asound: PipeWire's sink missing and
    back, the card taken away while reading, no PipeWire (aplay), no card."""
    sinks = ('\tid 40, type PipeWire:Interface:Node/3\n \t\tnode.name = "alsa_output.usb-X"\n'
             ' \t\tmedia.class = "Audio/Sink"\n')
    cli = ('[ "$1" = info ] && exit 0\n[ "$(cat $FDTP_FAKE_OUT/mode)" = ok ] && printf \'%s\' "$(cat $FDTP_FAKE_OUT/sinks)"\nexit 0\n')
    note = 'echo "$0 $*" >> $FDTP_FAKE_OUT/ran\nexec sleep 0.4\n'
    path = {'pw-cli': cli, 'pw-play': note, 'aplay': note, 'bluetoothctl': 'exit 0\n'}

    def run(name, mode, seconds, during=(), card=True, tools=path):
        r = Run(h, w, name, mode, [seconds, 'output:1'], during, tools, player=False)
        r.card = r.env.dir / 'asound' / 'card1'
        (r.card / 'pcm0p').mkdir(parents=True)
        (r.card / 'usbid').write_text('0499:172f\n')
        (r.card / 'id').write_text('UR22C\n')
        if not card:
            r.card.rename(r.env.dir / 'gone')
        r.env.env['FDTP_TTS_ASOUND'] = str(r.env.dir / 'asound')
        (r.out / 'sinks').write_text(sinks)
        r.run()
        r.clean()
        return r, (r.out / 'ran').read_text() if (r.out / 'ran').exists() else ''
    r, ran = run('usb-sink-back', 'none', '6', [(1, lambda r: r.mode('ok'))])
    require(r.band('音の出力先を待って') is not None and not r.band('もう一度') and r.sentences() == ALL and '--target alsa_output.usb-X' in ran, f'{r.name}: {r.ev} {ran}')

    def away(r):
        r.card.rename(r.env.dir / 'gone')
        (r.env.dir / 'bin' / 'pw-play').write_text('#!/bin/sh\nexit 1\n')

    def back(r):
        (r.env.dir / 'gone').rename(r.card)
        (r.env.dir / 'bin' / 'pw-play').write_text('#!/bin/sh\n' + note)
    r, ran = run('usb-unplugged', 'ok', '14', [(1, away), (4, back)])
    require(r.band('音の出力先を待って') and r.sentences() == ALL and r.ev[-1][1] == 'end', f'{r.name}: {r.ev}')
    r, ran = run('usb-aplay', 'ok', '4', tools={**path, 'pw-cli': 'exit 1\n'})
    require(r.sentences() == ALL and 'aplay -q -D plughw:CARD=UR22C' in ran, f'{r.name}: {r.ev} {ran}')
    r, ran = run('usb-none', 'ok', '1', card=False)
    require(r.ev[-1][1] == 'start' and 'USB オーディオの出力先が見つかりません' in r.ev[-1][2], f'{r.name}: {r.ev}')


def steady(h, w):
    """The waits begin at 2 seconds again only after 10 seconds of sound."""
    r = Run(h, w, 'steady', 'fail', ['17'], [(3, lambda r: r.mode('ok')), (9.4, lambda r: r.mode('fail')), (10.4, lambda r: r.mode('ok'))])
    r.env.env['FDTP_FAKE_SECONDS_PER_CHAR'] = '3'   # each piece says 6 seconds, and takes 0.3
    r.run()
    waits = r.lost()
    require(waits and abs(waits[0] - 2) < .3, f'{r.name}: waits {waits}')
    require(all(b < 4.5 for b in waits), f'{r.name}: waits {waits}')
    r.clean()


def editor(harness, w):
    e = check_tts.Env(w, 'editor')
    out = e.dir / 'out'
    out.mkdir()
    (out / 'mode').write_text('hang')
    e.env.update(FDTP_FAKE_OUT=str(out), FDTP_TTS_PLAYER=str(TESTS / 'tts_fake_out.sh'))
    s = check_tts.novel(harness, e, 'keys', '一文目。二文目。\n', 'F4 REALWAIT:1 SNAP x a b SNAP REALWAIT:1 SNAP')
    require(s[0]['state']['reading'][0] == 1 and s[1]['state']['reading'][0] == 0, 'editor: a key stops it')
    require(s[1]['state']['text'].startswith('ab一文目'), f'editor: the next keys type {s[1]["state"]["text"]!r}')
    print('---- editor: ok')


class Frozen:
    """A small ext4 image of our own, mounted and frozen: writing to it is
    uninterruptible until the thaw."""
    def __init__(self, work, name):
        self.image, self.name, self.dir = work / f'{name}.img', name, work / name / 'out' / 'frozen'
        with open(self.image, 'wb') as f:
            f.truncate(16 << 20)
        subprocess.run(['/usr/sbin/mkfs.ext4', '-q', str(self.image)], check=True)

    def sudo(self, *a, check=True):
        subprocess.run(['sudo', '-n', *map(str, a)], check=check, stderr=None if check else subprocess.DEVNULL)

    def freeze(self, _=None):
        self.sudo('/usr/bin/mount', '-o', 'loop', self.image, self.dir)
        self.sudo('chown', os.getuid(), self.dir)
        self.sudo('/usr/sbin/fsfreeze', '-f', self.dir)

    def thaw(self, _=None):
        self.sudo('/usr/sbin/fsfreeze', '-u', self.dir)

    def end(self):
        self.sudo('/usr/sbin/fsfreeze', '-u', self.dir, check=False)
        time.sleep(0.5)
        self.sudo('/usr/bin/umount', self.dir, check=False)


def frozen(h, w, which, name):
    f = Frozen(w, name)
    real = Run.run

    def run(self):
        f.freeze()
        return real(self)
    local = type('FrozenRun', (Run,), {'run': run})
    g = dict(globals(), Run=local)
    try:
        type(which)(which.__code__, g, None, which.__defaults__)(h, w, 'freeze', f.thaw)
    finally:
        f.end()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--frozen', action='store_true')
    args = parser.parse_args()
    build = args.build.resolve()
    (build / 'tmp').mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, FDTP_LANGUAGE='ja', TMPDIR=str(build / 'tmp'))
    subprocess.run(['make', '-s', '-C', str(check_tts.ROOT), f'BUILD={build}'] +
                   ([] if os.environ.get('FDTP_CHECK_CFLAGS') is None else [f'CFLAGS={os.environ["FDTP_CHECK_CFLAGS"]}']) +
                   ['-j8', 'all', 'tts-out-harness'], check=True, env=env)
    h, w = build / 'tts-out-harness', build / 'tts-out'
    shutil.rmtree(w, ignore_errors=True)
    (w / 'tmp').mkdir(parents=True)
    jobs = [(not_opening, h, w), (stopping, h, w), (stop_and_start, h, w), (pipewire, h, w), (usb, h, w), (steady, h, w),
            (editor, check_tts.build_novel(build), w)]
    if args.frozen:
        jobs += [(frozen, h, w, stopping, 'stopping-freeze'), (frozen, h, w, stop_and_start, 'stop-freeze')]
    failed = 0
    with ThreadPoolExecutor(len(jobs)) as pool:
        for job, f in [(j, pool.submit(*j)) for j in jobs]:
            try:
                f.result()
            except Exception as error:   # every job is to be told
                failed += 1
                print(f'FAIL: {job[0].__name__}: {error!r}', file=sys.stderr)
    if failed:
        return 1
    print('failing output checks passed')
    return 0


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (Failure, OSError, subprocess.CalledProcessError) as error:
        print(f'FAIL: {error}', file=sys.stderr)
        sys.exit(1)
