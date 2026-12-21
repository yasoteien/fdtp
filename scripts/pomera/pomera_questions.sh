# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
# The Pomera DM250 questions, in one place: sourced (". FILE") by
# ../configure (before make install) and by pomera_setup.sh (the .deb's
# fdtp-pomera-setup, after apt install). Not run by itself. Each question
# comes after what it does and how to undo it. Plain sh (dash). The libheif
# question (HEIC) is asked on any Debian, not only on a DM250.
#
# msg_init                 MSG=ja|en from LC_ALL, LC_MESSAGES, LANG (the first
#                          set; ja* is Japanese, but not on the Linux console,
#                          which cannot show it: then CONSOLE_NOTE=1);
#                          locale_now is that value
# pick JA EN, say JA EN, warn JA EN
# tty_init YES             TTY=yes|no (whether to ask: stdin is a terminal and
#                          YES is not 1; FDTP_CONFIGURE_TTY=yes|no replaces it,
#                          for the tests) and why (said when not asking)
# ask_yn y|n JA EN         ANSWER=yes|no; without a terminal the default, said so
# is_dm250 DT              true when DT/compatible or DT/model has "dm250"
# own_kernel               directory /usr/lib/pomera-kernel/$(uname -r),
#                          FDTP_CONFIGURE_OWNKERNEL=yes|no overrides it
# ask_pomera               with pomera-kernel (the kernel of the own SD image):
#                          the questions below, then ask_rtc (LOCAL only) and
#                          ask_kernel_apt; with any other kernel (ichinomoto's
#                          image): only legacy_notice, nothing is asked
# ask_wifi_ps              WIFI_PS=on (keep the kernel default, power saving on)|off;
#                          POMERA_WIFI_PS_DEFAULT=y keeps it
# ask_kernel_apt           KERNEL_APT=source|keep: with pomera-kernel, its apt
#                          source is added when missing (nothing is asked)
# ask_rtc                  RTC=yes|keep; FDTP_CONFIGURE_ADJTIME replaces /etc/adjtime
# legacy_notice            on a kernel that is not pomera-kernel: says that the
#                          workarounds for it stay frozen in FDTP 1.18 and the
#                          own SD image is recommended; never fails, never reads
# legacy_leftovers         lists the files the 1.18 workarounds left (PIO
#                          backup, pdcharge, CVE nftables, udev, watchdog) and
#                          where their undo scripts are; FDTP_LEGACY_ROOT
#                          prefixes the paths (the tests)
# ask_internal             the internal memory: INTERNAL=ro|rw|no (asked only
#                          when root and a FAT is found there; keep when the
#                          question was skipped: the setting is left as it is)
# ask_dict                 stock dictionaries: DICT=yes|no|keep; root and a
#                          successful fixed-p6 probe required (default yes)
# ask_heif                 libheif for HEIC (iPhone photos), which FDTP reads
#                          with dlopen when one is opened: when it is missing,
#                          root is asked to install it with apt; others are
#                          told the apt line. HEIF=yes|no (yes: there now)
# The caller sets PDIR (this directory) and UID_NOW (id -u).
# Up to FDTP 1.18 this also asked about the workarounds for the kernel of
# ichinomoto's image (Wi-Fi PIO and watchdog, PD hub charging, the
# CVE-2026-98432 nftables rules); they are kept frozen in 1.18 (the
# ichinomoto-kernel branch), not here.
# FDTP_CONFIGURE_DICT_PROBE replaces the dictionary probe (exit 0: found);
# FDTP_CONFIGURE_PROBE replaces the internal memory probe (the tests);
# FDTP_CONFIGURE_HEIF=yes|no whether libheif is installed, and
# FDTP_CONFIGURE_APT the apt-get command (the tests).

