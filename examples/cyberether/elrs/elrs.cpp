// SPDX-License-Identifier: GPL-2.0-only
#include "elrs.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <tuple>

#include <fftw3.h>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif

#include "dsp.h" // fftw_plan_mutex

namespace studio::elrs {

namespace {

const Mode kModes[] = {
    {50, 8, 12, 18, 8, 0, 2, kBytes, 20000},
    {100, 7, 12, 32, 8, 0, 4, kFullBytes, 10000},
    {150, 7, 12, 21, 8, 0, 4, kBytes, 6666},
    {250, 6, 14, 22, 0, 2, 4, kBytes, 4000},
    {333, 5, 12, 42, 0, 2, 4, kFullBytes, 3003},
    {500, 5, 12, 20, 0, 2, 4, kBytes, 2000, 6},
};

const uint8_t kWhiten[kFullBytes] = {0xFF, 0xFE, 0xFC, 0xF8, 0xF0, 0xE1, 0xC2, 0x85, 0x0B, 0x17, 0x2F, 0x5E, 0xBC}; // LoRa's, its first bytes

uint8_t hamming(int nib) { // LoRa's Hamming(8,4): d0 d1 d2 d3 p0 p1 p2 p3 from the top bit, d0 the nibble's low bit
  const int d0 = nib & 1, d1 = (nib >> 1) & 1, d2 = (nib >> 2) & 1, d3 = (nib >> 3) & 1;
  const int p0 = d0 ^ d1 ^ d2, p1 = d1 ^ d2 ^ d3, p2 = d0 ^ d1 ^ d3, p3 = d0 ^ d2 ^ d3;
  return uint8_t(d0 << 7 | d1 << 6 | d2 << 5 | d3 << 4 | p0 << 3 | p1 << 2 | p2 << 1 | p3);
}

int bits_of(const Mode &m, int i) { return i < m.short_syms ? m.sf - 2 : m.sf; }

// MD5 (RFC 1321), for the phrase's UID only
std::array<uint8_t, 16> md5(const std::string &s) {
  static const uint32_t k[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af, 0xffff5bb1,
      0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453,
      0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a, 0xfffa3942,
      0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70, 0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
      0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d,
      0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
  static const int r[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                            4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
  std::vector<uint8_t> msg(s.begin(), s.end());
  const uint64_t bits = uint64_t(msg.size()) * 8;
  msg.push_back(0x80);
  while (msg.size() % 64 != 56)
    msg.push_back(0);
  for (int i = 0; i < 8; i++)
    msg.push_back(uint8_t(bits >> (8 * i)));
  uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
  for (size_t o = 0; o < msg.size(); o += 64) {
    uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 16; i++)
      w[i] = uint32_t(msg[o + 4 * i]) | uint32_t(msg[o + 4 * i + 1]) << 8 | uint32_t(msg[o + 4 * i + 2]) << 16 | uint32_t(msg[o + 4 * i + 3]) << 24;
    for (int i = 0; i < 64; i++) {
      uint32_t f;
      int g;
      if (i < 16)
        f = (b & c) | (~b & d), g = i;
      else if (i < 32)
        f = (d & b) | (~d & c), g = (5 * i + 1) % 16;
      else if (i < 48)
        f = b ^ c ^ d, g = (3 * i + 5) % 16;
      else
        f = c ^ (b | ~d), g = (7 * i) % 16;
      const uint32_t t = a + f + k[i] + w[g];
      a = d, d = c, c = b;
      b += (t << r[i]) | (t >> (32 - r[i]));
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d;
  }
  std::array<uint8_t, 16> out;
  for (int i = 0; i < 16; i++)
    out[i] = uint8_t(h[i / 4] >> (8 * (i % 4)));
  return out;
}

} // namespace

const Mode *mode_for(int rate_hz) {
  for (const Mode &m : kModes)
    if (m.rate_hz == rate_hz)
      return &m;
  return nullptr;
}

void symbols_from_bytes(const uint8_t *bytes, const Mode &m, std::vector<int> &syms) {
  uint8_t stream[2 * kFullBytes * 8];
  const int words = 2 * m.bytes, bits = words * m.code;
  for (int c = 0; c < words; c++) {
    const uint8_t by = bytes[c / 2] ^ kWhiten[c / 2];
    const uint8_t w = hamming(c % 2 ? by >> 4 : by & 15);
    for (int b = 0; b < m.code; b++)
      stream[words * b + c] = (w >> (7 - b)) & 1;
  }
  syms.assign(m.payload_syms, 0);
  const int n = 1 << m.sf;
  for (int i = 0, at = 0; i < m.payload_syms; i++) {
    int g = 0;
    for (int j = 0; j < bits_of(m, i); j++, at++)
      g |= (at < bits ? stream[at] : 0) << j;
    int s = 0;
    for (int v = g; v; v >>= 1) // undo g = s ^ s >> 1
      s ^= v;
    syms[i] = ((i < m.short_syms ? s << 2 : s) + 1) % n;
  }
}

bool bytes_from_symbols(const int *syms, const Mode &m, uint8_t *bytes, int *fixed) {
  uint8_t stream[2 * kFullBytes * 8 + 16] = {0};
  const int n = 1 << m.sf, words = 2 * m.bytes, mask = 0xFF << (8 - m.code) & 0xFF;
  for (int i = 0, at = 0; i < m.payload_syms; i++) {
    int s = ((syms[i] - 1) % n + n) % n;
    if (i < m.short_syms)
      s = ((s + 2) % n) >> 2; // to the nearest of the values 4 apart
    const int g = s ^ (s >> 1);
    for (int j = 0; j < bits_of(m, i) && at < int(sizeof(stream)); j++, at++)
      stream[at] = (g >> j) & 1;
  }
  int nfix = 0;
  std::memset(bytes, 0, static_cast<size_t>(m.bytes));
  for (int c = 0; c < words; c++) {
    int w = 0;
    for (int b = 0; b < m.code; b++)
      w |= stream[words * b + c] << (7 - b);
    int best = -1, dist = 9;
    for (int x = 0; x < 16; x++) {
      const int d = __builtin_popcount(unsigned((w ^ hamming(x)) & mask));
      if (d < dist)
        dist = d, best = x;
    }
    if (dist > (m.code == 8 ? 1 : 0))
      return false;
    nfix += dist;
    bytes[c / 2] |= uint8_t(best << (c % 2 ? 4 : 0));
  }
  for (int i = 0; i < m.bytes; i++)
    bytes[i] ^= kWhiten[i];
  if (fixed)
    *fixed = nfix;
  return true;
}

uint16_t crc14(const uint8_t *data, size_t n, uint16_t seed) { // ExpressLRS's Crc2Byte at 14 bits, poly 0x2E57
  uint32_t crc = seed & 0x3FFF;
  for (size_t i = 0; i < n; i++) {
    crc ^= uint32_t(data[i]) << 6;
    for (int k = 0; k < 8; k++)
      crc = (crc << 1) ^ (crc & 0x2000 ? 0x2E57 : 0);
    crc &= 0x3FFF;
  }
  return uint16_t(crc);
}

namespace {
void crc_input(const uint8_t bytes[kBytes], uint8_t in[7]) { // byte 0 without the CRC's own bits
  in[0] = bytes[0] & 3;
  std::memcpy(in + 1, bytes + 1, 6);
}
} // namespace

uint16_t seed_of(const uint8_t bytes[kBytes]) {
  // The CRC is linear in its seed: crc(data, seed) = crc(data, 0) ^ crc(zeros, seed), and the last term is one
  // to one, so the table of it turned round gives the seed.
  static std::vector<uint16_t> undo;
  static std::once_flag once;
  std::call_once(once, [] {
    undo.assign(1 << 14, 0);
    const uint8_t z[7] = {0};
    for (int s = 0; s < 1 << 14; s++)
      undo[crc14(z, 7, uint16_t(s))] = uint16_t(s);
  });
  uint8_t in[7];
  crc_input(bytes, in);
  const uint16_t sent = uint16_t((bytes[0] >> 2) << 8 | bytes[7]);
  return undo[crc14(in, 7, 0) ^ sent];
}

void set_crc(uint8_t bytes[kBytes], uint16_t seed) {
  uint8_t in[7];
  crc_input(bytes, in);
  const uint16_t c = crc14(in, 7, seed);
  bytes[0] = uint8_t((bytes[0] & 3) | (c >> 8) << 2);
  bytes[7] = uint8_t(c);
}

uint16_t crc16(const uint8_t *data, size_t n, uint16_t seed) { // ... at 16 bits, poly 0x3D65
  uint32_t crc = seed;
  for (size_t i = 0; i < n; i++) {
    crc ^= uint32_t(data[i]) << 8;
    for (int k = 0; k < 8; k++)
      crc = (crc << 1) ^ (crc & 0x8000 ? 0x3D65 : 0);
    crc &= 0xFFFF;
  }
  return uint16_t(crc);
}

uint16_t from_full(const uint8_t full[kFullBytes], uint8_t bytes[kBytes]) {
  static std::vector<uint16_t> undo; // (as seed_of's)
  static std::once_flag once;
  std::call_once(once, [] {
    undo.assign(1 << 16, 0);
    const uint8_t z[11] = {0};
    for (int s = 0; s < 1 << 16; s++)
      undo[crc16(z, 11, uint16_t(s))] = uint16_t(s);
  });
  const uint16_t seed = undo[crc16(full, 11, 0) ^ uint16_t(full[11] | full[12] << 8)] & 0x3FFF;
  std::memset(bytes, 0, kBytes);
  bytes[0] = full[0] & 3;
  if (bytes[0] == kSync) {
    std::memcpy(bytes + 1, full + 1, 6);
  } else if (bytes[0] == kTelemetry) {
    if (full[0] & 4) // (has link statistics)
      bytes[1] = 1, std::memcpy(bytes + 2, full + 1, 4);
  } else if (bytes[0] == kSticks && (full[0] & 0x40)) { // (channels 9 to 16, or 1 to 4 and 10 to 13: it does not say which)
    bytes[0] = kData;
  } else if (bytes[0] == kSticks) {
    int ch[4];
    sticks_of(full, ch);
    uint64_t w = 0;
    for (int c = 0; c < 4; c++) // CRSF's 0..1984 halved; 172..1811, 988 to 2012 us, are the others' 0..1023
      w |= uint64_t(std::clamp((2 * ch[c] - 172) * 1023 / (1811 - 172), 0, 1023)) << (10 * c);
    for (int i = 0; i < 5; i++)
      bytes[1 + i] = uint8_t(w >> (8 * i));
    bytes[6] = full[0] & 0x80;
  }
  set_crc(bytes, seed);
  return seed;
}

std::array<uint8_t, 6> uid_of_phrase(const std::string &phrase) {
  const auto h = md5("-DMY_BINDING_PHRASE=\"" + phrase + "\""); // as the firmware's build derives it
  std::array<uint8_t, 6> uid;
  std::copy(h.begin(), h.begin() + 6, uid.begin());
  return uid;
}

bool seed_matches(uint16_t seed, const std::string &phrase, int *ota_version) {
  const auto uid = uid_of_phrase(phrase);
  const int v = ((uid[4] << 8 | uid[5]) & 0x3FFF) ^ seed;
  if (v != 3 && v != 4 << 8)
    return false;
  if (ota_version)
    *ota_version = v == 3 ? 3 : 4;
  return true;
}

void sticks_of(const uint8_t bytes[kBytes], int ch[4]) {
  uint64_t w = 0;
  for (int i = 0; i < 5; i++)
    w |= uint64_t(bytes[1 + i]) << (8 * i);
  for (int c = 0; c < 4; c++)
    ch[c] = int((w >> (10 * c)) & 1023);
}

// ---- samples to symbols -----------------------------------------------------------------------------------------
// The channel is mixed to 0 Hz and brought to 2 samples a chip (1.625 MS/s) once: by an integer to 5 MS/s, then by
// 13/40. A symbol is then 2^(sf+1) samples: times a down-chirp it is a tone whose FFT bin is the symbol's value,
// plus the carrier's offset in bins, plus how far into the symbol the window starts. The preamble (value 0) gives
// offset + lateness, the down-chirps after the sync word offset - lateness: so both are known, to half a symbol,
// and of the two answers the one with the small carrier offset is taken. That bound (kMaxCfo) also keeps out the
// next channel, 1 MHz away: its chirps wrap to an offset of 187.5 kHz.
namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kMaxCfo = 150e3; // Hz: 60 ppm of 2.48 GHz between the two crystals
constexpr int kTaps2 = 32;        // of the 13/40 resampler, each phase
constexpr size_t kRun = 256;      // outputs of the first filter made side by side (they and their inputs stay in the cache)

std::vector<float> lowpass(int len, double cutoff) { // Blackman-windowed sinc, cutoff in cycles a sample, sum 1
  std::vector<float> h(static_cast<size_t>(len));
  double sum = 0;
  for (int i = 0; i < len; i++) {
    const double t = i - (len - 1) / 2.0, w = 0.42 - 0.5 * std::cos(2 * kPi * i / (len - 1)) + 0.08 * std::cos(4 * kPi * i / (len - 1));
    const double v = (t == 0 ? 2 * cutoff : std::sin(2 * kPi * cutoff * t) / (kPi * t)) * w;
    h[static_cast<size_t>(i)] = static_cast<float>(v);
    sum += v;
  }
  for (float &v : h)
    v = static_cast<float>(v / sum);
  return h;
}
} // namespace

struct Demod::Impl {
  Mode m;
  double fs;
  int n, win, nfft, dec1;                // chips a symbol; samples a symbol at 2 a chip; the FFT; fs / 5 MS/s
  std::vector<float> h1, h2;             // the two low-passes (h2 for 13 phases)
  std::vector<std::complex<float>> up;   // one up-chirp of value 0, 2 samples a chip
  std::vector<std::complex<float>> part; // (a run's sums: more)
  struct Side { // an antenna's samples on their way (begin, more)
    std::vector<std::complex<float>> mix, y1, y; // (mix and y1 in rows)
    size_t q1 = 0, q2 = 0;                       // mix: dec1 rows of q1; y1: 40 rows of q2
    size_t have_x = 0, have_y1 = 0, have_y = 0;  // done so far: inputs, and outputs of the two filters
  } side[2];
  bool two = false;
  bool mirror = false; // the burst's chirps run the other way (see run)
  float weigh = 1;
  std::vector<std::array<float, 76>> both_taps; // at 5 MS/s: the two filters as one, for each of the 13 phases; each tap twice (more_5)
  fftwf_complex *in = nullptr, *out = nullptr;
  fftwf_plan plan = nullptr;
  // A burst on its way (open, go_on)
  size_t n_all = 0, head = 0;
  double f_off = 0;
  enum { Find, Place, Read } stage = Find;
  long coarse = 0, first = 0, start = 0; // the sync word, about; the payload; the sync word
  int next = 0;                          // the payload symbol to read
  double cfo = 0, p0 = 0, worst = 1;
  double beat = 0; // how sharp the sync word was that was found the usual way, and was none
  Way way = Way::Any;

