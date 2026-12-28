# SPDX-License-Identifier: GPL-2.0-only
# For sdr-up.sh and sdr-down.sh: the chip off and on again, and which driver it then meets. Its PLL and radio keep their state over a new
# load of the driver, so a load alone is not enough. Off only with no driver on it: brcmfmac does not notice, and can loop for good.
B=/sys/bus/platform/drivers/mmc-bcm2835 HOST=3f300000.mmcnr WL_ON=41	# Raspberry Pi CM0 / Cardputer Zero

unload() {
	# Not while the driver is still starting the chip, which it does after the load has returned: that is a kernel crash
	if ls -d /sys/bus/sdio/drivers/brcmfmac/mmc* > /dev/null 2>&1; then
		for _ in $(seq 30); do ls /sys/bus/sdio/drivers/brcmfmac/mmc*/net 2>/dev/null | grep -q . && break; sleep .3; done
		sleep .5
	fi
	for _ in $(seq 10); do
		lsmod | grep -q "^brcmfmac " || return 0
		timeout 15 rmmod brcmfmac_cyw 2>/dev/null
		timeout 15 rmmod brcmfmac 2>/dev/null && return 0
		sleep .3
	done
	echo "brcmfmac does not unload: restart the machine"
	return 1
}

chip_off() {
	pinctrl get $WL_ON | grep -q WL_ON || { echo "no WL_ON at GPIO $WL_ON: this knows the Cardputer Zero (Raspberry Pi CM0) only"; return 1; }
	unload || return 1
	[ ! -e $B/$HOST ] || echo $HOST > $B/unbind
	pinctrl set $WL_ON op dl
	sleep .1
}

chip_on() {	# load the driver first: else udev loads the system's as the chip appears
	pinctrl set $WL_ON op dh
	sleep .2
	echo $HOST > $B/bind
}