msg_init() {
	locale_now=${LC_ALL:-${LC_MESSAGES:-${LANG:-}}}
	case ${FDTP_MSG_LANG:-auto} in auto) ;; *) locale_now=$FDTP_MSG_LANG ;; esac
	case $locale_now in ja*) MSG=ja ;; *) MSG=en ;; esac
	CONSOLE_NOTE=
	if [ "$MSG" = ja ] && [ "${TERM:-}" = linux ]; then MSG=en; CONSOLE_NOTE=1; fi
}
pick() { if [ "$MSG" = ja ]; then printf '%s' "$1"; else printf '%s' "$2"; fi; }
say() { printf '%s\n' "$(pick "$1" "$2")"; }
warn() { printf '%s\n' "$(pick "注意: $1" "warning: $2")"; }

tty_init() {
	if [ -n "${FDTP_CONFIGURE_TTY:-}" ]; then TTY=$FDTP_CONFIGURE_TTY
	elif [ -t 0 ]; then TTY=yes
	else TTY=no
	fi
	[ "$1" = 1 ] && TTY=no
	why=$(if [ "$1" = 1 ]; then echo "--yes"; else pick "端末ではない" "not a terminal"; fi)
}

kernel_intro() {
	[ "${KERNEL_INTRO_SHOWN:-no}" = yes ] && return 0
	say "pomera-kernel（試験版）は、Linux 6.18 系の長期保守版に、DM250 用の直しを足したカーネルです。カーネルは機器を動かす Linux の中核部分です。" \
		"pomera-kernel (test release) is a kernel based on the Linux 6.18 longterm series with fixes for the DM250. A kernel is the core of Linux that operates the hardware."
	KERNEL_INTRO_SHOWN=yes
}
question_hint() {
	[ "${QUESTION_HINT_SHOWN:-no}" = yes ] && return 0
	say "はいは y、いいえは n。何も入力せず Enter を押すと、[Y/n]・[y/N] の大文字の方を選びます。" \
		"Enter y for yes or n for no. Press Enter without typing to choose the uppercase answer in [Y/n] or [y/N]."
	QUESTION_HINT_SHOWN=yes
}

ask_yn() {
	question_hint
	q=$(pick "$2" "$3")
	if [ "$1" = y ]; then hint='[Y/n]'; else hint='[y/N]'; fi
	if [ "$TTY" != yes ]; then
		if [ "$1" = y ]; then ANSWER=yes; else ANSWER=no; fi
		printf '%s %s %s\n' "$q" "$hint" "$(pick "→ ${ANSWER}（既定の答え、${why}）" "-> $ANSWER (the default, $why)")"
		return
	fi
	while :; do
		printf '%s %s ' "$q" "$hint"
		if ! read -r a; then a=; echo; fi
		case $a in
		'') if [ "$1" = y ]; then ANSWER=yes; else ANSWER=no; fi; return ;;
		y|Y|yes|Yes|YES|はい) ANSWER=yes; return ;;
		n|N|no|No|NO|いいえ) ANSWER=no; return ;;
		*) say "y か n で答えてください。" "Please answer y or n." ;;
		esac
	done
}

own_kernel() {
	case ${FDTP_CONFIGURE_OWNKERNEL:-} in yes) return 0 ;; no) return 1 ;; esac
	[ -d "/usr/lib/pomera-kernel/$(uname -r)" ]
}

is_dm250() {
	case $(cat "$1/compatible" "$1/model" 2>/dev/null | tr '\0' ' ' | tr 'A-Z' 'a-z') in
	*dm250*) return 0 ;;
	*) return 1 ;;
	esac
}

