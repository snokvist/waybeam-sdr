#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# An MT7922 or MT7921 (PCIe) from Wi-Fi to vfio-pci, for SDR mode without the kernel module, and back. As root:
#   tools/vfio.sh up [BDF]       BDF, as 0000:02:00.0: only needed with more than one such card
#   tools/vfio.sh down [BDF]
# The MT7922 shares its radio with the card's Bluetooth: that is off meanwhile, with every other Bluetooth adapter of the PC (btusb is unloaded). On an MT7921 it stays on.
# If the program, or its mt-card-guard, said that the card doesn't answer: no `down`, but switch the PC off and pull the plug. The Wi-Fi driver could hang the PC with
# such a card, and only one that is gone from the bus is noticed here. Bluetooth may be blocked after that: rfkill unblock bluetooth
# After a reboot the card is back at its Wi-Fi driver without `down`, but Bluetooth may still be blocked: rfkill unblock bluetooth
# vfio_test.sh tries it with a made-up PC (VFIO_SH_TEST: its folder).
set -uo pipefail
trap '' PIPE	# whoever reads what this says may leave: it still has to put things back
SYS=${VFIO_SH_TEST:-}/sys RUN=${VFIO_SH_TEST:-}/run PCI=${VFIO_SH_TEST:-}/sys/bus/pci
die() { echo "vfio.sh: $*" >&2; exit 1; }
usage() { echo "usage: vfio.sh up|down [BDF]" >&2; exit 2; }
[ $# -ge 1 ] && [ $# -le 2 ] || usage
mode=$1 bdf=${2:-}
case $mode in up|down) ;; *) usage ;; esac
[ "$(id -u)" = 0 ] || [ -n "${VFIO_SH_TEST:-}" ] || die "run as root"

