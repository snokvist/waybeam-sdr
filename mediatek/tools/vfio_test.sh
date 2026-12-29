#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# vfio.sh with a made-up PC: no root, no card, nothing of the real one is touched.   bash tools/vfio_test.sh
set -u
sh=$(dirname "$(readlink -f "$0")")/vfio.sh; top=$(mktemp -d) || exit 2; trap 'rm -rf "$top"' EXIT; T=$top/0
[ "$(id -u)" != 0 ] || { echo "not as root"; exit 2; }
# vfio.sh finds only what is in $T/bin: the stand-ins, and links to tools that change nothing outside $T. If one is missing, it is "not found", never the real one
TOOLS="awk basename cat find flock id ls ln mkdir od readlink rm sed seq touch tr"
py=$(command -v python3) A=0000:02:00.0 B=0000:03:00.0
ok() { if [ "$2" = 1 ]; then echo "ok   $1"; else echo "FAIL $1${3:+: $3}"; fi; }
has() { [[ $1 == *"$2"* ]] && echo 1; }
new() { # a PC with an MT7922 (A), and what stands in for its commands
	rm -rf "${T:?}"; mkdir -p "$T"/{bin,run,proc/77/fd,sys/bus/pci/{devices,drivers/{mt7921e,vfio-pci,xyz}},sys/module/{btusb,mt7921e}}; echo on > "$T/bt"; : > "$T/log"; : > "$T/addr"
	cat > "$T/put" <<'P'
#!/bin/bash
# what the kernel does with a write
R=$VFIO_SH_TEST; echo "put '$1' ${2#"$R"}" >> $R/log; d=$R/sys/bus/pci/devices/$1
case $2 in
*/driver_override) echo "$1" > "$2";;
*/driver/unbind) rm -f $d/driver $d/net/wl* -r;;
*/drivers_probe) o=$(cat $d/driver_override 2>/dev/null); to=${o:-mt7921e}; [ -e $R/novfio ] && [ "$to" = vfio-pci ] && exit 0
 ln -sfn ../../drivers/$to $d/driver; [ $to = mt7921e ] && [ ! -e $R/nonet ] && mkdir -p $d/net/wl0 && echo 1 > $d/net/wl0/type;;