ask_internal() {
	INTERNAL=keep
	say "== 内蔵文書を Linux で使う設定（Pomera DM250 だけ） ==" "== Using internal documents in Linux (Pomera DM250 only) =="
	found_fs=
	if [ "$UID_NOW" != 0 ]; then
		say "内蔵メモリの位置を確かめるには root が要ります（sudo ./configure なら確かめられます）。今は飛ばします。" \
			"Finding the internal memory needs root (sudo ./configure can do it). Skipped for now."
		return
	fi
	if [ -n "${FDTP_CONFIGURE_PROBE:-}" ]; then found_fs=$(eval "$FDTP_CONFIGURE_PROBE" 2>/dev/null | head -1)
	else found_fs=$(sh "$PDIR/pomera_mount_internal.sh" fstype 2>/dev/null | head -1)
	fi
	case $found_fs in vfat|exfat) ;; *)
		say "この Pomera では内蔵メモリの位置が分からないので飛ばします。" \
			"The internal memory was not found where it is on the Japanese DM250: skipped."
		return ;;
	esac
	if [ "$MSG" = ja ]; then cat <<EOF
標準 OS（ポメラのモード）の文書がある内蔵メモリ（${found_fs}）を
/mnt/pomera-internal で使えるようにつなぎます（マウント）。FDTP から利用できます。
  1. 読み取り専用（既定）: /etc/fstab に 1 行追加します。
     元の fstab は /etc/fstab.bak-internal に保存します。
  2. 読み書き: 起動後に pomera-internal.service が点検してマウントします。
  3. 起動時に自動で使う設定を解除する
     現在利用中の状態は、再起動または手動で切り離すまで残ります。
設定をやめるには: sudo sh $PDIR/pomera_mount_internal.sh unpersist
EOF
	else cat <<EOF
Connect the internal memory containing stock OS documents (Pomera mode;
${found_fs}) at /mnt/pomera-internal for use by FDTP (mounting).
  1. Read-only (default): adds a line to /etc/fstab and saves the original
     as /etc/fstab.bak-internal.
  2. Read-write: pomera-internal.service checks and mounts it after boot.
  3. Remove automatic access at boot
     Current access remains until reboot or manual unmounting.
To stop either setting: sudo sh $PDIR/pomera_mount_internal.sh unpersist
EOF
	fi
	question_hint
	if [ "$TTY" != yes ]; then
		INTERNAL=ro
		printf '%s\n' "$(pick "ポメラの内蔵文書を Linux でどう使いますか（1 読むだけ〈Enter 時の既定〉／2 編集・保存も行う／3 起動時に自動で使う設定を解除する）[1/2/3] → 1（既定の答え、${why}）" "How should Linux use the Pomera internal documents (1 read only, default on Enter / 2 edit and save too / 3 remove automatic access at boot)? [1/2/3] -> 1 (the default, $why)")"
		return
	fi
	while :; do
		printf '%s ' "$(pick 'ポメラの内蔵文書を Linux でどう使いますか（1 読むだけ〈Enter 時の既定〉／2 編集・保存も行う／3 起動時に自動で使う設定を解除する）[1/2/3]:' 'How should Linux use the Pomera internal documents (1 read only, default on Enter / 2 edit and save too / 3 remove automatic access at boot)? [1/2/3]:')"
		if ! read -r a; then a=; echo; fi
		case $a in
		''|1) INTERNAL=ro; return ;;
		3) INTERNAL=no; return ;;
		2)
			# Already read-write: no need to explain and confirm the risk again.
			if [ "$(sh "$PDIR/pomera_mount_internal.sh" persisted-mode 2>/dev/null)" = rw ]; then
				say "今も読み書きの設定です。そのまま続けます。" "Read-write is already set; keeping it."
				INTERNAL=rw; return
			fi
			if [ "$MSG" = ja ]; then cat <<EOF