put() { if [ -n "${VFIO_SH_TEST:-}" ]; then "$VFIO_SH_TEST/put" "$1" "$2"; else echo "$1" > "$2"; fi; }
driver() { if [ -e "$PCI/devices/$1/driver" ]; then basename "$(readlink -f "$PCI/devices/$1/driver")"; else echo none; fi; }
chip() {	# the ids mt7921e drives
	[ "$(cat "$PCI/devices/$1/vendor" 2>/dev/null)" = 0x14c3 ] || return 1
	case $(cat "$PCI/devices/$1/device") in 0x0616|0x7922) echo MT7922 ;; 0x7961|0x0608) echo MT7921 ;; *) return 1 ;; esac
}
if [ -z "$bdf" ]; then
	from=" mt7921e " to=" vfio-pci "
	[ $mode = down ] && from=" vfio-pci none " to=" mt7921e "
	found=() there=()
	for d in "$PCI"/devices/*; do
		b=${d##*/}
		chip "$b" >/dev/null || continue
		case $from in *" $(driver "$b") "*) found+=("$b") ;; esac
		case $to in *" $(driver "$b") "*) there+=("$b") ;; esac
	done
	[ ${#found[@]} -gt 0 ] || [ ${#there[@]} != 1 ] || found=("${there[0]}")	# (nothing to do: said below)
	[ ${#found[@]} -gt 0 ] || die "no MT7922 or MT7921 on${from% }"
	[ ${#found[@]} = 1 ] || die "more than one card on${from% }, say which: ${found[*]}"
	bdf=${found[0]}
fi
dev=$PCI/devices/$bdf
[ -d "$dev" ] || die "no PCI device $bdf"
name=$(chip "$bdf") || die "$bdf is no MT7922 or MT7921"
was=$RUN/wsdr-vfio-$bdf	# there while Bluetooth is off because of this card: how it was before, on or off
exec 9> "$RUN/wsdr-vfio.lock" && flock -w 15 9 || die "another vfio.sh is at work"
nets() { ls "$dev/net" 2>/dev/null; }

bt_on() {	# 2: no answer (without bluetoothd it would wait for ever; -k: `down` ignores TERM, and so does what it starts)
	local r
	r=$(timeout -k 1 5 bluetoothctl show 2>/dev/null)
	case $? in 124|137) return 2 ;; esac
	[[ $r == *"Powered: yes"* ]]
}
bt_off() {
	local f before=
	for f in "$RUN"/wsdr-vfio-*; do [ -e "$f" ] && before=$(cat "$f"); done	# off already, for another card or since an `up` that was cut off
	[ -n "$before" ] || { if bt_on; then before=on; else before=off; fi; }
	echo "$before" > "$was"
	rfkill block bluetooth; sleep 1
	rmmod btusb btmtk 2>/dev/null; sleep 1
	[ ! -d "$SYS/module/btusb" ]
}
bt_back() {
	local before f
	[ -e "$was" ] || return 0
	before=$(cat "$was")
	for f in "$RUN"/wsdr-vfio-*; do [ "$f" = "$was" ] || [ ! -e "$f" ] || { rm -f "$was"; echo "Bluetooth stays off: ${f##*wsdr-vfio-} still needs that"; return 0; }; done
	modprobe btusb
	rfkill unblock bluetooth
	if [ "$before" = on ]; then	# bluetoothd doesn't always switch it back on
		for _ in 1 2 3 4 5 6 7 8 9 10; do
			bt_on
			case $? in 0) break ;; 2) echo "bluetoothd doesn't answer: Bluetooth is unblocked, but may be off"; break ;; esac
			sleep 0.5; timeout -k 1 5 bluetoothctl power on >/dev/null 2>&1
		done
	fi
	rm -f "$was"
}
give_back() {	# to the driver the PC would have chosen. 2: the card is gone
	local n
	[ "$(od -An -tx1 -N2 "$dev/config" 2>/dev/null | tr -d ' ')" != ffff ] || { echo "vfio.sh: $bdf no longer answers on the bus. It stays where it is: switch the PC off and pull the plug" >&2; return 2; }
	put "" "$dev/driver_override"
	[ "$(driver "$bdf")" != mt7921e ] || return 0	# (`up` hadn't come to it yet)
	[ -d "$SYS/module/mt7921e" ] || modprobe mt7921e	# (takes a card without a driver by itself)
	[ "$(driver "$bdf")" != vfio-pci ] || put "$bdf" "$dev/driver/unbind"
	[ "$(driver "$bdf")" = mt7921e ] || put "$bdf" "$PCI/drivers_probe"
	for _ in $(seq 60); do [ -n "$(nets)" ] && break; sleep 0.5; done
	n=$(nets); n=${n%%$'\n'*}
	[ -n "$n" ] || { echo "vfio.sh: no Wi-Fi interface came back on $bdf ($(driver "$bdf")); see dmesg, and don't run 'up' now" >&2; return 1; }
	if [ -e "$RUN/wsdr-unmanaged-$bdf" ]; then rm -f "$RUN/wsdr-unmanaged-$bdf"
	else command -v nmcli >/dev/null && timeout -k 1 5 nmcli device set "$n" managed yes 2>/dev/null; fi
	echo "$name $bdf: Wi-Fi back, $n (if the network doesn't return by itself: nmcli device connect $n)"
}

in_use() {	# the PC, or somebody who is logged in over it, would be cut off: says how
	local n r u
	for n in $(nets); do
		r=$(ip -o address show dev "$n" scope global 2>&1) || { echo "can't tell whether $n is in use: $r"; return 0; }
		[ -z "$r" ] || { echo "$n is connected ($(awk '{print $4; exit}' <<<"$r")). Disconnect it first: nmcli device disconnect $n   (and after 'down': nmcli device connect $n)"; return 0; }
		for u in "$dev/net/$n"/upper_*; do [ ! -e "$u" ] || { echo "$n is part of ${u##*/upper_} (a bridge, bond or VLAN)"; return 0; }; done
		[ "$(cat "$dev/net/$n/type")" = 1 ] || { echo "$n is in monitor mode: a program may be using it"; return 0; }
		[ "$(cat "$dev/net/$n/carrier" 2>/dev/null)" != 1 ] || { echo "$n is connected, without an address (yet), or an access point. Disconnect it first"; return 0; }
	done
	return 1
}
undo() { give_back; [ $? = 2 ] || bt_back; }

if [ $mode = up ]; then
	case $(driver "$bdf") in
	vfio-pci)
		echo "$name $bdf is on vfio-pci already"
		[ "$name" != MT7922 ] || [ -e "$was" ] || [ ! -d "$SYS/module/btusb" ] || echo "vfio.sh: its Bluetooth is on (not bound by this script?): 'down' and 'up' switch it off" >&2
		exit 0 ;;
	mt7921e) ;;
	*) die "$bdf is on '$(driver "$bdf")', not on mt7921e, which has to have started it" ;;
	esac
	[ "$(cat "$SYS/module/mt7921_common/parameters/sdr" 2>/dev/null)" != Y ] || die "the kernel module is in SDR mode: tools/sdr-down.sh first"
	[ -e "$dev/iommu_group" ] || die "$bdf has no IOMMU group: switch the IOMMU on in the BIOS (and intel_iommu=on)"
	for d in "$dev"/iommu_group/devices/*; do	# vfio wants the whole group; bridges don't count
		b=${d##*/}
		[ "$b" = "$bdf" ] || case $(cat "$d/class" 2>/dev/null) in 0x0604*) ;; *) die "$b is in the same IOMMU group: vfio can't have $bdf alone" ;; esac
	done
	[ -n "$(nets)" ] || die "$bdf has no Wi-Fi interface: mt7921e hasn't started it (yet)"
	r=$(in_use) && die "$r"
	modprobe vfio-pci || die "no vfio-pci"
	trap 'trap "" INT TERM HUP QUIT; echo "vfio.sh: stopped, undoing it" >&2; undo; exit 130' INT TERM HUP QUIT
	if [ "$name" = MT7922 ]; then bt_off || { bt_back; die "btusb can't be unloaded"; }; fi
	r=$(in_use) && { bt_back; die "$r"; }	# (connected since; the card itself is untouched so far)
	for n in $(nets); do command -v nmcli >/dev/null && [[ $(timeout -k 1 5 nmcli -g GENERAL.STATE device show "$n" 2>/dev/null) == "10 "* ]] && touch "$RUN/wsdr-unmanaged-$bdf"; done	# (not NetworkManager's: `down` leaves it so)
	put vfio-pci "$dev/driver_override"
	put "$bdf" "$dev/driver/unbind"
	put "$bdf" "$PCI/drivers_probe"
	[ "$(driver "$bdf")" = vfio-pci ] || { undo; die "$bdf did not go to vfio-pci"; }
	trap - INT TERM HUP QUIT
	echo "$name $bdf is on vfio-pci, /dev/vfio/$(basename "$(readlink -f "$dev/iommu_group")")$([ -e "$was" ] && echo ', Bluetooth off'). Back: tools/vfio.sh down"
