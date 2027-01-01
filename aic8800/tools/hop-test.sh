#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# What FINDINGS.md, "Tunes at a sample", has not seen on a chip yet, one step at a time, the safest first. On the board, as root,
# beside wsdr_aic8800, the two modules, firmware/ and the other scripts of this directory; something on the air is needed for
# step 7 only. HANG: the step does something this chip has not done before and may hang it, or the board with it: have a way
# back (a hardware watchdog, or somebody at the plug), and keep the kernel's log (cat /dev/kmsg) on another machine meanwhile.
#   hop-test.sh STEP      0 1 2 3 4 4b 5 6 7
# A step ends at its first command that fails, with that command's exit code, and says what the failure means: go no
# further then. If the chip no longer answers ("cmd timed-out" in the log, or the tool says so): sdr-up.sh again. Nothing here
# transmits.
set -u
here=$(cd "$(dirname "$0")" && pwd)
W=$here/wsdr_aic8800
E=
trap 'c=$?; echo; echo "$E"; [ $c = 0 ] && echo "== step done" || echo "== STEP FAILED, exit $c"; dmesg | tail -4; exit $c' EXIT
run() { echo "# $*"; "$@" || exit $?; }
STOP=162	# where the recorder ends against the clock when no tune was done in place, in samples: step 0's number on this board
TOL=8
# A run whose chip line says where the recorder ended: r. Tunes left out (exit 3) are no failure of these
ended() {
	echo "# $*"; o=$("$@"); c=$?; echo "$o"
	[ $c = 0 ] || [ $c = 3 ] || exit $c
	r=$(echo "$o" | sed -n 's/.*the recorder ended \(-\{0,1\}[0-9]*\) samples.*/\1/p')
	[ -n "$r" ] || exit 1
}
# The same, and the recorder has to end where it does without a tune: else the samples after a tune are not where the ring has them
whole() {
	ended "$@"
	[ $((r - STOP)) -le $TOL ] && [ $((STOP - r)) -le $TOL ] && return
	echo "-> THE RECORDER ENDED $r samples from the clock, not $STOP: it did not run evenly through the tunes"; exit 1
}
# The same, measured and not judged: how far behind it ended, and that for each tune
still() {
	ended "$@"
	n=$(echo "$o" | sed -n 's/^chip: tuned \([0-9]*\),.*/\1/p')
	[ "${n:-0}" -gt 0 ] || { echo "-> no tune was done"; exit 1; }
	d=$(( (STOP - r + 32768) % 32768 )); [ $d -lt 32000 ] || d=$((d - 32768))
	echo "-> $n tunes, the recorder ended $d samples behind: $((d / n)) a tune ($((d * 50 / n / 1000)).$((d * 50 / n % 1000 / 100)) us)"
}
case ${1:-} in
0)	echo "== HANG (the program lies at 0x170800 now, 0x171000 before): the new driver, then what worked before"
	E="EXPECTED: as before. 'lost 0 samples in 0 gaps, 0 packets wrong', 'late 0', 'ended when told'; 20.0000 MS/s.
NEW in the chip's line: 'the recorder ended N samples from the clock'. N is what a stop takes, in samples: note it. It has to
be the same within a few samples in every run of every step below (on the board of FINDINGS.md: 161 or 162, 322 at 40 MS/s).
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
EXIT 3, tunes left out and nothing else wrong: a Wi-Fi frame on the air for more than 1 ms, or digits that ran into each
other while the chip waited for one: see step 3, and go on to it.
HANGS: the bus has to be quiet for a tune within 2.4 GHz too. Then hop_at() is of no use as it is."
	run "$W" hopat 2420 2460 3 --every 100 ;;
3)	echo "== the same every 8 ms, 10 s"
	E="EXPECTED: some 1250 tunes asked, all done but the five that still wait at the end and a few 'left out' (exit 3 is a pass
here): the chip refuses a tune when the MAC is in a Wi-Fi frame for more than 1 ms (then the recorder was stopped for nothing:
some 32000 'samples lost elsewhere' for each), and it loses a command whose digits ran into each other while it waited for such
a frame. 0 elsewhere, 0 wrong, late 0. The hole 0.5 to 1.0 ms.
On the board of FINDINGS.md: 1244 of 1250 done, 1 left out, hole 628 us on average.
MANY left out, or 'elsewhere' above 0: the commands do not reach the chip in time. One is 13 bytes, 0.33 ms each with the
driver's aicsdr_gap of 250: 4.3 ms. (With a gap of 600 a command takes 11 ms, more than the 8 ms between two tunes: they pile
up in the host, reach the chip after their sample and are done at once, late; the tool then compares each with the wrong one
of those it asked for. That was this step's second run at first, and it showed nothing about the chip.)"
	echo "# $W hopat 2420 2460 10 --every 8 --ahead 40   (a few tunes may be left out: exit 3)"
	"$W" hopat 2420 2460 10 --every 8 --ahead 40 || [ $? = 3 ] || exit 1 ;;
4)	echo "== HANG (a tune with the recorder running): in place, every 100 ms"
	E="EXPECTED: 'the block before one ends' between 26 us before and 2 us after 'the sample the tune was to begin at' (-26 to
