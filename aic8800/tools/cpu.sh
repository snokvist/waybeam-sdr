#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# What does a command cost the CPU? Runs it and prints, for SECONDS of it (after 2 s for its start): the time of all cores by kind,
# of each thread that had some, the interrupts and the thread switches. The cores' clock is held meanwhile, so that two runs
# compare, and put back after. Root. The first figure is all the time the cores were not idle; the kinds and the threads are counted
# by the tick (250 a second), and an interrupt's time goes to what it interrupted, or to nothing if that was an idle core.
#   cpu.sh [-f KHZ] SECONDS COMMAND...       KHZ: one of scaling_available_frequencies; default: the highest
set -u
khz=
[ "${1:-}" = -f ] && { khz=$2; shift 2; }
[ $# -ge 2 ] || { sed -n '3,7s/^# \{0,1\}//p' "$0"; exit 2; }
sec=$1; shift
t=$(mktemp -d) || exit 1

held=
hold() {
	for p in /sys/devices/system/cpu/cpufreq/policy*; do
		[ -e "$p/scaling_governor" ] || continue
		held="$held $p:$(cat "$p/scaling_governor"):$(cat "$p/scaling_min_freq"):$(cat "$p/scaling_max_freq")"
		k=${khz:-$(cat "$p/cpuinfo_max_freq")}
		echo performance > "$p/scaling_governor"
		echo "$k" > "$p/scaling_min_freq" 2>/dev/null; echo "$k" > "$p/scaling_max_freq"; echo "$k" > "$p/scaling_min_freq"
	done
}
back() {
	for h in $held; do
		p=${h%%:*}; r=${h#*:}; g=${r%%:*}; r=${r#*:}
		echo "${r#*:}" > "$p/scaling_max_freq"; echo "${r%%:*}" > "$p/scaling_min_freq"; echo "$g" > "$p/scaling_governor"
	done
	held=
}
trap 'back; rm -rf "$t"; exit 1' INT TERM
snap() {
	for s in /proc/[0-9]*/task/*/stat; do read -r l < "$s" && echo "T $l"; done 2>/dev/null
	sed -n 's/^cpu /C /p; s/^ctxt /X /p' /proc/stat
	echo "U $(cut -d' ' -f1 /proc/uptime) $(grep -c '^cpu[0-9]' /proc/stat)"
	sed 's/^/I /' /proc/interrupts
}

hold
"$@" > "$t/out" 2>&1 &
pid=$!
sleep 2
snap > "$t/a"
sleep "$sec"
snap > "$t/b"
clock=$(cat /sys/devices/system/cpu/cpufreq/policy0/scaling_cur_freq 2>/dev/null)
wait $pid
st=$?
back
awk -v sec="$sec" -v clock="$clock" '
function thread(   s, tid, n, f) {	# "T tid (name) state ... utime stime": the name may have spaces
	s = substr($0, 3); tid = s; sub(/ .*/, "", tid)
	n = s; sub(/^[0-9]+ \(/, "", n); sub(/\) [^)]*$/, "", n)
	sub(/^.*\) /, "", s); split(s, f, " ")
	if (FNR == NR) t0[tid] = f[12] + f[13]; else if (f[12] + f[13] > t0[tid]) th[n] += f[12] + f[13] - t0[tid]
}
function irq(   i, v, n) {
	if ($2 !~ /:$/) return
	v = 0; for (i = 3; i <= NF && $i ~ /^[0-9]+$/; i++) v += $i
	n = $2; for (; i <= NF; i++) if ($i !~ /^(GICv3|Level|Edge|[0-9]+)$/) n = n " " $i
	if (FNR == NR) i0[n] = v; else if (v - i0[n] >= sec) ir[n] = v - i0[n]
}
$1 == "T" { thread() }
$1 == "C" { for (i = 2; i <= 9; i++) if (FNR == NR) c0[i] = $i; else c[i] = $i - c0[i] }
$1 == "X" { if (FNR == NR) x0 = $2; else x = $2 - x0 }
$1 == "U" { if (FNR == NR) u0 = $2; else { sec = $2 - u0; wall = sec * $3 * 100 } }
$1 == "I" { irq() }
END {
	printf "%s kHz, %.1f s: %.1f %% of one core (by the tick: user %.1f, system %.1f, irq %.1f, softirq %.1f)\n", clock, sec, (wall - c[5] - c[6]) / sec, (c[2] + c[3]) / sec, c[4] / sec, c[7] / sec, c[8] / sec
	printf "threads, %% of one core:"
	for (n in th) if (th[n] / sec >= 0.2) printf "  %s %.1f", n, th[n] / sec
	printf "\ninterrupts a second:"
	for (n in ir) printf "  %s %.0f", n, ir[n] / sec
	printf "\nthread switches a second: %.0f\n", x / sec
}' "$t/a" "$t/b"
cat "$t/out" 2>/dev/null
rm -rf "$t"
exit $st
