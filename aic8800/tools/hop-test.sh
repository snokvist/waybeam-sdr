#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# What FINDINGS.md, "Tunes at a sample", has not seen on a chip yet, one step at a time, the safest first. On the board, as root,
# beside wsdr_aic8800, the two modules, firmware/ and the other scripts of this directory; something on the air is needed for
# step 7 only. HANG: the step does something this chip has not done before and may hang it, or the board with it: have a way
# back (a hardware watchdog, or somebody at the plug), and keep the kernel's log (cat /dev/kmsg) on another machine meanwhile.
#   hop-test.sh STEP
# A step ends at its first command that fails, with that command's exit code, and says what the failure means: go no
# further then. If the chip no longer answers ("cmd timed-out" in the log, or the tool says so): sdr-up.sh again. Nothing here
# transmits.
set -u
here=$(cd "$(dirname "$0")" && pwd)
W=$here/wsdr_aic8800
gap=/sys/module/aic8800_fdrv/parameters/aicsdr_gap
was=
E=
trap 'c=$?; [ -z "$was" ] || echo "$was" > $gap; echo; echo "$E"; [ $c = 0 ] && echo "== step done" || echo "== STEP FAILED, exit $c"; dmesg | tail -4; exit $c' EXIT
run() { echo "# $*"; "$@" || exit $?; }
case ${1:-} in
0)	echo "== HANG (the program lies at 0x170800 now, 0x171000 before): the new driver, then what worked before"
	E="EXPECTED: as before. 'lost 0 samples in 0 gaps, 0 packets wrong', 'late 0', 'ended when told'; 20.0000 MS/s.
NEW in the chip's line: 'the recorder ended N samples from the clock'. N is what a stop takes, in samples: note it. It has to
be the same within a few samples in every run of every step below.
FAILS at the first stream: the place is not free after all. Then nothing else here can be tried before the program is built
at 0x171000 again, with all of stream.c at -Os (it does not fit there otherwise)."
	run "$here/sdr-up.sh" "$here"
	run "$W" test 2437 5
	run "$W" test 5745 5
	run "$W" --fast test 5745 5
	run "$W" rate 2437
	run "$W" rec 5843 1 /dev/null ;;
1)	echo "== tunes at once, as before"
	E="EXPECTED: '14 hops asked, 14 seen', no packet wrong, nothing lost elsewhere, as before.
Whether the sample numbers are right now needs a beat: see step 7."
	run "$W" hop 2412 2472 3
	run "$W" hop 5745 5843 3
	run "$W" hop 2437 5745 3 ;;
2)	echo "== HANG (the host fetches while the chip tunes): a tune at a sample every 100 ms, by a new start of the recorder"
	E="EXPECTED: some 28 tunes asked, as many done but the last one or two, 0 left out, 0 elsewhere, 0 wrong, 0 lost elsewhere,
refused 0, late 0. The hole 0.5 to 1.3 ms, the block before it ends 0.3 to 1.2 ms before the sample (what the ring held is lost
this way), 'the new frequency is there' between 0.05 ms before it was asked for and 0.2 after (a negative number).
EXIT 3, tunes left out and nothing else wrong: a Wi-Fi frame on the air for more than 1 ms (last error 2), or digits that
ran into each other; step 3 says which, go on to it.
HANGS: the bus has to be quiet for a tune within 2.4 GHz too. Then hop_at() is of no use as it is."
	run "$W" hopat 2420 2460 3 --every 100 ;;
3)	echo "== the same every 8 ms, 10 s: once with the digits 0.25 ms apart, once 0.6"
	E="EXPECTED: some 1240 tunes each. Left out in the first run and not in the second: the stop of the recorder and the tune
keep the program from looking for more than 0.25 ms, and digits run into each other (nothing is done wrongly then, the tune is
left out): without in_place the gap has to be 600. In place (step 4 on) the program looks away for 0.15 ms only.
Left out in the second run too: not the digits. The chip's line says why the last one was refused."
	was=$(cat $gap) || exit 1
	echo "# $W hopat 2420 2460 10 --every 8 --ahead 40   (tunes may be left out in this run: exit 3)"
	"$W" hopat 2420 2460 10 --every 8 --ahead 40 || [ $? = 3 ] || exit 1
	echo 600 > $gap
	run "$W" hopat 2420 2460 10 --every 8 --ahead 40 ;;
4)	echo "== HANG (a tune with the recorder running): in place, every 100 ms"
	E="EXPECTED: 'the block before one ends' between 26 us before and 2 us after 'the sample the tune was to begin at' (-26 to
2; later where a Wi-Fi frame was on the air: by the rest of that frame), 'the hole is 150 to 180 us', 'there 20 to 70 us before
it was asked for', 0 left out, 0 wrong, 0 lost elsewhere, refused 0, late 0, and THE RECORDER ENDED WHERE IT DID IN STEP 0.
ANOTHER NUMBER there (the tool cannot know step 0's: compare by eye): the tune stops or resets the recorder, and the blocks
after it are not what their numbers say. in_place is not to be used then, and is to be taken out of the code again; steps 5
and 6 fall away, hop_at() without it stays.
LATE above 0: the tune takes longer than 0.48 ms here. The chip's line says how long ('tuned after')."
	run "$W" --place hopat 2420 2460 3 --every 100 ;;
5)	echo "== in place every 8 ms, 10 s and 60 s"
	E="EXPECTED: as step 4, 1250 and 7500 tunes, the recorder's end as in step 0."
	run "$W" --place hopat 2420 2460 10 --every 8
	run "$W" --place hopat 2400 2480 60 --every 8 ;;
6)	echo "== HANG (a gain table loaded with the recorder running): in place with a fixed gain"
	E="EXPECTED: as step 5; the hole some 30 us longer.
FAILS or hangs: in_place with the automatic gain only, until tune() leaves the table alone within 2.4 GHz (the firmware does
not load it again there, by its code)."
	run "$W" --place --gain 8 hopat 2420 2460 5 --every 8 ;;
7)	echo "== real samples over a tune in place, for a PC to look at: /tmp/hop-line.cs8, 20 MS/s, signed 8 bits, 40 MB"
	E="EXPECTED: 'hop asked at block N: told', then 'first block at 2433 MHz ...: block M of the file, some 3000 to 3600 samples
after the last one's end'. In the file whatever is on the air steadily (FINDINGS.md: a narrow line at 2429.93 MHz here) stands
4 MHz higher from the first sample of block M on, at the level it has a block later.
The sample numbers, with or without --place: a link's beat against Block::sample (fpvNOW's ExpressLRS reader) is off by the
same ppm with few and with many tunes a second, and does not wander; before this it was -70 ppm at 16 tunes a second and -480
at 500 Hz."
	run "$W" --place rec 2437 1 /tmp/hop-line.cs8 2433 ;;
*)	trap - EXIT; sed -n '3,10s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