2; later where a Wi-Fi frame was on the air: by the rest of that frame), 'the hole is 150 to 180 us', 'there 20 to 70 us before
it was asked for', 0 left out, 0 wrong, 0 lost elsewhere, refused 0, late 0, and the recorder ended within $TOL samples of
$STOP (the step fails on that by itself now).
On the board of FINDINGS.md, with the program of 2027-01-01: all as said, no hang, but THE RECORDER ENDED -13623: step 4b.
LATE above 0: the tune takes longer than 0.48 ms here. The chip's line says how long ('tuned after')."
	whole "$W" --place hopat 2420 2460 3 --every 100 ;;
4b)	echo "== HANG (as step 4, and no more than it; new only: 2400 to 2480 in one tune): how long the recorder stands still at a tune in place"
	E="A MEASUREMENT, with the program as it is: nine runs of 0.3 to 1 s, none fails on its number. Write down the nine '->' lines.
Step 4's 30 tunes left the recorder 13785 samples behind, or that and once or twice round the ring, which its end cannot
tell apart: 460 samples a tune (23 us), 1552 (78 us) or 2644 (132 us). Here no run has more than 10 tunes, so nothing goes
round. Runs 1 to 3: one tune each, 6000 samples further on in the ring each time. Runs 4 to 6: 3, 5 and 10 tunes. Runs 7 to
9: one tune over 80 MHz up, 1 MHz up, 80 MHz down.
THE SAME NUMBER A TUNE in all nine, within a few samples: the recorder stands still at every tune and goes on where it was.
  460: for a part of the tune only (likely the reset the firmware holds at its start, 0x120a64).
  2644: for as long as the MAC is at rest, the tune ('tuned after', some 124 us) and 8 us more.
  1552: for something between; the number says how long.
  Then the program can count it in, and the next build does: steps 5 to 7 are for that build.
RUNS 1 TO 3 DIFFER by about 6000 from one to the next: a tune puts the recorder back to the ring's start. Then it is as a new
start and can be counted in as one; the number of run 1 and the three differences say from where.
THE SAME IN 1 TO 6 BUT ANOTHER IN 7 TO 9: it follows the tune's length ('tuned after' in the chip's line differs then too).
NUMBERS THAT DIFFER BY TENS of samples between runs 1 to 3, or a number a tune that falls or rises from run 4 to 6: it is
not the same every time. A few samples each add up over the 125 tunes a second: the program then has to set itself right by
a new start of the recorder every so many tunes, or in_place goes out again.
HANGS, or a run fails otherwise: as step 4 (which passed twice on this)."
	still "$W" --place hopat 2420 2460 0.3 --every 1000
	still "$W" --place hopat 2420 2460 0.3 --every 1000 --ahead 20.3
	still "$W" --place hopat 2420 2460 0.3 --every 1000 --ahead 20.6
	still "$W" --place hopat 2420 2460 0.5 --every 200
	still "$W" --place hopat 2420 2460 0.5 --every 100
	still "$W" --place hopat 2420 2460 1 --every 100
	still "$W" --place hopat 2400 2480 0.3 --every 1000
	still "$W" --place hopat 2440 2441 0.3 --every 1000
	still "$W" --place hopat 2480 2400 0.3 --every 1000 ;;
5)	echo "== in place every 8 ms, 10 s and 60 s"
	E="NOT WITH THE PROGRAM OF 2027-01-01: it takes the ring's halves by the clock alone, so after a tune in place it has each
half before the recorder has filled it; this step then fails on where the recorder ended, and says nothing else.
EXPECTED with a program that counts the standstill in: as step 4, 1250 and 7500 tunes, 0 to 2 left out, and the recorder
ended within $TOL samples of $STOP after both runs (that mark is 1/900 of a sample a tune in the long one: if step 4b shows a
spread, the mark is set anew from it with that build)."
	whole "$W" --place hopat 2420 2460 10 --every 8
	whole "$W" --place hopat 2400 2480 60 --every 8 ;;
6)	echo "== HANG (a gain table loaded with the recorder running): in place with a fixed gain"
	E="NOT WITH THE PROGRAM OF 2027-01-01, as step 5.
EXPECTED: as step 5; the hole some 30 us longer, and the recorder's end as there (the gain's loading is within the MAC's rest).
FAILS or hangs: in_place with the automatic gain only, until tune() leaves the table alone within 2.4 GHz (the firmware does
not load it again there, by its code)."
	whole "$W" --place --gain 8 hopat 2420 2460 5 --every 8 ;;
7)	echo "== real samples over a tune in place, for a PC to look at: /tmp/hop-line.cs8, 20 MS/s, signed 8 bits, 40 MB"
	E="NOT WITH THE PROGRAM OF 2027-01-01, as step 5 (one tune: every half of the ring after it ends in samples of 1.6 ms before).
EXPECTED: 'hop asked at block N: told', then 'first block at 2433 MHz ...: block M of the file, some 3000 to 3600 samples
after the last one's end', and the recorder ended within $TOL samples of $STOP. In the file whatever is on the air steadily
(FINDINGS.md: a narrow line at 2429.93 MHz here) stands 4 MHz higher from the first sample of block M on, at the level it has
a block later, and its phase runs on evenly over every 16384 samples after that (a half of the ring).
The sample numbers, with or without --place: a link's beat against Block::sample (fpvNOW's ExpressLRS reader) is off by the
same ppm with few and with many tunes a second, and does not wander; before this it was -70 ppm at 16 tunes a second and -480
at 500 Hz."
	whole "$W" --place rec 2437 1 /tmp/hop-line.cs8 2433 ;;
*)	trap - EXIT; sed -n '3,10s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
