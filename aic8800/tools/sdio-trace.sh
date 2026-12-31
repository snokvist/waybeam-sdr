#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Where does a packet's time go on the host? Writes the kernel's events around the SDIO requests of a quarter of a second
# into FILE (the requests' start and end, the interrupts, the tasklets, the threads' wake-ups and switches), WAIT seconds from
# now: start it beside a stream. sdio-steps.py FILE makes the steps of it. Root; needs tracefs (CONFIG_FTRACE). The events
# cost time themselves: with them a round took about a tenth longer here.
#   sdio-trace.sh FILE [WAIT]
[ $# -ge 1 ] || { sed -n '3,7s/^# \{0,1\}//p' "$0"; exit 2; }
T=/sys/kernel/tracing; [ -e $T/tracing_on ] || T=/sys/kernel/debug/tracing
[ -e $T/tracing_on ] || { echo "no tracefs here"; exit 1; }
E="mmc/mmc_request_start mmc/mmc_request_done irq/irq_handler_entry irq/irq_handler_exit irq/softirq_entry irq/softirq_exit sched/sched_switch sched/sched_wakeup"
on=$(cat $T/tracing_on)
back() { for e in $E; do echo 0 > $T/events/$e/enable; done; echo > $T/trace; echo "$on" > $T/tracing_on; }
trap back EXIT; trap 'exit 1' INT TERM
echo 0 > $T/tracing_on; echo > $T/trace
for e in $E; do echo 1 > $T/events/$e/enable; done
sleep "${2:-4}"
echo 1 > $T/tracing_on; sleep 0.25; echo 0 > $T/tracing_on
cat $T/trace > "$1"
