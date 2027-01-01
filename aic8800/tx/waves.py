# SPDX-License-Identifier: GPL-2.0-only
# Waveforms as words for tone.c: an amplitude (0 to 4095) in bits 0 to 11, a frequency beside the carrier in bits 12 to 25, bit 28: on.
#   tone:MHZ:AMPLITUDE   chirp:FROM:TO:AMPLITUDE (MHz, 128 steps)   random:SEED:FROM:TO:AMPLITUDE:AMPLITUDE   @FILE (words in hex)
import random

STEP = 160 / 32768  # MHz


def word(mhz, amplitude):
    f = round(mhz / STEP)
    if not -8192 <= f < 8192 or not 0 <= amplitude < 4096:
        raise ValueError("a frequency within 40 MHz of the carrier, an amplitude of 0 to 4095")
    return 1 << 28 | (f & 0x3FFF) << 12 | amplitude


def split(w):  # MHz, amplitude
    return (((w >> 12 & 0x3FFF) ^ 0x2000) - 0x2000) * STEP, w & 0xFFF


def words(text):
    if text.startswith("@"):
        return [int(x, 16) for x in open(text[1:]).read().replace(",", " ").split()]
    kind, *v = text.split(":")
    v = [float(x) if "." in x else int(x, 0) for x in v]
    if kind == "tone" and len(v) == 2:
        return [word(*v)]
    if kind == "chirp" and len(v) == 3:
        return [word(v[0] + (v[1] - v[0]) * (i + 0.5) / 128, v[2]) for i in range(128)]
    if kind == "random" and len(v) == 5:
        r = random.Random(v[0])
        return [word(r.uniform(v[1], v[2]), r.randint(v[3], v[4])) for _ in range(128)]
    raise ValueError("not a waveform: " + text)
