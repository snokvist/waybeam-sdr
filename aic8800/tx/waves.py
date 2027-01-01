# SPDX-License-Identifier: GPL-2.0-only
# Waveforms as words for tone.c: an amplitude (0 to 4095) in bits 0 to 11, a frequency beside the carrier in bits 12 to 25, bit 28: on.
#   tone:MHZ:AMPLITUDE   chirp:FROM:TO:AMPLITUDE (MHz, 128 steps)   random:SEED:FROM:TO:AMPLITUDE:AMPLITUDE   @FILE (words in hex)
#   noise:SEED:MHZ:WIDTH:PEAK:RATE   I/Q of any kind: noise WIDTH MHz wide round MHZ, for RATE million words a second (128 points, over and over)
import cmath, math, random

STEP = 160 / 32768  # MHz


def word(mhz, amplitude):
    f = round(mhz / STEP)
    if not -8192 <= f < 8192 or not 0 <= amplitude < 4096:
        raise ValueError("a frequency within 40 MHz of the carrier, an amplitude of 0 to 4095")
    return 1 << 28 | (f & 0x3FFF) << 12 | amplitude


def split(w):  # MHz, amplitude
    return (((w >> 12 & 0x3FFF) ^ 0x2000) - 0x2000) * STEP, w & 0xFFF


def polar(z, rate, mhz, peak):  # I/Q (one round of it), a point a word at RATE M/s: what each word has to turn by, the rounding carried on
    top, out, at = max(abs(x) for x in z), [], cmath.phase(z[0])
    for i, x in enumerate(z):
        turn = (cmath.phase(z[(i + 1) % len(z)]) - at + math.pi) % (2 * math.pi) - math.pi
        w = word(mhz + turn * rate / 2 / math.pi, round(peak * abs(x) / top))
        out.append(w)
        at += 2 * math.pi * (split(w)[0] - mhz) / rate
    return out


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
    if kind == "noise" and len(v) == 5:
        seed, mhz, width, peak, rate = v
        r, k = random.Random(seed), int(width / rate * 64)
        tones = [(n, cmath.exp(2j * math.pi * r.random())) for n in range(-k, k + 1)]
        return polar([sum(c * cmath.exp(2j * math.pi * n * i / 128) for n, c in tones) for i in range(128)], rate, mhz, peak)
    raise ValueError("not a waveform: " + text)
