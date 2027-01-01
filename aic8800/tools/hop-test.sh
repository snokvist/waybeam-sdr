#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# What FINDINGS.md, "Tunes at a sample", has not seen on a chip yet, one step at a time, the safest first. On the board, as root,
# beside wsdr_aic8800, the two modules, firmware/ and the other scripts of this directory; something on the air is needed for
# steps 7 and 7b only. HANG: the step does something this chip has not done before and may hang it, or the board with it: have a way
# back (a hardware watchdog, or somebody at the plug), and keep the kernel's log (cat /dev/kmsg) on another machine meanwhile.
#   hop-test.sh STEP      0 1 2 3 4 5 6 7 7b
# A step ends at its first command that fails, with that command's exit code, and says what the failure means: go no
# further then. If the chip no longer answers ("cmd timed-out" in the log, or the tool says so): sdr-up.sh again. Nothing here
# transmits.
set -u
here=$(cd "$(dirname "$0")" && pwd)
W=$here/wsdr_aic8800
E=
trap 'c=$?; echo; echo "$E"; [ $c = 0 ] && echo "== step done" || echo "== STEP FAILED, exit $c"; dmesg | tail -4; exit $c' EXIT
run() { echo "# $*"; "$@" || exit $?; }
STOP=162	# where the recorder ends against the program's count without a tune in place, in samples: step 0's number on this board
TOL=60		# what the count may be off at a stream's end with tunes in place: 256 of them at most since a new start, each timed to a
		# sample or two and counted with a number that is right to half a cycle (1/24 sample): 11 + 32, and some
# A run whose chip line says where the recorder ended: r. Tunes left out (exit 3) are no failure of these
ended() {
	echo "# $*"; o=$("$@"); c=$?; echo "$o"
	[ $c = 0 ] || [ $c = 3 ] || exit $c
	r=$(echo "$o" | sed -n 's/.*the recorder ended \(-\{0,1\}[0-9]*\) samples.*/\1/p')
	[ -n "$r" ] || exit 1
}
# The same, and the recorder has to end where the program has it, within $1 samples
whole() {
	t=$1; shift; ended "$@"
	[ $((r - STOP)) -le $t ] && [ $((STOP - r)) -le $t ] && return
	echo "-> THE RECORDER ENDED $r samples from the count, not within $t of $STOP"; exit 1
}
# The same, measured: d, how far behind the count it ended, and n, the tunes (none by a new start: --renew 0)
still() {
	ended "$@"
	n=$(echo "$o" | sed -n 's/^chip: tuned \([0-9]*\),.*/\1/p')
	[ "${n:-0}" -gt 0 ] || { echo "-> no tune was done"; exit 1; }
	d=$(( (STOP - r + 49152) % 32768 - 16384 ))
	echo "-> $n tunes, the recorder ended $d samples behind the count: $((d * 100 / n)) hundredths of a sample a tune"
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
4)	echo "== HANG (a tune with the recorder running; the program counts the recorder's standstill in, new): in place, every 100 ms"
	E="EXPECTED: 'the block before one ends' 10 to 40 us before 'the sample the tune was to begin at' (a part of 256 samples more
is left out before a tune now; later where a Wi-Fi frame was on the air), 'the hole is 150 to 190 us', 'there 20 to 70 us before
it was asked for', 0 left out, 0 wrong, 0 lost elsewhere, refused 0, late 0.
THE '->' LINE: under 2000 hundredths of a sample a tune (1 us), either way. The program times the MAC's rest by its cycle
counter and takes the recorder to stand still for that long; what is left is a fixed number, which step 5 finds.
FAILS on that: the recorder does not stand still for as long as the MAC rests, to a microsecond. Then in_place goes out.
Before this build (2027-01-01): 2595 to 2759 samples behind a tune, 20 times the 'tuned after' in us: steps 4 and 4b then."
	still "$W" --place --renew 0 hopat 2420 2460 3 --every 100
	[ $((d * 100 / n)) -le 2000 ] && [ $((d * 100 / n)) -ge -2000 ] || exit 1 ;;
5)	echo "== in place every 8 ms: the number the program needs (--still), then 10 s and 60 s with it"
	E="EXPECTED: run 1 (500 tunes, none by a new start, --still 0) says how far behind the count the recorder ended: that, in
