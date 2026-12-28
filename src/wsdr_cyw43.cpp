// SPDX-License-Identifier: GPL-2.0-only
// The CYW43439 as a receiver (cyw43.h), by itself:
//   wsdr_cyw43 rec MHZ GAIN SECONDS FILE    5 MS/s cs8, MHZ (whole) at 0 Hz
//   wsdr_cyw43 test SECONDS [HOP_MS]        is the stream without a gap? With hops over 80 channels, were they at their sample?
// Root, after cypress/tools/sdr-up.sh.
#include "cyw43.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <random>
#include <thread>

using namespace wsdr;

static void print(const Cyw43Rx::Stats &s) {
  std::printf("chip: filter at most %u of 4096 samples behind, lapped %u times; mover at most %u of 4096 pairs behind, late %u times; error %u\n", s.chip_behind, s.chip_late,
              s.move_behind, s.move_late, s.error);
}

static int record(int mhz, int gain, double secs, const char *file) {
  FILE *f = std::fopen(file, "wb");
  if (!f)
    return std::perror(file), 1;
  // written after the end: a slow card must not hold up the reader
  std::vector<int8_t> all(static_cast<size_t>(secs * Cyw43Rx::kFs) * 2 / 512 * 512);
  Cyw43Rx rx;
  rx.start({.centres_mhz = {mhz}, .gain = gain});
  size_t at = 0;
  while (at < all.size())
    at += rx.read(&all[at], std::min<size_t>(all.size() - at, 65536));
  rx.stop();
  print(rx.stats());
  const bool ok = std::fwrite(all.data(), 1, all.size(), f) == all.size();
  return std::fclose(f) == 0 && ok ? 0 : (std::perror(file), 1);
}

static int test(double secs, double hop_ms) {
  Cyw43Config c;
  c.centres_mhz.clear();
  for (int k = 0; k < 80; k++)
    c.centres_mhz.push_back(2400 + k);
  c.first = 40, c.count = true, c.shift = 5;
  Cyw43Rx rx;
  rx.start(c);
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> got{0};
  uint64_t breaks = 0;
  std::exception_ptr failed;
  std::thread reader([&] {
    std::vector<int8_t> b(65536);
    uint16_t last = 0xffff;
    try {
      while (!stop) {
        const size_t n = rx.read(b.data(), b.size());
        for (size_t i = 0; i < n; i += 4)
          breaks += !cyw43_count_ok(&b[i], last);
        got += n / 2;
      }
    } catch (...) {
      failed = std::current_exception();
    }
  });
  const auto t0 = std::chrono::steady_clock::now();
  const auto t = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
  std::vector<uint64_t> want;
  unsigned seen = 0, wrong = 0;
  double slowest = 0;
  std::mt19937 rng(1);
  const uint64_t step = static_cast<uint64_t>(hop_ms * 1e-3 * Cyw43Rx::kFs), start = rx.position() + 500000;
  while (t() < secs && !failed) {
    if (step) {
      for (const unsigned done = rx.stats().hops; seen < done; seen++) {
        const auto h = rx.hopped(seen);
        wrong += h.sample != (want[seen] & ~1ull), slowest = std::max(slowest, h.us);
      }
      while (static_cast<double>(want.size() + 32) * hop_ms < secs * 1e3 && rx.hop_at(start + want.size() * step, static_cast<int>(rng() % 80)))
        want.push_back(start + want.size() * step);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  stop = true, reader.join();
  rx.stop();
  const auto s = rx.stats(); // (what the filter program says of itself is there once it has stopped)
  if (failed)
    std::rethrow_exception(failed);
  std::printf("%.1f s: %llu samples, %.3f MS/s, %llu breaks\n", t(), static_cast<unsigned long long>(got), static_cast<double>(got) / t() / 1e6, static_cast<unsigned long long>(breaks));
  if (step)
    std::printf("%u of %zu hops, %u not at their sample, retuned in at most %.1f us\n", seen, want.size(), wrong, slowest);
  print(s);
  return breaks || wrong || s.chip_late || s.move_late || (step && seen < want.size());
}

int main(int n, char **v) {
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  try {
    if (n == 6 && !std::strcmp(v[1], "rec"))
      return record(std::atoi(v[2]), std::atoi(v[3]), std::atof(v[4]), v[5]);
    if ((n == 3 || n == 4) && !std::strcmp(v[1], "test"))
      return test(std::atof(v[2]), n == 4 ? std::atof(v[3]) : 0);
  } catch (const std::exception &e) {
    return std::fprintf(stderr, "%s\n", e.what()), 1;
  }
  return std::fprintf(stderr, "wsdr_cyw43 rec MHZ GAIN SECONDS FILE | test SECONDS [HOP_MS]\n"), 2;
}
