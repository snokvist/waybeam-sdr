#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""A copy of the installed CYW43439 firmware that starts the chip at 164 MHz in place of 82.

  patch_fw.py OUTDIR     writes OUTDIR/brcm/brcmfmac43439-sdio*.bin

One word changes: the dividers of the CPU (byte 0) and of the buses with the MAC (byte 1) in the PLL settings for the 37.4 MHz
crystal, from 4 to 2. The PLL takes a new divider only while it is stopped, and the radio does not survive that later on: so
it has to be there when the firmware starts. The firmware is Infineon's and is not distributed here."""
import glob
import os
import sys

NAME = "/lib/firmware/brcm/brcmfmac43439-sdio"
ENTRY = bytes.fromhex("31040000" "8c2eba00")  # PLL words 2 and 3 for 37.4 MHz; word 4, the dividers, follows
OLD, NEW = bytes.fromhex("04040404"), bytes.fromhex("02020404")


def main():
    out = os.path.join(sys.argv[1], "brcm")
    src = os.path.realpath(NAME + ".bin")
    b = open(src, "rb").read()
    if b.count(ENTRY + OLD) != 1:
        sys.exit(f"{src}: not the firmware this was made for (7.95.75)")
    b = b.replace(ENTRY + OLD, ENTRY + NEW)
    os.makedirs(out, exist_ok=True)
    for n in glob.glob(NAME + "*.bin"):  # (the driver first asks for one with the board's name)
        if os.path.realpath(n) == src:
            with open(os.path.join(out, os.path.basename(n)), "wb") as f:
                f.write(b)


main()