cycles of 1/12 sample a tune, is the --still of the runs after it, and is kept in $here/still for steps 6 and 7. WRITE IT
DOWN: it goes into the program's default.
Run 2 (1250 tunes, none by a new start): the recorder ends within 150 samples of $STOP: 52 for the half cycle that the number
may be off, and a sample or two a tune that do not add up evenly.
Run 3 (7500 tunes, none by a new start) is measured, not judged: its '->' line says what 60 s add up to. Under 200 samples
(10 us): the 256 tunes between two new starts are far on the safe side. Over 500 (25 us): the ends of the ring's halves were
old samples by then; the default of 256 still holds if run 4 passes, and the number wants a finer unit.
Run 4 (7500 tunes, every 257th by a new start, the default): the recorder ends within $TOL of $STOP; 'the hole' is 150 to 190
us on average and up to 1.3 ms at most (those by a new start); 0 wrong, 0 lost elsewhere, late 0.
A few left out (exit 3) in any run: as step 3; in place none is expected, the program goes on looking while it waits for a frame.
RUN 2 FAILS: the standstill is not the MAC's rest and a fixed number. Then in_place goes out, hop_at() by a new start stays."
	still "$W" --place --renew 0 hopat 2420 2460 4 --every 8
	S=$(( (d * 12 + (d < 0 ? -n : n) / 2) / n )); echo "$S" > "$here/still"
	echo "-> --still $S"
	whole 150 "$W" --place --renew 0 --still "$S" hopat 2420 2460 10 --every 8
	still "$W" --place --renew 0 --still "$S" hopat 2400 2480 60 --every 8
	whole $TOL "$W" --place --still "$S" hopat 2400 2480 60 --every 8 ;;
6)	echo "== HANG (a gain table loaded with the recorder running): in place with a fixed gain"
	E="EXPECTED: as step 5's last run; the hole some 30 us longer (the table is loaded within the MAC's rest, which the program
times as a whole), the recorder's end within $TOL of $STOP.
FAILS or hangs: in_place with the automatic gain only, until tune() leaves the table alone within 2.4 GHz (the firmware does
not load it again there, by its code)."
	S=$(cat "$here/still") || exit 1
	whole $TOL "$W" --place --still "$S" --gain 8 hopat 2420 2460 5 --every 8 ;;
7)	echo "== real samples over 62 tunes in place, NOTHING ELSE SENDING NEARBY: /tmp/hop-line.cs8 (20 MB), for run.sh check on the PC"
	E="EXPECTED: some 62 tunes, 150 to 190 us of hole each, lost 0 samples in 0 gaps, the recorder's end within $TOL of $STOP.
Then on the PC: run.sh check (tools/hop-check.py): the steady line at 2429.93 MHz (FINDINGS.md) is in every run of blocks
between two tunes, 3 MHz to one side and to the other by turns, and its phase has no step in any: the samples are in order.
NO LINE in the runs: it is not on the air now; any steady narrow signal within 2420 to 2440 MHz will do (hop-check.py --line)."
	S=$(cat "$here/still") || exit 1
	whole $TOL "$W" --place --still "$S" rec 2427 0.5 /tmp/hop-line.cs8 2433 --every 8 ;;
7b)	echo "== the same WITH AN EXPRESSLRS TRANSMITTER ON nearby, a tune every 8 ms and every 64 ms: /tmp/hop-beat8.cs8, hop-beat64.cs8"
	E="EXPECTED: as step 7, 62 and 7 tunes. Then on the PC: PERIOD=2000 run.sh check (the transmitter's packet period in us: 2000
at 500 Hz, 4000 at 250): in both recordings its bursts begin on one beat, none further than 10 us from it, and the beat's
rate is the same in both within 15 ppm (numbers that were off by 0.1 us at every tune would make it 12 ppm more with 125
tunes a second than with 16). Before 2027-01-01, by a new start at once: -70 ppm at 16 tunes a second, -480 at 500 Hz."
	S=$(cat "$here/still") || exit 1
	whole $TOL "$W" --place --still "$S" rec 2427 0.5 /tmp/hop-beat8.cs8 2433 --every 8
	whole $TOL "$W" --place --still "$S" rec 2427 0.5 /tmp/hop-beat64.cs8 2433 --every 64 ;;
*)	trap - EXIT; sed -n '3,10s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
