#!/bin/sh
# fdtp-pomera-setup: the Pomera DM250 settings that ./configure asks about
# and sudo make install makes, for FDTP installed from the .deb (it puts
# this file at /usr/sbin/fdtp-pomera-setup and the rest of this directory
# at /usr/share/fdtp/pomera). From the source tree: sudo sh pomera/pomera_setup.sh.
#
#   sudo fdtp-pomera-setup [--yes]          the questions of ./configure (Wi-Fi
#                                           power saving, the mount mode of the
#                                           internal memory, stock dictionaries,
#                                           the hardware clock, installing libheif
#                                           for HEIC when it is missing), each
#                                           after what it does and how to undo
#                                           it; then the settings answered yes
#   sudo fdtp-pomera-setup --undo [--yes]   undo what is set
#   sudo fdtp-pomera-setup --status         list what is set; exit 0 when
#                                           something is (the .deb's prerm)
# The own SD image (pomera-kernel) already has the recommended answers;
# its first boot sets up the internal memory and the dictionaries, and its
# login notice points here when that could not be done.
# On another kernel (ichinomoto's image) nothing is asked: its workarounds
# stay frozen in FDTP 1.18 (legacy_notice in pomera_questions.sh).
# Reboot afterwards when it says so.
# --yes, or no terminal, takes every default.
# Does nothing on anything but a DM250. The language of the messages is
# that of ./configure (LC_ALL, LC_MESSAGES, LANG; English on the Linux console).
# For the tests: FDTP_CONFIGURE_DT, FDTP_CONFIGURE_UID, FDTP_CONFIGURE_PROBE,
# FDTP_CONFIGURE_TTY, FDTP_CONFIGURE_HEIF and FDTP_CONFIGURE_APT as in ./configure;
# FDTP_POMERA_DIR, where the scripts are; FDTP_KERNEL_APT_ROOT, FDTP_WIFI_PS_ROOT
# and FDTP_LEGACY_ROOT prefix the paths of those scripts and of the 1.18 leftovers.
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
set -u
if [ -n "${FDTP_POMERA_DIR:-}" ]; then PDIR=$FDTP_POMERA_DIR
else
	here=$(cd "$(dirname "$0")" && pwd)
	if [ -f "$here/pomera_questions.sh" ]; then PDIR=$here; else PDIR=/usr/share/fdtp/pomera; fi
fi
[ -f "$PDIR/pomera_questions.sh" ] || { echo "fdtp-pomera-setup: $PDIR/pomera_questions.sh is missing" >&2; exit 1; }
DT=${FDTP_CONFIGURE_DT:-/proc/device-tree}
UID_NOW=${FDTP_CONFIGURE_UID:-$(id -u)}
# The stock dictionaries are read by fdtp-dict (the armhf .deb); without it
# FDTP cannot use them, so pomera_questions.sh does not ask.
if [ -x "${FDTP_DICT_BIN:-/usr/bin/fdtp-dict}" ]; then PQ_DICT_READER=yes; else PQ_DICT_READER=no; fi
. "$PDIR/pomera_questions.sh"

MODE=setup YES=0
for a; do
	case $a in
	-y|--yes) YES=1 ;;
	--undo) MODE=undo ;;
	--status) MODE=status ;;
	-h|--help) sed -n '2,25p' "$0"; exit 0 ;;
	*) echo "fdtp-pomera-setup: unknown option $a" >&2; sed -n '7,16p' "$0" >&2; exit 2 ;;
	esac
done
msg_init
tty_init "$YES"

if ! is_dm250 "$DT"; then
	[ "$MODE" = status ] || say "Pomera DM250 ではないので、何もしません。" "Not a Pomera DM250: nothing to do."
	exit 1
fi
if [ "$UID_NOW" != 0 ]; then
	say "root が要ります: sudo fdtp-pomera-setup" "This needs root: sudo fdtp-pomera-setup" >&2
	exit 1
fi

# What is set now, one line each in SET (empty: nothing).
status() {
	SET= DICT_SET= PS_SET= INT_SET= KERNEL_APT_SET=
	if file=$(sh "$PDIR/pomera_wifi_ps.sh" status 2>/dev/null); then
		PS_SET=1
		SET="$SET$(pick "Wi-Fi の省電力をオフにする設定：あり" "Wi-Fi power-saving-off setting: present") ($file)
"
	fi
	if sh "$PDIR/pomera_mount_internal.sh" persisted >/dev/null 2>&1; then
		INT_SET=1
		internal_mode=$(sh "$PDIR/pomera_mount_internal.sh" persisted-mode 2>/dev/null)
		case $internal_mode in
		rw) label=$(pick "内蔵文書：読み書きで使う設定（pomera-internal.service）" "Internal documents: read-write access configured (pomera-internal.service)") ;;
		ro) label=$(pick "内蔵文書：読み取り専用で使う設定（/etc/fstab）" "Internal documents: read-only access configured (/etc/fstab)") ;;
		*) label=$(pick "内蔵文書：自動利用の設定あり（方式を判別できません）" "Internal documents: automatic access configured (mode unknown)") ;;
		esac
		SET="$SET$label
"
	fi
	if sh "$PDIR/pomera_mount_dict.sh" persisted >/dev/null 2>&1; then
		DICT_SET=1
		SET="$SET$(pick "純正電子辞書：読み取り専用で使う設定（/etc/fstab）" "Stock dictionaries: read-only access configured (/etc/fstab)")
