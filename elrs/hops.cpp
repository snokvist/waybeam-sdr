// SPDX-License-Identifier: GPL-2.0-only
// Bench: HopRx hopping by a made-up schedule. Receive only. What it says: how late the chip did the hops, lost banks, and the level around each retune.
//   hops --bus B --port P [--every-us 8000] [--seconds 10] [--gain 30]
#include <cmath>
#include <cstdio>
#include <random>
#include "hop_rx.h"
int main(int argc, char **argv) {
  wsdr::HopRxConfig c; double sec = 10; int every = 8000;
  for (int i = 1; i + 1 < argc; i += 2) { const std::string k = argv[i], v = argv[i + 1];
    if (k == "--bus") c.bus = std::stoi(v); else if (k == "--port") c.port = v; else if (k == "--every-us") every = std::stoi(v); else if (k == "--seconds") sec = std::stod(v); else if (k == "--gain") c.gain = std::stod(v); else return 2; }
  c.centres_mhz.clear(); for (int k = 0; k < 80; k++) c.centres_mhz.push_back(2400 + k);
  c.first = 41;
  try {
    wsdr::HopRx rx; rx.start(c); std::mt19937 g(1); std::vector<std::complex<float>> x(8192); uint64_t have = 0, next = 2500000; double p = 0; size_t zero = 0;
    while (double(have) < sec * 5e6) {
      const size_t n = rx.read(x.data(), x.size()); have += n; for (size_t i = 0; i < n; i++) p += std::norm(x[i]), zero += x[i] == std::complex<float>{};
      for (; next < have + 1500000; next += uint64_t(every) * 5) rx.hop_at(next, int(g() % 80));
    }
    const auto s = rx.stats();
    std::printf("%.1f s: %u hops, %u retunes, %u late (most %.0f us), %u transfers again, %u restarts, %u banks lost, slowest bank %.1f us, level %.1f dB in the channel, %.1f in 40 MHz, silence %.3f %% %s\n", double(have) / 5e6, s.hops, s.retunes, s.late, s.late_max_us, s.again, s.restarts, s.dropped, s.end_max_us, 10 * std::log10(p / double(have)), s.level_db, 100. * double(zero) / double(have), s.error.c_str());
  } catch (const std::exception &e) { return std::fprintf(stderr, "%s\n", e.what()), 1; }
}
