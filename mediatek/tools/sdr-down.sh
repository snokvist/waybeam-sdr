#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 unstablerobotgf
# Back to WiFi: unloading mt7921e replays the undo log, then the stock driver and Bluetooth return.
#   tools/sdr-down.sh      (run as root, with no program holding /dev/mt7921_sdr open)
set -uo pipefail

wifi_if() {
	for n in /sys/class/net/*; do
		[ "$(basename "$(readlink -f "$n/device/driver" 2>/dev/null)")" = mt7921e ] &&
			{ basename "$n"; return 0; }
	done
	return 1
}

for m in mt7921u mt7921s; do	# (one plugged in since: its driver has come by itself, and holds mt7921_common)
	[ -e /sys/module/$m/initstate ] || continue
	rmmod $m && echo $m >>/run/mt7921-others
done
for m in mt7921e mt7921_common; do	# (one that is gone: sdr-up.sh stopped half way)
	[ -e /sys/module/$m/initstate ] || continue
	rmmod $m || { echo "rmmod failed (is /dev/mt7921_sdr still open?)"; exit 1; }
done
dmesg | grep -E 'sdr: (undo|stream stopped)' | tail -2 | sed -E 's/^.*sdr: //'
modprobe mt7921e
if [ -e /run/mt7921-others ]; then
	sort -u /run/mt7921-others | while read -r m; do modprobe "$m" && echo "$m is back"; done
	rm -f /run/mt7921-others
fi
for _ in $(seq 60); do wifi_if >/dev/null && break; sleep 0.5; done
ret=0
if ifc=$(wifi_if); then
	echo "WiFi back: $ifc"
	command -v nmcli >/dev/null && nmcli device set "$ifc" managed yes
else
	echo "WiFi interface did not come back; see dmesg (don't run sdr-up.sh now)"
	ret=1
fi
modprobe btusb
rfkill unblock bluetooth
if [ -e /run/mt7922-bt-on ]; then	# it was on before sdr-up.sh; bluetoothd doesn't always switch it back on
	for _ in $(seq 20); do
		bt=$(timeout 5 bluetoothctl show 2>/dev/null); [ $? = 124 ] && { echo "bluetoothd doesn't answer: Bluetooth is unblocked, but may be off"; break; }
		[[ $bt == *'Powered: yes'* ]] && break
		sleep 0.5; timeout 5 bluetoothctl power on >/dev/null 2>&1
	done
	rm -f /run/mt7922-bt-on
fi
exit $ret
