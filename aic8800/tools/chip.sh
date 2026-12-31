# SPDX-License-Identifier: GPL-2.0-only
# For sdr-up.sh and sdr-down.sh: the chip off and on again, and which driver it then meets. The rebind of its SDIO host is a power
# cycle (the host's mmc-pwrseq): it comes back with nothing of what ran on it.
B=/sys/bus/platform/drivers/dwmmc_rockchip HOST=fe2c0000.mmc	# RK3566: Radxa Zero 3W, RunCam WiFiLink

ifname() { for n in /sys/bus/sdio/drivers/aicwf_sdio/*/net/* /sys/class/ieee80211/*/device/net/*; do [ -e "$n" ] && [ "$(basename "$(readlink -f "$n/device/driver")")" = aicwf_sdio ] && basename "$n" && return; done; true; }

board_ok() {	# before anything is changed
	[ -e /sys/bus/platform/devices/$HOST ] || { echo "no $HOST: this knows the RK3566 boards with an AIC8800D80 only"; return 1; }
	# Not somebody's disk: on other boards the same address is the SD card's
	for x in /sys/bus/platform/devices/$HOST/mmc_host/mmc*/mmc*/block; do [ ! -e "$x" ] || { echo "$HOST has a disk on it, not an AIC8800D80: wrong board"; return 1; }; done
}

chip_off() {
	for _ in 1 2 3; do
		grep -q '^aic8800_fdrv ' /proc/modules && timeout 15 rmmod aic8800_fdrv 2>/dev/null
		grep -q '^aic8800_bsp ' /proc/modules && timeout 15 rmmod aic8800_bsp 2>/dev/null
		grep -q '^aic8800_' /proc/modules || break
		sleep 1
	done
	# Never off with the driver still there: that hangs the kernel (henkwiedig)
	! grep -q '^aic8800_' /proc/modules || { echo "the Wi-Fi driver does not unload: end the program that receives, if there is one, or restart the board"; return 1; }
	[ ! -e /sys/bus/sdio/drivers/aicwf_sdio ] || { echo "the Wi-Fi driver is part of this kernel: it cannot be replaced"; return 1; }
	[ ! -e $B/$HOST ] || echo $HOST > $B/unbind
	sleep .3
}

chip_on() {	# and wait for the card
	echo $HOST > $B/bind
	for _ in $(seq 25); do grep -qs 0xc8a1 /sys/bus/sdio/devices/*/vendor && return 0; sleep .2; done
	echo "the chip does not appear"
	return 1
}

wait_if() { for _ in $(seq 40); do [ -n "$(ifname)" ] && return 0; sleep .2; done; return 1; }

# udev loads the system's driver as the chip appears, unless told not to
BL=/run/modprobe.d/aic8800-sdr.conf
udev_off() { mkdir -p /run/modprobe.d; printf "blacklist aic8800_bsp\nblacklist aic8800_fdrv\n" > $BL; udevadm control --reload; }
udev_on() { rm -f $BL; udevadm control --reload; }

# What manages the Wi-Fi on the images known: away from it, and back
service() { [ ! -x /etc/init.d/S45waybeam-wifi ] || /etc/init.d/S45waybeam-wifi "$1" > /dev/null 2>&1 || true; }
