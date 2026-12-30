# SPDX-License-Identifier: MIT
# Copyright (c) 2021-2026 Luigi F. Cruz (LICENSE-CyberEther). The Python block of CyberEther 2.1.0's example flowgraph "Wi-Fi SSID Receiver";
# unchanged but for these lines. wifi_two_channels.py loads it.
# SPDX-License-Identifier: MIT
from functools import lru_cache
import numpy as np
import zlib
import time

# Wi-Fi network name receiver
# ===========================
#
# Every Wi-Fi access point announces itself with a "beacon" frame, typically
# about ten times per second. A beacon carries the network name (SSID, left
# empty by hidden networks) and the BSSID, which identifies the network cell
# and for an access point is its MAC address. (Ad hoc networks send beacons
# too, with a generated BSSID, and are listed the same way.) This block
# listens to one 2.4 GHz channel, finds those frames in the raw radio
# samples, decodes them, and lists the networks it hears. It only listens
# and never transmits.
#
# A Wi-Fi frame travels through several layers, and decoding peels them off in
# reverse order:
#
#   radio samples  ->  find the preamble (a known pattern at the frame start)
#                  ->  correct timing and frequency, measure the channel
#                  ->  undo the modulation (points on a constellation -> bits)
#                  ->  undo error protection (deinterleave, Viterbi decoder;
#                      OFDM only, DSSS has no such stage)
#                  ->  undo the scrambler
#                  ->  check the CRC-32 checksum, then read the frame fields
#
# Two kinds of legacy Wi-Fi signal are supported:
#
#   OFDM (802.11a/g), 6 to 54 Mbps. The 20 MHz channel is split into 64
#     subcarriers, narrow tones side by side that each carry their own
#     value. 48 carry data and 4 carry known "pilot" values used for
#     tracking; the other 12, including the center, stay empty. Each symbol
#     lasts 4 us: 64 samples plus a 16-sample cyclic prefix, a copy of the
#     symbol's end placed in front of it.
#   DSSS (802.11b), 1 Mbps with the long preamble only. Each bit is spread
#     over an 11-chip Barker code at 11 Mchip/s, where a chip is one +1 or
#     -1 element of the code (experimental here).
#
# Newer formats (802.11n/ac/ax), CCK rates, and short DSSS preambles are
# ignored. Frames longer than 1,024 bytes are skipped. That covers typical
# beacons and probe responses, though the standard allows larger ones.
#
# The radio delivers complex samples: each one holds the signal's amplitude
# and phase at one instant, as a real (I) and an imaginary (Q) part.
#
# Here "frame" loosely means one Wi-Fi transmission: preamble, SIGNAL, and
# data. Strictly, the frame is the MAC frame it carries, which the standard
# calls the PSDU: a MAC header, a body, and a 4-byte CRC-32 at the end.
# Comments about a frame's bytes or its checksum mean the PSDU.
#
# How to read this file
# ---------------------
# The sections first build a toolbox, because some tables must exist before
# the receiver runs. To follow one frame in order, start at compute() at the
# bottom, then read _stf_candidates() and Steps 1 to 8 in _ofdm_packet(),
# and look up each toolbox section as a step calls it. _dsss_packets() makes
# the same journey for 802.11b. Back in compute(), _parse_ap() reads the
# network name from each frame, and _publish_network_sets() shares the table
# with the rest of the graph.
#
# Some parts carry a "Speed-up" note. They give the same result as the
# simpler method the note names, apart from rare ties and rounding, only
# faster in NumPy. The no-Viterbi shortcut is the exception, as its note
# explains. All of them are safe to skip on a first read.

# Sampling rate this receiver is written for: one 20 MHz Wi-Fi channel.
_FS = 20_000_000.0
# Longest frame (PSDU) to decode, in bytes.
_MAX_LEN = 1024
# How often the network table in the environment is refreshed, in seconds.
_STATUS_INTERVAL = 0.25
# The constellation holds 50 OFDM symbols of 48 data subcarriers, the newest
# received. At startup the first frame's points repeat to fill it.
_HISTORY_SIZE = 2_400

# Detection thresholds and limits. A higher threshold rejects more noise but
# misses weaker frames. A lower one finds more and wastes time on false alarms.
#
# Score (0 to 1) a short training field must exceed. Real preambles score
# near 1, while noise and ordinary data score well below. The code compares
# squares, which saves a square root per sample.
_STF_GATE = 0.72
# Samples the score must stay above the gate. A real STF lasts 160 samples,
# so a brief spike is not one. Keep it at 16 or more: the coarse search in
# _stf_candidates() relies on that.
_STF_MIN_RUN = 24
# Score (0 to 1) both long training field copies must reach.
_LTF_GATE = 0.55
# Samples searched for the LTF after a detection: the rest of the STF (up to
# 160), the LTF's 32-sample guard and its two 64-sample copies, plus margin.
_LTF_SEARCH = 520
# Most OFDM preambles decoded per buffer, so a noisy buffer cannot stall the
# graph. The rest wait for the next call.
_CANDIDATE_BUDGET = 16
# Barker matched filter quality (0 to 1) that counts as a clean DSSS bit.
_BARKER_GATE = 0.60
# Adjacent pairs of clean bits a DSSS timing needs before it is decoded.
_BARKER_MIN_PAIRS = 48
# How steady (0 to 1) the DBPSK carrier rotation must be to trust it.
_DBPSK_GATE = 0.35
# Samples always kept for the next buffer: more than a whole DSSS preamble
# and header (192 us, 3,840 samples), so a frame that starts near the end of
# one buffer is found again in the next.
_TAIL_KEEP = 5_000
# Longest tail kept while a frame waits for samples: 11 ms, more than the
# longest frame decoded (a 1,024-byte DSSS frame takes about 8.4 ms).
_TAIL_MAX = 220_000
# How long decoded frames are remembered, to report each one only once:
# 12.5 ms, longer than the tail.
_SEEN_WINDOW = 250_000

# OFDM subcarrier layout. Subcarriers are numbered -26..26 around the center,
# with the center (DC) left empty. Pilots sit at -21, -7, 7, and 21, and the
# other 48 carry data.
_DATA_K = np.array([k for k in range(-26, 27) if k and k not in (-21, -7, 7, 21)])
_PILOT_K = np.array([-21, -7, 7, 21])

# The long training field (LTF) is a known OFDM symbol sent twice near the
# start of every frame. These are its values on subcarriers -26..26, from the
# standard. Comparing what arrives with what was sent measures the channel.
_LTF_VALUES = np.fromstring(
    "1 1 -1 -1 1 1 -1 1 -1 1 1 1 1 "
    "1 1 -1 -1 1 1 -1 1 -1 1 1 1 1 "
    "0 1 -1 -1 1 1 -1 1 -1 1 -1 -1 -1 "
    "-1 -1 1 1 -1 -1 1 -1 1 -1 1 1 1 "
    "1",
    sep=" ",
    dtype=np.float64,
)
# The same symbol in FFT bin order (negative subcarriers wrap to the top
# bins), and as 64 time-domain samples for correlating against the input.
_LTF_F = np.zeros(64, dtype=np.complex128)
_LTF_F[np.arange(-26, 27) % 64] = _LTF_VALUES
_LTF_T = np.fft.ifft(_LTF_F)
_LTF_ENERGY = np.vdot(_LTF_T, _LTF_T).real

# The 11-chip Barker code that spreads each DSSS bit, at two samples per chip.
_BARKER = np.repeat(
    np.array([1, -1, 1, 1, -1, 1, 1, 1, -1, -1, -1], dtype=np.float32), 2
)

# OFDM data rates, keyed by the 4-bit RATE code in the frame's SIGNAL field,
# read least significant bit first: the bits sent as 1101 read as 11, 6 Mbps.
# Each entry is: Mbps, bits per subcarrier (1 BPSK, 2 QPSK, 4 16-QAM,
# 6 64-QAM), data bits per symbol, coded bits per symbol, and the puncturing
# pattern. Puncturing deletes some coded bits to raise the code rate from 1/2
# to 2/3 or 3/4: a 1 keeps a bit and a 0 deletes it. For example, at 6 Mbps
# each symbol carries 24 data bits, coded into 48 bits, one per BPSK data
# subcarrier, sent as 80 samples (4 us) with the cyclic prefix.
_RATES = {
    11: (6, 1, 24, 48, (1, 1)),
    15: (9, 1, 36, 48, (1, 1, 1, 0, 0, 1)),
    10: (12, 2, 48, 96, (1, 1)),
    14: (18, 2, 72, 96, (1, 1, 1, 0, 0, 1)),
    9: (24, 4, 96, 192, (1, 1)),
    13: (36, 4, 144, 192, (1, 1, 1, 0, 0, 1)),
    8: (48, 6, 192, 288, (1, 1, 1, 0)),
    12: (54, 6, 216, 288, (1, 1, 1, 0, 0, 1)),
}