読み書きを選ぶと Linux から内蔵メモリに書けます。純正のポメラのモードでも同じファイルが見えます。
Pomera が止まった時に書いていたファイルは、戻らないことがあります。
起動時は「使用中」の印だけを見ます。前回正常に終了しなかった印がある場合だけ、
起動後に fsck.fat -n（読むだけ）で点検します。
点検中は内蔵文書を使えるようになるまで待つ場合があります。
dosfstools が純正 OS の Shift_JIS の短い名前を誤って改名するため、自動修復はしません。
純正 OS の名前の付け方など、問題ないと確認済みの指摘だけなら読み書きを許可し、
それ以外は読むだけにして、
ログイン時と FDTP 起動時に結果を知らせます。
点検には dosfstools（fsck.fat）が要ります。無い時は sudo apt install dosfstools
やめるには: sudo sh $PDIR/pomera_mount_internal.sh unpersist
EOF
			else cat <<EOF
Read-write lets Linux write to the internal memory. The same files are visible
in the stock Pomera mode. A file being written when the Pomera stops may be lost.
At boot only the in-use flag is checked. Only if it indicates an unclean shutdown,
fsck.fat -n checks the memory after boot without writing to it.
You may need to wait for the check before the internal documents become available.
There is no automatic repair: dosfstools can incorrectly rename Shift_JIS short
names used by the stock OS. Read-write access is allowed only for findings known
to be harmless, such as stock OS naming conventions; otherwise access is read-only. The result is shown at login and when FDTP starts.
The check needs dosfstools (fsck.fat): sudo apt install dosfstools
To stop it: sudo sh $PDIR/pomera_mount_internal.sh unpersist
EOF
			fi
			ask_yn n "内蔵メモリの文書を Linux から編集・保存できる設定にしますか？
はいの場合：読み書きを許可
いいえの場合：使い方の選択に戻る
入力:" "Allow Linux to edit and save internal documents?
If yes: allow read-write access
If no: return to the access choices
Answer:"
			if [ "$ANSWER" = yes ]; then INTERNAL=rw; return; fi ;;
		*) say "1・2・3 のどれかで答えてください。" "Please answer 1, 2 or 3." ;;
		esac
	done
}

# DICT=keep when root or the fixed p6 probe is unavailable. The installer
# repeats the real probe; this replacement is only for the questions' tests.
ask_dict() {
	DICT=keep
	[ "$UID_NOW" = 0 ] || return 0
	# PQ_DICT_READER=no (configure: a tree without fdtp-dict's source, e.g.
	# the public one; pomera_setup.sh: no fdtp-dict installed): FDTP cannot
	# read them, so no question.
	[ "${PQ_DICT_READER:-yes}" = yes ] || [ -n "${FDTP_CONFIGURE_DICT_PROBE:-}" ] || return 0
	if [ -n "${FDTP_CONFIGURE_DICT_PROBE:-}" ]; then
		(eval "$FDTP_CONFIGURE_DICT_PROBE") >/dev/null 2>&1 || return 0
	else
		sh "$PDIR/pomera_mount_dict.sh" probe >/dev/null 2>&1 || return 0
	fi
	say "== 純正の電子辞書（Pomera DM250 だけ） ==" "== Stock electronic dictionaries (Pomera DM250 only) =="
	if [ "$MSG" = ja ]; then cat <<EOF
本体 eMMC の純正電子辞書を /mnt/pomera-dict に読み取り専用でマウントします。
/etc/fstab に 1 行追加し、元は /etc/fstab.bak-dict に保存します。
ジャーナルの再生はせず、eMMC には書き込みません。辞書データのコピーは作りません。
FDTP の小説エディタで Ctrl+J（選んだ語・カーソルの所の語）と F3（語を打つ）で引けます。
あわせて、ATOK のスポーツ・アニメ・エンタメ辞書の固有名詞を日本語入力（Mozc）に足します
（人名辞書は足すが切ってあります。使う時は pomera_atok_mozc.py names on）。
いいえを選ぶと起動時の自動マウント設定を解除します。現在のマウントは残ります。
戻すには: sudo sh $PDIR/pomera_mount_dict.sh unpersist
すぐ切り離すには: sudo sh $PDIR/pomera_mount_dict.sh umount
EOF
	else cat <<EOF
Mount the stock electronic dictionaries on the internal eMMC read-only at /mnt/pomera-dict.
Adds one line to /etc/fstab; saves the original as /etc/fstab.bak-dict.
No journal replay, eMMC writes or dictionary copies. In FDTP's novel editor,
Ctrl+J looks up the selection or the word at the cursor and F3 a typed word.
The proper nouns of ATOK's sports, anime and entertainment dictionaries also go
into the input method (Mozc); the personal names one is added switched off
(pomera_atok_mozc.py names on to use it).
Choosing no removes automatic mounting at boot; the current mount remains.
To undo: sudo sh $PDIR/pomera_mount_dict.sh unpersist
To unmount now: sudo sh $PDIR/pomera_mount_dict.sh umount
EOF
	fi
	ask_yn y "純正の電子辞書を FDTP で使えるようにしますか？
はいの場合：読み取り専用の自動マウントを設定
いいえの場合：自動マウント設定を解除
入力:" "Make the stock electronic dictionaries available to FDTP?
If yes: configure automatic read-only mounting
If no: remove automatic mounting
Answer:"
	DICT=$ANSWER
}

