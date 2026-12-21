#!/bin/sh
# The tests' player (FDTP_TTS_PLAYER, tests/check_tts.py): called with the
# WAV file; notes it in $FDTP_FAKE_PLAY_LOG and takes FDTP_FAKE_PLAY_SECONDS
# (1) seconds, as playing it would.
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
if [ -n "$FDTP_FAKE_PLAY_LOG" ]; then echo "$1" >> "$FDTP_FAKE_PLAY_LOG"; fi
exec sleep "${FDTP_FAKE_PLAY_SECONDS:-1}"
