#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-only
# ce_headless.sh PORT SERIAL viewer|sweep COMMAND...: CyberEther without a window on one of our adapters; runs COMMAND beside it
# (ce_measure.py, ce_live.py, ce_sweep.py, with CE_PORT and CE_PID set), then ends it. CE_APP: the AppImage; WSDR_MOD: our module's folder.
# CE_CONFIG: a config folder whose cyberether/settings.yaml has the MCP server on; it is copied, with PORT in place of 7373.
cd "$(dirname "$0")"; port=$1; serial=$2; kind=$3; shift 3
t=$(mktemp -d); mkdir -p "$t/cyberether"
sed "s/7373/$port/" "$CE_CONFIG/cyberether/settings.yaml" > "$t/cyberether/settings.yaml"
sed "s/serial=8812BU/serial=$serial/" "wsdr-$kind.yml" > "$t/g.yml"
[ -n "$CE_YML_RATE" ] && sed -i "s/sampleRate: .*/sampleRate: $CE_YML_RATE/" "$t/g.yml"
SOAPY_SDR_PLUGIN_PATH=$WSDR_MOD XDG_CONFIG_HOME=$t "$CE_APP" --headless "$t/g.yml" > "${CE_LOG:-$t/log}" 2>&1 &
for _ in $(seq 60); do ss -ltn | grep -q "127.0.0.1:$port " && break; sleep 0.3; done; sleep 2
pid=$(ss -ltnp | grep "127.0.0.1:$port " | sed 's/.*pid=\([0-9]*\).*/\1/')
[ -n "$pid" ] || { echo "CyberEther did not come up"; tail -5 "${CE_LOG:-$t/log}"; exit 1; }
CE_PORT=$port CE_PID=$pid "$@"
kill -TERM "$pid"; wait; rm -rf "$t"
