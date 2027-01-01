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
OFF=200		# samples (10 us) that the count may be off where a stretch of tunes in place ends: up to there the program leaves out
		# the right parts at a tune (stream.c, look())
# WHAT THE TOOL'S OWN WORDS DO NOT SHOW: '0 wrong' and 'lost elsewhere' are about the numbers the chip gives its packets, and
# about a counter the program writes over the samples. Old samples in a packet pass both. Whether the samples are the right
# ones is said only by where the recorder stood when it was stopped (the chip's word: 'the recorder ended', 'in place: ...')
# and by step 7, which looks at a signal.
# A run whose chip line says where the recorder ended: r. Tunes left out (exit 3) are no failure of these
ended() {
	echo "# $*"; o=$("$@"); c=$?; echo "$o"
	[ $c = 0 ] || [ $c = 3 ] || exit $c
	r=$(echo "$o" | sed -n 's/.*the recorder ended \(-\{0,1\}[0-9]*\) samples.*/\1/p')
	[ -n "$r" ] || exit 1
}
# The same with tunes in place. From the tool's 'in place:' line: P tunes, WT of them waited for a frame, N stretches (each
# ended by a new start or by the stream's end), and where the recorder was against the count at those ends: SUM, RMS, LO, HI
placed() {
	ended "$@"
	l=$(echo "$o" | grep '^in place: ') || { echo "-> no tune in place was done"; exit 1; }
	P=$(echo "$l" | sed -n 's/^in place: \([0-9]*\) tunes.*/\1/p'); WT=$(echo "$l" | sed -n 's/.* tunes, \([0-9]*\) waited.*/\1/p')
	N=$(echo "$l" | sed -n 's/.*; \([0-9]*\) stretches.*/\1/p'); SUM=$(echo "$l" | sed -n 's/.*, sum \(-\{0,1\}[0-9]*\),.*/\1/p')
	RMS=$(echo "$l" | sed -n 's/.*, rms \([0-9]*\),.*/\1/p')
	LO=$(echo "$l" | sed -n 's/.*, least \(-\{0,1\}[0-9]*\),.*/\1/p'); HI=$(echo "$l" | sed -n 's/.*, most \(-\{0,1\}[0-9]*\)$/\1/p')
	for v in "$P" "$WT" "$N" "$SUM" "$RMS" "$LO" "$HI"; do num "$v" || { echo "-> the tool's 'in place:' line is not as expected"; exit 1; }; done
	[ "$P" -gt 0 ] && [ "$N" -gt 0 ] || { echo "-> no tune in place was done"; exit 1; }
}
# The same, and at the end of every stretch the recorder has to be where the count has it, within $1 samples
within() {
	t=$1; shift; placed "$@"
	echo "-> $P tunes in place, $WT waited for a frame; at the ends of $N stretches the recorder was $((LO - STOP)) to $((HI - STOP)) samples from the count"
	[ $((LO - STOP)) -ge -$t ] && [ $((HI - STOP)) -le $t ] && return
	echo "-> NOT WITHIN $t"; exit 1
}
num() { case ${1:-} in ''|-|*[!0-9-]*|?*-*) return 1;; esac; }
# The number step 5 found, for --still
known() {
	S=$(cat "$here/still" 2>/dev/null)
	num "$S" && [ "$S" -ge -300 ] && [ "$S" -le 300 ] || { echo "no number from step 5 in $here/still: step 5 first"; exit 1; }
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
it was asked for', 0 left out, 0 lost elsewhere, refused 0, late 0.
THE '->' LINE: the 30 tunes are one stretch, and at its end the recorder is within 600 samples of the count: 20 a tune (1
us). The program times the MAC's rest by its cycle counter and takes the recorder to stand still for that long; what is
left is a fixed number, which step 5 finds, and some 20 samples rms for each tune that waited for a frame.
FAILS on that: the recorder does not stand still for as long as the MAC rests, to a microsecond. Then in_place goes out.
Before this build (2027-01-01): 2595 to 2759 samples behind a tune, 20 times the 'tuned after' in us."
	within 600 "$W" --place --renew 0 hopat 2420 2460 3 --every 100 ;;
5)	echo "== HANG (as step 4, at 2520 and 2560 MHz, where only tunes at once were done so far): the number the program needs, and how closely it counts"
	E="Runs 1 to 3 are at 2520 and 2560 MHz: no Wi-Fi there, so no tune should wait for a frame, and each is timed as well as
