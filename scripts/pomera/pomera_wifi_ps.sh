#!/bin/sh
# Pomera DM250: Wi-Fi (brcmfmac) power saving, as NetworkManager sees it.
# The kernel's default is power saving on. "off" writes one file that turns
# it off for every connection (now and at every boot); "on" removes that file.
#
#   sudo sh pomera_wifi_ps.sh off     power saving off (writes the file, applies it now)
#   sudo sh pomera_wifi_ps.sh on      power saving on (removes the file, applies it now)
#   sh pomera_wifi_ps.sh status       print the file and exit 0 when it is there; exit 1 if not
#
# The file is the one pomera_stability.sh install-ps wrote up to FDTP 1.18,
# so a setting made then is seen and removed the same way.
# For the tests: FDTP_WIFI_PS_ROOT prefixes the path; FDTP_WIFI_PS_IW and
# FDTP_WIFI_PS_SYSTEMCTL replace iw and systemctl; FDTP_CONFIGURE_UID, id -u.
# This file is part of FDTP (File & Directory Tool for Pomera).
# SPDX-FileCopyrightText: 2026 yasoteien
# SPDX-License-Identifier: AGPL-3.0-or-later
set -eu
ROOT=${FDTP_WIFI_PS_ROOT:-}
NM=$ROOT/etc/NetworkManager/conf.d/90-pomera-wifi-powersave.conf
iw=${FDTP_WIFI_PS_IW:-/usr/sbin/iw}
systemctl=${FDTP_WIFI_PS_SYSTEMCTL:-systemctl}
mode=${1:-status}
case $mode in
status)
	[ -f "$NM" ] || exit 1
	echo "$NM"
	exit 0 ;;
off|on) ;;
*) sed -n '2,12p' "$0"; exit 2 ;;
esac
[ "${FDTP_CONFIGURE_UID:-$(id -u)}" = 0 ] || { echo "run with sudo" >&2; exit 1; }
if [ "$mode" = off ]; then
	mkdir -p "$(dirname "$NM")"
	cat > "$NM" <<'EOF'
# pomera_wifi_ps.sh: brcmfmac's power saving off (2 = disable).
[connection]
wifi.powersave = 2
EOF
	"$iw" dev wlan0 set power_save off 2>/dev/null || true
else
	rm -f "$NM"
	"$iw" dev wlan0 set power_save on 2>/dev/null || true
fi
"$systemctl" reload NetworkManager 2>/dev/null || true
