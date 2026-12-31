// SPDX-License-Identifier: GPL-2.0-only
// The AIC8800D80 as a receiver (aic8800/): tests the stream, records.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "aic8800.h"

int main(int argc, char **argv) {
  wsdr::Aic8800Config c;
  std::vector<std::string> a;
  for (int i = 1; i < argc; i++) {
    const std::string s = argv[i];
    if (s == "--fast")
      c.fast = true;
    else if (s == "--gain" && i + 1 < argc)
      c.gain = static_cast<unsigned>(std::atoi(argv[++i]));
    else if (s == "--source" && i + 1 < argc)
      c.source = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 16));
    else if (s == "--width" && i + 1 < argc)
      c.width = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 16));
    else
      a.push_back(s);
  }
  if (a.size() < 2 || (a[0] == "rec" && a.size() < 4)) {
    std::fprintf(stderr, "wsdr_aic8800 test MHZ [SECONDS]      is the stream whole? a number at the start of every 256 samples\n"
                         "wsdr_aic8800 rec MHZ SECONDS FILE [MHZ2]  I/Q, signed 8 bits; MHZ2: a hop to it at half time (says where)\n"
                         "wsdr_aic8800 rate MHZ                measures the sample rate\n"
                         "wsdr_aic8800 hop MHZ MHZ2 [SECONDS]  one stream, by turns on the two, 0.2 s each\n"
                         "  --fast: 40 MS/s, not 20   --gain 0..15: fixed, the least to the most (MHZ2 under 256: the same)   --source HEX   --width HEX (aic8800/README.md)\n");
    return 2;
  }
  c.mhz = std::atof(a[1].c_str());
  try {
    wsdr::Aic8800Rx rx;
    if (a[0] == "rate") {
      for (const double m : rx.measure(c).msps)
        std::printf("%.5f ", m);
      std::printf("MS/s\n");
      return 0;
    }
    if (a[0] == "hop" && a.size() > 2) { // how long a hop takes, and whether the stream is whole between them
      const double mhz[2] = {c.mhz, std::atof(a[2].c_str())}, sec = a.size() > 3 ? std::atof(a[3].c_str()) : 5;
      c.count = true;
      rx.start(c);
      wsdr::Aic8800Rx::Block b;
      uint64_t next = 0, lost = 0, wrong = 0, got = 0, hole = 0;
      unsigned asked = 0, seen = 0, at = 0;
      double worst = 0, sum = 0;
      const auto t0 = std::chrono::steady_clock::now();
      auto told = t0;
      bool waiting = false;
      for (int idle = 0; idle < 10;) {
        const auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration<double>(now - t0).count() >= sec)
          break;
        if (!waiting && got && std::chrono::duration<double>(now - told).count() >= 0.2) {
          at ^= 1, told = now, waiting = rx.hop_now(mhz[at]);
          asked++;
        }
        const uint8_t *raw = rx.next(b);
        if (!raw) {
          idle++;
          continue;
        }
        idle = 0, got++;
        if (waiting && b.mhz == std::lround(mhz[at])) { // the first block of the new frequency: its hole is the hop's
          const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - told).count();
          waiting = false, seen++, sum += ms, worst = ms > worst ? ms : worst, hole += b.sample - next;
        } else if (b.sample != next)
          lost += b.sample - next;
        next = b.sample + rx.kPacket;
        wrong += !wsdr::aic8800_count_ok(raw, b.sample);
      }
      const auto s = rx.stop();
      std::printf("%u hops asked, %u seen, %.2f ms on average and %.2f at worst from the asking to the first block, %.0f samples of hole each;"
                  " %llu packets, %llu wrong, %llu samples lost elsewhere\n",
                  asked, seen, seen ? sum / seen : 0, worst, seen ? static_cast<double>(hole) / seen : 0, static_cast<unsigned long long>(got),
                  static_cast<unsigned long long>(wrong), static_cast<unsigned long long>(lost));
      std::printf("chip: tuned %u, refused %u (last error %u); the last one: MAC idle after %.0f us, tuned after %.0f, back after %.0f; late %u, dropped %u\n",
                  s.tuned, s.refused, s.tune_error, s.idle_us, s.tuned_us, s.tune_us, s.late, s.dropped);
      return asked && seen == asked && !wrong && !lost ? 0 : 1;
    }
    const bool test = a[0] == "test";
    const double sec = a.size() > 2 ? std::atof(a[2].c_str()) : 10;
    std::FILE *f = test ? nullptr : std::fopen(a[3].c_str(), "wb");
    if (!test && !f)
      throw std::runtime_error(a[3] + " cannot be written");
    c.count = test;
    rx.start(c);
    std::vector<int8_t> iq(2 * rx.kPacket);
    wsdr::Aic8800Rx::Block b;
    uint64_t next = 0, lost = 0, wrong = 0, got = 0, gaps = 0;
    int idle = 0, hopped = 0;
    const auto t0 = std::chrono::steady_clock::now();
    auto first = t0, last = t0;
    while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < sec && idle < 10) {
      const uint8_t *raw = test ? rx.next(b) : nullptr;
      if (!(test ? raw != nullptr : rx.read(b, iq.data()))) {
        idle++;
        continue;
      }
      idle = 0, last = std::chrono::steady_clock::now();
      if (!got++)
        first = last;
      if (!test && a.size() > 4 && !hopped && std::chrono::duration<double>(last - t0).count() >= sec / 2)
        hopped = 1, std::printf("hop asked at block %llu: %s\n", static_cast<unsigned long long>(got - 1), rx.hop_now(std::atof(a[4].c_str())) ? "told" : "NOT TOLD");
      if (hopped == 1 && b.tuned)
        hopped = 2, std::printf("first block at %u MHz, gain %u: block %llu of the file, %llu samples after the last one's end\n", b.mhz, b.gain,
                                static_cast<unsigned long long>(got - 1), static_cast<unsigned long long>(b.sample - next));
      if (b.sample != next)
        gaps++, lost += b.sample - next;
      next = b.sample + rx.kPacket;
      if (test && !wsdr::aic8800_count_ok(raw, b.sample))
        wrong++;
      if (f && std::fwrite(iq.data(), 1, iq.size(), f) != iq.size())
        throw std::runtime_error(a[3] + ": disk full?");
    }
    if (f)
      std::fclose(f);
    const auto s = rx.stop();
    const double dt = std::chrono::duration<double>(last - first).count();
    std::printf("%llu packets, %.3f MS/s (asked: %.3f); lost %llu samples in %llu gaps", static_cast<unsigned long long>(got),
                dt > 0 ? static_cast<double>((got - 1) * rx.kPacket + lost) / dt / 1e6 : 0, rx.rate_of(c.fast) / 1e6, static_cast<unsigned long long>(lost), static_cast<unsigned long long>(gaps));
    if (test)
      std::printf(", %llu packets wrong", static_cast<unsigned long long>(wrong));
    std::printf("; gain %u, AGC %u dB", b.gain, b.agc);
    std::printf("\nchip: %u packets in %.2f s, dropped %u, late %u, a half packed in %.0f us (%.0f at worst; it lasts %.0f), %u of 6 waited, sent in %.0f us at worst; %s\n",
                s.packets, s.seconds, s.dropped, s.late, s.half_us, s.worst_us, 16384e6 / rx.rate_of(c.fast), s.queue, s.worst_send_us,
                s.end == 2 ? "ended when told" : s.end == 3 ? "ENDED: THE MAC DID NOT COME BACK FROM A HOP" : "ENDED BECAUSE NOBODY READ FOR 0.2 s");
    return got && !lost && !wrong ? 0 : 1;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "wsdr_aic8800: %s\n", e.what());
    return 1;
  }
}