# Streaming state, kept between calls to compute().
#
# The radio hands over samples in fixed-size buffers, and a frame can start
# in one buffer and end in the next. The receiver therefore keeps a "tail" of
# recent samples and decodes the tail plus the new buffer together.
_tail = np.empty(0, np.complex64)  # leftover samples from earlier buffers
_cursor = 0  # total samples received since the last retune
_configuration = None  # (sample rate, frequency) currently tuned
_need = 0  # earliest buffer index an unfinished frame still needs
_seen = []  # (end sample, bytes) of recent frames, to drop duplicates
_handled = []  # stream positions of preambles already decoded or rejected
_diag = {}  # diagnostic counters shown in the environment
_networks = {}  # access points heard, keyed by "channel:BSSID"
_last_print = 0.0
_next_publish = 0.0
_total_compute = 0.0  # seconds spent decoding
_total_samples = 0  # samples decoded, to compare against real time
_history = np.zeros(_HISTORY_SIZE, dtype=np.complex64)  # constellation points
_history_filled = False


# ---------------------------------------------------------------------------
# Small helpers
# ---------------------------------------------------------------------------


def _count(key, amount=1):
    """Increment one diagnostic counter."""
    _diag[key] = int(_diag.get(key, 0)) + int(amount)


def _power(x):
    """Return the instantaneous power of complex samples."""
    return (x * x.conj()).real


def _sum_window(a, width):
    """Return the sum of every run of `width` consecutive values."""
    # A running cumulative sum would be simpler, but after a strong burst its
    # huge totals swamp the weak samples that follow. Instead, neighbors are
    # added in pairs, then pairs of pairs (2, 4, 8, ...), and the power-of-two
    # pieces that make up `width` are combined, so every sum stays local to
    # its own window.
    block = np.asarray(a)
    result = None
    span = 0
    step = 1
    # Here `block` holds sums of `step` consecutive values.
    while step <= width:
        if width & step:
            result = block if result is None else result[:-step] + block[span:]
            span += step
        if 2 * step <= width:
            block = block[:-step] + block[step:]
        step *= 2
    return result


# Wi-Fi sends most fields least significant bit first, so these helpers
# convert between bytes and bit arrays in that order. The CRC-32 is the
# exception (highest coefficient first), which zlib's bit-reversed CRC
# already matches; see _fcs_ok().


def _bits(data):
    """Unpack bytes into bits, least significant bit first."""
    return np.unpackbits(np.frombuffer(data, dtype=np.uint8), bitorder="little")


def _bytes(bits):
    """Pack bits, least significant bit first, into bytes."""
    return np.packbits(np.asarray(bits, dtype=np.uint8), bitorder="little").tobytes()


def _integer(bits):
    """Read a little-endian bit field as an integer."""
    return sum(int(b) << i for i, b in enumerate(bits))


def _parity(n):
    """Return the XOR of all bits in an integer."""
    return bin(int(n)).count("1") & 1


# ---------------------------------------------------------------------------
# Error correction: the convolutional code and its Viterbi decoder
# ---------------------------------------------------------------------------
#
# Before transmission, OFDM data passes through a rate-1/2 convolutional
# encoder: for every input bit it sends two output bits, each the parity of
# five chosen bits among the current bit and the six before it (a 64-state
# machine). The two generator polynomials, which do the choosing, are 133
# and 171 in octal. The receiver runs the Viterbi algorithm, which finds the
# input sequence whose encoded version best matches the noisy soft values
# received.
#
# The tables below list, for every decoder state, the two coded bits (as +1
# or -1) that each possible previous state would have produced.

# The generators 133 and 171 (octal), written bit-reversed as 0o155 and
# 0o117 because this register shifts each new bit in from the right.
_states = np.arange(64, dtype=np.int32)
_pred0 = _states >> 1
_pred1 = _pred0 | 32
_expected = []
for pred in (_pred0, _pred1):
    regs = (pred << 1) | (_states & 1)
    _expected.append(
        np.array(
            [[2 * _parity(r & 0o155) - 1, 2 * _parity(r & 0o117) - 1] for r in regs],
            dtype=np.float32,
        )
    )


def _viterbi_tables():
    """Tabulate five-step paths; each destination has 32 predecessors."""
    states = np.arange(64)[:, None]
    choices = np.arange(32)
    choices = sum(((choices >> bit) & 1) << (4 - bit) for bit in range(5))
    register = (states >> 5) | (choices[None, :] << 1)
    expected = []
    for bit in range(4, -1, -1):
        register = (register << 1) | ((states >> bit) & 1)
        for generator in (0o155, 0o117):
            expected.append([
                [2 * _parity(value & generator) - 1 for value in row]
                for row in register
            ])
    return np.asarray(expected, dtype=np.float32)


_REVERSED_STATES = sum(((_states >> bit) & 1) << (5 - bit) for bit in range(6))
# One matrix multiply scores all groups, instead of repeatedly scoring paths.
_GROUP_EXPECTED = np.ascontiguousarray(
    _viterbi_tables()[:, _REVERSED_STATES].reshape(10, -1)
)


def _viterbi(soft, end_zero=True):
    """Soft Viterbi in NumPy, advancing five bits per Python iteration."""
    pairs = np.asarray(soft, dtype=np.float32).reshape(-1, 2)
    remainder = len(pairs) % 5
    metric = np.full(64, -1e9, dtype=np.float32)
    metric[0] = 0
    prefix_trace = np.empty((remainder, 64), dtype=np.uint8)
    for index, pair in enumerate(pairs[:remainder]):
        a = metric[_pred0] + _expected[0] @ pair
        b = metric[_pred1] + _expected[1] @ pair
        prefix_trace[index] = b > a
        metric = np.maximum(a, b)
    groups = pairs[remainder:].reshape(-1, 10)
    # Chunk the cost matrix to bound temporary storage to about 2 MiB.
    metric = metric[_REVERSED_STATES]
    trace = np.empty((len(groups), 64), dtype=np.uint8)
    for first in range(0, len(groups), 256):
        with np.errstate(over="ignore", invalid="ignore", divide="ignore"):
            costs = (groups[first:first + 256] @ _GROUP_EXPECTED).reshape(-1, 32, 2, 32)
        for offset, cost in enumerate(costs):
            index = first + offset
            candidates = (metric.reshape(2, 32) + cost).reshape(64, 32)
            winners = candidates.argmax(axis=1)
            trace[index] = winners
            metric = candidates[_states, winners]
            if index % 32 == 31:
                metric -= metric.max()
    state = 0 if end_zero else int(_REVERSED_STATES[np.argmax(metric[_REVERSED_STATES])])
    group_states = np.empty(len(groups), dtype=np.uint8)
    for index in range(len(groups) - 1, -1, -1):
        group_states[index] = _REVERSED_STATES[state]
        state = (state & 1) * 32 + int(trace[index, state])
    state = int(_REVERSED_STATES[state])
    result = np.empty(len(pairs), dtype=np.uint8)
    result[remainder:] = ((group_states[:, None] >> np.arange(4, -1, -1)) & 1).ravel()
    for index in range(remainder - 1, -1, -1):
        result[index] = state & 1
        state = (state >> 1) | (int(prefix_trace[index, state]) << 5)
    return result




# ---------------------------------------------------------------------------
# Interleaving and constellations
# ---------------------------------------------------------------------------
#
# The interleaver shuffles the coded bits of each OFDM symbol so that bits
# that were neighbors land on subcarriers far apart. A fade that wipes out a
# few subcarriers then causes scattered errors, which the Viterbi decoder
# corrects far more easily than the same errors bunched together. The
# receiver applies the same permutation in reverse.
#
# Each modulation maps a group of bits to one point on the complex plane
# (Gray-coded, so neighboring points differ by one bit). The points are
# scaled so every modulation has the same average power.

