#!/bin/bash
# The VOP output's gate on the Pomera (docs/hwaccel/FDTP.md 5): gate.sh FDTP DIR [PARTS]  (PARTS of 12345, default all; 12 and 345 take under 30 s each), under the device lock:
#   flock -o -w 900 ~/work/vpu/lock timeout -k 3 60 bash gate.sh ...
# -o: the editor starts mozc_server, which outlives FDTP and would keep the lock (2026-12-28, 34 minutes).
# Every frame against the canvas, starting and ending again and again, killed, and the ways back to GL.
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
exe=$1; dir=$2; export FDTP_LANGUAGE=ja; o=$(mktemp -d ~/work/fdtp/gate.XXXX)
# A home of the tests' own (kept: the first start of the input method is slow), so that the servers started here can be told from the user's.
parts=${3:-12345}; export HOME=${GATE_HOME:-$HOME/work/fdtp/home}; mkdir -p "$HOME/.config"
clean() {
	for p in $(pgrep -u "$(id -u)" 'mozc|uim|fdtp'); do
		{ tr '\0' '\n' < /proc/$p/environ; } 2>/dev/null | grep -qxF "HOME=$HOME" && kill -${1:-TERM} "$p" 2>/dev/null
	done
}
trap 'clean; sleep 0.5; clean KILL; rm -rf "$o"' EXIT
# No trap for TERM, and the signal only once FDTP says it is up: opening the log can wait for the SD card for over
# half a second, and until exec the child is still bash, whose trap swallows the signal (seen on the Pomera, 11 of 60).
# begin LOG SIGNAL: starts FDTP, waits until it is up, sends the signal; its exit code, or "HANGS" after 5 s.
begin() {
	rm -f "$o/$1"; "$exe" --kms "$dir" < /dev/null > "$o/$1" 2>&1 & p=$!
	for i in $(seq 100); do grep -qs "^vop: .*no GL" "$o/$1" && break; sleep 0.05; done
	sleep 0.2; kill -$2 $p
	for i in $(seq 100); do kill -0 $p 2>/dev/null || break; sleep 0.05; done
	kill -0 $p 2>/dev/null && { kill -KILL $p; rc=HANGS; wait $p 2>/dev/null; return; }
	wait $p 2>/dev/null; rc=$?
}
cma() { awk '/CmaFree/{print $2}' /proc/meminfo; }
fb() { sudo -n sh -c 'cat /sys/kernel/debug/dri/*/framebuffer' 2>/dev/null | grep -c '^framebuffer'; }
shown() { sudo -n sh -c 'cat /sys/kernel/debug/dri/*/state' 2>/dev/null | grep -A3 '^plane\[' | grep -E 'crtc=|fb=' | tr -s '\t\n ' ' '; echo; }
run() { "$exe" --kms "$dir" < /dev/null > "$o/$1" 2>&1; echo $?; }
keys='DOWN SNAP v SNAP PGDN SNAP DOWN DOWN SNAP UP SNAP q e WAIT:0.3 SNAP PGDN SNAP DOWN SNAP C-t SNAP ESC h SNAP ESC SNAP q y'
echo "before: $(shown)"
if [[ $parts = *1* ]]; then
# 1. What is shown is the canvas, byte for byte, in every frame.
FDTP_DISPLAY_CHECK=1 FDTP_TEST_KEYS="$keys" FDTP_SNAPSHOT_PREFIX=$o/s timeout 20 "$exe" --kms "$dir" < /dev/null > $o/check 2>&1; echo "1 checked: rc $? $(grep checked $o/check)"
fi; if [[ $parts = *2* ]]; then
# 2. Twenty times: the contiguous memory and the framebuffers come back.
a=$(cma); n=$(fb)
for k in $(seq 20); do begin t TERM; [ "$rc" = 0 ] || echo "  rc $rc at $k"; done
echo "2 twenty starts: CmaFree $a -> $(cma) kB, framebuffers $n -> $(fb), $(tail -1 $o/t)"
echo "  after: $(shown)"
fi; if [[ $parts = *3* ]]; then
# 3. SIGINT, SIGHUP, SIGKILL.
for s in INT HUP KILL; do begin k $s; echo "3 $s: rc $rc $(shown)"; done
fi; if [[ $parts = *4* ]]; then
# 4. The ways back to GL.
( FDTP_DISPLAY=gl timeout -s TERM 1.5 "$exe" --kms "$dir" < /dev/null; echo "rc $?" ) > $o/gl 2>&1; echo "4 asked for GL: $(grep -E 'vop|renderer|rc' $o/gl | tr '\n' ' ')"
( timeout -s TERM 2 "$exe" --kms --size 100x30 "$dir" < /dev/null; echo "rc $?" ) > $o/size 2>&1; echo "  100x30: $(grep -E 'vop|renderer|scaled|rc' $o/size | tr '\n' ' ')"
"$exe" --kms "$dir" < /dev/null > $o/first 2>&1 & p=$!; sleep 0.7
( timeout -s TERM 2 "$exe" --kms "$dir" < /dev/null; echo "rc $?" ) > $o/second 2>&1; echo "  another has the screen: $(tr '\n' ' ' < $o/second | cut -c1-200)"
kill -TERM $p; wait $p
( FDTP_DISPLAY_FAULT=3 FDTP_TEST_KEYS="$keys" FDTP_SNAPSHOT_PREFIX=$o/f timeout 25 "$exe" --kms "$dir" < /dev/null; echo "rc $?" ) > $o/fault 2>&1; echo "  fails while running: $(grep -E 'fail|renderer|rc' $o/fault | tr '\n' ' ') pictures $(ls $o/f*.ppm | wc -l) of 11"
fi
# 5. The keyboard is free again.
echo "5 keyboard: $(sudo -n fuser /dev/input/event* 2>/dev/null | wc -w) users; FDTP left: $(pgrep -c -x "$(basename "$exe" | cut -c1-15)")"
