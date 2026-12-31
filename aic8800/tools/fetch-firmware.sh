#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# AICSemi's firmware for the AIC8800D80 of SDK V4.0 (2025-04-10), as Radxa publishes it: not in this repo, its own terms apply.
# The receiver's program knows the addresses of this build only. Into DIR (default: firmware/ beside this script).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
dir=${1:-$here/firmware}
at=https://raw.githubusercontent.com/radxa-pkg/aic8800/dd2afa18bc/src/SDIO/driver_fw/fw/aic8800D80
mkdir -p "$dir"
while read -r _ f; do [ -s "$dir/$f" ] || { curl -sfL "$at/$f" -o "$dir/$f.part" && mv "$dir/$f.part" "$dir/$f"; }; done < "$here/firmware.sha256"
cd "$dir" && sha256sum -c "$here/firmware.sha256"
