#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Builds stream.c into ../../src/aic8800_fw.h (checked in, so that only a change to it needs the compiler).
# Any Cortex-M4 toolchain: CROSS=arm-none-eabi- , or Debian's arm-linux-gnueabihf- as by default.
set -eu
cd "$(dirname "$0")"
C=${CROSS:-arm-linux-gnueabihf-}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
"${C}gcc" -mcpu=cortex-m4 -mthumb -mfloat-abi=soft -O2 -Wall -ffreestanding -fno-builtin -fno-jump-tables -fno-toplevel-reorder -fno-pic -nostdlib -c stream.c -o "$T/stream.o"
"${C}ld" -e entry -T link.ld -o "$T/stream.elf" "$T/stream.o"
"${C}objcopy" -O binary "$T/stream.elf" "$T/stream.bin"
[ -z "${KEEP:-}" ] || cp "$T/stream.elf" "$KEEP"
python3 - "$T/stream.bin" "$("${C}nm" "$T/stream.elf" | sed -n 's/ T entry$//p')" > "$T/out.h" <<'P'
import struct, sys
b = open(sys.argv[1], "rb").read()
b += b"\0" * (-len(b) % 4)
w = struct.unpack(f"<{len(b) // 4}I", b)
print("// SPDX-License-Identifier: GPL-2.0-only\n// Made by aic8800/firmware/build.sh from stream.c: do not edit.\n#pragma once\n#include <cstdint>\n\nnamespace wsdr::aic8800_fw {")
print(f"inline constexpr uint32_t stream_at = 0x{int(sys.argv[2], 16):x}; // where it goes in the chip (link.ld)")
print("inline constexpr uint32_t stream[] = {")
for i in range(0, len(w), 10):
    print("    " + ", ".join(f"0x{v:08x}" for v in w[i:i + 10]) + ",")
print("};\n} // namespace wsdr::aic8800_fw")
P
mv "$T/out.h" ../../src/aic8800_fw.h
echo "src/aic8800_fw.h: $(stat -c %s "$T/stream.bin") bytes"