HEIF_PKGS='libheif1 libheif-plugin-libde265'
heif_have() {
	case ${FDTP_CONFIGURE_HEIF:-} in yes) return 0 ;; no) return 1 ;; esac
	if command -v dpkg-query >/dev/null 2>&1; then
		for p in $HEIF_PKGS; do
			case $(dpkg-query -W -f='${Status}' "$p" 2>/dev/null) in *" installed") ;; *) return 1 ;; esac
		done
		return 0
	fi
	{ /sbin/ldconfig -p 2>/dev/null || ldconfig -p 2>/dev/null; } | grep -q 'libheif\.so\.1 '
}

ask_heif() {
	say "== HEIC（iPhone の写真） ==" "== HEIC (iPhone photos) =="
	if heif_have; then
		HEIF=yes
		say "libheif があるので、HEIC の写真を画像の表示で開けます。" "libheif is installed: the image viewer opens HEIC photos."
		return
	fi
	HEIF=no
	apt=${FDTP_CONFIGURE_APT:-apt-get}
	if [ "$UID_NOW" != 0 ] || ! command -v "${apt%% *}" >/dev/null 2>&1; then
		say "HEIC を開くには libheif が要ります。入れるには: sudo apt install $HEIF_PKGS" \
			"Opening HEIC needs libheif. To install it: sudo apt install $HEIF_PKGS"
		return
	fi
	if [ "$MSG" = ja ]; then cat <<EOF
iPhone のカメラの写真（HEIC）を FDTP の画像の表示で開くための部品
（${HEIF_PKGS}）を apt で入れます。
FDTP は libheif を写真を開く時に読むので、入れなくても FDTP は動きます（HEIC だけ開けません）。
あとで入れても FDTP の作り直しは要りません。
外すには: sudo apt remove $HEIF_PKGS
EOF
	else cat <<EOF
Installs $HEIF_PKGS with apt, for opening iPhone camera photos (HEIC)
in FDTP's image viewer. FDTP reads libheif when a photo is opened: without it
FDTP still works (only HEIC does not open), and installing it later needs no rebuild.
To remove it: sudo apt remove $HEIF_PKGS
EOF
	fi
	ask_yn y "HEIC の写真を開く部品 libheif を入れますか？
はいの場合：apt で導入
いいえの場合：導入せず HEIC は開けない
入力:" "Install libheif to open HEIC photos?
If yes: install through apt
If no: skip installation; HEIC cannot be opened
Answer:"
	if [ "$ANSWER" != yes ]; then
		say "入れませんでした。あとで入れるには: sudo apt install $HEIF_PKGS" \
			"Not installed. To install it later: sudo apt install $HEIF_PKGS"
	elif $apt install -y $HEIF_PKGS; then
		HEIF=yes
	else
		say "入りませんでした（上の理由）。あとで入れるには: sudo apt install $HEIF_PKGS" \
			"It was not installed (see above). To install it later: sudo apt install $HEIF_PKGS"
	fi
}

