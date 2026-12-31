// SPDX-License-Identifier: GPL-2.0-only
// Offline check of aic8800_unpack (aic8800_unpack.h) against the plain way, a sample at a time, for every byte and for lengths that
// end in the middle of the fast way's steps. Exit 0 = all pass. (The fast way is NEON: build this for arm64 to check that.)
#include "aic8800_unpack.h"

#include <cstdio>
#include <random>
#include <vector>

int main() {
  std::mt19937 g(1);
  std::vector<uint8_t> raw(4096);
  for (size_t i = 0; i < raw.size(); i++)
    raw[i] = static_cast<uint8_t>(i < 1024 ? i / 4 << (i % 4 * 2) : g());
  int bad = 0;
  for (const size_t n : {size_t{4}, size_t{12}, size_t{16}, size_t{20}, size_t{252}, raw.size()})
    for (const size_t at : {size_t{0}, size_t{4}, size_t{1000}}) {
      if (at + n > raw.size())
        continue;
      std::vector<int8_t> a(2 * n + 1, 99), b(2 * n + 1, 99); // (one more: nothing is written past the end)
      wsdr::aic8800_unpack(raw.data() + at, a.data(), n);
      for (size_t i = 0; i < n; i++) { // sample i: I from byte 3 or 2 of its word, Q from 1 or 0; the top nibble for the word's first two
        const uint8_t *w = raw.data() + at + i / 4 * 4;
        const unsigned k = i % 4, sh = k < 2 ? 4 : 0;
        b[2 * i] = static_cast<int8_t>(8 * (2 * ((w[3 - k % 2] >> sh) & 15) - 15));
        b[2 * i + 1] = static_cast<int8_t>(8 * (2 * ((w[1 - k % 2] >> sh) & 15) - 15));
      }
      if (a != b)
        bad++, std::printf("FAIL: %zu samples from byte %zu\n", n, at);
    }
  std::printf(bad ? "aic8800_unpack: %d wrong\n" : "aic8800_unpack: ok\n", bad);
  return bad != 0;
}
