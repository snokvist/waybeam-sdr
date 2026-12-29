// SPDX-License-Identifier: GPL-2.0-only
// Bench: every packet of one channel in a recording of rx (--rec), looked for all along it: demod FILE LO_MHZ CH_MHZ RATE PHRASE [conj]
#include <complex>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include "elrs.h"
namespace studio { std::mutex &fftw_plan_mutex() { static std::mutex m; return m; } }
using namespace studio::elrs;
int main(int c, char **v) {
  if (c < 6) return 2;
  FILE *f = std::fopen(v[1], "rb"); std::fseek(f, 0, SEEK_END); const size_t n = size_t(std::ftell(f)) / 8; std::rewind(f); std::vector<uint64_t> w(n); if (std::fread(w.data(), 8, n, f) != n) return 1;
  std::vector<std::complex<float>> a(n), b(n); const bool conj = c > 6; const float s = conj ? -1 : 1;
  for (size_t i = 0; i < n; i++) { const auto g = [&](int o) { return float((int(w[i] >> o & 0xfff) ^ 0x800) - 0x800); }; a[i] = {g(0), s * g(12)}, b[i] = {g(24), s * g(36)}; }
  const Mode &m = *mode_for(std::stoi(v[4])); Demod d(m, 40e6); const double off = s * (std::stod(v[3]) - std::stod(v[2])) * 1e6; const size_t burst = size_t(m.burst_s() * 40e6), len = burst + 60000; double last = -1e9; int found = 0, right = 0;
  for (size_t at = 0; at + len <= n; at += 30000) {
    std::vector<int> sy; Demod::Info in; if (!d.run(b.data() + at, a.data() + at, 1.f, len, off, sy, &in)) continue;
    const double t = double(at) + in.first_sample; if (t - last < double(burst) / 2) continue; last = t; found++;
    uint8_t y[kBytes]; int fixed = 0; const bool ok = bytes_from_symbols(sy.data(), m, y, &fixed), ours = ok && seed_matches(seed_of(y), v[5]); right += ours;
    if (found <= 12) { std::printf("%.3f ms cfo %.1f kHz sharp %.2f %s fixed %d %s ", t / 40e3, in.cfo_hz / 1e3, in.sharp, in.mirrored ? "mirrored" : "usual", fixed, ok ? ours ? "OURS" : "other seed" : "unreadable"); if (ok) for (int i = 0; i < kBytes; i++) std::printf("%02x", y[i]); std::printf("\n"); }
  }
  std::printf("%d preambles, %d ours\n", found, right);
}