# pomera-kernel needs none of the workarounds of FDTP 1.18 (it has the DMA,
# charging and CVE fixes). Only Wi-Fi power saving is a choice.
POMERA_WIFI_PS_DEFAULT=${POMERA_WIFI_PS_DEFAULT:-y}
ask_wifi_ps() {
	ask_yn "$POMERA_WIFI_PS_DEFAULT" "Wi-Fi の省電力をオンにしますか？
はいの場合：以前の省電力オフ設定も解除
いいえの場合：省電力をオフ
入力:" "Enable Wi-Fi power saving?
If yes: also remove earlier power-saving-off settings
If no: turn power saving off
Answer:"
	if [ "$ANSWER" = yes ]; then WIFI_PS=on; else WIFI_PS=off; fi
}
ask_rtc() {
	RTC=keep
	[ "$(sed -n '3p' "${FDTP_CONFIGURE_ADJTIME:-/etc/adjtime}" 2>/dev/null)" = LOCAL ] || return 0
	say "ポメラ内蔵の時計（RTC）は協定世界時（UTC）を保存しますが、/etc/adjtime は現地時間として読む設定（LOCAL）です。ネットにつながずに起動すると時刻がずれる原因になります（日本時間の場合は 9 時間）。timedatectl set-local-rtc 0 で読み取り方を UTC に変えます。戻すには: sudo timedatectl set-local-rtc 1" \
		"The Pomera hardware clock (RTC) stores Coordinated Universal Time (UTC), but /etc/adjtime is set to read local time (LOCAL). This can shift the time when booting without a network (9 hours for Japan time). timedatectl set-local-rtc 0 changes the interpretation to UTC. To undo: sudo timedatectl set-local-rtc 1"
	ask_yn y "時刻のずれを直すため、内蔵時計を UTC として読み取る設定に変えますか？
はいの場合：変更
いいえの場合：現在の設定を残す
入力:" "Read the hardware clock as UTC to correct the time shift?
If yes: change
If no: keep the current setting
Answer:"
	[ "$ANSWER" != yes ] || RTC=yes
}

# With pomera-kernel its apt source is added when missing (an install that
# predates it); nothing is asked. Installing pomera-kernel on another image
# is not offered any more (FDTP 1.18 did, for ichinomoto's image).
ask_kernel_apt() {
	KERNEL_APT=keep
	own_kernel || return 0
	if ! sh "$PDIR/pomera_kernel_apt.sh" status >/dev/null 2>&1; then KERNEL_APT=source; fi
	return 0
}