  struct Peak {
    double bin = 0;   // 0 .. n, in quarter bins
    double sharp = 0; // the peak's share of the spectrum's sum: high when one symbol fills the window
  };

  // The two filters. An output is a sum of inputs times taps, added in the taps' order; made alone it is as slow
  // as its additions end to end, each waiting for the one before. So a run of outputs is made side by side: one
  // tap goes into all of them before the next tap does. No sum changes by that: each still adds its own terms in
  // the same order. The inputs of a run then have to lie in a row, so mix and y1 are kept as rows: sample i of mix
  // in row i % dec1 (the next output's inputs are dec1 on), sample i of y1 in row i % 40.
  // In two calls where the burst's head is looked at first: begin(all of it), then more(as far as is wanted), which
  // goes on from where the one before ended.
  size_t outputs1(size_t nx) const { return nx >= h1.size() ? (nx - h1.size()) / static_cast<size_t>(dec1) + 1 : 0; }
  void begin(Side &s, size_t nx) {
    auto &[mix, y1, y, q1, q2, have_x, have_y1, have_y] = s;
    const size_t d1 = static_cast<size_t>(dec1);
    q1 = nx / d1 + 1, mix.resize(d1 * q1);
    q2 = outputs1(nx) / 40 + 1, y1.resize(40 * q2);
    have_x = have_y1 = have_y = 0;
  }
  // At 5 MS/s the first filter keeps the rate, so both are one of 37 taps, and an output is made alone, four numbers at a time: a
  // seventh of the time on a small ARM core
  void more_5(Side &s, size_t nx) {
    typedef float V __attribute__((vector_size(16)));
    const size_t n1 = outputs1(nx);
    const long last = 13L * kTaps2 - 1, reach = 13L * (static_cast<long>(n1) - 1) - last;
    s.y.resize(n1 && reach >= 0 ? static_cast<size_t>(reach / 40 + 1) : 0);
    for (size_t j = s.have_y; j < s.y.size(); j++) {
      const long t = 40L * static_cast<long>(j) + last;
      const float *h = both_taps[static_cast<size_t>(t % 13)].data(), *p = reinterpret_cast<const float *>(&s.mix[static_cast<size_t>(t / 13 - (kTaps2 - 1))]);
      V a{}, b{};
      for (int k = 0; k < 72; k += 8) {
        V u, v, g, e;
        std::memcpy(&u, p + k, 16), std::memcpy(&v, p + k + 4, 16), std::memcpy(&g, h + k, 16), std::memcpy(&e, h + k + 4, 16);
        a += u * g, b += v * e;
      }
      V u{}, g;
      std::memcpy(&u, p + 72, 8), std::memcpy(&g, h + 72, 16);
      a += u * g, a += b;
      s.y[j] = {a[0] + a[2], a[1] + a[3]};
    }
    s.have_y = s.y.size();
  }
  void more(Side &s, const std::complex<float> *x, size_t nx, double f_off) { // (x, f_off: the same in each call)
    auto &[mix, y1, y, q1, q2, have_x, have_y1, have_y] = s;
    const size_t d1 = static_cast<size_t>(dec1);
    // (the carrier is taken out 256 columns at a time: its turn at the first one, times a table of the turns from there)
    const double step = -2 * kPi * f_off / fs;
    const auto turn = [&](size_t i) { return std::complex<float>(std::polar(1.0, step * static_cast<double>(i))); };
    std::complex<float> tab[256];
    for (size_t j = 0; j < 256; j++)
      tab[j] = turn(j * d1);
    const size_t span = 256 * d1; // (all rows of it before the next: it stays in the cache. One begun is made again)
    for (size_t base = have_x / span * span; base < nx; base += span)
      for (size_t row = 0; row < d1 && base + row < nx; row++) {
        const size_t at = base + row;
        const std::complex<float> w = turn(at);
        std::complex<float> *to = &mix[row * q1 + at / d1];
        const size_t cols = std::min<size_t>(256, (nx - at + d1 - 1) / d1);
        for (size_t j = 0; j < cols; j++)
          to[j] = x[at + j * d1] * (tab[j] * w);
      }
    have_x = nx;
    if (dec1 == 1)
      return more_5(s, nx);
    // y1[i] = sum over k of mix[d1 * i + k] * h1[k]
    const size_t l1 = h1.size(), n1 = outputs1(nx);
    for (size_t i0 = have_y1; i0 < n1; i0 += kRun) {
      const size_t run = std::min(kRun, n1 - i0);
      part.assign(run, {});
      std::complex<float> *acc = part.data();
      for (size_t k = 0; k < l1; k++) {
        const std::complex<float> *p = &mix[k % d1 * q1 + k / d1 + i0];
        const float h = h1[k];
        for (size_t u = 0; u < run; u++)
          acc[u] += p[u] * h;
      }
      for (size_t u = 0; u < run; u++)
        y1[(i0 + u) % 40 * q2 + (i0 + u) / 40] = acc[u];
    }
    have_y1 = n1;
    // y[j] = sum over q of h2[q] * (y1 with 12 zeros between its samples)[40 * j + last - q]: the outputs 13 apart
    // have the same taps, and their inputs are 40 apart
    const long last = 13L * kTaps2 - 1;
    const long reach = 13L * (static_cast<long>(n1) - 1) - last; // (under 0: not one output; the division would round to 0)
    const long count = n1 && reach >= 0 ? reach / 40 + 1 : 0;
    y.resize(count > 0 ? static_cast<size_t>(count) : 0);
    for (size_t c = have_y; c < have_y + 13 && c < y.size(); c++) {
      const long t = 40L * static_cast<long>(c) + last, r = t % 13, i0 = t / 13;
      part.assign((y.size() - c + 12) / 13, {});
      std::complex<float> *acc = part.data();
      for (int k = 0; k < kTaps2; k++) {
        const size_t at = static_cast<size_t>(i0 - k);
        const std::complex<float> *p = &y1[at % 40 * q2 + at / 40];
        const float h = h2[static_cast<size_t>(r + 13 * k)];
        for (size_t m = 0; m < part.size(); m++)
          acc[m] += p[m] * h;
      }
      for (size_t m = 0; m < part.size(); m++)
        y[c + 13 * m] = acc[m];
    }
    have_y = y.size();
  }
  std::vector<float> both; // (nfft)
  void spectrum(const std::vector<std::complex<float>> &of, long at, bool down) {
    std::memset(in, 0, sizeof(fftwf_complex) * static_cast<size_t>(nfft));
    for (int o = 0; o < win; o++) {
      const std::complex<float> s = of[static_cast<size_t>(at + o)], v = (mirror ? std::conj(s) : s) * (down ? up[static_cast<size_t>(o)] : std::conj(up[static_cast<size_t>(o)]));
      in[o][0] = v.real(), in[o][1] = v.imag();
    }
    fftwf_execute(plan);
  }
  // The window of one symbol from y[at], undone with a down-chirp (or, down = true, with an up-chirp)
  bool symbol(long at, bool down, Peak &p) {
    if (at < 0 || static_cast<size_t>(at + win) > side[0].y.size())
      return false;
    if (two) { // (the second antenna's powers wait in `both`)
      spectrum(side[1].y, at, down);
      for (size_t i = 0; i < static_cast<size_t>(nfft); i++)
        both[i] = weigh * (out[i][0] * out[i][0] + out[i][1] * out[i][1]);
    }
    spectrum(side[0].y, at, down);
    // (in stretches, so that the compiler can do four at a time)
    sums.resize(static_cast<size_t>(nfft / 2));
    float *const a = sums.data();
    const float *const u = out[0], *const v = out[nfft / 2];
    if (two)
      for (int i = 0; i < nfft / 2; i++) // the tone or its copy one bandwidth away: the two halves together
        a[i] = std::sqrt(u[2 * i] * u[2 * i] + u[2 * i + 1] * u[2 * i + 1] + both[static_cast<size_t>(i)]) + std::sqrt(v[2 * i] * v[2 * i] + v[2 * i + 1] * v[2 * i + 1] + both[static_cast<size_t>(i + nfft / 2)]);
    else
      for (int i = 0; i < nfft / 2; i++)
        a[i] = std::sqrt(u[2 * i] * u[2 * i] + u[2 * i + 1] * u[2 * i + 1]) + std::sqrt(v[2 * i] * v[2 * i] + v[2 * i + 1] * v[2 * i + 1]);
    double sum = 0;
    float best = -1;
    int where = 0;
    for (int i = 0; i < nfft / 2; i += 8) { // (nfft / 2 is a multiple of 128)
      float part = 0, most = a[i];
      for (int k = i; k < i + 8; k++)
        part += a[k], most = std::max(most, a[k]);
      sum += part;
      if (most > best) {
        best = most;
        for (where = i; a[where] != most;)
          where++;
      }
    }
    p.bin = where / 4.0;
    p.sharp = sum > 0 ? static_cast<double>(best) / sum : 0;
    return true;
  }
  double off(double bin, double from) const { // bin - from, wrapped to -n/2 .. n/2
    double d = std::fmod(bin - from, static_cast<double>(n));
    if (d > n / 2.0)
      d -= n;
    if (d <= -n / 2.0)
      d += n;
    return d;
  }
  // The sync word in the windows of a grid that are there: its window, or -1. seen: those worked out so far; j: how far it has been looked for
  long find(long grid, std::vector<Peak> &seen, size_t &j) {
    const long whole = (static_cast<long>(side[0].y.size()) - grid) / win; // windows in y on this grid
    for (; static_cast<long>(j) + 1 < whole; j++) {
      while (seen.size() < j + 2) { // (a window is worked out when the search comes to it: those past the sync word never)
        Peak p;
        symbol(grid + static_cast<long>(seen.size()) * win, false, p);
        seen.push_back(p);
      }
      const double from = seen[j - 1].bin;
      bool steady = true;
      for (size_t b = 2; b <= 4; b++)
        steady = steady && std::abs(off(seen[j - b].bin, from)) < 1.5;
      if (steady && std::abs(off(seen[j].bin, from + 8)) < 1.5 && std::abs(off(seen[j + 1].bin, from + 16)) < 1.5) // (16 is half way round at SF 5)
        return static_cast<long>(j);
    }
    return -1;
  }
  std::vector<Peak> seen; // the first grid's, while the burst comes in
  size_t seen_to = 4;
  std::vector<float> sums; // (nfft / 2)
  bool mean(long at, int count, double &bin) { // of `count` windows back from `at`: the preamble's value there
    double re = 0, im = 0;
    for (int b = 1; b <= count; b++) {
      Peak p;
      if (!symbol(at - static_cast<long>(b) * win, false, p))
        return false;
      re += std::cos(2 * kPi * p.bin / n), im += std::sin(2 * kPi * p.bin / n);
    }
    bin = std::atan2(im, re) / (2 * kPi) * n;
    return true;
  }
};

Demod::Demod(const Mode &m, double fs) : _d(new Impl) {
  Impl &d = *_d;
  d.m = m, d.fs = fs;
  d.dec1 = static_cast<int>(std::lround(fs / 5e6));
  if (d.dec1 < 1 || std::abs(fs - 5e6 * d.dec1) > 1)
    throw std::invalid_argument("elrs: the sample rate must be a multiple of 5 MS/s");
  d.n = 1 << m.sf, d.win = 2 * d.n, d.nfft = 8 * d.n;
  d.h1 = lowpass(6 * d.dec1, 2.2e6 / fs);       // 5 MS/s: flat to 0.6 MHz, down by 4.4 MHz
  d.h2 = lowpass(13 * kTaps2, 1.0e6 / (5e6 * 13)); // 1.625 MS/s: flat to 0.56 MHz, down by 1.45 MHz
  for (float &v : d.h2)
    v *= 13;
  if (d.dec1 == 1) {
    d.both_taps.assign(13, {});
    for (int r = 0; r < 13; r++)
      for (int q = 0; q < kTaps2; q++)
        for (size_t k = 0; k < d.h1.size(); k++)
          for (size_t two = 0; two < 2; two++)
            d.both_taps[static_cast<size_t>(r)][2 * (static_cast<size_t>(kTaps2 - 1 - q) + k) + two] += d.h2[static_cast<size_t>(r + 13 * q)] * d.h1[k];
  }
  d.both.resize(static_cast<size_t>(d.nfft));
  d.up.resize(static_cast<size_t>(d.win));
  for (int k = 0; k < d.win; k++) {
    const double ph = kPi * (static_cast<double>(k) * k / (4.0 * d.n) - k / 2.0);
    d.up[static_cast<size_t>(k)] = {static_cast<float>(std::cos(ph)), static_cast<float>(std::sin(ph))};
  }
  std::lock_guard<std::mutex> g(fftw_plan_mutex());
  d.in = fftwf_alloc_complex(static_cast<size_t>(d.nfft)), d.out = fftwf_alloc_complex(static_cast<size_t>(d.nfft));
  d.plan = fftwf_plan_dft_1d(d.nfft, d.in, d.out, FFTW_FORWARD, FFTW_ESTIMATE);
}

Demod::~Demod() {
  std::lock_guard<std::mutex> g(fftw_plan_mutex());
  fftwf_destroy_plan(_d->plan);
  fftwf_free(_d->in), fftwf_free(_d->out);
}

bool Demod::run(const std::complex<float> *x, size_t n, double f_off_hz, std::vector<int> &syms, Info *info, size_t head) {
  return run(x, nullptr, 1, n, f_off_hz, syms, info, head);
}

bool Demod::run(const std::complex<float> *x, const std::complex<float> *z, float weigh, size_t n, double f_off_hz, std::vector<int> &syms, Info *info, size_t head) {
  open(n, f_off_hz, head);
  Impl &d = *_d;
  d.two = z != nullptr, d.weigh = weigh;
  if (z)
    d.begin(d.side[1], n);
  return go_on(x, z, n, syms, info) == Step::Read;
}

void Demod::open(size_t n, double f_off_hz, size_t head, Way way) {
  Impl &d = *_d;
  d.n_all = n, d.head = head > 0 && head < n ? head : n, d.f_off = f_off_hz;
  d.two = false, d.weigh = 1, d.stage = Impl::Find, d.way = way, d.seen.clear(), d.seen_to = 4, d.beat = 0;
  d.begin(d.side[0], n);
}

Demod::Step Demod::go_on(const std::complex<float> *x, size_t have, std::vector<int> &syms, Info *info) { return go_on(x, nullptr, have, syms, info); }

Demod::Step Demod::go_on(const std::complex<float> *x, const std::complex<float> *z, size_t have, std::vector<int> &syms, Info *info) {
  Impl &d = *_d;
  const Mode &m = d.m;
  have = std::min(have, d.n_all);
  const auto more = [&](size_t upto) {
    d.more(d.side[0], x, upto, d.f_off);
    if (z)
      d.more(d.side[1], z, upto, d.f_off);
  };
  const Step wait = have < d.n_all ? Step::More : Step::No; // for what is not there yet
  if (d.stage == Impl::Find) {
    if (have < d.head && d.way == Way::Any)
      return Step::More;
    more(std::min(have, d.head));
    // 1. On any grid the preamble reads one steady value, and the sync word 8 and 16 above it, in the windows
    //    that hold more than half of each; on a grid half a symbol off both halves tie, so two grids are tried.
    //    An ExpressLRS link whose UID ends in an even byte has all of its chirps mirrored ("InvertIQ"; what the SX1280 calls
    //    normal). The channel is at 0 Hz here, so such a burst is the complex conjugate of the other kind: looked for second.
    d.mirror = d.way == Way::Mirrored;
    long grid = 0, sync = d.find(0, d.seen, d.seen_to);
    if (sync < 0 && have < d.head)
      return Step::More;
    for (int look = 1; look < (d.way == Way::Any ? 4 : 2) && sync < 0; look++) {
      d.mirror = d.way == Way::Any ? look >= 2 : d.mirror;
      grid = static_cast<long>(look & 1) * d.n;
      std::vector<Impl::Peak> seen;
      size_t to = 4;
      sync = d.find(grid, seen, to);
    }
    if (sync < 0)
      return Step::No;
    d.coarse = grid + sync * d.win; // within half a symbol of the sync word's start
    d.stage = Impl::Place;
  }
  if (have > d.side[0].have_x)
    more(have);
  const long there = static_cast<long>(d.side[0].y.size());
  // At some places a mirrored burst looks like one of the usual way at first, and only here it shows that it is none: so the other
  // way is tried too. Its chirps are the sharper ones then; when they are not, it is a usual burst from a channel nearby.
  const auto other = [&](double sharp) {
    if (d.way != Way::Any || d.mirror)
      return Step::No;
    d.way = Way::Mirrored, d.stage = Impl::Find, d.seen.clear(), d.seen_to = 4, d.beat = sharp;
    return go_on(x, z, have, syms, info);
  };
  if (d.stage == Impl::Place) {
    const long coarse = d.coarse;
    if (wait == Step::More && there < coarse + 5 * d.win) // (as far as the windows below can lie)
      return wait;
    // 2. How late that is: preamble value = offset + lateness, down-chirp value = offset - lateness (in chips).
    //    One of the two windows after the sync word lies wholly in the 2.25 down-chirps: the sharper one.
    double &p0 = d.p0, &cfo = d.cfo;
    Impl::Peak d2, d3;
    if (!d.mean(coarse, 4, p0) || !d.symbol(coarse + 2 * d.win, true, d2) || !d.symbol(coarse + 3 * d.win, true, d3))
      return other(0);
    const double dn = d2.sharp > d3.sharp ? d2.bin : d3.bin;
    double late = d.off(p0, dn) / 2;                        // or half a symbol from it
    if (std::abs(d.off(p0 - late, 0)) > d.n / 4.0)          // the carrier offset that goes with it: take the small one
      late += late > 0 ? -d.n / 2.0 : d.n / 2.0;
    long &start = d.start;
    start = coarse - std::lround(2 * late);            // the sync word's first sample, or a symbol from it:
    // 3. Check it there (lateness is known to a whole symbol only when the coarse window held more than half of
    //    the sync word's first symbol; near a tie it may be the one before or after), then read the payload
    //    after the sync word, the 2.25 down-chirps and the fine symbols
    Impl::Peak s1, s2;
    for (int tries = 0;; tries++) {
      if (!d.mean(start, 4, p0) || !d.symbol(start, false, s1) || !d.symbol(start + d.win, false, s2))
        return other(0);
      cfo = (d.mirror ? -1 : 1) * d.off(p0, 0) * kBw / d.n;
      const auto is = [&](const Impl::Peak &s, double v, double by) { return std::abs(d.off(s.bin, p0 + v)) < by; };
      if (is(s1, 8, 1.5) && is(s2, 16, 1.5))
        break;
      if (tries == 1)
        return other(s1.sharp + s2.sharp);
      if (is(s1, 0, 1.5) && is(s2, 8, 1.5))
        start += d.win;
      else if (is(s1, 15, 3)) // (16, or down to 14: the mean then has the sync word's first symbol in it)
        start -= d.win;
      else
        return other(s1.sharp + s2.sharp);
    }
    if (std::abs(cfo) > kMaxCfo)
      return other(s1.sharp + s2.sharp);
    if (s1.sharp + s2.sharp <= d.beat)
      return Step::No;
    d.first = start + (2 + m.fine_syms) * d.win + (9 * d.win) / 4;
    d.next = 0, d.worst = 1, d.stage = Impl::Read;
  }
  syms.resize(static_cast<size_t>(m.payload_syms));
  for (; d.next < m.payload_syms; d.next++) {
    Impl::Peak p;
    const long at = d.first + static_cast<long>(d.next) * d.win;
    if (at + d.win > there)
      return wait;
    if (!d.symbol(at, false, p))
      return Step::No;
    syms[static_cast<size_t>(d.next)] = ((static_cast<int>(std::lround(d.off(p.bin, d.p0))) % d.n) + d.n) % d.n;
    d.worst = std::min(d.worst, p.sharp);
  }
  if (info) {
    // y[j] sits at x[(40 * j + (13 * kTaps2 - 1) / 2) / 13 * dec1 + (h1.size() - 1) / 2], the filters' delays undone
    const double j = static_cast<double>(d.start - static_cast<long>(m.preamble) * d.win);
    info->first_sample = ((40 * j + (13 * kTaps2 - 1) / 2.0) / 13) * d.dec1 + (static_cast<double>(d.h1.size()) - 1) / 2;
    info->cfo_hz = d.cfo;
    info->sharp = static_cast<float>(d.worst);
    info->mirrored = d.mirror;
  }
  return Step::Read;
}

// ---- a span to packets ------------------------------------------------------------------------------------------
namespace {
constexpr size_t kRing = 1u << 20; // samples kept: 13 ms at 80 MS/s (the longest burst is 10.8)
constexpr int kEvery = 2;          // every 2nd block is looked at: half the work, and a packet still has 65 or more of
                                   // them (kBridge, the floor's steps and the blocks before a burst are set for this)
constexpr int kBridge = 5;         // blocks a burst may dip for (128 us)
constexpr float kOver = 8;         // a channel is on from 9 dB over its floor ...
constexpr float kNarrow = 4;       // ... and 6 dB over the channels 2 MHz away
// Weak packets (Scanner::Impl::follow)
constexpr uint64_t kPast = 512;    // blocks looked at whose powers are kept, 26 ms
constexpr int kQuiet = 16;         // ... that are summed for a channel's noise
constexpr double kBlockDev = 0.3;  // a block's power in a channel, noise alone: its deviation as a share of its mean
constexpr double kStands = 3.5;    // a channel is tried from so many deviations of the sum over a packet
constexpr int kTries = 3;          // channels tried a packet
constexpr float kFirm = 32;        // a run this much over the floor (15 dB) has no breaks: where it begins and ends is right
constexpr double kVain = 2;        // of the time: so much of it may be tried in vain, all links together (more would cost strong packets)
constexpr double kForget = 60;     // s without a packet, then a link is not followed any more
} // namespace

struct Scanner::Impl {
  double fs = 0, centre = 0;
  int expected = -1, expected_too = -1; // expect()
  int blk = 0; // samples a block (25.6 us)
  std::vector<std::complex<float>> ring, ring_z; // (ring_z: the second antenna's; empty: there is none)
  float weigh = 1;                              // its power times this has the first one's noise
  uint64_t fed = 0, blocks = 0; // samples fed; the next block to look at (block b is samples [b * blk, (b + 1) * blk))
  double t_end = 0, utc_end = 0;
  std::vector<float> win;
  fftwf_complex *in = nullptr, *out = nullptr;
  fftwf_plan plan = nullptr;
  struct Chan {
    double mhz = 0, off_hz = 0;
    int k0 = 0, k1 = 0; // its FFT bins, k0 .. k1 (to be taken modulo blk)
    float p = 0, floor = 0;
    float pa = 0, pz = 0, floor_a = 0, floor_z = 0; // (with two antennas: each one's)
    bool on = false;
    uint64_t first = 0, last = 0;
    double sum = 0, sum_a = 0, sum_z = 0;
    std::vector<float> past; // its powers in the last kPast blocks looked at
    double quiet = 0;        // its noise: the mean power of a block
    uint64_t run_first = 1, run_last = 0; // its last run that was over, or weak packet
    bool run_read = false, run_firm = false; // ... was a packet; stood out well (kFirm)
    bool firm() const { return sum > kFirm * floor * static_cast<double>((last - first) / kEvery + 1); } // (its run)
    int quiets = 0, run = 0; // (run: sums in a row that were over it, or under it: negative)
    Packet sticks; // the last stick packet on it
  };
  std::vector<Chan> ch;
  std::vector<std::unique_ptr<Demod>> demod; // one a mode (kModes' order)
  struct Seen {
    uint16_t seed;
    int n;
    uint64_t last;
    bool sticks; // it reads as a stick packet's
  };
  std::vector<Seen> seen;
  // The links a sync packet has named (kept: a link that comes back is known at once)
  struct Link {
    uint16_t seed;
    int ota;
    int tlm;     // the receiver answers in every tlm-th packet's place (1: never)
    int counter; // version 4: the packet counter at time t, and the rate it counts at
    double t;
    int rate_hz;
    bool sure = true; // (one that wide() has found only once: not yet)
    bool guess = false; // wide() found it, no sync packet has named it
  };
  std::vector<Link> links;
  // The links whose next packet is looked for (positions: samples since reset, those lost counted)
  struct Track {
    uint16_t seed;
    size_t mode;
    double at, period;         // where its last slot began, and from one to the next
    double from, slots;        // for the period: a packet's place, and the slots since
    double heard;              // where its last packet began
    double mhz = 0;            // on which channel
    double reply = 0;          // where the receiver's answers begin in their slots (MEASURED: 0.22 ms before, at 250 Hz); 0: not known
    long slot = 0;             // `at`'s number
    // The transmitter, close to its pilot, and the receiver, in the quad, are not heard alike: each one's last packet
    struct End {
      long slot = 0;
      double power = 0; // (0: none so far)
    } sticks, answer;
    double base = 0; // the time that `period` was measured over
    long every = 0; // the receiver answers in each every-th slot, as far as is known (0: not)
  };
  std::vector<Track> tracks;
  double credit = 0; // samples' worth of packets that may still be tried in vain (follow)
  int64_t lost = 0;
  uint64_t whole_from = 0; // (lost:) samples lost since reset; the ring holds none from before a hole (whole_from: as fed)
  // Where a packet read from s0 on begins (it can have begun before that, unseen)
  uint64_t began(uint64_t s0, const Demod::Info &info) const {
    const double in = info.first_sample / (fs < 5e6 ? 2 : 1);
    return in < 0 ? s0 - std::min(s0, static_cast<uint64_t>(-in)) : s0 + static_cast<uint64_t>(in);
  }
  void heard(const Packet &pk, size_t mode, double at, double power);
  void quiet(Chan &c, uint64_t look);
  void follow(std::vector<Packet> &found);
  bool weak(Chan &c, const Track &t, double at, double power, std::vector<Packet> &found);
  bool named(Packet &pk, Packet &before); // finds its link: the packet's seed, type and version; before: its channel's last
  void sync(const Packet &pk); // a sync packet's link into links
  void wide(const Packet &pk, const Packet &before); // ... that of two stick packets of one hop, "wide" switches
  void add(const Link &l);
  // Bursts as short as FLRC's, a second's at a time (unread): how many began in each 20th of a ms (of ten), and on each channel
  struct Beat {
    double from = 0; // (a position)
    int all = 0, at[200] = {0}, on[80] = {0};
  } beat;
  int beats = 0; // seconds in a row that looked like such a link
  void short_burst(const Chan &c, double at);
  void short_done(double now);
  uint64_t missed[sizeof kModes / sizeof kModes[0]] = {0};
  unsigned vain[sizeof kModes / sizeof kModes[0]] = {0}; // bursts in a row that were none of the mode's
  // Runs that ended in the last few blocks. One that gave no packet counts as missed unless a much stronger one
  // that did decode ran at the same time: then it is that burst's image in the receiver (its mirror about the
  // centre, a product of a strong signal), which nobody sent.
  struct Done {
    uint64_t first, last;
    double p;
    size_t mode;
    bool ok;
  };
  std::vector<Done> done;
  struct Wait {
    size_t i, of;
    uint64_t until;
  };
  std::vector<Wait> waits;
  std::vector<std::pair<double, size_t>> over; // (block: the runs that ended in it, power and channel)
  std::vector<std::complex<float>> burst;
  std::vector<std::complex<float>> burst_z;
  // ... of a ring from s0 on, in a row (in `into` where they do not lie so)
  static const std::complex<float> *samples(const std::vector<std::complex<float>> &of, uint64_t s0, size_t len, size_t up, std::vector<std::complex<float>> &into);
  enum Ears { First, Second, Both };
  bool read(size_t mode, uint64_t s0, uint64_t s1, Ears ears, const Chan &c, size_t head, Packet &pk, Demod::Info &info);
  std::vector<int> syms;