_interleavers = {}
_constellations = {}
for nbpsc in (1, 2, 4, 6):
    # The two permutation steps from the standard, for 48 subcarriers with
    # `nbpsc` bits each.
    n = 48 * nbpsc
    k = np.arange(n)
    i = (n // 16) * (k % 16) + k // 16
    s = max(nbpsc // 2, 1)
    j = s * (i // s) + (i + n - (16 * i) // n) % s
    _interleavers[nbpsc] = j
    # Every bit pattern for this modulation, and its point on the plane.
    labels = ((np.arange(1 << nbpsc)[:, None] >> np.arange(nbpsc)) & 1).astype(np.uint8)
    if nbpsc == 1:
        # BPSK: bit 0 -> -1, bit 1 -> +1, on the real axis only.
        points = (2 * labels[:, 0].astype(float) - 1).astype(complex)
    else:
        # QPSK and QAM: the first half of each bit group picks the real level
        # and the second half the imaginary level. In each half, the first bit
        # picks the sign and the rest pick the distance from the center,
        # Gray-coded. For 16-QAM, bits 0 and 1 give the real part: 00 -> -3,
        # 01 -> -1, 11 -> +1, 10 -> +3.
        half = nbpsc // 2

        def component(axis):
            first = axis * half
            magnitude = np.ones(len(labels))
            for offset in range(half - 1, 0, -1):
                level = half - offset
                magnitude = (2**level) - (
                    2 * labels[:, first + offset].astype(float) - 1
                ) * magnitude
            return (2 * labels[:, first].astype(float) - 1) * magnitude

        # Divide by sqrt(2), sqrt(10), or sqrt(42) for unit average power.
        points = (component(0) + 1j * component(1)) / np.sqrt(
            {2: 2, 4: 10, 6: 42}[nbpsc]
        )
    _constellations[nbpsc] = (points, labels)


# Speed-up for _demap(): a square QAM grid is two independent number lines,
# real and imaginary, and each bit depends on only one of them. Distances are
# measured along that line alone (at most 8 levels) instead of to every
# point. The other line adds the same amount to both sides, so the result is
# identical.
_DEMAP_AXES = {}
for bits_per_symbol, (points, labels) in _constellations.items():
    axes = []
    for axis, values in enumerate((points.real, points.imag)):
        levels, indices = np.unique(values, return_index=True)
        axes.append((levels, labels[indices]))
    _DEMAP_AXES[bits_per_symbol] = axes


def _demap(symbols, nbpsc, polarity=1):
    """Turn received constellation points into soft bits."""
    # For every bit, compare the squared distance to the nearest point where
    # that bit is 0 with the squared distance to the nearest point where it
    # is 1. The difference is positive when 1 is more likely, and larger when
    # the point is clear. For BPSK that difference is just 4 times the real
    # part, so the real part is used directly.
    symbols = np.asarray(symbols)
    if nbpsc == 1:
        return (symbols.real * polarity).astype(np.float32)
    symbols = symbols * polarity
    result = np.empty((len(symbols), nbpsc), dtype=np.float32)
    half = nbpsc // 2
    for axis, values in enumerate((symbols.real, symbols.imag)):
        # Real part: first half of the bits. Imaginary part: second half.
        levels, labels = _DEMAP_AXES[nbpsc][axis]
        distance = (values[:, None] - levels[None, :]) ** 2
        for bit in range(axis * half, (axis + 1) * half):
            ones = labels[:, bit].astype(bool)
            result[:, bit] = distance[:, ~ones].min(axis=1) - distance[:, ones].min(
                axis=1
            )
    return result.ravel()


def _depuncture(soft, pattern, bit_count):
    """Insert neutral soft bits where the puncturing pattern removed them."""
    # A zero soft value means "no idea", so the decoder relies on the bits
    # around it to fill in the deleted ones.
    if pattern == (1, 1):
        return soft[: 2 * bit_count] if len(soft) >= 2 * bit_count else None
    mask = np.resize(np.asarray(pattern, dtype=bool), 2 * bit_count)
    if len(soft) < int(mask.sum()):
        return None
    result = np.zeros(2 * bit_count, dtype=np.float32)
    result[mask] = soft[: int(mask.sum())]
    return result


# ---------------------------------------------------------------------------
# The OFDM scrambler
# ---------------------------------------------------------------------------
#
# 802.11b uses the same polynomial differently; see _dsss_phase().
#
# Transmitters XOR the data with a pseudo-random sequence from a 7-bit shift
# register (x^7 + x^4 + 1), so long runs of identical bits do not produce
# strong spectral lines. The sequence repeats every 127 bits. Its start point
# (the seed) is a nonzero value the transmitter picks, often a new one for
# each frame.


def _scramble_reference(bits, seed):
    """Run the 802.11 scrambler bit by bit, as the standard describes it."""
    out = np.empty(len(bits), dtype=np.uint8)
    state = int(seed)
    for i, bit in enumerate(bits):
        feedback = ((state >> 6) ^ (state >> 3)) & 1
        out[i] = int(bit) ^ feedback
        state = ((state << 1) | feedback) & 127
    return out


# Precompute the 127-bit sequence for every nonzero seed. The first 7 bits of
# each sequence are unique, which lets the receiver identify the seed.
_SCRAMBLER_SEQUENCES = {
    seed: _scramble_reference(np.zeros(127, dtype=np.uint8), seed)
    for seed in range(1, 128)
}
_SCRAMBLE_SEEDS = {
    _integer(sequence[:7]): seed for seed, sequence in _SCRAMBLER_SEQUENCES.items()
}


@lru_cache(maxsize=32)
def _scramble_mask(seed, capacity):
    """Return a cached scrambler sequence of at least the given length."""
    return np.resize(_SCRAMBLER_SEQUENCES[seed], capacity)


def _scramble(bits, seed):
    """XOR bits with the scrambler sequence for one seed."""
    # Speed-up: the mask for each seed is cached, rounded up to a power-of-two
    # length so frames of similar size share one. The cache holds at most 32.
    capacity = 1 << max(0, len(bits) - 1).bit_length()
    mask = _scramble_mask(int(seed), capacity)
    return np.bitwise_xor(np.asarray(bits, dtype=np.uint8), mask[: len(bits)])


def _descramble(bits):
    """Recover the seed from the zero SERVICE bits, then descramble."""
    # Every frame's data begins with a 16-bit SERVICE field of zeros. After
    # scrambling, its first 7 bits are the scrambler sequence itself, which
    # reveals the seed. If the whole field is not zero after descrambling,
    # the frame is not valid.
    if len(bits) < 16:
        return None
    seed = _SCRAMBLE_SEEDS.get(_integer(bits[:7]))
    if seed is None:
        return None
    result = _scramble(bits, seed)
    return None if np.any(result[:16]) else result


# ---------------------------------------------------------------------------
# OFDM equalization
# ---------------------------------------------------------------------------

# The four pilots carry +1, +1, +1, -1, flipped as a whole from symbol to
# symbol by a 127-step sign sequence that comes from the same shift register
# as the scrambler, started with all ones.
_pol = []
_reg = 127
for _ in range(127):
    f = ((_reg >> 6) ^ (_reg >> 3)) & 1
    _pol.append(1 - 2 * f)
    _reg = ((_reg << 1) | f) & 127


_DATA_BINS = _DATA_K % 64
_PILOT_BINS = _PILOT_K % 64
_PILOT_SIGNS = np.array([1, 1, 1, -1])
_PILOT_POLARITY = np.asarray(_pol)
_PILOT_SLOPE_SCALE = np.dot(_PILOT_K, _PILOT_K)


def _equalize_symbols(samples, channel, first_symbol):
    """Correct a batch of OFDM symbols and return the 48 data points of each."""
    # 1. An FFT turns each symbol into its 64 subcarrier values. Dividing by
    #    the channel estimate undoes the gain and phase each subcarrier
    #    picked up on the way (multipath, filters, cables).
    spectrum = np.fft.fft(samples, axis=1) / channel
    # 2. The pilots should match their known values. Any leftover rotation
    #    comes from residual frequency offset and phase noise (the same angle
    #    on every subcarrier) and from sampling time error (an angle growing
    #    across subcarriers). Fit a line, offset plus slope, to the pilot
    #    phases, unwrapped first so an angle near +-180 degrees cannot jump
    #    by a full turn between neighbors.
    numbers = (first_symbol + np.arange(len(samples))) % 127
    expected = _PILOT_POLARITY[numbers, None] * _PILOT_SIGNS
    phase = np.unwrap(np.angle(spectrum[:, _PILOT_BINS] * expected), axis=1)
    slope = np.sum(phase * _PILOT_K, axis=1) / _PILOT_SLOPE_SCALE
    intercept = phase.mean(axis=1)
    # 3. Rotate the 48 data subcarriers back by that line.
    correction = np.exp(-1j * (intercept[:, None] + slope[:, None] * _DATA_K))
    return spectrum[:, _DATA_BINS] * correction


def _equalize(z, offset, channel, symbol_number):
    """Correct the one OFDM symbol that starts at `offset`."""
    return _equalize_symbols(z[offset : offset + 64][None, :], channel, symbol_number)[
        0
    ]


# ---------------------------------------------------------------------------
# OFDM: finding and decoding a frame
# ---------------------------------------------------------------------------
#
# An OFDM frame starts with a preamble:
#
#   short training field (STF): the same 16 samples repeated 10 times, 8 us
#   long training field (LTF):  a 32-sample guard, then the 64-sample LTF twice
#   SIGNAL symbol:              rate and length of the frame, always at 6 Mbps
#   DATA symbols:               SERVICE field, the frame bytes, tail and padding


def _stf_candidates(x):
    """Find short training fields, returning start and coarse frequency offset."""
    # Because the STF repeats every 16 samples, multiplying the signal by the
    # complex conjugate of a copy of itself 16 samples earlier gives products
    # that all point the same way during an STF. The size of their sum,
    # normalized by the signal energy, approaches 1 there and stays small on
    # noise or ordinary data. The angle of the sum is how far the carrier
    # rotated in 16 samples, which gives a first estimate of the frequency
    # offset.
    if len(x) < 320:
        return []
    products = np.conj(x[:-16]) * x[16:]
    power = _power(x)
    # Speed-up: scoring every sample is slow, so first score a grid of one
    # point every 16 samples. An accepted plateau lasts at least
    # _STF_MIN_RUN samples, so it always covers a grid point, and only the
    # neighborhoods of passing grid points need the full search. The grid
    # gate sits a hair lower so rounding cannot make it miss one at any
    # realistic signal level (absurdly large samples could overflow).
    groups = len(x) // 16
    coarse_p = _sum_window(products[: (groups - 1) * 16].reshape(-1, 16).sum(axis=1), 4)
    coarse_e = _sum_window(power[: groups * 16].reshape(-1, 16).sum(axis=1), 4)
    coarse_score = _power(coarse_p) / np.maximum(coarse_e[:-1] * coarse_e[1:], 1e-24)
    seeds = np.flatnonzero(coarse_score > _STF_GATE**2 - 1e-5)
    if not len(seeds):
        _count("ofdmPreambleCandidates", 0)
        return []
    # Merge neighborhoods that are close together. The grid points between
    # separate clusters failed the gate, and a real plateau passes every grid
    # point it covers, so none can hide in a gap.
    splits = np.flatnonzero(np.diff(seeds) > 2) + 1
    candidates = []
    for cluster in np.split(seeds, splits):
        # Repeat the same measurement at every sample in this neighborhood,
        # over a 64-sample window.
        first = max(0, int(cluster[0]) * 16 - 15)
        stop = min(len(x) - 79, int(cluster[-1]) * 16 + 16)
        p = _sum_window(products[first : stop + 63], 64)
        energy = _sum_window(power[first : stop + 79], 64)
        score = _power(p) / np.maximum(energy[:-16] * energy[16:], 1e-24)
        # A real STF keeps the score high for a while. Keep runs above the
        # gate that last at least _STF_MIN_RUN samples.
        mask = score > _STF_GATE**2
        edges = np.diff(np.r_[False, mask, False].astype(np.int8))
        starts = np.flatnonzero(edges == 1)
        ends = np.flatnonzero(edges == -1)
        for start, end in zip(starts, ends):
            if end - start < _STF_MIN_RUN:
                continue
            best = int(start + np.argmax(score[start:end]))
            # The offset is the rotation per sample, in radians.
            candidates.append((first + int(start), float(np.angle(p[best]) / 16)))
    _count("ofdmPreambleCandidates", len(candidates))
    return candidates


def _pending(index):
    """Keep samples from an index onward for a frame that is not complete yet."""
    global _need
    _need = min(_need, max(0, int(index)))


# What _ofdm_packet() returns for a frame that runs past the end of the
# buffer, so compute() knows to try it again once more samples arrive.
_WAITING = "waiting"


def _ofdm_packet(iq, candidate, frequency_offset):
    """Decode one OFDM frame: the frame, None if a check fails, or _WAITING."""
    # Step 1: find where the first 64-sample LTF copy begins, just after the
    # field's 32-sample guard. Every later offset counts from there.
    # Correlate the frequency-corrected samples with the known LTF and look
    # for the two copies, 64 samples apart. If the frame runs past the end of
    # the buffer, ask for those samples to be kept and try again next time.
    start = max(0, candidate - 32)
    if len(iq) - start < _LTF_SEARCH:
        _pending(start)
        return _WAITING
    search = iq[start : start + _LTF_SEARCH] * np.exp(
        -1j * frequency_offset * np.arange(_LTF_SEARCH)
    )
    correlation = np.correlate(search, _LTF_T, "valid")
    window_power = _sum_window(np.abs(search) ** 2, 64)
    correlation_score = np.abs(correlation) / np.sqrt(
        np.maximum(window_power * _LTF_ENERGY, 1e-24)
    )
    pair_score = np.minimum(correlation_score[:-64], correlation_score[64:])
    # A guard against false matches on the STF's repeating pattern. The LTF
    # normally comes after the whole STF (160 samples) and its own 32-sample
    # guard, well past the first 64 positions. If the STF was cut short, as
    # at the very start of a stream, a real LTF could fall here and that
    # frame is missed.
    pair_score[:64] = 0
    ltf_start = int(np.argmax(pair_score))
    if pair_score[ltf_start] < _LTF_GATE:
        _count("ltfRejected")
        return None
    _count("ltfAccepted")

    # Step 2: refine the frequency offset. The two LTF copies are identical
    # when sent, so the angle between them is the rotation in 64 samples,
    # four times longer than the STF gave and so more precise.
    fine_offset = float(
        np.angle(
            np.vdot(
                search[ltf_start : ltf_start + 64],
                search[ltf_start + 64 : ltf_start + 128],
            )
        )
        / 64
    )
    frequency_offset += fine_offset
    ltf_start += start
    if ltf_start + 208 > len(iq):
        _pending(start)
        return _WAITING

    # Step 3: estimate the channel. Average the FFTs of the two LTF copies
    # to reduce noise, then divide by the values that were sent. What is
    # left is the gain and phase of each subcarrier. The 208 samples are the
    # two LTF copies (128) and the SIGNAL symbol with its prefix (80). The
    # data samples are corrected later, once SIGNAL says how many there are.
    training = iq[ltf_start : ltf_start + 208] * np.exp(
        -1j * frequency_offset * np.arange(208)
    )
    channel = (np.fft.fft(training[:64]) + np.fft.fft(training[64:128])) * 0.5
    active = np.abs(_LTF_F) > 0
    channel[active] /= _LTF_F[active]
    # Empty subcarriers get a gain of 1 and tiny gains are floored, so the
    # division in _equalize_symbols() never divides by zero.
    channel[~active] = 1
    channel[np.abs(channel) < 1e-9] = 1e-9

    # Step 4: decode the SIGNAL symbol, which follows the LTF after its own
    # 16-sample cyclic prefix (at 128 + 16 = 144). It is one BPSK symbol
    # carrying 24 bits at rate 1/2: a 4-bit RATE code, a reserved zero, the
    # 12-bit LENGTH in bytes, an even parity bit, and six zero tail bits.
    # Those fixed parts double as a check that this really is a Wi-Fi frame.
    # SIGNAL is not scrambled; only the DATA symbols are.
    signal_symbols = _equalize(training, 144, channel, 0)
    signal_info = None
    # A defensive retry with the sign flipped. Pilot tracking already removes
    # a constant sign error, so this rarely changes anything. Whichever sign
    # passes is applied to the data symbols too.
    for polarity in (1, -1):
        signal_bits = _clean_signal((polarity * signal_symbols.real)[_interleavers[1]])
        rate_code = _integer(signal_bits[:4])
        psdu_length = _integer(signal_bits[5:17])
        if (
            rate_code in _RATES
            and signal_bits[4] == 0
            and not np.any(signal_bits[18:])
            and int(signal_bits[:18].sum()) % 2 == 0
        ):
            signal_info = (rate_code, psdu_length, polarity)
            break
    if signal_info is None:
        _count("signalRejected")
        return None
    rate_code, psdu_length, polarity = signal_info
    _count("signalAccepted")
    # Frames under 28 bytes (a 24-byte header plus the CRC) cannot be
    # management frames, and long frames are skipped.
    if psdu_length < 28 or psdu_length > _MAX_LEN:
        _count("lengthLimited")
        return None
    (
        rate_mbps,
        bits_per_carrier,
        data_bits_per_symbol,
        coded_bits_per_symbol,
        pattern,
    ) = _RATES[rate_code]

    # Step 5: work out how many DATA symbols follow. The data is the 16-bit
    # SERVICE field, the frame bytes, and 6 tail bits, rounded up to whole
    # symbols of 80 samples each.
    bit_count = 16 + 8 * psdu_length + 6
    symbol_count = int(np.ceil(bit_count / data_bits_per_symbol))
    end = ltf_start + 128 + 80 * (1 + symbol_count)
    if end > len(iq):
        _pending(start)
        _count("awaitingOFDMData")
        return _WAITING

    # Step 6: demodulate. Drop each symbol's 16-sample cyclic prefix, keep
    # the 64 useful samples, equalize, and turn the points into soft bits.
    offsets = 208 + np.arange(80 * symbol_count)
    data = iq[ltf_start + 208 : end] * np.exp(-1j * frequency_offset * offsets)
    samples = data.reshape(symbol_count, 80)[:, 16:]
    symbols = _equalize_symbols(samples, channel, 1)
    soft = _demap(symbols.ravel(), bits_per_carrier, polarity).reshape(
        symbol_count, coded_bits_per_symbol
    )

    # Step 7: undo the interleaver and puncturing, then the convolutional
    # code and the scrambler. For unpunctured rates, an error-free frame can
    # skip the Viterbi decoder (see _fast_psdu below), which then also does
    # Step 8 itself.
    # The table lists where the transmitter moved each bit, so indexing by
    # it puts the received bits back in their original order.
    soft = soft[:, _interleavers[bits_per_carrier]].ravel()
    coded = _depuncture(soft, pattern, bit_count)
    if coded is None:
        return None
    psdu = _fast_psdu(coded, psdu_length) if pattern == (1, 1) else None
    if psdu is None:
        decoded = _descramble(_viterbi(coded))
        if decoded is None:
            _count("serviceRejected")
            return None
        # Step 8: the frame bytes follow the 16 SERVICE bits. Keep the frame
        # only if its CRC-32 checksum matches. (The six tail bits after them
        # were zeroed after scrambling, so descrambling does not leave them
        # zero; they are simply dropped.)
        psdu = _bytes(decoded[16 : 16 + 8 * psdu_length])
        if not _fcs_ok(psdu):
            _count("ofdmFcsRejected")
            return None
    # Return where the frame was, its bytes, its rate, the measured carrier
    # offset in Hz, and its equalized data points for the constellation.
    return (
        start,
        end,
        psdu,
        f"OFDM {rate_mbps} Mbps",
        frequency_offset * _FS / (2 * np.pi),
        polarity * symbols.ravel(),
    )


# Speed-up: a shortcut around the Viterbi decoder, safe to skip on a first
# read. Unlike the other speed-ups it is not an exact copy of Viterbi: it can
# occasionally accept a frame Viterbi would have missed, but everything it
# returns has passed the same checks. A strong, clean signal often arrives
# without a single bit error. In that case the hard decisions (the signs of
# the soft values) already form a valid codeword, and the encoder can be
# inverted with a few XORs instead of a full trellis search. Every shortcut
# result is still checked: SIGNAL by its fixed fields, and frames by their
# SERVICE field and CRC-32. Anything doubtful falls back to Viterbi.


def _clean_signal(soft):
    """Decode the SIGNAL bits, skipping Viterbi when they arrived error-free."""
    # If the hard decisions already form a valid codeword, it is exactly the
    # codeword Viterbi is looking for, so decode it directly. Only extreme
    # rounding cases, such as soft values near zero, could make Viterbi
    # itself land elsewhere.
    soft = np.asarray(soft, dtype=np.float32)
    pairs = soft.reshape(-1, 2) > 0
    a = int.from_bytes(_bytes(pairs[:, 0]), "little")
    b = int.from_bytes(_bytes(pairs[:, 1]), "little")
    mask = (1 << len(pairs)) - 1
    # Treat each bit stream as a polynomial in binary arithmetic, where adding
    # is XOR and each shift is one delay. The encoder makes a = g0 * x and
    # b = g1 * x, with g0 = 133 (delays 0, 2, 3, 5, 6) and g1 = 171 (delays
    # 0, 1, 2, 3, 6). Then g1 * a and g0 * b both equal g0 * g1 * x, so their
    # XOR, the "syndrome" below, is zero for any error-free pair of streams.
    syndrome = (
        a
        ^ (a << 1)
        ^ (a << 2)
        ^ (a << 3)
        ^ (a << 6)
        ^ b
        ^ (b << 2)
        ^ (b << 3)
        ^ (b << 5)
        ^ (b << 6)
    ) & mask
    if syndrome:
        return _viterbi(soft)
    # Undoing g0 on the first stream recovers the data bits. Accept them only
    # if the six tail bits are zero, as SIGNAL requires, and no soft value is
    # exactly zero (a tie, which Viterbi breaks its own way).
    bits = _inverse_word(a, len(pairs), (2, 3, 5, 6))
    return bits if not np.any(bits[-6:]) and np.all(soft != 0) else _viterbi(soft)


def _inverse_word(word, length, taps):
    """Undo one convolutional generator, recovering the bits it was fed."""
    mask = (1 << length) - 1
    stride = 1
    # The generator is 1 + P (P holds the delays in `taps`), and dividing by
    # it equals multiplying by (1 + P)(1 + P^2)(1 + P^4)..., where in binary
    # arithmetic P^2 is P with every delay doubled. Each loop round applies
    # one factor, until the delays pass the frame length.
    while taps[0] * stride < length:
        previous = word
        for delay in taps:
            word ^= previous << (delay * stride)
        word &= mask
        stride *= 2
    return _bits(word.to_bytes((length + 7) // 8, "little"))[:length]


def _fast_psdu(coded, length):
    """Decode a frame without Viterbi; None unless SERVICE and CRC check out."""
    pairs = coded.reshape(-1, 2)
    # Either coded stream alone determines the data: undo g0 on the first or
    # g1 on the second. Try both, since an error may hit only one of them.
    # The first that passes SERVICE and CRC wins, even if Viterbi, weighing
    # both streams together, would have chosen something else.
    for column, taps in enumerate(((2, 3, 5, 6), (1, 2, 3, 6))):
        # Build the second stream only if the first one fails its checks.
        word = int.from_bytes(_bytes(pairs[:, column] > 0), "little")
        decoded = _descramble(_inverse_word(word, len(pairs), taps))
        if decoded is not None:
            psdu = _bytes(decoded[16 : 16 + 8 * length])
            if _fcs_ok(psdu):
                return psdu
    return None


# ---------------------------------------------------------------------------
# Checksums
# ---------------------------------------------------------------------------


# Precompute the eight CRC shifts once, instead of for every header byte.
def _crc16_table():
    table = []
    for value in range(256):
        for _ in range(8):
            value = (value >> 1) ^ (0x8408 if value & 1 else 0)
        table.append(value)
    return tuple(table)


_CRC16_TABLE = _crc16_table()


def _crc16_x25(data):
    """Compute the CRC-16 that protects the DSSS header."""
    # 0x8408 is the polynomial x^16 + x^12 + x^5 + 1 written bit-reversed,
    # to match the least-significant-bit-first order. The register starts
    # at 0xFFFF and the result is inverted at the end.
    crc = 0xFFFF
    for b in data:
        crc = (crc >> 8) ^ _CRC16_TABLE[(crc ^ b) & 0xFF]
    return crc ^ 0xFFFF


def _fcs_ok(psdu):
    """Check the CRC-32 frame check sequence at the end of a PSDU."""
    # Every MAC frame (PSDU) ends with a 4-byte CRC-32 of its header and
    # body, the same CRC that zlib computes. Any single wrong bit changes it,
    # so a match means the frame almost certainly arrived intact.
    return len(psdu) >= 4 and zlib.crc32(psdu[:-4]) & 0xFFFFFFFF == int.from_bytes(
        psdu[-4:], "little"
    )


# ---------------------------------------------------------------------------
# DSSS (802.11b, 1 Mbps)
# ---------------------------------------------------------------------------
#
# At 1 Mbps each bit lasts 1 us and is multiplied by the 11-chip Barker code
# at 11 Mchip/s. The Barker code's correlation with itself peaks when
# aligned and stays small at every other whole-chip offset, so a matched
# filter (a correlator with the code) turns each bit back into one clear
# peak. Bits are sent as phase changes between consecutive peaks (DBPSK):
# no change for 0, a half turn for 1.
#
# A long-preamble frame starts with 128 scrambled ones (SYNC), the 16-bit
# start frame delimiter (SFD), and a 48-bit header with the rate, the length
# in microseconds, and a CRC-16. The frame bytes follow.

# Fractions for resampling 20 MS/s to 22 MS/s, two samples per chip.
_CHIP_FRACTIONS = (1 - np.arange(1, 11) / 11).astype(np.float32)


def _barker_frontend_uncached(x):
    """Resample to two samples per chip, then run the Barker matched filter."""
    # Linear interpolation from 20 to 22 MS/s. The pattern repeats every ten
    # inputs (eleven outputs), so whole periods are done as one matrix and
    # the short leftover tail separately.
    count = int((len(x) - 1) * 1.1)
    rows = (len(x) - 1) // 10
    complete = rows * 11
    interpolated = np.empty(count, np.complex64)
    groups = interpolated[:complete].reshape(rows, 11)
    left = x[: rows * 10].reshape(rows, 10)
    right = x[1 : rows * 10 + 1].reshape(rows, 10)
    groups[:, 0] = left[:, 0]
    groups[:, 1:] = (right - left) * _CHIP_FRACTIONS + left
    if complete < count:
        positions = np.arange(complete, count) / 1.1
        indices = positions.astype(np.intp)
        fraction = (positions - indices).astype(np.float32)
        interpolated[complete:] = (x[indices + 1] - x[indices]) * fraction + x[indices]
    # The matched filter: correlate with the 22-sample Barker code.
    # Speed-up: same result as np.correlate(interpolated, _BARKER). The code's
    # signs come in runs (+ - ++ - +++ ---), so sums of two and three chips
    # are computed once and added or subtracted at the right offsets, instead
    # of multiplying every sample by all 22 coefficients.
    pairs = interpolated[:-1] + interpolated[1:]
    length = count - 21
    triples = pairs[:-4] + pairs[2:-2] + pairs[4:]
    matched = (
        triples[4 : 4 + length] + triples[10 : 10 + length] - triples[16 : 16 + length]
    )
    matched += pairs[:length]
    matched -= pairs[2 : 2 + length]
    matched -= 2 * pairs[8 : 8 + length]
    # Quality near 1 means the samples look exactly like a Barker chip
    # sequence. Noise and OFDM signals score much lower.
    energy = _sum_window(_power(interpolated), 22)
    quality = np.sqrt(_power(matched) / np.maximum(22 * energy, 1e-24))
    return matched, quality



# Cache the DSSS front end across overlapping streaming buffers. Sample origins
# stay on a ten-input-sample grid, matching the 20-to-22 MS/s resampling period.
_barker_cache = None


def _barker_frontend(x, origin=None):
    global _barker_cache
    if origin is None:
        return _barker_frontend_uncached(x)
    previous = _barker_cache
    matched = quality = None
    if previous is not None:
        configuration, previous_origin, previous_length, old_m, old_q = previous
        shift = origin - previous_origin
        if (configuration == _configuration and shift >= 0 and shift % 10 == 0
                and shift < previous_length and len(x) >= previous_length - shift):
            output_shift = (shift // 10) * 11
            # Reuse only fully periodic interpolation groups, excluding the
            # old fractional end group and the matched filter's 21-sample edge.
            reusable = max(0, ((previous_length - 1) // 10) * 11 - 21 - output_shift)
            if reusable > max(4096, len(x) * 0.22):
                _count("dsssFrontendReusedSamples", reusable)
                suffix_input = (reusable // 11) * 10
                suffix_output = (suffix_input // 10) * 11
                extra_m, extra_q = _barker_frontend_uncached(x[suffix_input:])
                trim = reusable - suffix_output
                matched = np.concatenate((old_m[output_shift:output_shift + reusable], extra_m[trim:]))
                quality = np.concatenate((old_q[output_shift:output_shift + reusable], extra_q[trim:]))
    if matched is None:
        matched, quality = _barker_frontend_uncached(x)
    _barker_cache = (_configuration, origin, len(x), matched, quality)
    return matched, quality


def _phase_sums(values):
    """Sum values separately for each of the 22 sample offsets within a bit."""
    rows = len(values) // 22
    totals = values[: rows * 22].reshape(rows, 22).sum(axis=0)
    totals[: len(values) % 22] += values[rows * 22 :]
    return totals


def _dsss_phase(symbols, good):
    """Recover descrambled bits and the carrier offset from one bit timing."""
    # Multiplying each peak by the conjugate of the one before leaves only
    # the phase change, the DBPSK bit, plus a constant rotation from the
    # carrier frequency offset. Squaring removes the bit (a half turn
    # squared is a full turn), so the average of the squares reveals twice
    # the rotation.
    products = symbols[1:] * np.conj(symbols[:-1])
    selected = products[good]
    normalized = selected / np.maximum(np.abs(selected), 1e-20)
    rotation = np.mean(normalized**2)
    if abs(rotation) < _DBPSK_GATE:
        return None, 0
    # The carrier rotation per bit (1 us), in radians.
    angle = float(np.angle(rotation) * 0.5)
    # Undo the rotation and decide each bit: a negative product is a 1.
    raw = ((products * np.exp(-1j * angle)).real < 0).astype(np.uint8)
    # 802.11b uses a self-synchronizing scrambler (x^7 + x^4 + 1): each bit
    # is descrambled with the received bits 4 and 7 places earlier, so no
    # seed is needed.
    descr = raw.copy()
    descr[7:] = raw[7:] ^ raw[3:-4] ^ raw[:-7]
    return descr, angle


def _dsss_packets(iq, previous_samples, origin=None):
    """Decode long-preamble 1 Mbps DSSS frames from a sample buffer."""
    # The radio samples at 20 MS/s but chips arrive at 11 Mchip/s, so the
    # samples are first resampled to 22 MS/s, two per chip. The matched
    # filter assumes square chips. Real transmitters shape their pulses and
    # rooms add echoes, which costs some sensitivity.
    if len(iq) < 4500:
        return []
    matched, quality = _barker_frontend(iq, origin)
    # One bit is 22 samples after resampling, so there are 22 possible
    # timings. Each "phase" below is one of them, and taking every 22nd
    # filter output at that offset gives one peak per bit.
    # Mark the clean filter outputs, then count for each timing how often two
    # neighboring bits are both clean. A timing needs _BARKER_MIN_PAIRS of
    # them before its carrier offset is estimated.
    strong = quality > _BARKER_GATE
    good = strong[22:] & strong[:-22]
    counts = _phase_sums(good)
    if not np.any(counts >= _BARKER_MIN_PAIRS):
        return []
    records = []
    # Start frame delimiters to look for, as descrambled bits in the order
    # sent (least significant bit first). 0xF3A0 is the long-preamble SFD,
    # and 0x05CF, the same bits in reverse order, is the short-preamble SFD.
    patterns = (_bits(b"\xa0\xf3").tobytes(), _bits(b"\xcf\x05").tobytes())
    # Try the cleanest timings first: once one decodes a frame, the others
    # skip it. Raising the quality to the 8th power (squaring three times)
    # lets the clean outputs dominate the ranking.
    weights = np.minimum(quality, 1.0)
    for _ in range(3):
        np.square(weights, out=weights)
    scores = _phase_sums(weights)
    phase_order = np.argsort(-scores, kind="stable")
    for phase in phase_order:
        if counts[phase] < _BARKER_MIN_PAIRS:
            continue
        symbols = matched[phase::22]
        if len(symbols) < 200:
            continue
        descr, angle = _dsss_phase(symbols, good[phase::22])
        if descr is None:
            continue
        # Search the bit stream for delimiters. Byte strings make the search
        # fast: each bit is one byte here.
        data = descr.tobytes()
        found = []
        for pattern in patterns:
            sfd_start = data.find(pattern, 7)
            while sfd_start != -1 and len(found) < 16:
                found.append(sfd_start)
                sfd_start = data.find(pattern, sfd_start + 1)
            if len(found) == 16:
                break
        # Check at most 16 delimiters per timing, to bound the work.
        for sfd_start in found[:16]:
            header = sfd_start + 16
            # A long-preamble frame began 128 SYNC bits before the delimiter.
            # Bit k comes from comparing peaks k and k + 1, so it belongs to
            # peak k + 1, and the frame starts at peak sfd_start + 1 - 128.
            # Convert that peak back to a sample index at 20 MS/s.
            # (A short preamble has only 56 SYNC bits, and those frames send
            # their header at 2 Mbps, which reads as garbage here. The CRC-16
            # and rate checks below normally reject it.)
            packet_start = int(max(0, phase + 22 * (sfd_start - 127)) / 1.1)
            # Neighboring timings often find the same frame. Skip it if one
            # already decoded it (records only hold frames that passed CRC).
            if any(abs(packet_start - r[0]) < 40 for r in records):
                continue
            if header + 48 > len(descr):
                _pending(packet_start)
                continue
            # The 48-bit header: SIGNAL (rate), SERVICE, LENGTH, and CRC-16.
            header_bytes = _bytes(descr[header : header + 48])
            if _crc16_x25(header_bytes[:4]) != int.from_bytes(
                header_bytes[4:], "little"
            ):
                continue
            _count("dsssPlcpAccepted")
            # SIGNAL 10 means 1 Mbps (in units of 100 kb/s). Other rates use
            # different modulations this receiver does not decode.
            if header_bytes[0] != 10:
                _count("unsupportedDSSSRate")
                continue
            # LENGTH is in microseconds. At 1 Mbps that equals the bit count.
            payload_bit_count = int.from_bytes(header_bytes[2:4], "little")
            if (
                payload_bit_count % 8
                or payload_bit_count < 28 * 8
                or payload_bit_count > _MAX_LEN * 8
            ):
                continue
            payload_start = header + 48
            payload_end = payload_start + payload_bit_count
            # The sample just past the frame. The last bit (payload_end - 1)
            # belongs to peak payload_end, whose 22 samples end 22 later.
            # Dividing by 1.1 converts back to 20 MS/s.
            sample_end = int(np.ceil((phase + 22 * payload_end + 22) / 1.1))
            if payload_end > len(descr):
                _pending(packet_start)
                _count("awaitingDSSSData")
                continue
            if sample_end <= previous_samples:
                continue
            psdu = _bytes(descr[payload_start:payload_end])
            if not _fcs_ok(psdu):
                _count("dsssFcsRejected")
                continue
            # DSSS frames have no OFDM points, so None goes to the
            # constellation slot.
            records.append(
                (
                    packet_start,
                    sample_end,
                    psdu,
                    "DSSS 1 Mbps",
                    angle * 1e6 / (2 * np.pi),
                    None,
                )
            )
    return records


# ---------------------------------------------------------------------------
# Reading the frame: who is this access point?
# ---------------------------------------------------------------------------


def _parse_ap(psdu):
    """Read the BSSID, SSID, and channel from a beacon or probe response."""
    # A beacon or probe response has a 24-byte header followed by its body:
    #
    #   bytes 0-1    frame control (protocol version, type, subtype, flags)
    #   bytes 2-3    duration
    #   bytes 4-21   three addresses; the third is the BSSID
    #   bytes 22-23  sequence and fragment number
    #   bytes 24-35  timestamp (8), beacon interval (2), capabilities (2)
    #   bytes 36-    a list of elements: ID (1 byte), length (1 byte), value
    #
    # The CRC-32 at the end has already been checked, so drop it.
    frame = psdu[:-4]
    if len(frame) < 38:
        return None
    # Keep only version 0 management frames (type 0) with subtype 8 (beacon)
    # or 5 (probe response). The mask 0x4700 picks the flags that must be
    # clear: bits 8 and 9 (to or from the distribution system, the network
    # behind the access points), 10 (more fragments), and 14 (encrypted).
    fc = int.from_bytes(frame[:2], "little")
    if fc & 0x000F or ((fc >> 4) & 15) not in (5, 8) or fc & 0x4700:
        return None
    if int.from_bytes(frame[22:24], "little") & 15:
        return None
    bssid = ":".join(f"{v:02X}" for v in frame[16:22])
    # Walk the elements. ID 0 is the SSID (up to 32 bytes), ID 3 is the
    # channel the access point says it uses, and ID 61 (HT Operation)
    # repeats that channel in its first byte.
    offset = 36
    ssid = None
    channel = None
    while offset + 2 <= len(frame):
        tag, size = frame[offset : offset + 2]
        offset += 2
        if offset + size > len(frame):
            return None
        value = frame[offset : offset + size]
        offset += size
        if tag == 0 and ssid is None:
            if size > 32:
                return None
            ssid = value
        elif tag == 3 and size == 1:
            channel = int(value[0])
        elif tag == 61 and size >= 1 and channel is None:
            channel = int(value[0])
    if ssid is None:
        return None
    # A hidden network sends an empty SSID, or one filled with zero bytes.
    hidden = not ssid or not any(ssid)
    # SSIDs are just bytes. Show them as UTF-8 text and escape anything
    # unprintable, so odd names cannot break the display.
    text = ssid.decode("utf-8", errors="backslashreplace")
    text = "".join(c if c.isprintable() else f"\\x{ord(c):02x}" for c in text)
    return {
        "ssid": "<hidden>" if hidden else text,
        "ssidHex": ssid.hex(),
        "hidden": bool(hidden),
        "bssid": bssid,
        "advertisedChannel": channel,
        "frameType": "Beacon" if ((fc >> 4) & 15) == 8 else "Probe response",
    }


def _wifi_channel(frequency):
    """Map a 2.4 GHz center frequency to its channel number, or None."""
    # Channels 1 to 13 are 5 MHz apart from 2412 MHz. Channel 14 is a
    # special case at 2484 MHz.
    if abs(frequency - 2484e6) < 1e6:
        return 14
    ch = int(round((frequency - 2412e6) / 5e6)) + 1
    return (
        ch
        if 1 <= ch <= 13 and abs(frequency - (2412e6 + 5e6 * (ch - 1))) < 1e6
        else None
    )


# ---------------------------------------------------------------------------
# Publishing results to CyberEther
# ---------------------------------------------------------------------------


def _publish_network_sets(ctx):
    """Publish the access point table and SSID summary to the environment."""
    # The flowgraph environment (ctx.env) is shared with the rest of the
    # graph. The Note block reads these values to draw its live table.
    points = [
        dict(ap)
        for ap in sorted(
            _networks.values(), key=lambda ap: (ap["tunedChannel"], ap["bssid"])
        )
    ]
    groups = {}
    hidden = []
    for ap in points:
        if ap.get("hidden", False):
            hidden.append(ap)
            continue
        # Group by the raw SSID bytes, not the displayed text, since two
        # different names can look alike once escaped. Each access point
        # (BSSID) stays its own entry within the group.
        identity = ap["ssidHex"]
        if identity not in groups:
            groups[identity] = {
                "ssid": ap["ssid"],
                "ssidHex": identity,
                "accessPoints": [],
            }
        groups[identity]["accessPoints"].append(ap)
    for group in groups.values():
        group["bssids"] = sorted({ap["bssid"] for ap in group["accessPoints"]})
        group["channels"] = sorted(
            {
                ap.get("advertisedChannel") or ap["tunedChannel"]
                for ap in group["accessPoints"]
            }
        )
    ctx.env["wifi_networks"] = {"accessPoints": points}
    # The environment holds JSON-like values, so use lists and dictionaries
    # rather than Python sets.
    ctx.env["wifi_ssids"] = {
        "ssids": sorted({group["ssid"] for group in groups.values()}),
        "ssidCount": len(groups),
        "accessPointCount": len(points),
        "hiddenAccessPointCount": len(hidden),
        "bySSIDHex": dict(sorted(groups.items())),
        "hiddenAccessPoints": hidden,
        "updatedUnix": float(time.time()),
        "scope": "SSID bytes deduplicated from checksum-valid decoded beacons/probe responses; not a complete band survey",
        "powerNote": "lastBlockPowerDbfs is aggregate receiver-block energy, not calibrated per-AP RSSI",
    }


def _push_symbols(points):
    """Append equalized data subcarriers to the constellation history."""
    global _history_filled
    points = np.asarray(points, dtype=np.complex64).reshape(-1)[-_HISTORY_SIZE:]
    if not points.size:
        return
    if not _history_filled:
        # Fill the whole history from the first frame, so the display does
        # not start with a cluster of zeros at the origin.
        _history[:] = np.resize(points, _HISTORY_SIZE)
        _history_filled = True
        return
    # Shift the older points left and append the new ones at the end.
    _history[: _HISTORY_SIZE - points.size] = _history[points.size :]
    _history[_HISTORY_SIZE - points.size :] = points


# ---------------------------------------------------------------------------
# The main entry point, called by CyberEther for every buffer from the radio
# ---------------------------------------------------------------------------


def compute(ctx):
    """Decode one input buffer and publish networks, status, and symbols."""
    global _tail, _cursor, _configuration, _need, _seen, _handled, _networks
    global _last_print, _next_publish, _total_compute, _total_samples
    global _history_filled
    started = time.perf_counter()
    new_network = False

    # Read the new samples, and the sample rate and frequency the radio
    # attached to them.
    samples = np.ascontiguousarray(ctx.inputs[0], dtype=np.complex64).reshape(-1)
    sample_rate = float(ctx.input_attrs[0].get("sampleRate", _FS))
    frequency = float(ctx.input_attrs[0].get("frequency", 2437e6))
    channel = _wifi_channel(frequency)
    configuration = (sample_rate, frequency)

    # On the first call, pick up networks a previous run left in the
    # environment, so editing the code does not empty the table.
    if _configuration is None:
        previous_aps = ctx.env.get("wifi_networks", {}).get("accessPoints", [])
        for access_point in previous_aps:
            if (
                isinstance(access_point, dict)
                and "bssid" in access_point
                and "tunedChannel" in access_point
            ):
                _networks[f"{access_point['tunedChannel']}:{access_point['bssid']}"] = (
                    dict(access_point)
                )
    # After a retune, samples from the old channel are useless: start over.
    # The network table is kept, since each entry records its channel.
    if configuration != _configuration:
        _tail = np.empty(0, np.complex64)
        _cursor = 0
        _seen = []
        _handled = []
        _diag.clear()
        _total_compute = 0.0
        _total_samples = 0
        _configuration = configuration
        _next_publish = 0.0
        _history.fill(0)
        _history_filled = False
        print(
            f"[Wi-Fi] Listening on channel {channel} at {frequency/1e6:.3f} MHz, {sample_rate/1e6:.3f} MS/s"
        )
    # Publish before the early returns below, so a retune clears the display.
    ctx.outputs[0][...] = _history
    # Only a 20 MS/s capture centered on a Wi-Fi channel can be decoded.
    if abs(sample_rate - _FS) > 1.0 or channel is None:
        ctx.env["wifi_receiver"] = {
            "status": "Use 20 MS/s and tune a 2.4 GHz Wi-Fi channel center",
            "frequencyMHz": frequency / 1e6,
        }
        return
    if not samples.size:
        return
    # A buffer with NaN or infinite samples is unusable, and so is any frame
    # it would join: drop it along with the tail.
    if not np.all(np.isfinite(samples.view(np.float32))):
        _tail = np.empty(0, np.complex64)
        _cursor += samples.size
        _count("invalidInputBlocks")
        return

    # Average power of this buffer, in dB relative to full scale.
    block_power_dbfs = float(
        10 * np.log10(float(np.vdot(samples, samples).real / samples.size) + 1e-20)
    )
    # Join the leftover tail with the new buffer. Subtracting the mean
    # removes the DC spike that many radios add at the center frequency.
    previous_samples = len(_tail)
    buffer = np.r_[_tail, samples - np.mean(samples)]
    origin = _cursor - previous_samples
    # By default keep only the last _TAIL_KEEP samples for the next call.
    # Any frame still waiting for samples moves this point earlier.
    _need = max(0, len(buffer) - _TAIL_KEEP)
    records = []

    # Search for OFDM frames. Each candidate preamble is decoded in turn, in
    # time order. Kept samples come around again, so preambles an earlier
    # call already decoded or rejected are skipped for free. After
    # _CANDIDATE_BUDGET attempts, the remaining preambles keep their samples
    # for the next call. There they are the oldest unfinished ones, so they
    # get the budget first, unless the tail reaches _TAIL_MAX and drops them.
    dsp_started = time.perf_counter()
    attempted = 0
    candidates = _stf_candidates(buffer)
    for pos, omega in candidates:
        # Positions can shift by a few samples between calls.
        absolute = origin + pos
        if any(abs(absolute - h) < 32 for h in _handled):
            continue
        # A preamble found inside a frame already decoded, or just before its
        # start, is almost always a false detection on that frame, so skip
        # it. A second transmission overlapping the first is skipped too.
        if any(r[0] - 32 <= pos < r[1] for r in records):
            _count("duplicatePreambleSuppressed")
            _handled.append(absolute)
            continue
        if attempted >= _CANDIDATE_BUDGET:
            _count("candidateBudgetExceeded")
            _pending(pos - 32)
            continue
        attempted += 1
        result = _ofdm_packet(buffer, pos, omega)
        if result is _WAITING:
            continue
        _handled.append(absolute)
        if result is not None:
            records.append(result)
    ofdm_elapsed = time.perf_counter() - dsp_started

    # Search the same samples for DSSS frames.
    dsss_started = time.perf_counter()
    records.extend(_dsss_packets(buffer, previous_samples, origin))
    dsss_elapsed = time.perf_counter() - dsss_started

    # Handle every frame that passed its checksum.
    for start, end, psdu, phy, cfo, symbols in records:
        # The same frame can be found twice when it spans two buffers.
        absolute_end = origin + end
        if any(p == psdu and abs(e - absolute_end) < 200 for e, p in _seen):
            continue
        _seen.append((absolute_end, psdu))
        _count("validFcsFrames")
        if symbols is not None:
            _push_symbols(symbols)
        # Only beacons and probe responses are read. Other frames are skipped
        # here, even ones that also carry an SSID.
        access_point = _parse_ap(psdu)
        if access_point is None:
            continue
        _count("ssidFrames")
        key = f"{channel}:{access_point['bssid']}"
        previous_ap = _networks.get(key, {})
        access_point.update(
            {
                "tunedChannel": channel,
                "frequencyMHz": frequency / 1e6,
                "phy": phy,
                "cfoHz": float(cfo),
                "framesSeen": int(previous_ap.get("framesSeen", 0)) + 1,
                "lastSeenUnix": float(time.time()),
                "lastBlockPowerDbfs": block_power_dbfs,
            }
        )
        _networks[key] = access_point
        if previous_ap.get("ssidHex") != access_point["ssidHex"]:
            new_network = True
            print(
                f"[Wi-Fi] SSID {access_point['ssid']!r}, BSSID {access_point['bssid']}, channel {access_point['advertisedChannel'] or channel}, {phy}, FCS valid"
            )

    # Advance the stream position, forget old duplicates, and keep the tail
    # for the next call, capped at _TAIL_MAX samples.
    _cursor += samples.size
    _seen = [(e, p) for e, p in _seen if e >= _cursor - _SEEN_WINDOW]
    keep_start = max(_need, len(buffer) - _TAIL_MAX, 0)
    # Retain up to nine extra samples to preserve the resampling phase.
    keep_start -= keep_start % 10
    if keep_start > _need:
        _count("pendingBufferLimited")
    _tail = buffer[keep_start:].copy()
    # Forget finished preambles whose samples are no longer kept.
    _handled = [h for h in _handled if h - 32 >= origin + keep_start]

    # Send the newest constellation points to the output port.
    ctx.outputs[0][...] = _history

    # Compare decoding time with signal time, averaged since the last retune.
    # A ratio above 1 means this computer cannot keep up. Once the radio's
    # buffer (Buffer Multiplier) fills, it starts dropping samples.
    elapsed = time.perf_counter() - started
    _total_compute += elapsed
    _total_samples += samples.size
    ratio = _total_compute / (_total_samples / sample_rate)
    # Every frame updates the network table right away, but copying the whole
    # table into the environment is slow. Refresh it four times a second, or
    # at once when a new network appears.
    now = time.monotonic()
    if new_network or now >= _next_publish:
        _next_publish = now + _STATUS_INTERVAL
        source_metrics = ctx.metrics.get("wifi_source", {})
        _publish_network_sets(ctx)
        ctx.env["wifi_receiver"] = {
            "status": (
                "Receiving checksum-valid SSIDs"
                if _diag.get("ssidFrames", 0)
                else "Listening; no checksum-valid SSID yet"
            ),
            "channel": channel,
            "frequencyMHz": frequency / 1e6,
            "sampleRateMsps": sample_rate / 1e6,
            "inputPowerDbfs": block_power_dbfs,
            "processedSeconds": _cursor / sample_rate,
            "diagnostics": dict(_diag),
            "viterbiBackend": "NumPy (five-bit trellis)",
            "dsssBackend": "NumPy (streaming cache)",
            "lastBlockDSPms": {
                "ofdm": float(1000 * ofdm_elapsed),
                "dsss": float(1000 * dsss_elapsed),
            },
            "computeToSignalTimeRatio": float(ratio),
            "realTimeWarning": bool(ratio > 1),
            "limitations": "Legacy OFDM and long-preamble 1 Mbps DSSS only; max 1024-byte PSDU.",
            "sourceMetrics": source_metrics,
        }
    # Print a short summary to the console every five seconds.
    if time.monotonic() - _last_print > 5:
        _last_print = time.monotonic()
        print(
            f"[Wi-Fi] Channel {channel}: {len(_networks)} APs, diagnostics {_diag}, compute/signal ratio {ratio:.2f}"
        )
