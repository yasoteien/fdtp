#!/bin/bash
# rgabench.c for the Pomera, on the build host: rgabench.sh FDTP_DIR HWACCEL_DIR OUT
# FDTP_DIR: fdtp/ with its cross build done; HWACCEL_DIR: rga.c rga.h rk_rga1.h
# (port/hwaccel, on the common branch until it is merged); OUT: the program.
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
set -e
R=${SYSROOT:-$HOME/work/sysroot-armhf} B=$1/build-arm-linux-gnueabihf T=arm-linux-gnueabihf
rm -f "$B/fdtp"
LIBS=$(make -C "$1" CROSS=$T- all | grep -- "-o .*/fdtp " | tr ' ' '\n' | grep -E '^-(l|L|Wl)' | tr -d "'" | tr '\n' ' ')
OBJS=$(ls "$B"/*.o | grep -vE 'fdtp_main|preview_main|vopout')
$T-gcc -std=c11 -O2 -Wall -Wextra -D_FILE_OFFSET_BITS=64 -I"$1/src" -I"$2" -I"$R/usr/include" -I"$R/usr/include/$T" -I/usr/include/libdrm \
	-o "$3" "$1/tools/perf/rgabench.c" "$2/rga.c" $OBJS $LIBS