esac
[ -e $R/slow ] && /usr/bin/sleep 0.4; exit 0
P
	stub() { printf '#!/bin/bash\nR=$VFIO_SH_TEST; echo "%s $*" >> $R/log\n%s\n' "$1" "$2" > "$T/bin/$1"; }
	stub rfkill 'case $1 in block) echo yes > $R/blocked;; unblock) rm -f $R/blocked;; list) [ -e $R/blocked ] && echo "	Soft blocked: yes";; esac; exit 0'; stub sleep '[ -e $R/joins ] && echo 1 > $R/sys/bus/pci/devices/0000:02:00.0/net/wl0/carrier; [ "$1" = 1 ] || exec /usr/bin/sleep 0.01'; stub nmcli '[ "$1" = -g ] && cat $R/nmstate 2>/dev/null; exit 0'
	stub modprobe 'case $1 in btusb|mt7921e) mkdir -p $R/sys/module/$1;; esac; d=$R/sys/bus/pci/devices/0000:02:00.0; [ "$1" = mt7921e ] && [ ! -e $d/driver ] && ln -s ../../drivers/mt7921e $d/driver && mkdir -p $d/net/wl0 && echo 1 > $d/net/wl0/type; exit 0'; stub rmmod '[ -e $R/stuck ] || rm -rf $R/sys/module/btusb; echo off > $R/bt'
	stub bluetoothctl '[ -e $R/nobluetoothd ] && exec /usr/bin/sleep 60; case $1 in power) echo on > $R/bt;; show) echo "Controller x"; /usr/bin/sleep 0.02; echo "	Powered: $(sed "s/on/yes/;s/off/no/" $R/bt)"; for i in $(seq 200); do echo "	UUID: $i"; done;; esac'
	stub ip 'cat $R/addr'; stub timeout 'if [ $1 = -k ]; then shift 3; exec /usr/bin/timeout -k 0.1 0.3 "$@"; fi; shift; exec /usr/bin/timeout 0.3 "$@"'
	chmod +x "$T/put" "$T"/bin/*; for t in $TOOLS; do ln -s "$(command -v "$t")" "$T/bin/$t"; done
	VFIO_SH_TEST=$T "$T/bin/rfkill" try 2>/dev/null || { echo "FAIL no program can be started in $T"; exit 1; }; : > "$T/log"; card $A 0x0616 7
}
card() { # BDF ID GROUP
	local d=$T/sys/bus/pci/devices/$1; mkdir -p "$d/net/wl0" "$T/groups/$3/devices"; echo 0x14c3 > "$d/vendor"; echo "$2" > "$d/device"; echo 0x028000 > "$d/class"; echo 1 > "$d/net/wl0/type"
	printf '\xc3\x14' > "$d/config"; ln -sfn ../../drivers/mt7921e "$d/driver"; ln -sfn "$T/groups/$3" "$d/iommu_group"; ln -sfn "$d" "$T/groups/$3/devices/$1"
}
v() { out=$(PATH=$T/bin VFIO_SH_TEST=$T /bin/bash "$sh" "$@" 2>&1); rc=$?; }
drv() { basename "$(readlink "$T/sys/bus/pci/devices/$1/driver" || echo none)"; }
bt() { [ "$(cat "$T/bt")" = "$1" ] && [ -d "$T/sys/module/btusb" ] && [ -z "$(ls "$T/run" | grep -v lock)" ] && echo 1; }
refuses() { # WHAT TEXT args: nothing may have been touched
	local what=$1 text=$2; shift 2; v "$@"; ok "$what" "$([ $rc = 1 ] && [ "$(has "$out" "$text")" ] && ! grep -qE "^(put|rmmod|rfkill|modprobe)" "$T/log" && echo 1)" "$out"
}
D=sys/bus/pci/devices/$A
plain='import os,signal,sys; [signal.signal(s, signal.SIG_DFL) for s in (2, 3, 13)]; os.execv("/bin/bash", ["bash", sys.argv[1], "up"])'	# (INT is ignored in the background otherwise)
cases() {
for f in vfio.sh vfio_test.sh sdr-up.sh sdr-down.sh; do ok "$f can be read" "$(/bin/bash -n "${sh%/*}/$f" 2>&1 && echo 1)"; done
new; v up; ok "up" "$([ $rc = 0 ] && [ "$(drv $A)" = vfio-pci ] && [ ! -d "$T/sys/module/btusb" ] && echo 1)" "$out"; v up; ok "up again changes nothing" "$(has "$out" already)" "$out"
ln -s /dev/vfio/7 "$T/proc/77/fd/5"; echo prog > "$T/proc/77/comm"; : > "$T/log"; refuses "down while a program has it" "prog (77)" down; rm "$T/proc/77/fd/5"
mkdir -p "$T/$D/vfio-dev/vfio3"; ln -s /dev/vfio/devices/vfio3 "$T/proc/77/fd/5"; refuses "the same through iommufd" "prog (77)" down; rm "$T/proc/77/fd/5"
v down; ok "down: Wi-Fi and Bluetooth back" "$([ $rc = 0 ] && [ "$(drv $A)" = mt7921e ] && [ "$(cat "$T/$D/driver_override")" = "" ] && bt on)" "$out"
new; echo off > "$T/bt"; v up; v down; ok "Bluetooth that was off stays off" "$(bt off)"
new; echo '3: wl0 inet 192.0.2.5/24 scope global wl0' > "$T/addr"; refuses "a connected card" "192.0.2.5/24" up
new; echo 1 > "$T/$D/net/wl0/carrier"; refuses "connected without an address" "access point" up
new; touch "$T/joins"; v up; ok "connected while Bluetooth is switched off: all as before" "$([ $rc = 1 ] && [ "$(drv $A)" = mt7921e ] && has "$out" "is connected" > /dev/null && ! grep -q unbind "$T/log" && bt on)" "$out"
new; v up; v down; grep -q "managed yes" "$T/log" && has "$out" "Wi-Fi back" > /dev/null; m=$?; new; echo "100 (connected)" > "$T/nmstate"; v up; v down; grep -q "managed yes" "$T/log" || m=1; new; echo "10 (unmanaged)" > "$T/nmstate"; v up; v down; ok "NetworkManager gets it back only if it had it" "$([ $m = 0 ] && ! grep -q "managed yes" "$T/log" && has "$out" "Wi-Fi back" > /dev/null && bt on)" "$out"
new; v up; ln -sfn ../../drivers/mt7921e "$T/$D/driver"; rm "$T"/run/*; v down; ok "after a reboot: it says that Bluetooth is blocked" "$(has "$out" "rfkill unblock")" "$out"
new; ln -sfn ../../drivers/vfio-pci "$T/$D/driver"; v up; ok "bound by hand: it says that Bluetooth is on" "$(has "$out" "Bluetooth is on")" "$out"
new; v up; rmdir "$T/sys/module/mt7921e"; v down; ok "mt7921e not loaded: down loads it" "$([ $rc = 0 ] && [ "$(drv $A)" = mt7921e ] && grep -q "^modprobe mt7921e" "$T/log" && bt on)" "$out"
new; v up; rmdir "$T/sys/module/mt7921e"; rm "$T/$D/driver"; : > "$T/log"; v down; ok "nor a driver: loading it is enough" "$([ $rc = 0 ] && [ "$(drv $A)" = mt7921e ] && ! grep -qE "unbind|drivers_probe" "$T/log" && bt on)" "$out"
new; echo 803 > "$T/$D/net/wl0/type"; refuses "monitor mode" monitor up
new; mkdir "$T/$D/net/wl0/upper_br0"; refuses "in a bridge, or under a VLAN" br0 up
new; rm -r "$T/$D/net/wl0"; refuses "without an interface" "hasn't started" up
new; ln -sfn ../../drivers/xyz "$T/$D/driver"; refuses "on another driver" xyz up $A; refuses "the same, down" xyz down $A
new; card $B 0x7961 7; refuses "two in one IOMMU group" "same IOMMU group" up $A; refuses "two cards, none named" "say which" up
new; mkdir -p "$T/sys/module/mt7921_common/parameters"; echo Y > "$T/sys/module/mt7921_common/parameters/sdr"; refuses "the module is in SDR mode" sdr-down.sh up
new; echo 0x1234 > "$T/$D/device"; refuses "no such card" "no MT7922" up; refuses "nor by name" "is no MT7922" up $A
new; card $B 0x7961 8; v up $B; ok "an MT7921 leaves Bluetooth alone" "$([ "$(drv $B)" = vfio-pci ] && bt on)" "$out"
new; card $B 0x0616 8; v up $A; v up $B; v down $A; ok "two MT7922: Bluetooth stays off for the other" "$([ ! -d "$T/sys/module/btusb" ] && has "$out" "$B")" "$out"; v down; ok "and comes back with it" "$(bt on)" "$out"
new; touch "$T/stuck"; v up; ok "btusb can't be unloaded: all as before" "$([ $rc = 1 ] && [ "$(drv $A)" = mt7921e ] && bt on)" "$out"
new; touch "$T/novfio"; v up; ok "vfio-pci doesn't take it: all as before" "$([ $rc = 1 ] && [ "$(drv $A)" = mt7921e ] && bt on)" "$out"
new; touch "$T/nobluetoothd"; t=$SECONDS; v up; v down; ok "no bluetoothd: it doesn't hang" "$([ $((SECONDS - t)) -lt 20 ] && [ "$(drv $A)" = mt7921e ] && [ -d "$T/sys/module/btusb" ] && echo 1)" "$out"
new; v up; touch "$T/nobluetoothd"; t=$SECONDS; v down; ok "bluetoothd gone in between: nor here" "$([ $((SECONDS - t)) -lt 10 ] && [ "$(drv $A)" = mt7921e ] && [ -d "$T/sys/module/btusb" ] && has "$out" "doesn't answer")" "$out"
new; v up; PATH=$T/bin VFIO_SH_TEST=$T /bin/bash "$sh" down 2>/dev/null | true; for _ in $(seq 50); do [ -z "$(ls "$T/run" | grep -v lock)" ] && break; sleep 0.1; done; ok "down, and nobody reads what it says" "$(bt on)"
new; v up; printf '\xff\xff' > "$T/$D/config"; v down; ok "gone from the bus: it stays, and Bluetooth off" "$([ $rc = 1 ] && [ ! -d "$T/sys/module/btusb" ] && [ "$(drv $A)" = vfio-pci ] && has "$out" plug)" "$out"
new; v up; printf '\xff\xff' > "$T/$D/config"; rm "$T/$D/driver"; v down; ok "the same without a driver" "$([ $rc = 1 ] && [ "$(drv $A)" = none ] && [ ! -d "$T/sys/module/btusb" ] && echo 1)" "$out"
new; touch "$T/slow"; PATH=$T/bin VFIO_SH_TEST=$T /bin/bash "$sh" up > "$T/out" 2>&1 & p=$!
for _ in $(seq 200); do [ -s "$T/run/wsdr-vfio-$A" ] && break; sleep 0.02; done
v down; wait $p; ok "down while up is at work waits for it" "$([ $rc = 0 ] && has "$(cat "$T/out")" "is on vfio-pci" > /dev/null && has "$out" "Wi-Fi back" > /dev/null && [ "$(drv $A)" = mt7921e ] && bt on)" "$(cat "$T/out") $out"
new; echo 'echo 1 > $VFIO_SH_TEST/off; /usr/bin/sleep 1' >> "$T/bin/rmmod"; PATH=$T/bin VFIO_SH_TEST=$T $py -c "$plain" "$sh" > "$T/out" 2>&1 & p=$!
for _ in $(seq 200); do [ -e "$T/off" ] && break; sleep 0.02; done
kill -INT $p; wait $p; ok "stopped while Bluetooth is switched off: the card is left alone" "$(grep -q undoing "$T/out" && ! grep -qE "unbind|drivers_probe|managed" "$T/log" && [ "$(drv $A)" = mt7921e ] && bt on)" "$(cat "$T/out")"
new; touch "$T/slow"; PATH=$T/bin VFIO_SH_TEST=$T /bin/bash "$sh" up > "$T/out" 2>&1 & p=$!	# the "on" that was saved must outlive a second up
for _ in $(seq 200); do [ -s "$T/run/wsdr-vfio-$A" ] && break; sleep 0.02; done
at=$(drv $A); kill -KILL $p; wait $p 2>/dev/null; sleep 0.6; v up; v down; ok "up killed once Bluetooth is off, up again, down" "$([ "$at" = mt7921e ] && bt on)" "$at $out"
}
ended() { # by signal $1
	local s=$1 at p undone
	for at in 0.05 0.3 0.6 0.9 1.2; do
		new; touch "$T/slow"; PATH=$T/bin VFIO_SH_TEST=$T $py -c "$plain" "$sh" > "$T/out" 2>&1 & p=$!
		sleep $at; kill -$s $p 2>/dev/null; for _ in 1 2 3 4; do sleep 0.25; [ $s = KILL ] || kill -$s $p 2>/dev/null; done; wait $p 2>/dev/null; [ $s = KILL ] && sleep 0.5; v down
		undone=$(grep -c "stopped, undoing" "$T/out"); [ "$undone" -le 1 ] || ok "undone once, not $undone times" 0
		ok "up ended by $s after $at s, then down" "$([ "$(drv $A)" = mt7921e ] && [ -z "$(cat "$T/$D/driver_override" 2>/dev/null)" ] && bt on)" "$(tr '\n' ' ' < "$T/out") $out $(ls "$T/run")"
	done
}
for part in cases "ended INT" "ended TERM" "ended HUP" "ended QUIT" "ended KILL"; do ( T=$top/${part// /-}; $part; echo "end of $part" ) > "$top/${part// /-}.out" 2>&1 & done; wait
cat "$top"/*.out | grep -v "^end of"
[ "$(cat "$top"/*.out | grep -c "^end of")" = 6 ] && ! grep -q "^FAIL" "$top"/*.out && { echo "all ok"; exit 0; }
echo "something FAILED"; exit 1
