#!/bin/sh
# The signed apt source of pomera-kernel (the kernel of the own SD image):
# add it, or inspect/remove it (never the kernel itself).
#   sh pomera_kernel_apt.sh source    add the source and its public key (root)
#   sh pomera_kernel_apt.sh remove    remove the source; the key only when no
#                                     other apt source uses it (the own SD
#                                     image's fdtp.sources is signed with it)
#   sh pomera_kernel_apt.sh status    exit 0 when remove would remove something
# Installing pomera-kernel on another image (ichinomoto's) was dropped in
# FDTP 1.19 ("install" says so and does nothing): use the own SD image.
# When the package pomera-archive-keyring is installed it owns the key file
# (it may hold newer keys than the copy here), so the key is never written
# or removed by this script.
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
# FDTP_KERNEL_APT_ROOT prefixes system paths for tests; POMERA_KERNEL_APT_URL
# replaces the repository URL.
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2027 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
set -eu
DIR=$(cd "$(dirname "$0")" && pwd)
. "$DIR/pomera_questions.sh"
msg_init
ROOT=${FDTP_KERNEL_APT_ROOT:-}
KEY=$ROOT/usr/share/keyrings/pomera-kernel.asc
SOURCE=$ROOT/etc/apt/sources.list.d/pomera-kernel.sources
URL=${POMERA_KERNEL_APT_URL:-https://yasoteien.github.io/pomera-kernel-apt/}
# The primary fingerprints the bundled key file may hold (space separated).
KEY_FPRS="E9B307FAF435923A22E2A7109110B3116ECA5467 E8511EBFA0BCC9874407189FA48CDB2CB35DCF76"
key_is_packaged() { [ -e "$ROOT/var/lib/dpkg/info/pomera-archive-keyring.list" ] && [ -s "$KEY" ]; }
# Another apt source signed with the same key (other than ours).
key_used_elsewhere() {
	for f in "$ROOT"/etc/apt/sources.list "$ROOT"/etc/apt/sources.list.d/*; do
		[ -f "$f" ] && [ "$f" != "$SOURCE" ] || continue
		grep -q '/usr/share/keyrings/pomera-kernel\.asc' "$f" && return 0
	done
	return 1
}
mode=${1:-}
case $mode in
status)
	[ -e "$SOURCE" ] && exit 0
	[ -e "$KEY" ] && ! key_is_packaged && ! key_used_elsewhere && exit 0
	exit 1 ;;
install)
	say "ichinomoto 氏のイメージへ pomera-kernel（試験版）を入れる道は、FDTP 1.19 で外しました。何もしません。pomera-kernel とおすすめの設定が最初から入った SD イメージを勧めます: $FDTP_IMAGE_URL" \
		"Installing pomera-kernel (test release) on ichinomoto's image was dropped in FDTP 1.19: nothing is done. We recommend the SD image that comes with pomera-kernel and the recommended settings: $FDTP_IMAGE_URL" >&2
	exit 2 ;;
source|remove) ;;
*) echo "usage: sh $0 source|remove|status" >&2; exit 2 ;;
esac
[ "${FDTP_CONFIGURE_UID:-$(id -u)}" = 0 ] || {
	say "カーネルの apt の設定には root が要ります。" "The kernel apt settings need root." >&2; exit 1;
}
if [ "$mode" = remove ]; then
	rm -f "$SOURCE"
	if key_is_packaged; then
		:
	elif key_used_elsewhere; then
		say "公開鍵 /usr/share/keyrings/pomera-kernel.asc は、ほかの apt の配布元（FDTP など）が使っているので残します。" \
			"The public key /usr/share/keyrings/pomera-kernel.asc is kept: another apt source (such as FDTP's) uses it."
	else
		rm -f "$KEY"
	fi
	exit 0
fi
if ! key_is_packaged; then
command -v gpg >/dev/null 2>&1 || {
	say "公開鍵の指紋を確かめるには gpg が要ります。" "Checking the public key fingerprint needs gpg." >&2; exit 1;
}
# Read the bundled key without importing keys or using the user's keyring.
# An empty, throwaway home: $DIR is the package's own (read-only under /usr).
gpghome=$(mktemp -d)
key_info=$(gpg --batch --no-options --no-keyring --trust-model always --no-auto-check-trustdb --lock-never \
	--homedir "$gpghome" --show-keys --with-colons "$DIR/pomera-kernel.asc") || { rm -rf "$gpghome"; exit 1; }
rm -rf "$gpghome"
fingerprint=$(printf '%s\n' "$key_info" | awk -F: '$1 == "pub" { primary=1; next } $1 == "fpr" && primary { print $10; primary=0 }')
ok=
for k in $fingerprint; do
	case " $KEY_FPRS " in *" $k "*) ok=yes ;; *) ok=; break ;; esac
done
[ "$ok" = yes ] || {
	say "公開鍵の指紋が一致しません。何も設定しません。" "Public key fingerprint mismatch: nothing was set up." >&2; exit 1;
}
fi
install -d "$(dirname "$KEY")" "$(dirname "$SOURCE")"
key_is_packaged || install -m 644 "$DIR/pomera-kernel.asc" "$KEY"
cat > "$SOURCE" <<EOF
Types: deb
URIs: $URL
Suites: stable
Components: main
Architectures: armhf
Signed-By: /usr/share/keyrings/pomera-kernel.asc
EOF
chmod 644 "$SOURCE"