  void release() {
    std::lock_guard<std::mutex> g(fftw_plan_mutex());
    if (plan)
      fftwf_destroy_plan(plan);
    if (in)
      fftwf_free(in);
    if (out)
      fftwf_free(out);
    plan = nullptr, in = out = nullptr;
  }
  void block(std::vector<Packet> &found, const std::complex<float> *x, const std::complex<float> *z);
  void ended(Chan &c, std::vector<Packet> &found);
};

Scanner::Scanner() : _d(new Impl) {}
Scanner::~Scanner() { _d->release(); }
uint64_t Scanner::missed(int rate_hz) const {
  for (size_t i = 0; i < sizeof kModes / sizeof kModes[0]; i++)
    if (kModes[i].rate_hz == rate_hz)
      return _d->missed[i];
  return 0;
}
void Scanner::gap(uint64_t lost) {
  for (Impl::Chan &c : _d->ch)
    c.on = false;
  _d->waits.clear();
  // (the next block starts at the next sample fed: what is left of a block before the hole is skipped)
  const uint64_t b = static_cast<uint64_t>(_d->blk);
  if (b)
    _d->lost += static_cast<int64_t>(lost + _d->fed), _d->fed = (_d->fed + b - 1) / b * b, _d->lost -= static_cast<int64_t>(_d->fed), _d->blocks = _d->fed / b, _d->whole_from = _d->fed;
  if (!lost) // (positions from before it say nothing about those after it)
    _d->tracks.clear(), _d->beats = 0, _d->beat = {}, _d->beat.from = static_cast<double>(_d->fed) + static_cast<double>(_d->lost);
}
bool Scanner::unread() const { return _d->beats >= 2; }
int Scanner::channels() const { return static_cast<int>(_d->ch.size()); }

void Scanner::expect(uint16_t seed, int other) { _d->expected = seed, _d->expected_too = other; }

void Scanner::reset(double fs, double centre_hz) {
  Impl &d = *_d;
  const bool same = fs == d.fs;
  d.fs = fs, d.centre = centre_hz;
  d.fed = d.blocks = d.lost = d.whole_from = 0;
  d.tracks.clear();
  d.beat = {}, d.beats = 0, d.credit = 0;
  d.seen.clear();
  d.links.clear();
  d.ch.clear();
  d.done.clear();
  d.ring_z.clear(), d.weigh = 1;
  d.waits.clear();
  if (!same) {
    d.release();
    d.demod.clear();
    d.blk = 0;
    for (int b = 64; b <= 2048; b *= 2) // 2.5, 5, 10, 20, 40, 80 MS/s
      if (std::abs(fs - b / 25.6e-6) < 1e3)
        d.blk = b;
    if (!d.blk)
      return;
    d.ring.assign(kRing, {});
    d.win.resize(static_cast<size_t>(d.blk));
    for (int i = 0; i < d.blk; i++)
      d.win[static_cast<size_t>(i)] = static_cast<float>(0.5 - 0.5 * std::cos(2 * kPi * i / d.blk));
    {
      std::lock_guard<std::mutex> g(fftw_plan_mutex());
      d.in = fftwf_alloc_complex(static_cast<size_t>(d.blk)), d.out = fftwf_alloc_complex(static_cast<size_t>(d.blk));
      d.plan = fftwf_plan_dft_1d(d.blk, d.in, d.out, FFTW_FORWARD, FFTW_ESTIMATE);
    }
    for (const Mode &m : kModes)
      d.demod.push_back(std::make_unique<Demod>(m, std::max(fs, 5e6))); // (2.5 MS/s: ended makes it 5)
  }
  if (!d.blk)
    return;
  for (int k = 0; k < 80; k++) { // the 2.4 GHz band's channels, those inside the span (+-0.4 MHz, 1 kHz forgiven)
    Impl::Chan c;
    c.mhz = 2400.4 + k;
    c.off_hz = c.mhz * 1e6 - centre_hz;
    if (std::abs(c.off_hz) > fs / 2 - 0.4e6 + 1e3)
      continue;
    c.k0 = static_cast<int>(std::lround((c.off_hz - 0.4e6) / fs * d.blk));
    c.k1 = static_cast<int>(std::lround((c.off_hz + 0.4e6) / fs * d.blk));
    c.past.assign(kPast, 0);
    d.ch.push_back(c);
  }
}

// Into the ring, past the caches where the processor can: what is written is read again only where a burst is demodulated, and
// until then it would only push other data out (a block is looked at in the caller's samples: block)
static void keep(std::complex<float> *to, const std::complex<float> *from, size_t n) {
#if defined(__SSE2__)
  size_t i = 0;
  if (reinterpret_cast<uintptr_t>(to) % 16 && n)
    to[i] = from[i], i++;
  if (reinterpret_cast<uintptr_t>(to + i) % 16 == 0) {
    for (; i + 2 <= n; i += 2)
      _mm_stream_ps(reinterpret_cast<float *>(to + i), _mm_loadu_ps(reinterpret_cast<const float *>(from + i)));
    _mm_sfence();
  }
  std::memcpy(static_cast<void *>(to + i), from + i, (n - i) * sizeof *to);
#else
  std::memcpy(static_cast<void *>(to), from, n * sizeof *to);
#endif
}

void Scanner::feed(const std::complex<float> *x, size_t n, double t_end, double utc_end, std::vector<Packet> &out, const std::complex<float> *z) {
  Impl &d = *_d;
  if (!d.blk || d.ch.empty())
    return;
  d.t_end = t_end, d.utc_end = utc_end;
  if (z && d.ring_z.empty())
    d.ring_z.assign(kRing, {});
  for (size_t i = 0; i < n;) { // into the ring
    const size_t at = static_cast<size_t>(d.fed % kRing), take = std::min(n - i, kRing - at);
    keep(&d.ring[at], x + i, take);
    if (z)
      keep(&d.ring_z[at], z + i, take);
    i += take, d.fed += take;
  }
  while ((d.blocks + 1) * static_cast<uint64_t>(d.blk) <= d.fed) {
    const uint64_t b0 = d.blocks * static_cast<uint64_t>(d.blk), fed0 = d.fed - n; // (a block wholly in x: there, which is in the cache)
    d.block(out, b0 >= fed0 ? x + (b0 - fed0) : nullptr, z && b0 >= fed0 ? z + (b0 - fed0) : nullptr);
    d.blocks += kEvery;
  }
}

// The floor: the level 1 block in 5 is under (a burst of 10 ms lifts it by under 1 dB)
static void settle(float &floor, float p) {
  if (floor <= 0)
    floor = p;
  else
    floor *= p > floor ? 1.0008f : 0.9968f;
}

void Scanner::Impl::block(std::vector<Packet> &found, const std::complex<float> *x_, const std::complex<float> *z_) {
  // (kRing is a multiple of blk: a block never wraps)
  const size_t from = static_cast<size_t>(blocks * static_cast<uint64_t>(blk) % kRing);
  const auto powers = [&](const std::complex<float> *x, float Chan::*to) {
    for (int i = 0; i < blk; i++) {
      in[i][0] = x[i].real() * win[static_cast<size_t>(i)];
      in[i][1] = x[i].imag() * win[static_cast<size_t>(i)];
    }
    fftwf_execute(plan);
    for (Chan &c : ch) {
      float p = 0;
      for (int k = c.k0; k <= c.k1; k++) {
        const int i = k < 0 ? k + blk : k; // (a channel inside the span: k0 and k1 are within blk / 2 of 0)
        p += out[i][0] * out[i][0] + out[i][1] * out[i][1];
      }
      c.*to = p;
    }
  };
  if (ring_z.empty()) {
    powers(x_ ? x_ : &ring[from], &Chan::p);
  } else {
    powers(x_ ? x_ : &ring[from], &Chan::pa), powers(z_ ? z_ : &ring_z[from], &Chan::pz);
    float all_a = 0, all_z = 0;
    for (Chan &c : ch) {
      settle(c.floor_a, c.pa), settle(c.floor_z, c.pz);
      all_a += c.floor_a, all_z += c.floor_z;
    }
    weigh = all_z > 0 ? std::clamp(all_a / all_z, 1e-3f, 1e3f) : 1;
    for (Chan &c : ch)
      c.pz *= weigh, c.p = c.pa + c.pz;
  }
  // (the floors in a loop of their own: a floor's branch waits for its sum, and on a wrong guess the CPU throws
  // away the next channels' sums, which it has begun by then)
  for (Chan &c : ch) {
    settle(c.floor, c.p);
  }
  const uint64_t look = blocks / kEvery;
  for (Chan &c : ch) {
    c.past[look % kPast] = c.p;
    if (look % kQuiet == kQuiet - 1)
      quiet(c, look);
  }
  const size_t n = ch.size();
  for (size_t i = 0; i < n; i++) {
    Chan &c = ch[i];
    bool hot = c.p > kOver * c.floor;
    if (hot) { // the strongest of its neighbours, and narrow: over what is 2 MHz to either side (a 2.5 MHz span has none)
      hot = (i == 0 || c.p >= ch[i - 1].p) && (i + 1 >= n || c.p > ch[i + 1].p);
      float side = 0;
      int sides = 0;
      if (i >= 2)
        side += ch[i - 2].p, sides++;
      if (i + 2 < n)
        side += ch[i + 2].p, sides++;
      hot = hot && c.p * static_cast<float>(sides) >= kNarrow * side;
    }
    if (hot) {
      if (!c.on)
        c.on = true, c.first = blocks, c.sum = c.sum_a = c.sum_z = 0;
      c.last = blocks;
      c.sum += c.p, c.sum_a += c.pa, c.sum_z += c.pz;
    } else if (c.on && blocks - c.last > kBridge) {
      c.on = false;
      size_t of = n; // (a much stronger one that began with it goes on: it may be that one's image, and waits for it)
      for (size_t k = 0; k < n; k++)
        if (const Chan &o = ch[k]; o.on && o.sum > 4 * c.sum && std::max(o.first, c.first) - std::min(o.first, c.first) <= 8)
          of = k;
      if (of < n)
        waits.push_back({i, of, blocks + 16});
      else
        over.push_back({c.sum, i});
    }
  }
  std::erase_if(waits, [&](const Wait &w) {
    if (ch[w.of].on && blocks < w.until && !ch[w.i].on)
      return false;
    if (!ch[w.i].on) // (else its next burst has begun, and what is known of this one is gone)
      over.push_back({ch[w.i].sum, w.i});
    return true;
  });
  // (the strongest first: a packet's images on other channels end with it, can be read too, and would be taken for it)
  if (over.size() > 1)
    std::sort(over.rbegin(), over.rend());
  for (const auto &[power, i] : over)
    ended(ch[i], found);
  over.clear();
  follow(found);
  if (const double now = static_cast<double>(blocks * static_cast<uint64_t>(blk) + static_cast<uint64_t>(lost)); now - beat.from >= fs)
    short_done(now);
  for (size_t i = 0; i < done.size();) {
    const Done &e = done[i];
    if (blocks < e.last + 16) {
      i++;
      continue;
    }
    if (!e.ok) {
      bool image = false;
      for (const Done &o : done)
        image = image || (o.ok && o.p > 4 * e.p && o.first < e.first + 8 && e.first < o.first + 8 && o.last < e.last + 8 && e.last < o.last + 8);
      if (!image && ch.size() > 2) // (2.5 MHz: no channel to compare with, so most are no burst of this channel's)
        missed[e.mode]++;
    } else if (blocks < e.last + 64) { // (kept a little longer: an image's run may end later than its burst's)
      i++;
      continue;
    }
    done.erase(done.begin() + static_cast<long>(i));
  }
}

// A sync packet: hop index, counter, [3: switch mode 1 bit, telemetry ratio 3, rate 4; UID 3] [4: rate; the same byte],
// UID 4, UID 5 (its low 6 bits changed by the model match). The seed is UID 4 and 5 with the version in it.
void Scanner::Impl::sync(const Packet &pk) {
  const uint8_t *b = pk.bytes;
  for (const int ota : {3, 4}) {
    const int uid = pk.seed ^ (ota == 3 ? ota : ota << 8);
    if ((uid >> 8) != (b[5] & 0x3F) || ((uid ^ b[6]) & 0xC0))
      continue;
    const int ratio = (b[ota == 3 ? 3 : 4] >> 1) & 7; // 0: none, 1: 1 in 128, .. 7: 1 in 2
    const Link l{pk.seed, ota, ratio ? 1 << (8 - ratio) : 1, b[2], pk.t, pk.rate_hz};
    return add(l);
  }
}

void Scanner::Impl::add(const Link &l) {
  if (l.ota == 3 && !l.guess) // (what wide() took for others are this one's)
    std::erase_if(links, [&](const Link &o) { return o.guess && o.seed != l.seed && !((o.seed ^ l.seed) & ~0x700); });
  const auto had = std::find_if(links.begin(), links.end(), [&](const Link &o) { return o.seed == l.seed; });
  if (had != links.end())
    *had = l;
  else if (links.push_back(l); links.size() > 64)
    links.erase(links.begin());
}

// Two packets of one hop, their places p and p + n apart by n packets' time: how their seeds differ tells p (each pair of
// places its own way), and so the link's seed. It counts once found twice in 7 s: a wrong decode can look so too.
// In a folded band two of neighbouring hops can come on one channel, and give a wrong seed (at 50 Hz often): so not once
// a sync packet has named the link
void Scanner::Impl::wide(const Packet &pk, const Packet &before) {
  const double apart = (pk.t - before.t) * pk.rate_hz;
  const Mode &m = *mode_for(pk.rate_hz);
  const int n = static_cast<int>(std::lround(apart)), hop = m.hop_every;
  if (m.bytes == kBytes && pk.rate_hz == before.rate_hz && n >= 1 && std::abs(apart - n) < 0.2)
    for (int p = 1; p + n <= hop; p++)
      if ((pk.seed ^ before.seed) == (p ^ (p + n)) << 8) {
        const uint16_t seed = static_cast<uint16_t>(before.seed ^ p << 8);
        if (std::any_of(links.begin(), links.end(), [&](const Link &l) { return l.ota == 3 && !l.guess && !((l.seed ^ seed) & ~0x700); }))
          return;
        const auto had = std::find_if(links.begin(), links.end(), [&](const Link &l) { return l.seed == seed; });
        if (had == links.end())
          add({seed, 3, 1, 0, pk.t, pk.rate_hz, false, true});
        else if (!had->sure)
          had->sure = pk.t - had->t < 7, had->t = pk.t;
      }
}

bool Scanner::Impl::named(Packet &pk, Packet &before) {
  if (pk.type == kSync)
    sync(pk);
  else if (pk.type == kSticks)
    wide(pk, before), before = pk;
  for (const Link &l : links) // (its own seed first: another's "wide" packet could read so too)
    if (l.sure && l.ota == 3 && l.seed == pk.seed)
      return pk.ota = 3, true;
  for (Link &l : links) {
    const int d = pk.seed ^ l.seed;
    if (l.ota == 3) {
      if (!l.sure || !(pk.type == kSticks && mode_for(pk.rate_hz)->bytes == kBytes && !(d & 0xFF) && d >> 8 <= mode_for(pk.rate_hz)->hop_every)) // ("wide" switches)
        continue;
    } else if (pk.type != kSync) {
      if (d > 0xFF || pk.rate_hz != l.rate_hz)
        continue;
      const int due = l.counter + static_cast<int>(std::lround((pk.t - l.t) * l.rate_hz)), off = static_cast<int8_t>(d - due);
      if (std::abs(off) > 1) // (1: the clock may be some milliseconds off)
        continue;
      l.counter = d, l.t = pk.t;
      // (the receiver answers in some of the even places, in version 4 with types 0, link statistics, and 1, data. How
      // often is as old as the last sync packet: so only an odd place's are sure to be sticks)
      if (d % 2 == 0)
        pk.type = l.tlm > 1 && d % l.tlm == 0 && mode_for(pk.rate_hz)->bytes == kBytes ? kTelemetry : kData;
    } else if (d) {
      continue;
    }
    pk.seed = l.seed, pk.ota = l.ota;
    return true;
  }
  return false;
}

const std::complex<float> *Scanner::Impl::samples(const std::vector<std::complex<float>> &of, uint64_t s0, size_t len, size_t up, std::vector<std::complex<float>> &into) {
  const size_t from = static_cast<size_t>(s0 % kRing);
  if (up == 1 && from + len <= kRing)
    return &of[from]; // (where it lies in the ring, or a copy when it goes round the end)
  into.assign(up * len, {});
  for (size_t i = 0; i < len; i++)
    into[up * i] = of[(from + i) % kRing];
  return into.data();
}

// The samples s0 .. s1 as a packet of the mode. head: in how many of them the sync word is looked for (Demod)
bool Scanner::Impl::read(size_t mode, uint64_t s0, uint64_t s1, Ears ears, const Chan &c, size_t head, Packet &pk, Demod::Info &info) {
  const Mode &m = kModes[mode];
  const size_t len = static_cast<size_t>(s1 - s0), up = fs < 5e6 ? 2 : 1; // 2.5 MS/s: a zero after each sample makes it 5 (the
  // demodulator's filters take out the copy of the signal that puts 2.5 MHz away)
  const std::complex<float> *x = samples(ears == Second ? ring_z : ring, s0, len, up, burst);
  const std::complex<float> *z = ears == Both ? samples(ring_z, s0, len, up, burst_z) : nullptr;
  uint8_t raw[kFullBytes];
  if (!demod[mode]->run(x, z, weigh, up * len, c.off_hz, syms, &info, up * head) || !bytes_from_symbols(syms.data(), m, raw))
    return false;
  if (m.bytes == kFullBytes)
    std::memcpy(pk.full, raw, kFullBytes), pk.seed = from_full(raw, pk.bytes);
  else
    std::memcpy(pk.bytes, raw, kBytes), pk.seed = seed_of(raw);
  pk.type = packet_type(pk.bytes);
  pk.rate_hz = m.rate_hz;
  pk.mhz = c.mhz, pk.cfo_hz = info.cfo_hz;
  return true;
}

void Scanner::Impl::ended(Chan &c, std::vector<Packet> &found) {
  const uint64_t nblk = c.last - c.first + 1;
  const double dur = static_cast<double>(nblk) * blk / fs;
  c.run_first = c.first, c.run_last = c.last, c.run_read = false, c.run_firm = c.firm();
  if (dur > 0.28e-3 && dur < 0.48e-3)
    short_burst(c, static_cast<double>(c.first * static_cast<uint64_t>(blk) + static_cast<uint64_t>(lost)));
  for (size_t mi = 0; mi < demod.size(); mi++) {
    const Mode &m = kModes[mi];
    if (std::abs(dur - m.burst_s()) > 0.12 * m.burst_s())
      continue;
    // the burst with four blocks before it (it may have begun in one not looked at) and what has come since
    const uint64_t s0 = c.first >= 4 ? (c.first - 4) * static_cast<uint64_t>(blk) : 0, s1 = (blocks + 1) * static_cast<uint64_t>(blk);
    if (fed - s0 > kRing)
      break;
    if (m.sf == 5 && ++vain[mi] > 50 && vain[mi] % 4) { // (as short as many of Wi-Fi's: while there are only those, one in 4)
      missed[mi]++;
      return;
    }
    // (the blocks before it, the preamble, the sync word and three symbols: the filters' and a late start)
    const size_t head = static_cast<size_t>((m.preamble + 5) * m.symbol_s() * fs) + 6 * static_cast<size_t>(blk);
    Demod::Info info;
    Packet pk;
    const double p = c.sum / static_cast<double>((c.last - c.first) / kEvery + 1);
    const bool ok = read(mi, s0, s1, !ring_z.empty() && c.sum_z > c.sum_a ? Second : First, c, head, pk, info);
    done.push_back({c.first, c.last, p, mi, ok});
    c.run_read = ok;
    if (!ok)
      return;
    vain[mi] = 0;
    const uint64_t at = began(s0, info);
    const double back = static_cast<double>(fed - at) / fs;
    pk.t = t_end - back, pk.t_utc = utc_end - back;
    const bool known = named(pk, c.sticks);
    // a link from its third packet; after 7 s without one it starts again (a stray decode has a seed of its own; on 2 of
    // the 80 channels a 50 Hz link can be silent for some seconds)
    Seen *sn = nullptr;
    bool family = false; // stick packets of "links" that differ as one's do (see Scanner): its sync packet will tell
    const bool sticks = pk.type == kSticks;
    // (a packet's weaker copy on another channel can begin a little before the one taken last)
    const auto since = [at](const Seen &e) { return at > e.last ? static_cast<double>(at - e.last) : 0; };
    for (Seen &e : seen) {
      const int d = e.seed ^ pk.seed;
      if (!d)
        sn = &e;
      else if (!known && sticks && e.sticks && e.n > 1 && (!(d & ~0x700) || !(d & ~0xFF)) && since(e) < 7 * fs)
        family = true;
    }
    if (!sn) {
      if (seen.size() >= 64)
        seen.erase(std::min_element(seen.begin(), seen.end(), [](const Seen &a, const Seen &b) { return a.last < b.last; }));
      seen.push_back({pk.seed, 0, at, sticks});
      sn = &seen.back();
    }
    if (since(*sn) > 7 * fs)
      sn->n = 0;
    sn->n = std::min(sn->n + 1, 3);
    sn->last = std::max(sn->last, at), sn->sticks = sticks && !known;
    if ((sn->n < 3 || family) && pk.seed != expected && pk.seed != expected_too) {
      missed[mi]++;
      return;
    }
    for (const Track &t : tracks) // (follow() had it, as its run went on after it; or its copy on another channel)
      if (t.seed == pk.seed && t.mode == mi && std::abs(static_cast<double>(at + lost) - t.heard) < 0.3 * t.period)
        return;
    pk.dur_us = dur * 1e6;
    pk.db = static_cast<float>(10 * std::log10(std::max(p / c.floor, 1e-9)));
    found.push_back(pk);
    heard(pk, mi, static_cast<double>(at + lost), p);
    return;
  }
}

void Scanner::Impl::short_burst(const Chan &c, double at) {
  const double ms = at / fs * 1e3;
  beat.all++, beat.at[static_cast<int>(std::fmod(ms, 10) * 20) % 200]++, beat.on[static_cast<int>(std::lround(c.mhz - 2400.4)) % 80]++;
}

// 80 bursts in the second or more (an F500 link in a quarter of the band has 125), 7 in 10 of them within 0.15 ms of the beat, on
// 6 channels or more, none with over a third. Bluetooth's slots of 0.625 ms begin at 4 or 8 places of the ms; its LE audio keeps
// to the beat, but comes each 10 ms: at one or two places of those, where F500 has 5
void Scanner::Impl::short_done(double now) {
  int most = 0, place = 0, used = 0, busiest = 0;
  for (int i = 0; i < 20; i++) {
    int all = 0, top = 0;
    for (int ms = 0; ms < 10; ms++) {
      const int k = 20 * ms + i, n = beat.at[k] + beat.at[(k + 1) % 200] + beat.at[(k + 2) % 200];
      all += n, top = std::max(top, n);
    }
    if (all > most)
      most = all, place = top;
  }
  for (const int n : beat.on)
    used += n > 0, busiest = std::max(busiest, n);
  const bool is = beat.all >= 80 && most * 10 >= beat.all * 7 && place * 10 <= most * 4 && used >= 6 && busiest * 3 <= beat.all;
  beats = is ? std::min(beats + 1, 3) : std::max(beats - 1, 0);
  beat = {}, beat.from = now;
}

// A channel's noise: the level that 3 in 10 sums of kQuiet blocks are under (a link's packets lift it hardly), and what the
// mean is over that
void Scanner::Impl::quiet(Chan &c, uint64_t look) {
  double sum = 0;
  for (uint64_t b = look + 1 - kQuiet; b <= look; b++)
    sum += c.past[b % kPast];
  sum *= 1.035 / kQuiet;
  if (c.quiet <= 0) // (at first; or there were only zeros)
    c.quiet = sum, c.quiets = 0;
  const bool up = sum > c.quiet;
  c.run = up == (c.run > 0) ? c.run + (up ? 1 : -1) : up ? 1 : -1;
  const double by = std::min(0.5, std::max(0.006, 0.2 / ++c.quiets) * (1 + std::max(0, up ? c.run - 60 : -c.run - 8))); // (faster after a jump: up, once it has lasted for 50 ms, as a link is on a channel for up to 40)
  c.quiet *= up ? 1 + 0.3 * by : 1 - 0.7 * by;
  c.quiets = std::min(c.quiets, 1000);
}

// A link's packet began at `at`: its next ones are due whole periods later. The receiver's answers do not set the clock
void Scanner::Impl::heard(const Packet &pk, size_t mode, double at, double power) {
  const auto begin = [&] {
    Track t{};
    t.seed = pk.seed, t.mode = mode, t.at = t.from = t.heard = at, t.period = kModes[mode].slot_us * 1e-6 * fs, t.mhz = pk.mhz, t.sticks.power = power;
    return t;
  };
  const double nominal = kModes[mode].slot_us * 1e-6 * fs;
  auto t = std::find_if(tracks.begin(), tracks.end(), [&](const Track &o) { return o.seed == pk.seed; });
  if (t == tracks.end()) {
    if (pk.type == kTelemetry)
      return;
    if (tracks.size() < 16)
      return tracks.push_back(begin());
    const auto old = std::min_element(tracks.begin(), tracks.end(), [](const Track &a, const Track &b) { return a.heard < b.heard; });
    if (at - old->heard > 7 * fs)
      *old = begin();
    return;
  }
  const double n = std::round((at - t->at) / t->period), off = at - t->at - n * t->period;
  // (version 4 does not always tell whose a packet is: named())
  if (pk.type == kTelemetry || (pk.type == kData && std::abs(off) > 150e-6 * fs && std::abs(off) < 0.2 * t->period)) {
    if (t->mode != mode || std::abs(off) > 0.2 * t->period)
      return;
    const long slot = t->slot + std::lround(n);
    if (t->answer.power > 0 && slot > t->answer.slot)
      t->every = std::gcd(t->every, slot - t->answer.slot);
    if (t->reply && t->slot - t->sticks.slot > 25) // (no stick packet of late: the clock goes by the answers)
      t->at += off - t->reply;
    else
      t->reply = off;
    t->heard = std::max(t->heard, at), t->mhz = pk.mhz, t->answer = {slot, power};
    return;
  }
  if (t->mode != mode || std::abs(off) > 150e-6 * fs) { // (set anew, or another transmitter with its phrase)
    *t = begin();
    return;
  }
  const long slot = t->slot + std::lround(n);
  if (t->every && (slot - t->answer.slot) % t->every == 0) // (not the receiver's, then: how often it answers has changed, or the transmitter began anew)
    t->every = 0, t->answer = {};
  t->heard = std::max(t->heard, at), t->mhz = pk.mhz, t->sticks = {slot, power};
  if (n < 0)
    return;
  t->at = at, t->slots += n, t->slot += std::lround(n);
  if (const double long_ = at - t->from; long_ > std::max(fs, t->base)) { // the two crystals' difference, over 1 to 20 s
    t->base = std::min(long_, 10 * fs);
    t->period = std::clamp(long_ / t->slots, nominal * (1 - 100e-6), nominal * (1 + 100e-6));
    if (long_ > 20 * fs)
      t->from = at, t->slots = 0;
  }
}

// The slots that are over by now, without a packet so far: the channels whose power over the slot stands out
void Scanner::Impl::follow(std::vector<Packet> &found) {
  const uint64_t end = blocks + 1; // (blocks looked at so far are under it)
  const double now = static_cast<double>(end * static_cast<uint64_t>(blk) + lost);
  credit = std::min(credit + kVain * kEvery * blk, 0.2 * fs);
  for (size_t ti = 0; ti < tracks.size(); ti++) {
    const Mode &m = kModes[tracks[ti].mode];
    const double burst = m.burst_s() * fs, wait = 14.0 * blk; // (the wait: a strong one has ended by itself then)
    if (now - tracks[ti].heard > kForget * fs) {
      tracks.erase(tracks.begin() + static_cast<long>(ti--));
      continue;
    }
    while (tracks[ti].at + tracks[ti].period + burst + wait <= now) {
      Track &t = tracks[ti];
      t.at += t.period, t.slots++, t.slot++;
      const double slot = t.at;
      if (slot - t.heard < 0.3 * t.period || slot < static_cast<double>(whole_from + lost) + 0.2 * t.period + 8.0 * blk)
        continue;
      std::vector<std::tuple<double, size_t, double, double>> best; // how far it stands out, the channel, where it began, its power
      // The receiver's place, or a stick packet's; either, as long as that is not known, and where no answer has come of late
      const bool answers = t.every && (t.slot - t.answer.slot) % t.every == 0, only = answers && t.slot - t.answer.slot <= 2 * t.every;
      for (const bool reply : {false, true}) {
        if (reply ? !t.reply || (t.every && !answers) : only)
          continue;
        // (it does not fade away from one packet to the next: 20 dB at first, 10 more each 4 of its slots without one)
        const Track::End &last = reply ? t.answer : t.sticks;
        const double ago = static_cast<double>(t.slot - last.slot) / static_cast<double>(reply && t.every ? t.every : 1);
        const double least = last.power * std::pow(10, -2 - ago / 4), off = reply ? t.reply : 0;
        const double at = slot + off;
        // the blocks looked at that are wholly in it
        const uint64_t step = static_cast<uint64_t>(kEvery) * static_cast<uint64_t>(blk);
        const uint64_t b0 = (static_cast<uint64_t>(at) - lost + step - 1) / step, b1 = (static_cast<uint64_t>(at + burst) - lost - static_cast<uint64_t>(blk)) / step;
        if (b1 <= b0 || blocks / kEvery - b0 >= kPast)
          continue;
        const double looks = static_cast<double>(b1 - b0 + 1);
        std::vector<double> over(ch.size()); // each channel's mean power over the slot, less its noise
        for (size_t i = 0; i < ch.size(); i++) {
          double sum = 0;
          for (uint64_t b = b0; b <= b1; b++)
            sum += ch[i].past[b % kPast];
          over[i] = sum / looks - ch[i].quiet;
        }
        // (most of the slot is under a packet that was read, or a strong burst that began too late or ended too early for this packet: another
        // link's, or Wi-Fi's. One that covers all of it can be two in a row, this one among them)
        const auto others = [&](const Chan &c) {
          const uint64_t s = kEvery * b0, e = kEvery * b1;
          const auto covers = [&](uint64_t first, uint64_t last) { return std::min(last, e) > std::max(first, s) + (e - s) / 2; };
          // (one that shares the packet's beginning or its end is the packet itself, cut by a Wi-Fi burst over it)
          const auto near = [](uint64_t x, uint64_t y) { return std::max(x, y) - std::min(x, y) <= 6; };
          const bool cut = near(c.run_first, s) || near(c.run_last, e);
          return (covers(c.run_first, c.run_last) && (c.run_read || (!cut && c.run_firm && (c.run_first > s + 10 || c.run_last + 10 < e)))) || (c.on && covers(c.first, c.last) && c.first > s + 10 && c.firm());
        };
        for (size_t i = 0; i < ch.size(); i++) {
          if (ch[i].quiet <= 0)
            continue;
          const double z = over[i] / ch[i].quiet * std::sqrt(ring_z.empty() ? looks : 2 * looks) / kBlockDev; // (two antennas: twice the sums)
          if (z < kStands || over[i] < least || (i > 0 && over[i] < over[i - 1]) || (i + 1 < ch.size() && over[i] < over[i + 1]))
            continue;
          const double side = (i >= 2 ? std::max(over[i - 2], 0.) : 0) + (i + 2 < ch.size() ? std::max(over[i + 2], 0.) : 0);
          if (over[i] < side || others(ch[i])) // (what is wider is none)
            continue;
          best.push_back({ch[i].mhz == t.mhz ? 2 * z : z, i, at, over[i]}); // (it stays some packets on a channel)
        }
      }
      std::sort(best.rbegin(), best.rend());
      for (size_t k = 0; k < best.size() && k < static_cast<size_t>(kTries) && credit > 0; k++) {
        if (const Track was = t; weak(ch[std::get<1>(best[k])], was, std::get<2>(best[k]), std::get<3>(best[k]), found))
          break;
        credit -= burst;
      }
    }
  }
}

bool Scanner::Impl::weak(Chan &c, const Track &t, double at, double power, std::vector<Packet> &found) {
  const Mode &m = kModes[t.mode];
  const uint64_t from_ = static_cast<uint64_t>(at) - lost, spare = 8 * static_cast<uint64_t>(blk);
  // (where the slot puts the sync word is known to 0.15 ms, and four symbols before it are all the demodulator uses: the
  // preamble's first ones are not filtered)
  const int lead = std::min(m.preamble, 6);
  const uint64_t skip = static_cast<uint64_t>((m.preamble - lead) * m.symbol_s() * fs);
  const uint64_t s0 = from_ + skip > spare ? from_ + skip - spare : 0, s1 = std::min(from_ + static_cast<uint64_t>(m.burst_s() * fs) + spare, fed);
  if (s0 < whole_from || fed - s0 > ring.size())
    return false;
  const size_t head = static_cast<size_t>((lead + 5) * m.symbol_s() * fs) + 16 * static_cast<size_t>(blk);
  Demod::Info info;
  Packet pk;
  if (!read(t.mode, s0, s1, ring_z.empty() ? First : Both, c, head, pk, info))
    return false;
  const uint64_t first = began(s0, info);
  const double back = static_cast<double>(fed - first) / fs;
  pk.t = t_end - back, pk.t_utc = utc_end - back; // (named() goes by it)
  // this link's, or it does not count: as sent (sync packets, "hybrid" switches), with the place in the hop, or the counter
  const int d = pk.seed ^ t.seed;
  if (d && !(!(d & 0xFF) && d >> 8 <= m.hop_every) && d > 0xFF)
    return false;
  if (!named(pk, c.sticks) && d)
    return false;
  if (pk.seed != t.seed)
    return false;
  pk.dur_us = m.burst_s() * 1e6;
  pk.db = static_cast<float>(10 * std::log10(std::max(power / c.quiet, 1e-9)));
  for (Seen &e : seen)
    if (e.seed == pk.seed)
      e.n = 3, e.last = std::max(e.last, first);
  c.run_first = first / static_cast<uint64_t>(blk), c.run_last = c.run_first + static_cast<uint64_t>(m.burst_s() * fs) / static_cast<uint64_t>(blk), c.run_read = true; // (not to be tried for another link)
  found.push_back(pk);
  heard(pk, t.mode, static_cast<double>(first + lost), power);
  return true;
}

} // namespace studio::elrs
