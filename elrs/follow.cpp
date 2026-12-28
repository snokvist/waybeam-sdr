// SPDX-License-Identifier: GPL-2.0-only
// Bench: a link followed through its hops by an 8812BU (HopRx) with fpvNOW's Follower. Receive only.
//   follow --bus B --port P --phrase P (or --phrase-file F) [--seconds 10] [--gain 30] [--antenna 1] [--lo 10 --hi 74: count these channels]
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>
#include "elrs_follow.h"
#include "hop_rx.h"
namespace studio { std::mutex &fftw_plan_mutex() { static std::mutex m; return m; } }
using namespace studio::elrs;
int main(int argc, char **argv) {
  wsdr::HopRxConfig c; std::string phrase, log; double sec = 10; int lo = 0, hi = 79;
  for (int i = 1; i + 1 < argc; i += 2) { const std::string k = argv[i], v = argv[i + 1];
    if (k == "--bus") c.bus = std::stoi(v); else if (k == "--port") c.port = v; else if (k == "--phrase") phrase = v; else if (k == "--phrase-file") { std::ifstream f(v); std::getline(f, phrase); }
    else if (k == "--seconds") sec = std::stod(v); else if (k == "--gain") c.gain = std::stod(v); else if (k == "--log") log = v; else if (k == "--lo") lo = std::stoi(v); else if (k == "--hi") hi = std::stoi(v); else if (k == "--antenna") c.antenna = std::stoi(v); else return 2; }
  if (phrase.empty()) return std::fprintf(stderr, "--phrase\n"), 2;
  c.centres_mhz.clear(); for (int k = 0; k < kChannels; k++) c.centres_mhz.push_back(2400 + k); // (a channel's centre is 0.4 above)
  c.first = kSyncChannel, c.beside_mhz = 0.4;
  try {
    Follower link(uid_of_phrase(phrase), wsdr::HopRx::kFs, 0.4e6); wsdr::HopRx rx; rx.start(c); std::printf("listening\n"), std::fflush(stdout);
    std::vector<std::complex<float>> x(4096); std::vector<Follower::Slot> sl; std::vector<Follower::Hop> hp; bool locked = false; uint64_t have = 0;
    FILE *lf = log.empty() ? nullptr : std::fopen(log.c_str(), "w"); std::array<std::array<int, 2>, kChannels> per{}; struct One { int ch, at; bool ok; }; std::vector<One> all; std::vector<float> db; int fixed = 0; bool any = false; double read_s = 0;
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(sec);
    while (std::chrono::steady_clock::now() < end) {
      const size_t n = rx.read(x.data(), x.size()); if (!n) continue; have += n; sl.clear(), hp.clear();
      const auto a = std::chrono::steady_clock::now(); link.feed(x.data(), n, sl, hp); read_s += std::chrono::duration<double>(std::chrono::steady_clock::now() - a).count();
      for (const auto &h : hp) h.at ? void(rx.hop_at(h.at, h.channel)) : rx.hop_now(h.channel);
      const auto st = link.status();
      if (st.locked != locked) { locked = st.locked; std::printf(locked ? "locked at %.3f s: %d Hz\n" : "lost at %.3f s\n", double(have) / 5e6, st.rate_hz), std::fflush(stdout); any = false; }
      for (const auto &s : sl) { if (lf) { const bool full = mode_for(st.rate_hz) && mode_for(st.rate_hz)->bytes == kFullBytes; std::fprintf(lf, "%.6f %d %d %s ", double(s.at) / 5e6, s.nonce, s.channel, s.telemetry ? "answer" : s.ok ? "read" : "missed"); if (s.ok) for (int i = 0; i < (full ? kFullBytes : kBytes); i++) std::fprintf(lf, "%02x", full ? s.full[i] : s.bytes[i]); std::fprintf(lf, "\n"); }
        if (s.telemetry) continue; if (s.ok && s.type != kSync) any = true; if (!any) continue; // (from the link's first stick packet on)
        all.push_back({s.channel, s.nonce & 3, s.ok}); if (s.ok) db.push_back(s.dbfs), fixed += s.fixed; }
    }
    if (lf) { for (const auto &t : rx.tunings()) std::fprintf(lf, "tuned %.6f %d\n", double(t.first) / 5e6, t.second); std::fclose(lf); }
    while (!all.empty() && !all.back().ok) all.pop_back(); // (after the sender's end)
    int ok = 0, n = 0, at[4][2] = {}; for (const One &o : all) if (o.ch >= lo && o.ch <= hi) { n++, ok += o.ok, at[o.at][0] += o.ok, at[o.at][1]++; per[size_t(o.ch)][0] += o.ok, per[size_t(o.ch)][1]++; }
    std::sort(db.begin(), db.end()); const auto s = rx.stats(); const auto st = link.status();
    std::printf("channels %d to %d: read %d of %d (%.2f %%); by place in the hop:", lo, hi, ok, n, n ? 100. * ok / n : 0.); for (auto &q : at) std::printf(" %.1f", q[1] ? 100. * q[0] / q[1] : 0.);
    std::printf(" %%; %d bits corrected; level %.0f dBFS (%.0f to %.0f); clock %+.1f ppm\n", fixed, db.empty() ? 0. : double(db[db.size() / 2]), db.empty() ? 0. : double(db.front()), db.empty() ? 0. : double(db.back()), st.clock_ppm);
    std::printf("missed on:"); for (int k = 0; k < kChannels; k++) if (per[size_t(k)][1] > per[size_t(k)][0]) std::printf(" %d:%d/%d", k, per[size_t(k)][1] - per[size_t(k)][0], per[size_t(k)][1]); std::printf("\n");
    std::printf("%u hops, %u retunes, %u late (most %.0f us), %u again, %u restarts, %u banks lost, slowest %.1f us, follower %.0f %% of a core %s\n", s.hops, s.retunes, s.late, s.late_max_us, s.again, s.restarts, s.dropped, s.end_max_us, 100 * read_s / sec, s.error.c_str());
  } catch (const std::exception &e) { return std::fprintf(stderr, "%s\n", e.what()), 1; }
}
