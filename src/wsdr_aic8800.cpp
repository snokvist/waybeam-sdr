// SPDX-License-Identifier: GPL-2.0-only
// The AIC8800D80 as a receiver (aic8800/): tests the stream, records.
#include <chrono>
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
    if (s == "--half")
      c.half = true;
    else if (s == "--source" && i + 1 < argc)
      c.source = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 16));
    else if (s == "--width" && i + 1 < argc)
      c.width = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 16));
    else
      a.push_back(s);
  }
  if (a.size() < 2 || (a[0] == "rec" && a.size() < 4)) {
    std::fprintf(stderr, "wsdr_aic8800 test MHZ [SECONDS]      is the stream whole? numbers in place of samples\n"
                         "wsdr_aic8800 rec MHZ SECONDS FILE    I/Q, signed 8 bits\n"
                         "wsdr_aic8800 rate MHZ                measures the sample rate\n"
                         "  --half: twice the samples   --source HEX   --width HEX (aic8800/README.md)\n");
    return 2;
  }
  c.mhz = std::atof(a[1].c_str());
  try {
    wsdr::Aic8800Rx rx;
    if (a[0] == "rate") {
      for (const double m : rx.measure(c, c.mhz * 1e6 / (c.half ? 125 : 250)).msps)
        std::printf("%.5f ", m);
      std::printf("MS/s\n");
      return 0;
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
    int idle = 0;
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
                dt > 0 ? static_cast<double>((got - 1) * rx.kPacket + lost) / dt / 1e6 : 0, rx.rate() / 1e6, static_cast<unsigned long long>(lost), static_cast<unsigned long long>(gaps));
    if (test)
      std::printf(", %llu packets wrong", static_cast<unsigned long long>(wrong));
    std::printf("\nchip: %u packets in %.2f s, dropped %u, late %u, a half packed in %.0f us at worst, %u of 8 waited, sent in %.0f us at worst; %s\n",
                s.packets, s.seconds, s.dropped, s.late, s.worst_us, s.queue, s.worst_send_us,
                s.end == 2 ? "ended when told" : "ENDED BECAUSE NOBODY READ (some 200 dropped for that)");
    return got && !lost && !wrong ? 0 : 1;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "wsdr_aic8800: %s\n", e.what());
    return 1;
  }
}