# FDTP 1.18 is the last version with the workarounds for the kernel of
# ichinomoto's Debian 13 image; the public tree keeps them on this branch.
FDTP_FROZEN_URL=https://github.com/yasoteien/fdtp/tree/ichinomoto-kernel
FDTP_IMAGE_URL=https://github.com/yasoteien/pomera-dm250-image
legacy_notice() {
	say "== ichinomoto 氏のイメージのカーネルで動いています ==" "== Running on the kernel of ichinomoto's image =="
	say "このカーネル向けの FDTP の設定と対策（Wi-Fi の PIO・停止時の自動再起動、PD ハブ経由の充電、CVE-2026-98432 の対策）は、FDTP 1.18 で凍結しました。FDTP 1.19 からは扱わないので、ここでは Pomera の設定を何も聞かず、何も変えません。" \
		"FDTP's settings and workarounds for this kernel (Wi-Fi PIO and automatic restart, PD hub charging, the CVE-2026-98432 mitigation) were frozen in FDTP 1.18. FDTP 1.19 no longer handles them, so no Pomera settings are asked about or changed here."
	say "FDTP とおすすめの設定が最初から入った、DM250 用の SD イメージ（自前のカーネル）を勧めます: $FDTP_IMAGE_URL" \
		"We recommend the SD image for the DM250 (with its own kernel), which comes with FDTP and the recommended settings: $FDTP_IMAGE_URL"
	say "FDTP 1.18 の台本は、凍結した branch に残してあります: $FDTP_FROZEN_URL" \
		"The FDTP 1.18 scripts are kept on the frozen branch: $FDTP_FROZEN_URL"
	return 0
}
# What the 1.18 workarounds left, by the files alone (their scripts are gone).
# The PIO backup is listed only off pomera-kernel: with it the boot data
# belongs to the kernel and U-Boot set.
legacy_leftovers() {
	lr=${FDTP_LEGACY_ROOT:-}
	left=
	if [ -e "$lr/etc/systemd/system/pdcharge.service" ]; then
		left="$left  $(pick "PD ハブ経由の充電の追加プログラム" "Additional PD hub charging program"): /etc/systemd/system/pdcharge.service  (sudo sh pomera_pdcharge.sh remove)
"
	fi
	if [ -e "$lr/etc/nftables.d/fdtp-cve-2026-98432.nft" ]; then
		left="$left  $(pick "CVE-2026-98432 の対策（nftables）" "CVE-2026-98432 mitigation (nftables)"): /etc/nftables.d/fdtp-cve-2026-98432.nft  (sudo sh pomera_cve_2026_98432.sh remove)
"
	fi
	for f in /etc/udev/rules.d/92-pomera-dma.rules /etc/systemd/system.conf.d/90-pomera-watchdog.conf; do
		if [ -e "$lr$f" ]; then
			left="$left  $(pick "Wi-Fi の安定化の旧対策" "Old Wi-Fi stability workaround"): $f  (sudo sh pomera_stability.sh remove-old)
"
		fi
	done
	# The file is named: run from a clone, pomera_dma_pio.sh looks for its
	# backups beside itself, not in /var/lib/fdtp where the .deb's copy put them.
	if ! own_kernel; then
		bk=
		for f in "$lr/var/lib/fdtp/"rsce-backup-*.bin; do [ -f "$f" ] && bk=${f#"$lr"}; done
		if [ -n "$bk" ]; then
			left="$left  $(pick "SD の PIO の書き換え前の控え" "Backup from before the SD's PIO change"): $bk  (sudo sh pomera_dma_pio.sh restore $bk)
"
		fi
	fi
	[ -n "$left" ] || return 0
	say "FDTP 1.18 までの対策が残っています。FDTP 1.19 には外す台本がありません:" \
		"Workarounds from FDTP 1.18 or earlier are still set; FDTP 1.19 has no scripts to remove them:"
	printf '%s' "$left"
	say "外すには、FDTP 1.18 の台本を取り出し（git clone -b ichinomoto-kernel https://github.com/yasoteien/fdtp）、その scripts/pomera で括弧の中のコマンドを流します。" \
		"To remove them, get the FDTP 1.18 scripts (git clone -b ichinomoto-kernel https://github.com/yasoteien/fdtp) and run the command in brackets in its scripts/pomera."
	return 0
}

ask_pomera() {
	WIFI_PS=keep RTC=keep KERNEL_APT=keep INTERNAL=keep DICT=keep
	if ! own_kernel; then
		legacy_notice
		legacy_leftovers
		return 0
	fi
	kernel_intro
	say "pomera-kernel（試験版）には Wi-Fi・PD ハブ経由の充電・通信の脆弱性 CVE-2026-98432 の修正が含まれるため、FDTP 側の追加対策はありません。" \
		"pomera-kernel (test release) includes the fixes for the Wi-Fi, PD hub charging and network vulnerability CVE-2026-98432, so FDTP adds no workarounds."
	legacy_leftovers
	ask_wifi_ps
	echo
	ask_internal
	ask_dict
	echo
	ask_rtc
	ask_kernel_apt
}
