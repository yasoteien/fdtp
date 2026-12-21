#!/usr/bin/env python3
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
"""The tests' synthesiser (FDTP_TTS_SYNTH, tests/check_tts.py), called as
open_jtalk: -x DIC -m VOICE [-r SPEED] -ow OUT.wav TEXTFILE. Writes a silent
WAV (1000 Hz, 16 bit, mono) of FDTP_FAKE_SECONDS_PER_CHAR (0.1) seconds per
character, after FDTP_FAKE_SYNTH_DELAY (0.05) seconds. Appends the text to
FDTP_FAKE_SYNTH_LOG. Fails (exit 1, no file) when the text contains
FDTP_FAKE_SYNTH_FAIL."""
import os
import struct
import sys
import time

args = sys.argv[1:]
out = args[args.index('-ow') + 1]
text = open(args[-1], encoding='utf-8').read().rstrip('\n')
log = os.environ.get('FDTP_FAKE_SYNTH_LOG')
if log:
    with open(log, 'a', encoding='utf-8') as f:
        f.write(f'{" ".join(args[:-1])}\t{text}\n')
time.sleep(float(os.environ.get('FDTP_FAKE_SYNTH_DELAY', '0.05')))
fail = os.environ.get('FDTP_FAKE_SYNTH_FAIL')
if fail and fail in text:
    sys.exit(1)
if out == '/dev/null':
    sys.exit(0)
rate = 1000
frames = int(len(text) * float(os.environ.get('FDTP_FAKE_SECONDS_PER_CHAR', '0.1')) * rate)
data = b'\0\0' * frames
with open(out, 'wb') as f:
    f.write(b'RIFF' + struct.pack('<I', 36 + len(data)) + b'WAVE')
    f.write(b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 1, rate, rate * 2, 2, 16))
    f.write(b'data' + struct.pack('<I', len(data)) + data)
