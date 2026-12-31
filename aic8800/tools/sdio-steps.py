#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# The steps of the driver's receive loop, from a file of sdio-trace.sh: for every packet the status poll (CMD52), the read
# (CMD53), and what lies between, as medians in microseconds, and the value that a tenth of the packets were over.
#   sdio-steps.py FILE...
import re, statistics, sys

STEPS = ("poll: start to done", "poll done to the read's start", "read: start to its last interrupt", "last interrupt to the request's end",
         "request's end to the thread running", "thread running to the next poll's start (a sleep too, if it had time)", "a round")
for name in sys.argv[1:]:
    ev = []
    for l in open(name, errors="replace"):
        m = re.match(r"\s*(.+?)-(\d+)\s+\[(\d+)\]\s+(\S+)\s+([\d.]+): (\w+): (.*)", l)
        if m:
            ev.append((float(m.group(5)), m.group(1), m.group(6), m.group(7)))
    ev.sort()
    reads = [(d.split(":")[0], task) for _, task, e, d in ev if e == "mmc_request_start" and "cmd_opcode=53 " in d]
    if not reads:
        print(f"{name}: no SDIO reads in it")
        continue
    host, thread = max(set(reads), key=reads.count)  # the stream's: most of the reads
    steps = {k: [] for k in STEPS}
    last, irq = {}, None
    for ts, task, e, d in ev:
        if e in ("mmc_request_start", "mmc_request_done") and d.startswith(host + ":"):
            op = int(re.search(r"cmd_opcode=(\d+)", d).group(1))
            if e.endswith("start") and op == 52:
                if "run" in last:
                    steps[STEPS[5]].append(ts - last["run"])
                if "poll" in last:
                    steps[STEPS[6]].append(ts - last["poll"])
                last = {"poll": ts}
            elif e.endswith("start") and op == 53 and "polled" in last:
                steps[STEPS[1]].append(ts - last["polled"])
                last["read"], irq = ts, None
            elif e.endswith("done") and op == 52 and "poll" in last:
                steps[STEPS[0]].append(ts - last["poll"])
                last["polled"] = ts
            elif e.endswith("done") and op == 53 and "read" in last and irq:
                steps[STEPS[2]].append(irq - last["read"])
                steps[STEPS[3]].append(ts - irq)
                last["end"] = ts
        elif e == "irq_handler_entry" and "dw-mci" in d and "read" in last and "end" not in last:
            irq = ts
        elif e == "sched_switch" and f"next_comm={thread} " in d and "end" in last and "run" not in last:
            last["run"] = ts
            steps[STEPS[4]].append(ts - last["end"])
    print(f"{name}: {host}, {thread}, {len(steps[STEPS[6]])} rounds")
    for k, v in steps.items():
        if v:
            print(f"  {k:72} {1e6 * statistics.median(v):5.0f}   {1e6 * sorted(v)[len(v) * 9 // 10]:5.0f}")
