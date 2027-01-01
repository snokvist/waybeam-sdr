#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# aic8800_bsp.ko and aic8800_fdrv.ko with aic8800-sdr.patch, into build/ here.
#   build.sh KDIR SOURCE
# KDIR    the build tree or headers of exactly the kernel that will load them, with its Module.symvers
# SOURCE  radxa-pkg/aic8800 at dd2afa18bc (the driver that belongs to the firmware of ../tools/fetch-firmware.sh)
# Cross-building: ARCH=arm64 CROSS_COMPILE=aarch64-... in the environment.
set -eu
[ $# = 2 ] || { sed -n '3,7s/^# \{0,1\}//p' "$0"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
kdir=$(cd "$1" && pwd) src=$(cd "$2/src/SDIO/driver_fw/driver/aic8800" && pwd)
b=$here/build
rm -rf "$b"
mkdir -p "$b/src"
cp -r "$src/." "$b/src/"
(cd "$b/src" && patch -s -p1 < "$here/aic8800-sdr.patch")
# (the vendor's Makefile sets -j$(nproc) itself: nproc counts the cores this may run on. The prefix map: the vendor's messages
# name their source file, and the modules are not to carry this machine's paths)
taskset -c "0-$((${JOBS:-4} - 1))" make -C "$kdir" M="$b/src" CONFIG_AIC_FW_PATH=/lib/firmware/aic8800 KCFLAGS="-fmacro-prefix-map=$b/src/=" -j"${JOBS:-4}" modules
"${CROSS_COMPILE:-}strip" -g -o "$b/aic8800_bsp.ko" "$b/src/aic8800_bsp/aic8800_bsp.ko"
"${CROSS_COMPILE:-}strip" -g -o "$b/aic8800_fdrv.ko" "$b/src/aic8800_fdrv/aic8800_fdrv.ko"
modinfo -F vermagic "$b/aic8800_fdrv.ko"
