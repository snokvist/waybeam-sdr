#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# brcmfmac.ko and brcmfmac-cyw.ko with brcmfmac-sdr.patch, into build/ here.
#   build.sh KDIR SOURCE
# KDIR    the build tree or headers of exactly the kernel that will load them (/lib/modules/VERSION/build), its tools made for
#         this machine (README, "The driver")
# SOURCE  drivers/net/wireless/broadcom/brcm80211 of the kernel source; the patch is against raspberrypi/linux rpi-6.18.y, ba32401d
# Cross-building: ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- in the environment. Not on the Cardputer Zero with -j3: its memory
# was not enough, and it hung.
set -eu
[ $# = 2 ] || { sed -n '3,9s/^# \{0,1\}//p' "$0"; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
kdir=$(cd "$1" && pwd) src=$(cd "$2" && pwd)
b=$here/build
rm -rf "$b"
mkdir -p "$b/src"
cp -r "$src/." "$b/src/"
(cd "$b/src" && patch -s -p6 < "$here/brcmfmac-sdr.patch")
make -C "$kdir" M="$b/src" -j"$(nproc)" modules
cp "$b/src/brcmfmac/brcmfmac.ko" "$b/src/brcmfmac/cyw/brcmfmac-cyw.ko" "$b/"
modinfo -F vermagic "$b/brcmfmac.ko"
