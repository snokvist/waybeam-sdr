#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# tx/build/: tx.bin, seq.bin, hook.bin for the board, and `packets` for this machine.
#   build.sh FPVNOW      a checkout of github.com/snokvist/fpvNOW, for its ExpressLRS code (needs src/elrs_follow.*)
set -eu
[ $# = 1 ] || { sed -n '3,4s/^# \{0,1\}//p' "$0"; exit 2; }
F=$(cd "$1" && pwd)
cd "$(dirname "$0")"
C=${CROSS:-arm-linux-gnueabihf-}
B=build
mkdir -p $B
python3 ../firmware/psm.py seq.psm -o $B/seq.bin
"${C}gcc" -mcpu=cortex-m3 -mthumb -mfloat-abi=soft -O2 -Wall -Wno-misleading-indentation -ffreestanding -fno-builtin -fno-jump-tables -nostdlib -c tx.c -o $B/tx.o
"${C}ld" -e entry -T ../firmware/link.ld -o $B/tx.elf $B/tx.o
"${C}objcopy" -O binary $B/tx.elf $B/tx.bin
[ "$(stat -c %s $B/tx.bin)" -le 4096 ] || { echo "tx.bin is over its 4 KiB: the hook comes after it"; exit 1; }
"${C}gcc" -mcpu=cortex-m3 -mthumb -mfloat-abi=soft -c ../firmware/hook.S -o $B/hook.o
"${C}objcopy" -O binary -j .text $B/hook.o $B/hook.bin
g++ -O2 -Wall -std=c++20 -I"$F/third_party/wsdr-studio" -I"$F/src" packets.cpp "$F/src/elrs_follow.cpp" "$F/third_party/wsdr-studio/elrs.cpp" -o $B/packets -lfftw3f
ls -l $B/*.bin $B/packets
