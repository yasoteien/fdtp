#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""FDTP's weight on the Pomera (docs/hwaccel/FDTP.md 1), run there as root:

  keybench.py FDTP DIR OUT SETUP ACTION [NAME=VALUE ...]

under the device lock: flock -o -w 900 ~/work/vpu/lock timeout -k 3 60 ...
(-o: what FDTP starts must not keep the lock).

Starts FDTP (as $SUDO_USER) on DIR with FDTP_PERF, types through a uinput
keyboard (keyd takes it as any keyboard, so the keys go the usual way), and
prints one line: CPU per frame (keys, drawing, sending), the GPU's time per
frame (drm_sched), the CPU of the whole machine and key to vblank.

  SETUP   keys typed first, e.g. "down enter wait:1"
  ACTION  keys measured, joined with +: a key is held HOLD seconds (2;
          the kernel repeats it), then tapped TAPS times (9) for the latency
"""
import ctypes, fcntl, os, pwd, random, signal, struct, subprocess, sys, termios, time

CODES = dict(esc=1, minus=12, equal=13, bs=14, tab=15, q=16, w=17, e=18, r=19, t=20, y=21, u=22, i=23, o=24, p=25,
             enter=28, ctrl=29, a=30, s=31, d=32, f=33, g=34, h=35, j=36, k=37, l=38, shift=42, z=44, x=45, c=46, v=47,
             b=48, n=49, m=50, space=57, f1=59, f2=60, home=102, up=103, pgup=104, left=105, right=106, end=107,
             down=108, pgdn=109)
CODES.update({str(n): 1 + n for n in range(1, 10)}, **{'0': 11, 'semicolon': 39, 'dot': 52, 'comma': 51})
T = '/sys/kernel/tracing/'


def now():
    return time.clock_gettime(time.CLOCK_MONOTONIC)


class Keyboard:
    def __init__(self):
        self.down = set()
        self.fd = os.open('/dev/uinput', os.O_WRONLY | os.O_NONBLOCK)
        fcntl.ioctl(self.fd, 0x40045564, 1)          # UI_SET_EVBIT EV_KEY
        for code in range(1, 128):
            fcntl.ioctl(self.fd, 0x40045565, code)   # UI_SET_KEYBIT
        os.write(self.fd, struct.pack('80sHHHHi64i64i64i64i', b'fdtp keybench', 3, 0x1209, 0x7a7a, 1, 0, *[0] * 256))
        fcntl.ioctl(self.fd, 0x5501)                 # UI_DEV_CREATE

    def send(self, code, value):
        (self.down.add if value else self.down.discard)(code)
        size = struct.calcsize('llHHi')
        os.write(self.fd, struct.pack('llHHi', 0, 0, 1, code, value) + struct.pack('llHHi', 0, 0, 0, 0, 0))
        assert size

    def press(self, name, held=0.02):
        codes = [CODES[n] for n in name.split('-')]
        for c in codes:
            self.send(c, 1)
        t = now()
        time.sleep(held)
        for c in reversed(codes):
            self.send(c, 0)
        return t

    def release(self):
        for code in sorted(self.down):
            self.send(code, 0)

    def close(self):
        self.release()
        time.sleep(0.1)   # keyd passes the releases on before the keyboard goes
        fcntl.ioctl(self.fd, 0x5502)
        os.close(self.fd)


def put(name, text):
    with open(T + name, 'w') as f:
        f.write(text)


def busy():
    v = [int(x) for x in open('/proc/stat').readline().split()[1:9]]
    return sum(v) - v[3] - v[4], sum(v)


def states():   # {kHz: ticks} of the cores' common clock
    try:
        return {int(l.split()[0]): int(l.split()[1]) for l in open('/sys/devices/system/cpu/cpufreq/policy0/stats/time_in_state')}
    except OSError:
        return {}


def spent(pid):   # CPU seconds of the whole process (its CPU-time clock)
    return time.clock_gettime((~pid << 3) | 2)


def servers(uid):   # the input method's servers, which outlive FDTP
    found = set()
    for p in filter(str.isdigit, os.listdir('/proc')):
        try:
            if os.stat('/proc/' + p).st_uid == uid and open(f'/proc/{p}/comm').read().startswith(('mozc', 'uim')):
                found.add(int(p))
        except OSError:
            pass
    return found


def main():
    exe, directory, out, setup, action = sys.argv[1:6]
    extra = dict(a.split('=', 1) for a in sys.argv[6:])
    hold, taps = float(extra.pop('HOLD', 2)), int(extra.pop('TAPS', 9))
    idle = float(extra.pop('IDLE', 0))   # then one more tap after so many seconds of rest
    user = pwd.getpwnam(os.environ['SUDO_USER'])
    perf = out + '.perf'
    if os.path.exists(perf):
        os.unlink(perf)
    env = dict(HOME=extra.pop('HOME', user.pw_dir), PATH='/usr/bin:/bin', LANG='ja_JP.UTF-8', TERM='linux', FDTP_PERF=perf, **extra)
    # Stopped from outside (timeout, Ctrl+C): the clean-up below still runs.
    for s in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
        signal.signal(s, lambda *_: sys.exit(1))
    running = servers(user.pw_uid)
    kb = Keyboard()
    time.sleep(0.6)
    groups = os.getgrouplist(user.pw_name, user.pw_gid)
    log = open(out + '.log', 'w')
    app = subprocess.Popen([exe, '--kms', directory], env=env, stdin=subprocess.DEVNULL, stdout=log, stderr=log,
                           user=user.pw_uid, group=user.pw_gid, extra_groups=groups, cwd=user.pw_dir)
    lat = []
    try:
        for _ in range(100):   # the keyboard is taken: the program is up
            time.sleep(0.05)
            if 'input:' in open(out + '.log').read():
                break
        time.sleep(0.5)
        for k in setup.split():
            if app.poll() is not None:
                sys.exit('%s ended by itself, exit %d' % (exe, app.returncode))   # no key to the console
            if k.startswith('wait:'):
                time.sleep(float(k[5:]))
            else:
                kb.press(k)
                time.sleep(0.25)
        time.sleep(0.8)
        put('tracing_on', '0'); put('trace', ''); put('trace_clock', 'mono'); put('buffer_size_kb', '2048')
        put('events/drm/drm_vblank_event_delivered/enable', '1'); put('events/gpu_scheduler/enable', '1')
        put('tracing_on', '1')
        cpu0, t0, p0, m0 = busy(), now(), spent(app.pid), states()
        keys = action.split('+')
        for k in keys:
            kb.press(k, hold / len(keys))
        t1, cpu1, p1, m1 = now(), busy(), spent(app.pid), states()
        time.sleep(0.4)
        random.seed(1)
        for i in range(taps):
            lat.append(kb.press(keys[i % len(keys)]))
            time.sleep(0.15 + random.random() / 60)
        # At rest (nothing pressed): what keeping the screen costs.
        time.sleep(0.5)
        r0, s0, q0 = busy(), now(), spent(app.pid)
        time.sleep(1.2)
        r1, s1, q1 = busy(), now(), spent(app.pid)
        if idle:
            time.sleep(idle)
            late = kb.press(keys[0])
            time.sleep(0.5)
        if app.poll() is not None:
            print(os.path.basename(out), 'ENDED BY ITSELF, exit', app.returncode)
        put('tracing_on', '0')
        trace = open(T + 'trace').read()
    finally:
        put('events/drm/drm_vblank_event_delivered/enable', '0'); put('events/gpu_scheduler/enable', '0')
        put('tracing_on', '0'); put('trace_clock', 'local')
        kb.release()   # while FDTP still holds the keyboard
        time.sleep(0.1)
        app.send_signal(signal.SIGTERM)
        try:
            app.wait(6)
        except subprocess.TimeoutExpired:
            app.kill()
        kb.close()
        for sig in (signal.SIGTERM, signal.SIGKILL):   # only those started here
            for p in servers(user.pw_uid) - running:
                try:
                    os.kill(p, sig)
                except ProcessLookupError:
                    pass
            time.sleep(0.3)
        # Keys that reached the console before FDTP held the keyboard or after.
        for tty in ('/dev/tty0', '/dev/tty1'):
            try:
                t = os.open(tty, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
                termios.tcflush(t, termios.TCIFLUSH)
                os.close(t)
            except OSError:
                pass
    with open(out + '.trace', 'w') as f:
        f.write(trace)
    flips, run, gpu = [], {}, []
    for line in trace.splitlines():
        p = line.split()
        if 'drm_vblank_event_delivered:' in p:
            flips.append(float(p[p.index('drm_vblank_event_delivered:') - 1][:-1]))
        for kind in ('drm_sched_job_run:', 'drm_sched_job_done:'):
            if kind in p:
                t = float(p[p.index(kind) - 1][:-1])
                fence = next((x for x in p if x.startswith('fence=')), '').rstrip(',')
                if 'run' in kind:
                    run[fence] = (t, 'pp' if 'pp' in line.split('ring=')[-1] else 'gp')
                elif fence in run:
                    a, ring = run.pop(fence)
                    gpu.append((a, t - a, ring))
    # F start end keys key_cpu draw_cpu send_cpu 0 rows
    frames = [[float(x) for x in l.split()[1:]] for l in open(perf) if l.startswith('F ')]
    act = [f for f in frames if t0 <= f[0] <= t1 + 0.1 and f[7] > 0]
    n = len(act) or 1
    mean = lambda i: sum(f[i] for f in act) / n
    proc = (p1 - p0) * 1000 / n
    pp = sum(d for a, d, r in gpu if t0 <= a <= t1 and r == 'pp') * 1000 / n
    # A tap is shown at the first vblank event after the frame that has it.
    before = max([f[2] for f in frames if f[1] <= lat[0]] or [0]) if lat else 0
    ms = []
    for i, t in enumerate(lat):
        f = next((f for f in frames if f[2] >= before + i + 1 and f[7] > 0), None)
        e = f and next((x for x in flips if x > f[1] - 0.002), None)
        if e and e - t < 1:
            ms.append((e - t) * 1000)
    ms.sort()
    if idle:
        f = next((f for f in frames if f[0] > late and f[7] > 0), None)
        e = f and next((x for x in flips if x > f[1] - 0.002), None)
        print('first key after %g s of rest: %.1f ms' % (idle + 1.7, (e - late) * 1000 if e else -1))
    ticks = sum(m1.values()) - sum(m0.values())
    mhz = sum(k * (m1[k] - m0.get(k, 0)) for k in m1) / 1000 / ticks if ticks else 0
    pct = lambda a, b: 400.0 * (b[0] - a[0]) / max(1, b[1] - a[1])
    rest = [f for f in frames if s0 <= f[0] <= s1]
    print('%-14s fps %4.1f | key %5.2f draw %5.2f send %5.2f = %6.2f ms cpu/frame (process %6.2f) at %4.0f MHz | gpu %5.2f ms | cpu %3.0f/400 | '
          'latency median %5.1f max %5.1f (%d/%d) | rest: cpu %4.1f/400 frames %.1f/s process %.2f%%' % (
              os.path.basename(out), len(act) / (t1 - t0), mean(3), mean(4), mean(5), mean(3) + mean(4) + mean(5), proc, mhz, pp,
              pct(cpu0, cpu1), ms[len(ms) // 2] if ms else -1, ms[-1] if ms else -1, len(ms), len(lat), pct(r0, r1),
              len(rest) / (s1 - s0), (q1 - q0) * 100 / (s1 - s0)))


main()
