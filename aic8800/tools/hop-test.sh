#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# What FINDINGS.md, "Tunes at a sample", has not seen on a chip yet, one step at a time, the safest first. On the board, as root,
# beside wsdr_aic8800, the two modules, firmware/ and the other scripts of this directory; a transmitter is needed for step 9
# only. HANG: the step does something this chip has not done before and may hang it, or the board with it: have a way back
# (a hardware watchdog, or somebody at the plug), and keep the kernel's log (cat /dev/kmsg) on another machine meanwhile.
#   hop-test.sh STEP
# A step that fails: stop there. If the chip no longer answers ("cmd timed-out" in the log, or the tool says so): sdr-up.sh
# again, and the step's line below says what was learned. Nothing here transmits.
set -u
here=$(cd "$(dirname "$0")" && pwd)
W=$here/wsdr_aic8800
gap=/sys/module/aic8800_fdrv/parameters/aicsdr_gap
say() { echo; echo "== $*"; }
run() { echo "# $*"; "$@"; echo "# exit $?"; }
case ${1:-} in
0)	say "HANG (the program lies at 0x170800 now, 0x171000 before): the new driver, then what worked before"
	"$here/sdr-up.sh" "$here" || exit 1
	run "$W" test 2437 5
	run "$W" test 5745 5
	run "$W" --fast test 5745 5
	run "$W" rate 2437
	echo "EXPECTED: as before. 'lost 0 samples in 0 gaps, 0 packets wrong', 'late 0', 'ended when told'; 20.0000 MS/s."
	echo "NEW in the chip's line: 'the recorder ended N samples from the clock'. N is what a stop takes, in samples: note it. It"
	echo "has to be the same within a few samples in every run of every step below."
	echo "FAILS at the first command: the place is not free after all. Build with '. = 0x171000' in firmware/link.ld and all of"
	echo "stream.c at -Os (it does not fit otherwise) before anything else is tried." ;;
1)	say "tunes at once, as before: are the sample numbers right now?"
	run "$W" hop 2412 2472 3
	run "$W" hop 5745 5843 3
	run "$W" hop 2437 5745 3
	echo "EXPECTED: '14 hops asked, 14 seen', no packet wrong, nothing lost elsewhere, as before."
	echo "The numbers themselves need a beat: see step 9." ;;
2)	say "HANG (packets of 33 blocks): short packets"
	run "$W" --short test 2437 5
	run "$W" --short rec 5745 1 /dev/null
	echo "EXPECTED: about 6100 packets in 5 s, lost 0, wrong 0, late 0; 'from a packet's first sample until the chip offers it'"
	echo "about 1155 us (2140 without --short: step 0)."
	echo "FAILS: leave short_packets alone; nothing else needs it." ;;
3)	say "HANG (the host fetches while the chip tunes): a tune at a sample every 100 ms, by a new start of the recorder"
	run "$W" hopat 2420 2460 3 --every 100
	echo "EXPECTED: some 28 tunes asked, as many done but the last one or two, 0 elsewhere, 0 wrong, 0 lost elsewhere, refused 0,"
	echo "late 0. The hole 0.5 to 1.3 ms, the block before it ends 0.3 to 1.2 ms before the sample (what the ring held is lost"
	echo "this way), 'the new frequency is there' between 0.05 ms before it was asked for and 0.2 after (a negative number)."
	echo "REFUSED above 0 with nothing else wrong: a Wi-Fi frame on the air for more than 1 ms (error 2), or digits that ran into"
	echo "each other: step 4 says which."
	echo "HANGS: the bus has to be quiet for a tune within 2.4 GHz too. Then hop_at() is of no use as it is: say so." ;;
4)	say "the same every 8 ms, 10 s: once with the digits 0.25 ms apart, once 0.6"
	run "$W" hopat 2420 2460 10 --every 8 --ahead 40
	echo 600 > $gap
	run "$W" hopat 2420 2460 10 --every 8 --ahead 40
	echo 250 > $gap
	echo "EXPECTED: some 1240 tunes each. Refused in the first run and not in the second: the stop of the recorder and the tune"
	echo "keep the program from looking for more than 0.25 ms, and digits run into each other (nothing is done wrongly then, the"
	echo "tune is left out). In place (step 5 on) it looks away for 0.15 ms only." ;;
5)	say "HANG (a tune with the recorder running): in place, every 100 ms"
	run "$W" --place hopat 2420 2460 3 --every 100
	echo "EXPECTED: 'the block before one ends' between 26 us before and 2 us after 'the sample the tune was to begin at' (-26"
	echo "to 2; later where a Wi-Fi frame was on the air: by the rest of that frame), 'the hole is 150 to 180 us', 'there 20 to"
	echo "70 us before it was asked for', 0 wrong, 0 lost elsewhere, refused 0, late 0, and THE RECORDER ENDED WHERE IT DID IN STEP 0."
	echo "ANOTHER NUMBER there: the tune stops or resets the recorder, and the blocks after it are not what their numbers say."
	echo "in_place is not to be used then; steps 6 to 8 fall away, hop_at() without it stays."
	echo "LATE above 0: the tune takes longer than 0.48 ms here. The chip's line says how long ('tuned after')." ;;
6)	say "in place every 8 ms, 10 s and 60 s"
	run "$W" --place hopat 2420 2460 10 --every 8
	run "$W" --place hopat 2400 2480 60 --every 8
	echo "EXPECTED: as step 5, 1250 and 7500 tunes. Any 'late' or 'wrong' at all is a failure." ;;
7)	say "HANG (a gain table loaded with the recorder running): in place with a fixed gain"
	run "$W" --place --gain 8 hopat 2420 2460 5 --every 8
	echo "EXPECTED: as step 6; the hole some 30 us longer."
	echo "FAILS or hangs: in_place with the automatic gain only, until tune() leaves the table alone within 2.4 GHz (the firmware"
	echo "does not load it again there, by its code)." ;;
8)	say "in place with short packets"
	run "$W" --place --short hopat 2420 2460 10 --every 8
	echo "EXPECTED: as step 6; 'from a packet's first sample until the chip offers it' about 1150 us on average, 1400 at most." ;;
9)	say "real samples over a tune in place, for a PC to look at: /tmp/hop-line.cs8, 20 MS/s, signed 8 bits, 40 MB"
	run "$W" --place rec 2437 1 /tmp/hop-line.cs8 2433
	echo "EXPECTED: 'hop asked at block N: told', then 'first block at 2433 MHz ...: block M of the file, some 3000 to 3600"
	echo "samples after the last one's end'. In the file whatever is on the air steadily (FINDINGS.md: a narrow line at 2429.93 MHz"
	echo "here) stands 4 MHz higher from the first sample of block M on, at the level it has a block later."
	echo "The sample numbers, with or without --place: a link's beat against Block::sample (fpvNOW's ExpressLRS reader) is off by"
	echo "the same ppm with few and with many tunes a second, and does not wander; before this it was -70 ppm at 16 tunes a"
	echo "second and -480 at 500 Hz." ;;
*)	sed -n '3,10s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
run dmesg | tail -4
