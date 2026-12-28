#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Builds the on-chip programs into ../../src/cyw43_fw.h (checked in, so that only a change to them needs the compiler).
# Any Cortex-M3 toolchain: CROSS=arm-none-eabi- , or Debian's arm-linux-gnueabihf- as by default.
set -eu
cd "$(dirname "$0")"
C=${CROSS:-arm-linux-gnueabihf-}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
"${C}gcc" -mcpu=cortex-m3 -mthumb -mfloat-abi=soft -O2 -Wall -ffreestanding -fno-builtin -fno-jump-tables -nostdlib -c stream.c -o "$T/stream.o"
"${C}ld" -e entry -T link.ld -o "$T/stream.elf" "$T/stream.o"
"${C}objcopy" -O binary "$T/stream.elf" "$T/stream.bin"
"${C}gcc" -mcpu=cortex-m3 -mthumb -mfloat-abi=soft -c hook.S -o "$T/hook.o"
"${C}objcopy" -O binary -j .text "$T/hook.o" "$T/hook.bin"
[ "$(stat -c %s "$T/stream.bin")" -le 4096 ] || { echo "stream.bin is over its 4 KiB"; exit 1; }
for s in 2 3 4 5; do python3 ddc.py $s > "$T/ddc.psm"; python3 psm.py "$T/ddc.psm" -o "$T/ddc$s.bin" > /dev/null; done
python3 ddc.py 5 count > "$T/ddc.psm"; python3 psm.py "$T/ddc.psm" -o "$T/count.bin" > /dev/null
python3 - "$T" > "$T/out.h" <<'P'
import struct, sys
print("// SPDX-License-Identifier: GPL-2.0-only\n// Made by cypress/firmware/build.sh from hook.S, stream.c and ddc.py: do not edit.\n#pragma once\n#include <cstdint>\n\nnamespace wsdr::cyw43_fw {")
for n in ("hook", "stream", "ddc2", "ddc3", "ddc4", "ddc5", "count"):
    b = open(f"{sys.argv[1]}/{n}.bin", "rb").read()
    b += b"\0" * (-len(b) % 4)
    w = struct.unpack(f"<{len(b) // 4}I", b)
    print(f"inline constexpr uint32_t {n}[] = {{")
    for i in range(0, len(w), 10):
        print("    " + ", ".join(f"0x{v:08x}" for v in w[i:i + 10]) + ",")
    print("};")
print("} // namespace wsdr::cyw43_fw")
P
mv "$T/out.h" ../../src/cyw43_fw.h
echo "src/cyw43_fw.h: stream $(stat -c %s "$T/stream.bin") bytes, PSM $(stat -c %s "$T/ddc4.bin") bytes"
