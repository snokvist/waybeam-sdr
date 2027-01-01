#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Builds tone.c into build/tone.bin. CROSS=arm-none-eabi- , or Debian's arm-linux-gnueabihf- as by default.
set -eu
cd "$(dirname "$0")"
C=${CROSS:-arm-linux-gnueabihf-}
mkdir -p build
"${C}gcc" -mcpu=cortex-m4 -mthumb -mfloat-abi=soft -O2 -Wall -Wextra -ffreestanding -fno-builtin -fno-jump-tables -fno-toplevel-reorder -fno-pic -nostdlib -c tone.c -o build/tone.o
"${C}ld" -e entry -T link.ld -o build/tone.elf build/tone.o
"${C}objcopy" -O binary build/tone.elf build/tone.bin
echo "build/tone.bin: $(stat -c %s build/tone.bin) bytes"