else
	case $(driver "$bdf") in
	mt7921e) put "" "$dev/driver_override"; bt_back; echo "$name $bdf is on mt7921e already"
		[[ $(rfkill list bluetooth 2>/dev/null) != *"Soft blocked: yes"* ]] || echo "Bluetooth is blocked. If that is from before a reboot: rfkill unblock bluetooth"
		exit 0 ;;
	vfio-pci|none) ;;
	*) die "$bdf is on '$(driver "$bdf")'" ;;
	esac
	open=(-lname "/dev/vfio/$(basename "$(readlink -f "$dev/iommu_group")")")
	for d in "$dev"/vfio-dev/*; do [ -e "$d" ] && open+=(-o -lname "/dev/vfio/devices/${d##*/}"); done
	p=$(find "${VFIO_SH_TEST:-}"/proc/[0-9]*/fd \( "${open[@]}" \) -print 2>/dev/null)	# a program, or mt-card-guard, which puts the card in order after one
	p=${p%%$'\n'*}; p=${p#"${VFIO_SH_TEST:-}/proc/"}; p=${p%%/*}
	[ -z "$p" ] || die "$(cat "${VFIO_SH_TEST:-}/proc/$p/comm" 2>/dev/null) ($p) still has the card"
	trap '' INT TERM HUP QUIT
	give_back; ret=$?
	[ $ret != 2 ] && { [ $ret = 0 ] || [ "$(driver "$bdf")" != vfio-pci ]; } || exit 1	# (gone, or still ours: Bluetooth stays off)
	bt_back
	exit $ret
fi
