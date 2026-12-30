#!/bin/bash
# run.sh BUILD_DIR JITTER_NS CONFIG_DIR(port 7374): one headless CyberEther on the fake device, what reaches the display
cd "$(dirname "$0")/.."
JITTER_NS=$2 SOAPY_SDR_PLUGIN_PATH=$1 XDG_CONFIG_HOME=$3 timeout 13 ~/.cache/cyberether/CyberEther-linux-x64.AppImage --headless "$PWD/repro/jitter.yml" > "$1/$2.log" 2>&1 &
P=$!
for i in $(seq 30); do ss -ltn | grep -q 127.0.0.1:7374 && break; sleep 0.3; done; sleep 2
python3 - "$2" <<'PY'
import sys, time, urllib.request
sys.path.insert(0, ".")
import ce_measure as m
o = urllib.request.Request
urllib.request.Request = lambda u, *a, **k: o(u.replace("7373", "7374"), *a, **k)
a = m.snap(); time.sleep(4); b = m.snap(); dt = b["t"] - a["t"]
print("JITTER_NS", sys.argv[1], "| shown %.1f %%" % (100 * (b["cycles"] - a["cycles"]) * b["elements"] / (10e6 * dt)), "|", {k: b["at"].get(k) for k in ("receivedSamples", "radioLostSamples", "radioGaps", "bufferLostSamples")})
PY
wait $P
