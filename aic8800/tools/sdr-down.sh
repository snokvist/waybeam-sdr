#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Back from sdr-up.sh to Wi-Fi: the chip off and on again, the system's own driver and firmware. Root.
set -u
here=$(cd "$(dirname "$0")" && pwd)
. "$here/chip.sh"
board_ok || exit 1
chip_off || exit 1
udev_on
chip_on || exit 1
modprobe aic8800_bsp && modprobe aic8800_fdrv && wait_if || { echo "no Wi-Fi interface came back: restart the board"; exit 1; }
service start
echo "Wi-Fi again: $(ifname)"
