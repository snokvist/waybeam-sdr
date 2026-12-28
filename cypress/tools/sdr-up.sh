#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Switches a CYW43439 on SDIO (M5Stack Cardputer Zero) from Wi-Fi to SDR: the driver of ../driver, and a copy of the installed
# firmware that runs the chip at 164 MHz. Root. The Wi-Fi is off until sdr-down.sh or a restart; nothing installed is changed.
#   sdr-up.sh [MODULES]      where brcmfmac.ko and brcmfmac-cyw.ko are (default: beside this script, then ../driver/build)
set -eu
here=$(cd "$(dirname "$0")" && pwd)
mods=${1:-$here}
[ -e "$mods/brcmfmac.ko" ] || mods=$here/../driver/build
FW=/sys/module/firmware_class/parameters/path
dev() { for f in /sys/kernel/debug/ieee80211/phy*/wsdr_ops; do [ -e "$f" ] && ls "/sys/class/ieee80211/$(basename "$(dirname "$f")")/device/net" 2>/dev/null | head -1 && return; done; true; }

for ko in brcmfmac brcmfmac-cyw; do
	have=$(modinfo -F vermagic "$mods/$ko.ko" 2>/dev/null | cut -d' ' -f1)
	[ "$have" = "$(uname -r)" ] || { echo "$mods/$ko.ko is for '$have', this is $(uname -r): build it (driver/build.sh)"; exit 1; }
done
T=/run/wsdr-fw		# stays until sdr-down.sh: a reset of the chip loads the firmware again
case "$(cat $FW)" in "" | "$T") ;; *) echo "firmware_class has a path already ($(cat $FW)): not touched"; exit 1 ;; esac
undo() { printf '\n' > $FW; rm -rf "$T"; }
trap undo EXIT
rm -rf "$T"
mkdir -m 755 "$T"
python3 "$here/patch_fw.py" "$T"
modprobe brcmutil cfg80211 2>/dev/null || modprobe -a brcmutil cfg80211

. "$here/chip.sh"
load() {
	chip_off && insmod "$mods/brcmfmac.ko" && insmod "$mods/brcmfmac-cyw.ko" || return 1
	chip_on
	for _ in $(seq 15); do [ -n "$(dev)" ] && return 0; sleep .3; done
	return 1
}
printf %s "$T" > $FW
load || load || { echo "the chip does not start with the changed firmware"; exit 1; }
sleep .5
d=$(dev)
command -v nmcli > /dev/null && nmcli dev set "$d" managed no || true
ip link set "$d" up
iw dev "$d" set power_save off
trap - EXIT
echo "SDR up: $d"
