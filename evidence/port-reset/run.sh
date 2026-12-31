#!/bin/bash
# run.sh: the seven cases, 40 MS/s, receive only. BIN: the build folder
cd "$(dirname "$0")"; R="timeout -k 2 40 $BIN/wsdr_rxtest --pid 0xb812 --freq 5.5e9 --rate 1"
row() { python3 - "$1" <<'P'
import json,sys
l=[json.loads(x) for x in open(sys.argv[1]+'.out') if x.startswith('{')]; s=l[-1]
print(sys.argv[1], {k:s.get(k) for k in ('msps','restarts','port_resets','drops','stale','seq_bad','state')}, [round(x['t'],2) for x in l if x.get('ev')=='restart'])
P
grep -h "session:\|re-open" $1.err | sort | uniq -c; }
$R --seconds 8 > plain.out 2> plain.err; row plain; echo "after: $(python3 port.py read)"
$R --seconds 8 --link-awake > awake.out 2> awake.err; row awake; echo "after: $(python3 port.py read)"
$R --seconds 14 > resets.out 2> resets.err & sleep 5; for i in 1 2 3 4; do echo "before $(python3 port.py read)"; python3 port.py reset > /dev/null; sleep 1.5; done; echo "then $(python3 port.py read)"; wait; row resets
$R --seconds 10 > burst.out 2> burst.err & sleep 4; for i in 1 2 3 4 5 6; do python3 port.py reset > /dev/null; sleep .07; done; sleep 2; echo "then $(python3 port.py read)"; wait; row burst
timeout -k 2 40 $BIN/wsdr_rxtest --pid 0xb812 --rate 1 --sweep 5180e6:5320e6:20e6 --grid-ms 100 --seconds 14 > sweep.out 2> sweep.err & sleep 4; for i in $(seq 20); do python3 port.py reset > /dev/null; sleep .37; done; sleep 1; echo "then $(python3 port.py read)"; wait; row sweep
timeout -k 2 40 $BIN/wsdr_rxtest --pid 0xb812 --rate 1 --sweep 5180e6:5320e6:20e6 --grid-ms 100 --seconds 14 > sweep0.out 2> sweep0.err; row sweep0
$R --seconds 12 > self.out 2> self.err & sleep 4; python3 port.py hold 7 & sleep 1; python3 port.py reset > /dev/null; sleep 2; python3 port.py reset >/dev/null; wait; row self; echo "after: $(python3 port.py read)"
