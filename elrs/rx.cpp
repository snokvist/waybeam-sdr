// SPDX-License-Identifier: GPL-2.0-only
// Bench: an 8812BU at 40 MS/s, fpvNOW's ExpressLRS decoder on it, each packet a line; --rec keeps the first samples. Receive only.
//   rx --bus B --port P [--mhz 2422] [--gain 20] [--seconds 5] [--phrase P] [--rec F --rec-s 0.3]
#include <chrono>
#include <complex>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>
#include "elrs.h"
#include "receiver.h"
namespace studio { std::mutex &fftw_plan_mutex() { static std::mutex m; return m; } }
using namespace studio::elrs;
int main(int argc, char **argv) {
  int bus = -1; std::string port, phrase, rec; double mhz = 2422, gain = 20, sec = 5, rec_s = 0.3, dec = 0;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string k = argv[i], v = argv[i + 1];
    if (k == "--bus") bus = std::stoi(v); else if (k == "--port") port = v; else if (k == "--mhz") mhz = std::stod(v);
    else if (k == "--gain") gain = std::stod(v); else if (k == "--seconds") sec = std::stod(v); else if (k == "--phrase") phrase = v;
    else if (k == "--rec") rec = v; else if (k == "--dec") dec = std::stod(v); else if (k == "--rec-s") rec_s = std::stod(v); else return 2;
  }
  wsdr::Receiver rx(std::make_shared<Logger>());
  wsdr::RxSettings rs; rs.freq = 5180e6, rs.rate_sel = 1, rs.gain_db = gain;
  try { rx.open(wsdr::kPid8812bu, rs, bus, port); } catch (const std::exception &e) { return std::fprintf(stderr, "%s\n", e.what()), 1; }
  rs.freq = mhz * 1e6; rx.set(rs);
  struct B { std::vector<uint8_t> d; wsdr::BankMeta m; };
  std::mutex m; std::condition_variable cv; std::deque<B> q;
  rx.start([&](const uint8_t *b, size_t n, const wsdr::BankMeta &x) { std::lock_guard<std::mutex> l(m); q.push_back({std::vector<uint8_t>(b, b + n), x}); cv.notify_one(); });
  std::printf("listening\n"), std::fflush(stdout);
  Scanner sc; uint32_t gen = ~0u; uint64_t next = 0; std::vector<studio::elrs::Packet> pk; size_t n = 0, ours = 0, holes = 0; double lv = 0; size_t nb = 0;
  bool started = false; std::complex<float> ds = 0; std::complex<double> ph = 1; const auto st = std::polar(1.0, -2 * M_PI * dec / 40); size_t dn = 0; FILE *f = rec.empty() ? nullptr : std::fopen(rec.c_str(), "wb"); size_t left = size_t(rec_s * 40e6 / 8192);
  const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(sec);
  while (std::chrono::steady_clock::now() < end && access((rec + ".end").c_str(), F_OK) != 0) {
    B b; { std::unique_lock<std::mutex> l(m); if (!cv.wait_for(l, std::chrono::milliseconds(200), [&] { return !q.empty(); })) continue; b = std::move(q.front()); q.pop_front(); }
    if (std::abs(b.m.centre_hz - mhz * 1e6) > 3e6) continue;
    const size_t k = b.d.size() / 8; std::vector<std::complex<float>> a(k), z(k);
    for (size_t i = 0; i < k; i++) { uint64_t w; std::memcpy(&w, b.d.data() + 8 * i, 8); const auto s = [&](int o) { return float((int(w >> o & 0xfff) ^ 0x800) - 0x800); }; a[i] = {s(0), s(12)}, z[i] = {s(24), s(36)}; lv += std::norm(z[i]); }
    nb += k;
    if (f && left && (started || (started = access((rec + ".go").c_str(), F_OK) == 0))) { left--;
        if (dec == 0) std::fwrite(b.d.data(), 1, b.d.size(), f);
        else { // (--dec MHz: path B, that offset brought to 0, the mean of each 40: 1 MS/s complex float; a lost bank as zeros)
          if (dn && b.m.seq > next) { std::vector<std::complex<float>> none(size_t((b.m.seq - next) * k) / 40); std::fwrite(none.data(), 8, none.size(), f); }
          if (dn % (8192 * 25) == 0) { FILE *g = std::fopen((rec + ".t").c_str(), dn ? "a" : "w"); std::fprintf(g, "%zu %.7f\n", dn / 40, b.m.t_utc); std::fclose(g); }
          for (size_t i = 0; i < k; i++) { ds += z[i] * std::complex<float>(ph); ph *= st; if (++dn % 40 == 0) { ds /= 40.f; std::fwrite(&ds, 8, 1, f); ds = 0; } }
          ph /= std::abs(ph);
        } }
    if (b.m.gen != gen) sc.reset(b.m.fs, b.m.centre_hz), gen = b.m.gen; else if (b.m.seq != next) sc.gap((b.m.seq - next) * k), holes++;
    next = b.m.seq + 1; const double t = b.m.t_utc + double(k) / b.m.fs; pk.clear(); if (dec == 0) sc.feed(a.data(), k, t, t, pk, z.data());
    for (const studio::elrs::Packet &p : pk) {
      const bool mine = !phrase.empty() && seed_matches(p.seed, phrase); n++, ours += mine;
      if (n <= 40 || n % 100 == 0) { std::printf("%.4f %.1f MHz %d Hz %.0f us %.1f dB seed %04x%s ", p.t, p.mhz, p.rate_hz, p.dur_us, p.db, p.seed, mine ? " OURS" : ""); for (int i = 0; i < kBytes; i++) std::printf("%02x", p.bytes[i]); std::printf("\n"), std::fflush(stdout); }
    }
  }
  rx.stop(); if (f) std::fclose(f);
  std::printf("%zu packets, %zu ours, %zu holes, level B %.1f\n", n, ours, holes, 10 * std::log10(lv / double(nb ? nb : 1)));
}