"
	fi
	if sh "$PDIR/pomera_kernel_apt.sh" status >/dev/null 2>&1; then
		KERNEL_APT_SET=1
		SET="$SET$(pick "pomera-kernel（試験版）を apt で入れるための配布元の登録・署名確認用の鍵" "apt distribution source registration / signature verification key for pomera-kernel (test release)")
"
	fi
}

case $MODE in
status)
	status
	[ -n "$SET" ] || exit 1
	printf '%s' "$SET"
	exit 0
	;;
undo)
	[ -z "$CONSOLE_NOTE" ] || echo "(LANG is ja*, but the Linux console cannot show Japanese: the messages are in English.)"
	say "== FDTP の Pomera の設定を戻す ==" "== Undo FDTP's Pomera settings =="
	status
	reboot=no
	say "時計の読み取り設定は --undo の対象外です。" "Hardware clock interpretation is outside --undo."
	if [ -z "$SET" ]; then
		say "このコマンドで解除できる追加設定はありません。時計の読み取り設定は対象外です。" "There are no additional settings this command can remove. Hardware clock interpretation is outside its scope."
		legacy_leftovers
		exit 0
	fi
	say "今あるもの:" "Set now:"
	printf '%s' "$SET" | sed 's/^/  /'
	if [ -n "$PS_SET$INT_SET$DICT_SET" ]; then
		say "一覧にある追加設定だけを解除します。内蔵文書の現在の利用状態は、再起動まで残ります。" \
			"Only the listed additional settings are removed. Current internal document access remains until reboot."
	fi
	[ -z "$DICT_SET" ] || say "電子辞書の現在のマウントも、切り離すか再起動するまで残ります。" "The current dictionary mount also remains until unmount or reboot."
	[ -z "$KERNEL_APT_SET" ] || say "pomera-kernel（試験版）を apt で入れるための配布元の登録を外します。署名確認用の鍵は、ほかの配布元（FDTP など）が使っていなければ外します。カーネルは外しません。" "Remove the apt distribution source registration for pomera-kernel (test release); its signature verification key too, unless another source (such as FDTP's) uses it. The kernel stays installed."
	ask_yn y "一覧の FDTP の追加設定を解除しますか？
はいの場合：解除
いいえの場合：残す
入力:" "Remove the listed FDTP additional settings?
If yes: remove
If no: keep
Answer:"
	if [ "$ANSWER" = yes ]; then
		[ -z "$PS_SET" ] || sh "$PDIR/pomera_wifi_ps.sh" on
		[ -z "$INT_SET" ] || { sh "$PDIR/pomera_mount_internal.sh" unpersist && reboot=yes; }
		[ -z "$DICT_SET" ] || { sh "$PDIR/pomera_mount_dict.sh" unpersist && reboot=yes; }
		[ -z "$KERNEL_APT_SET" ] || sh "$PDIR/pomera_kernel_apt.sh" remove
	fi
	legacy_leftovers
	[ "$reboot" = no ] || say "再起動してください（sudo reboot）。" "Please reboot (sudo reboot)."
	exit 0
	;;
esac

[ -z "$CONSOLE_NOTE" ] || echo "(LANG is ja*, but the Linux console cannot show Japanese: the messages are in English.)"
say "FDTP の Pomera DM250 の設定（${PDIR}）" "FDTP's Pomera DM250 settings ($PDIR)"
echo
ask_pomera
echo
ask_heif
echo
# 3 (do not mount) changes something only when an earlier mount is set up.
if [ "$INTERNAL" = no ] && ! sh "$PDIR/pomera_mount_internal.sh" persisted 2>/dev/null; then INTERNAL=keep; fi
# Wi-Fi power saving: only a change from what the file says now is made.
if sh "$PDIR/pomera_wifi_ps.sh" status >/dev/null 2>&1; then
	[ "$WIFI_PS" != off ] || WIFI_PS=keep
else
	[ "$WIFI_PS" != on ] || WIFI_PS=keep
fi
if [ "$DICT" = keep ] && [ "$INTERNAL" = keep ] && [ "$WIFI_PS" = keep ] && [ "$RTC" != yes ] && [ "$KERNEL_APT" != yes ] && [ "$KERNEL_APT" != source ]; then
	say "Pomera 固有の追加設定は変更しませんでした。" "Pomera-specific additional settings were not changed."
	exit 0
fi
if [ "$TTY" = yes ]; then
	POMERA_KERNEL_APT=$KERNEL_APT POMERA_WIFI_PS=$WIFI_PS POMERA_RTC=$RTC POMERA_DICT=$DICT POMERA_INTERNAL=$INTERNAL FDTP_MSG_LANG=$MSG FDTP_CONFIGURE_DT=$DT sh "$PDIR/install_pomera.sh"
else
	POMERA_KERNEL_APT=$KERNEL_APT POMERA_WIFI_PS=$WIFI_PS POMERA_RTC=$RTC POMERA_DICT=$DICT POMERA_INTERNAL=$INTERNAL FDTP_MSG_LANG=$MSG FDTP_CONFIGURE_DT=$DT sh "$PDIR/install_pomera.sh" </dev/null
fi
