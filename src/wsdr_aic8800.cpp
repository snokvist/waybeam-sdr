// SPDX-License-Identifier: GPL-2.0-only
// The AIC8800D80 as a receiver (aic8800/): tests the stream, records.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <string>
#include <vector>

#include "aic8800.h"

// What the chip found at each new start of the recorder after tunes in place, and at the stream's end
static void placed(const wsdr::Aic8800Rx::Stats &s) {
  if (s.stretches)
    std::printf("in place: %u tunes, %u waited for a frame; %u stretches of them (to a new start or the end), the recorder %.1f samples from the count after one on average,"
                " sum %d, rms %.0f, least %d, most %d\n",
                s.placed, s.waited, s.stretches, static_cast<double>(s.off_sum) / s.stretches, s.off_sum, s.off_rms, s.off_min, s.off_max);
}

int main(int argc, char **argv) {
  wsdr::Aic8800Config c;
  std::vector<std::string> a;
  double every = 8, ahead = 20; // ms, of hopat
  bool timed = false;           // rec: tunes by turns, as hopat's
  for (int i = 1; i < argc; i++) {
    const std::string s = argv[i];
    if (s == "--fast")
      c.fast = true;
    else if (s == "--place")
      c.in_place = true;
    else if (s == "--every" && i + 1 < argc)
      every = std::atof(argv[++i]), timed = true;
    else if (s == "--ahead" && i + 1 < argc)
      ahead = std::atof(argv[++i]);
    else if (s == "--still" && i + 1 < argc)
      c.still = std::atoi(argv[++i]);
    else if (s == "--renew" && i + 1 < argc)
      c.renew = static_cast<unsigned>(std::atoi(argv[++i]));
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
                         "wsdr_aic8800 rec MHZ SECONDS FILE [MHZ2]  I/Q, signed 8 bits; MHZ2: a hop to it at half time (says where; with --place as hopat's),\n"
                         "                                     or with --every MS by turns as hopat. FILE.idx: where the blocks stop following each\n"
                         "                                     other: the sample of the file, its number in the stream, MHz (tools/hop-check.py)\n"
                         "wsdr_aic8800 rate MHZ                measures the sample rate\n"
                         "wsdr_aic8800 hop MHZ MHZ2 [SECONDS]  one stream, by turns on the two, 0.2 s each\n"
                         "wsdr_aic8800 hopat MHZ MHZ2 [SECONDS]  the same by the chip itself at samples it is given (2350..2850 MHz), one every --every MS (8),\n"
                         "                                     told --ahead MS (20); --place: without a new start of the recorder, --still N and\n"
                         "                                     --renew N as Aic8800Config's (aic8800/FINDINGS.md)\n"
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
        next = b.sample + b.samples;
        wrong += !wsdr::aic8800_count_ok(raw, b.sample, b.samples);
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
    if (a[0] == "hopat" && a.size() > 2) { // tunes at samples: where did each begin, what is missing, and is the rest whole
      const double mhz[2] = {c.mhz, std::atof(a[2].c_str())}, sec = a.size() > 3 ? std::atof(a[3].c_str()) : 5, us = 1e6 / rx.rate_of(c.fast);
      const auto step = static_cast<uint64_t>(every * 1e3 / us), far = static_cast<uint64_t>(ahead * 1e3 / us);
      const double lead = rx.kLead * 1e6 / us;
      struct Asked {
        uint64_t by;
        long mhz;
      };
      std::deque<Asked> asked;
      c.count = true;
      rx.start(c);
      wsdr::Aic8800Rx::Block b;
      uint64_t next = 0, lost = 0, wrong = 0, got = 0, by = 0;
      unsigned told = 0, untold = 0, done = 0, left = 0, elsewhere = 0, tuned = 0, at = 0;
      double end_sum = 0, end_min = 1e9, end_max = -1e9, hole_sum = 0, hole_max = 0, there_min = 1e9;
      const auto t0 = std::chrono::steady_clock::now();
      for (int idle = 0; idle < 10 && std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < sec;) {
        const uint8_t *raw = rx.next(b);
        if (!raw) {
          idle++;
          continue;
        }
        idle = 0;
        if (!got++)
          by = b.sample + far, next = b.sample;
        for (; b.sample + b.samples + far >= by; by += step) {
          at ^= 1;
          if (rx.hop_at(by, mhz[at]))
            asked.push_back({by, std::lround(mhz[at])}), told++;
          else
            untold++;
        }
        for (; !asked.empty() && asked.front().by + step / 2 < b.sample; left++) // (its sample is long past: the chip left it out)
          asked.pop_front();
        if (b.tuned != tuned && asked.empty())
          elsewhere++, tuned = b.tuned, next = b.sample; // (a tune nobody asked for)
        if (b.tuned != tuned) { // the first block after a tune: the one before it ended where the tune began
          const Asked last = asked.front();
          asked.pop_front(), tuned = b.tuned, done++;
          const double end = (static_cast<double>(next) - (static_cast<double>(last.by) - lead)) * us, hole = static_cast<double>(b.sample - next) * us;
          const double there = (static_cast<double>(last.by) - static_cast<double>(b.sample)) * us;
          end_sum += end, end_min = std::min(end_min, end), end_max = std::max(end_max, end);
          hole_sum += hole, hole_max = std::max(hole_max, hole), there_min = std::min(there_min, there);
          elsewhere += b.mhz != last.mhz;
        } else if (b.sample != next)
          lost += b.sample - next;
        next = b.sample + b.samples;
        wrong += !wsdr::aic8800_count_ok(raw, b.sample, b.samples);
      }
      const auto s = rx.stop();
      const double n = done ? done : 1;
      std::printf("%u tunes asked (%u more not taken), %u done, %u left out, %u elsewhere than asked. The block before one ends %.0f us after the sample the tune was to begin at"
                  " on average (%.0f to %.0f), the hole is %.0f us on average and %.0f at most, and the new frequency is there %.0f us before it was asked for at worst\n",
                  told, untold, done, left, elsewhere, end_sum / n, end_min, end_max, hole_sum / n, hole_max, there_min);
      std::printf("%llu packets, %llu wrong, %llu samples lost elsewhere\n", static_cast<unsigned long long>(got), static_cast<unsigned long long>(wrong),
                  static_cast<unsigned long long>(lost));
      std::printf("chip: tuned %u, refused %u (last error %u); the last one: MAC idle after %.0f us, tuned after %.0f, back after %.0f; late %u, dropped %u; the recorder ended %d samples from the clock\n",
                  s.tuned, s.refused, s.tune_error, s.idle_us, s.tuned_us, s.tune_us, s.late, s.dropped, s.ring);
      placed(s);
      // 3: tunes were left out (the chip refused them: digits that ran into each other, or too many at a time), and nothing else is wrong
      return !told || !done || elsewhere || wrong || lost || s.late ? 1 : left || s.refused ? 3 : 0;
    }
    const bool test = a[0] == "test";
    const double sec = a.size() > 2 ? std::atof(a[2].c_str()) : 10;
    std::FILE *f = test ? nullptr : std::fopen(a[3].c_str(), "wb"), *idx = test ? nullptr : std::fopen((a[3] + ".idx").c_str(), "w");
    if (!test && (!f || !idx))
      throw std::runtime_error(a[3] + " cannot be written");
    const double mhz2[2] = {c.mhz, a.size() > 4 ? std::atof(a[4].c_str()) : 0};
    const auto step = static_cast<uint64_t>(every * 1e-3 * rx.rate_of(c.fast)), far = static_cast<uint64_t>(ahead * 1e-3 * rx.rate_of(c.fast));
    uint64_t by = 0, filed = 0;
    unsigned tuned = 0, tunes = 0, at = 0, was = 0;
    c.count = test;
    rx.start(c);
    std::vector<int8_t> iq(2 * rx.kPacket);
    wsdr::Aic8800Rx::Block b;
    uint64_t next = 0, lost = 0, wrong = 0, got = 0, gaps = 0, samples = 0, hole = 0;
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
      if (!test && a.size() > 4 && timed) { // tunes by turns, each told `ahead` of its sample
        if (got == 1)
          by = b.sample + far;
        for (; b.sample + b.samples + far >= by; by += step)
          at ^= 1, rx.hop_at(by, mhz2[at]);
      } else if (!test && a.size() > 4 && !hopped && std::chrono::duration<double>(last - t0).count() >= sec / 2)
        hopped = 1, std::printf("hop asked at block %llu: %s\n", static_cast<unsigned long long>(got - 1), // (--place: by the chip, --ahead ms later)
                                (c.in_place ? rx.hop_at(b.sample + b.samples + static_cast<uint64_t>(ahead * 1e-3 * rx.rate_of(c.fast)), std::atof(a[4].c_str())) : rx.hop_now(std::atof(a[4].c_str()))) ? "told" : "NOT TOLD");
      if (idx && (got == 1 || b.sample != next || b.mhz != was))
        std::fprintf(idx, "%llu %llu %u\n", static_cast<unsigned long long>(filed), static_cast<unsigned long long>(b.sample), b.mhz);
      was = b.mhz, filed += b.samples;
      if (timed && got > 1 && b.tuned != tuned) // (a tune's own hole is not a loss)
        tunes++, hole += b.sample - next;
      else if (hopped == 1 && b.tuned)
        hopped = 2, hole = b.sample - next, std::printf("first block at %u MHz, gain %u: block %llu of the file, %llu samples after the last one's end\n", b.mhz, b.gain,
                                                        static_cast<unsigned long long>(got - 1), static_cast<unsigned long long>(hole));
      else if (b.sample != next)
        gaps++, lost += b.sample - next;
      tuned = b.tuned;
      if (got == 1)
        samples = 0; // (the rate is counted from the first block's end)
      else
        samples += b.samples;
      next = b.sample + b.samples;
      if (test && !wsdr::aic8800_count_ok(raw, b.sample, b.samples))
        wrong++;
      if (f && std::fwrite(iq.data(), 1, 2 * b.samples, f) != 2 * b.samples)
        throw std::runtime_error(a[3] + ": disk full?");
    }
    if (f)
      std::fclose(f), std::fclose(idx);
    const auto s = rx.stop();
    if (timed && tunes)
      std::printf("%u tunes, %.0f us of hole each; ", tunes, static_cast<double>(hole) / tunes * 1e6 / rx.rate_of(c.fast));
    const double dt = std::chrono::duration<double>(last - first).count();
    std::printf("%llu packets, %.3f MS/s (asked: %.3f); lost %llu samples in %llu gaps", static_cast<unsigned long long>(got),
                dt > 0 ? static_cast<double>(samples + lost + hole) / dt / 1e6 : 0, rx.rate_of(c.fast) / 1e6, static_cast<unsigned long long>(lost), static_cast<unsigned long long>(gaps));
    if (test)
      std::printf(", %llu packets wrong", static_cast<unsigned long long>(wrong));
    std::printf("; gain %u, AGC %u dB", b.gain, b.agc);
    std::printf("\nchip: %u packets in %.2f s, dropped %u, late %u, a half packed in %.0f us (%.0f at worst; it lasts %.0f), %u of 6 waited, sent in %.0f us at worst; "
                "the recorder ended %d samples from the clock; %s\n",
                s.packets, s.seconds, s.dropped, s.late, s.half_us, s.worst_us, 16384e6 / rx.rate_of(c.fast), s.queue, s.worst_send_us, s.ring,
                s.end == 2 ? "ended when told" : s.end == 3 ? "ENDED: THE MAC DID NOT COME BACK FROM A HOP" : "ENDED BECAUSE NOBODY READ FOR 0.2 s");
    placed(s);
    return got && !lost && !wrong ? 0 : 1;
  } catch (const std::exception &e) {
    std::fprintf(stderr, "wsdr_aic8800: %s\n", e.what());
    return 1;
  }
}
