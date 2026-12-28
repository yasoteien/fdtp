#!/bin/sh
# The tests' output that fails (tests/check_tts_out.py). As the player, called
# with the WAV file last; does what the word in $FDTP_FAKE_OUT/mode says:
#   ok      plays (0.3 s)
#   fail    does not open: ends with 1 after 0.2 s
#   hang    never ends, and does not mind SIGTERM
#   freeze  writes to $FDTP_FAKE_OUT/frozen/x: on a frozen file system it is
#           in the kernel (state D), where SIGKILL does not reach it either,
#           as with a USB device that does not answer
# Notes the time and the word in $FDTP_FAKE_OUT/played.
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
mode=$(cat "$FDTP_FAKE_OUT/mode")
echo "$(date +%s.%N) $$ $mode" >> "$FDTP_FAKE_OUT/played"
case $mode in
ok) exec sleep 0.3;;
fail) sleep 0.2; exit 1;;
hang) trap '' TERM; while :; do sleep 1; done;;
freeze) echo x > "$FDTP_FAKE_OUT/frozen/x"; exit 1;;
esac
