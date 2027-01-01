#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Builds video.c into build/video.bin. CROSS=arm-none-eabi- , or Debian's arm-linux-gnueabihf- as by default.
set -eu
cd "$(dirname "$0")"
C=${CROSS:-arm-linux-gnueabihf-}
mkdir -p build
"${C}gcc" -mcpu=cortex-m4 -mthumb -mfloat-abi=soft -O2 -Wall -Wextra -ffreestanding -fno-builtin -fno-jump-tables -fno-toplevel-reorder -fno-pic -nostdlib -c video.c -o build/video.o
"${C}ld" -e entry -T ../tx/link.ld -o build/video.elf build/video.o
"${C}objcopy" -O binary build/video.elf build/video.bin
echo "build/video.bin: $(stat -c %s build/video.bin) bytes"
# The sender, for this machine (--dump) and, with a compiler for the board (CXX_BOARD=aarch64-linux-gnu-g++), for that
g++ -std=c++20 -O3 -ffast-math -Wall -Wextra vtx.cpp -o build/vtx-pc -lpthread
[ -z "${CXX_BOARD:-}" ] || "$CXX_BOARD" -std=c++20 -O3 -ffast-math -mcpu=cortex-a55 -static -s -Wall -Wextra vtx.cpp -o build/vtx -lpthread