the program can.
RUN 1 (500 tunes, a new start after every 16, --still 0): some 30 stretches. The mean of the count's error over them is the
fixed number: --still, in cycles of 1/12 sample a tune. WRITE IT DOWN: it goes into the program's default. Its rms is not
judged here: the number itself is in it, as the last stretch is shorter. More than 1 in 50 waited: the air is not free
there; the run is of no use, again later.
RUN 2 (the same with that --still): 'rms' is how much the count's error differs from one stretch of 16 tunes to the next:
EXPECTED under 8 samples, FAILS above 16 (4 a tune: 256 tunes would then be off by more than the 10 us that the program
allows for, three times in a thousand stretches; the '->' line says how many tunes a stretch may have instead, --renew).
RUN 3 (1250 tunes, a new start after every 256): four whole stretches and a shorter one. At the end of each
the recorder is within $OFF samples of the count; EXPECTED within 60.
RUN 4 (7500 tunes at 2400 and 2480 MHz, the default): some 30 to 45 stretches, shorter the more tunes waited for a frame
(one counts as 16). Within $OFF at the end of each. 'the hole' 150 to 190 us on average, up to 1.3 ms at most (those by a
new start). Left out: none is expected from the tunes in place (the program goes on looking while it waits); one by a
new start waits as in step 3 and can be refused or lose a command, 1 in 257 of them.
MORE THAN ABOUT 1 IN 15 WAITED in run 4 (the '->' line says how many) and it fails: that proves nothing, a good program
fails so in one run of six or eight with 1 in 10 waiting. Again in quieter air.
Only when all four have passed is the number kept, in $here/still, for steps 6 to 7b: after a failure step 5 comes again.
FAILS otherwise: the recorder's standstill is not the MAC's rest and a fixed number, closely enough. Then in_place goes out
and hop_at() by a new start stays."
	rm -f "$here/still"
	placed "$W" --place --renew 16 hopat 2520 2560 4 --every 8
	x=$(( (N * STOP - SUM) * 12 )); S=$(( (x + (x < 0 ? -P : P) / 2) / P ))
	echo "-> $P tunes in place in $N stretches, $WT waited for a frame; --still $S"
	[ $((WT * 50)) -le "$P" ] && [ "$N" -ge 10 ] && [ "$S" -ge -300 ] && [ "$S" -le 300 ] || exit 1
	placed "$W" --place --renew 16 --still "$S" hopat 2520 2560 4 --every 8
	echo "-> $P tunes in place in $N stretches, $WT waited for a frame; rms $RMS samples over 16 tunes: --renew up to $((RMS > 1 ? 66 * 66 * 16 / (RMS * RMS) : 4096))"
	[ $((WT * 50)) -le "$P" ] && [ "$N" -ge 10 ] && [ "$RMS" -le 16 ] || exit 1
	within $OFF "$W" --place --renew 256 --still "$S" hopat 2520 2560 10 --every 8
	within $OFF "$W" --place --renew 256 --still "$S" hopat 2400 2480 60 --every 8
	echo "$S" > "$here/still" ;;
6)	echo "== HANG (a gain table loaded with the recorder running): in place with a fixed gain"
	E="This step tells two things apart that no run has so far: the recorder stands still WHILE THE MAC RESTS (what the program
counts), or only while the firmware's tune runs. With a fixed gain the program loads the gain's table after the tune, with
the MAC still at rest ('tuned after' is longer by that: some 30 us).
RUN 1 (10 tunes, no new start): at the end the recorder is within 120 samples of the count. AHEAD OF IT BY SOME 600 FOR
EACH TUNE (20 for each us that 'tuned after' is longer than in step 4): it ran while the table was loaded. Then the program
has to time the tune alone, a change of two lines; with the automatic gain nothing is wrong either way.
RUN 2 (625 tunes, the default): as step 5's run 3, the hole longer by the table's loading.
HANGS: in_place with the automatic gain only, until tune() leaves the table alone within 2.4 GHz (the firmware does not load
it again there, by its code)."
	known
	within 120 "$W" --place --renew 0 --still "$S" --gain 8 hopat 2420 2460 1 --every 100
	within $OFF "$W" --place --renew 256 --still "$S" --gain 8 hopat 2420 2460 5 --every 8 ;;
7)	echo "== real samples over 62 tunes in place, NOTHING ELSE SENDING NEARBY: /tmp/hop-line.cs8 (20 MB), for run.sh check on the PC"
	E="EXPECTED: some 62 tunes, 150 to 190 us of hole each, lost 0 samples in 0 gaps, the recorder within $OFF of the count.
Then on the PC: run.sh check (tools/hop-check.py): the steady line at 2429.93 MHz (FINDINGS.md) is in every run of blocks
between two tunes, 3 MHz to one side and to the other by turns, and its phase has no step in any: the samples are in order.
It sees 32 old samples or more (1.6 us), not fewer, and it does not judge the first 512 samples after a tune.
NO LINE in the runs: it is not on the air now; any steady narrow signal within 2420 to 2440 MHz will do (hop-check.py --line)."
	known
	within $OFF "$W" --place --renew 256 --still "$S" rec 2427 0.5 /tmp/hop-line.cs8 2433 --every 8 ;;
7b)	echo "== the same WITH AN EXPRESSLRS TRANSMITTER ON nearby, a tune every 8 ms and every 64 ms: /tmp/hop-beat8.cs8, hop-beat64.cs8"
	E="EXPECTED: as step 7, 62 and 7 tunes. Then on the PC: PERIOD=2000 run.sh check (the transmitter's packet period in us: 2000
at 500 Hz, 4000 at 250): in both recordings its bursts begin on one beat, none further than 10 us from it, and the beat's
rate is the same in both within 15 ppm, which the check compares itself (numbers that were off by 0.1 us at every tune would
make it 12 ppm more with 125 tunes a second than with 16). Before 2027-01-01, by a new start at once: -70 ppm at 16 tunes a
second, -480 at 500 Hz."
	known
	within $OFF "$W" --place --renew 256 --still "$S" rec 2427 0.5 /tmp/hop-beat8.cs8 2433 --every 8
	within $OFF "$W" --place --renew 256 --still "$S" rec 2427 0.5 /tmp/hop-beat64.cs8 2433 --every 64 ;;
*)	trap - EXIT; sed -n '3,10s/^# \{0,1\}//p' "$0"; exit 2 ;;
esac
