#!/bin/sh
# The Pomera DM250 part of `sudo make install` (mk/install.mk runs it with
# the answers of ./configure), of fdtp-pomera-setup (pomera_setup.sh) and of
# the own SD image's first boot (tools/image/firstboot/pomera-apply-internal
# runs it with SUDO_USER, POMERA_INTERNAL=ro, POMERA_DICT=yes,
# FDTP_CONFIGURE_OWNKERNEL=yes and FDTP_MSG_LANG=ja; keep that working):
#   POMERA_INTERNAL=ro     pomera_mount_internal.sh persist
#   POMERA_INTERNAL=rw     pomera_mount_internal.sh persist rw
#   POMERA_INTERNAL=no      pomera_mount_internal.sh unpersist (a mount set up
#                           by an earlier install is removed)
#   POMERA_INTERNAL=keep    nothing (the question was skipped)
#   POMERA_DICT=yes|no|keep  persist / unpersist / leave dictionaries unchanged
#                            (yes also puts the ATOK proper nouns into the
#                            sudo user's Mozc, no takes them out; FDTP_DICT_BIN
#                            names fdtp-dict when it is not in /usr/bin)
#   POMERA_WIFI_PS=off|on|keep  pomera_wifi_ps.sh off / on / leave unchanged
#   POMERA_RTC=yes          timedatectl set-local-rtc 0 (no RTC clock write)
#   POMERA_KERNEL_APT=source|no|keep  add the source / leave unchanged (yes, from
#                           1.18: only a notice; installing pomera-kernel was dropped)
#   POMERA_INTERNAL_RO=yes is accepted as the legacy equivalent of ro.
# POMERA_STABILITY, POMERA_PDCHARGE, POMERA_CVE and POMERA_CLEAN_OLD (the
# workarounds for the kernel of ichinomoto's image, up to FDTP 1.18) are
# ignored: an old config.mk may still have them.
# FDTP_MSG_LANG=ja|en picks the messages (default: LC_ALL, LC_MESSAGES, LANG).
# Does nothing when the machine is not a DM250 (/proc/device-tree's
# compatible or model has no "dm250"; FDTP_CONFIGURE_DT replaces
# /proc/device-tree, for the tests).
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
set -eu
DIR=$(cd "$(dirname "$0")" && pwd)
WIFI_PS=${POMERA_WIFI_PS:-keep}
RTC=${POMERA_RTC:-keep}
KERNEL_APT=${POMERA_KERNEL_APT:-keep}
DICT=${POMERA_DICT:-keep}
INTERNAL=${POMERA_INTERNAL:-}
if [ -z "$INTERNAL" ]; then
	if [ "${POMERA_INTERNAL_RO:-no}" = yes ]; then INTERNAL=ro; else INTERNAL=keep; fi
fi
DT=${FDTP_CONFIGURE_DT:-/proc/device-tree}
msg_lang=${FDTP_MSG_LANG:-${LC_ALL:-${LC_MESSAGES:-${LANG:-}}}}
case $msg_lang in auto) msg_lang=${LC_ALL:-${LC_MESSAGES:-${LANG:-}}} ;; esac
say() { case $msg_lang in ja*) printf '%s\n' "$1" ;; *) printf '%s\n' "$2" ;; esac; }

[ "$DICT" = yes ] || [ "$DICT" = no ] || [ "$KERNEL_APT" = yes ] || [ "$KERNEL_APT" = source ] || [ "$WIFI_PS" = off ] || [ "$WIFI_PS" = on ] || [ "$RTC" = yes ] || [ "$INTERNAL" = ro ] || [ "$INTERNAL" = rw ] || [ "$INTERNAL" = no ] || exit 0
model=$(cat "$DT/compatible" "$DT/model" 2>/dev/null | tr '\0' ' ' || true)
case $(printf '%s' "$model" | tr 'A-Z' 'a-z') in
*dm250*) ;;
*) say "Pomera DM250 ではないので、Pomera の設定は飛ばします。" "Not a Pomera DM250: the Pomera settings are skipped."; exit 0 ;;
esac
[ "$(id -u)" = 0 ] || { say "Pomera の設定には root が要ります（sudo make install）" "The Pomera settings need root (sudo make install)" >&2; exit 1; }

case $WIFI_PS in
 off) sh "$DIR/pomera_wifi_ps.sh" off ;;
 on) sh "$DIR/pomera_wifi_ps.sh" on ;;
esac
if [ "$RTC" = yes ]; then timedatectl set-local-rtc 0; fi
case $INTERNAL in
ro)
	say "== 内蔵メモリの読み取り専用マウント ==" "== Read-only mount of the internal memory =="
	sh "$DIR/pomera_mount_internal.sh" persist || say "マウントの設定は行いませんでした（上の理由）。" "The mount was not set up (see above)."
	;;
rw)
	say "== 内蔵メモリの読み書きマウント ==" "== Read-write mount of the internal memory =="
	sh "$DIR/pomera_mount_internal.sh" persist rw || say "マウントの設定は行いませんでした（上の理由）。" "The mount was not set up (see above)."
	;;
no)
	# "Do not mount" this time: a mount an earlier install set up is removed.
	if sh "$DIR/pomera_mount_internal.sh" persisted 2>/dev/null; then
		say "== 内蔵メモリのマウントをやめる ==" "== Removing the internal memory mount =="
		sh "$DIR/pomera_mount_internal.sh" unpersist || true
	fi
	;;
esac
# The ATOK proper nouns in the user's Mozc (pomera_atok_mozc.py), as that
# user (sudo's SUDO_USER; nothing for root itself): added with the
# dictionaries' mount, taken out with it.
atok_mozc() {
	u=${SUDO_USER:-}
	[ -n "$u" ] && [ "$u" != root ] && command -v python3 >/dev/null && command -v runuser >/dev/null || return 0
	h=$(getent passwd "$u" | cut -d: -f6)
	[ -n "$h" ] || return 0
	runuser -u "$u" -- env -u XDG_CONFIG_HOME HOME="$h" FDTP_MSG_LANG="$msg_lang" ${FDTP_DICT_BIN:+FDTP_DICT_BIN="$FDTP_DICT_BIN"} \
		python3 "$DIR/pomera_atok_mozc.py" "$1"
}
case $DICT in
 yes)
	if sh "$DIR/pomera_mount_dict.sh" persist; then
		say "== ATOK の固有名詞を日本語入力（Mozc）へ ==" "== ATOK proper nouns into the input method (Mozc) =="
		atok_mozc install || say "ATOK の固有名詞は入れませんでした（上の理由）。" "The ATOK proper nouns were not added (see above)."
	else say "辞書のマウントは設定しませんでした（上の理由）。" "The dictionary mount was not set up (see above)."
	fi ;;
 no) sh "$DIR/pomera_mount_dict.sh" unpersist; atok_mozc remove || true ;;
esac
case $KERNEL_APT in
 yes)
	# A config.mk from 1.18 or earlier: installing pomera-kernel on another
	# image is not done any more.
	say "pomera-kernel（試験版）を入れる設定は、FDTP 1.19 で外しました（何もしません）。pomera-kernel とおすすめの設定が最初から入った SD イメージを勧めます: https://github.com/yasoteien/pomera-dm250-image" \
		"Installing pomera-kernel (test release) was dropped in FDTP 1.19 (nothing is done). We recommend the SD image that comes with pomera-kernel and the recommended settings: https://github.com/yasoteien/pomera-dm250-image" ;;
 source) FDTP_MSG_LANG=$msg_lang sh "$DIR/pomera_kernel_apt.sh" source ;;
esac
