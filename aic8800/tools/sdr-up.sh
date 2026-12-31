#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Switches the built-in AIC8800D80 of a Radxa Zero 3W from Wi-Fi to SDR: the driver of ../driver, and the firmware build that the
# receiver's program knows (fetch-firmware.sh). Root. The Wi-Fi is off until sdr-down.sh or a restart; nothing installed is changed.
#   sdr-up.sh [DIR]      where aic8800_bsp.ko, aic8800_fdrv.ko and firmware/ are (default: beside this script)
set -u
here=$(cd "$(dirname "$0")" && pwd)
dir=$(cd "${1:-$here}" && pwd) || exit 1
. "$here/chip.sh"
for ko in aic8800_bsp aic8800_fdrv; do
	have=$(modinfo -F vermagic "$dir/$ko.ko" 2>/dev/null | cut -d' ' -f1)
	[ "$have" = "$(uname -r)" ] || { echo "$dir/$ko.ko is for '$have', this is $(uname -r): build it (driver/build.sh)"; exit 1; }
done
(cd "$dir/firmware" && sha256sum -c "$here/firmware.sha256" > /dev/null 2>&1) || { echo "$dir/firmware is not complete: fetch-firmware.sh"; exit 1; }

board_ok || exit 1
service stop
udev_off
chip_off || exit 1
modprobe cfg80211
chip_on && insmod "$dir/aic8800_bsp.ko" "aic_fw_path=$dir/firmware" && insmod "$dir/aic8800_fdrv.ko" && wait_if && [ -e /dev/aicsdr ] && [ -e /dev/aiciq ] ||
	{ echo "the chip does not start with this driver and firmware; sdr-down.sh for Wi-Fi"; exit 1; }
d=$(ifname)
ip link set "$d" down
iw dev "$d" set type monitor && ip link set "$d" up || { echo "no monitor mode on $d"; exit 1; }
echo "SDR up: $d"
