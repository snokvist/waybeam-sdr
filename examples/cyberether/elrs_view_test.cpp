// SPDX-License-Identifier: GPL-2.0-only
// Offline: two made ExpressLRS links (250 and 50 Hz) at 80 MS/s, in noise and with Wi-Fi-like wide bursts over them, through elrs_view.cpp:
// are both found, with their sticks, and are their packets where they belong in the hop map? Nothing is transmitted.
#include "elrs/elrs.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

extern "C" {
void *ev_new();
void ev_free(void *);
void ev_feed(void *, const float *, size_t, double, double);
int ev_row(void *, float *);
size_t ev_json(void *, char *, size_t);
}

using cf = std::complex<float>;
using namespace studio::elrs;
constexpr double kFs = 80e6, kHz = 2440e6, kSeconds = 1.6;
static int g_fail = 0;
#define CHECK(c) ((c) ? void() : (void)(std::printf("FAIL line %d: %s\n", __LINE__, #c), g_fail++))

struct Made {
  double t;
  int channel;
};

// A link's packets into x: LoRa chirps, sticks (ch1 = 100, ch2 = 300, ch3 = 700, ch4 = 900), a new channel every hop
static std::vector<Made> add_link(std::vector<cf> &x, int rate, uint16_t seed, float level, int step, double start) {
  const Mode &m = *mode_for(rate);
  uint8_t b[kBytes] = {0};
  const uint64_t w = 100ull | 300ull << 10 | 700ull << 20 | 900ull << 30;
  for (int i = 0; i < 5; i++)
    b[1 + i] = uint8_t(w >> (8 * i));
  b[6] = 0x80; // channel 5: armed
  set_crc(b, seed);
  std::vector<int> pay;
  symbols_from_bytes(b, m, pay);
  struct Sym {
    int value;
    bool down;
    double len;
  };
  std::vector<Sym> seq(size_t(m.preamble), Sym{0, false, 1});
  seq.insert(seq.end(), {{8, false, 1}, {16, false, 1}, {0, true, 1}, {0, true, 1}, {0, true, 0.25}});
  seq.insert(seq.end(), size_t(m.fine_syms), Sym{1, false, 1});
  for (int v : pay)
    seq.push_back({v, false, 1});
  std::vector<Made> made;
  int n = 0;
  for (double t0 = start; t0 + m.burst_s() < kSeconds - 0.02; t0 += m.slot_us * 1e-6, n++) {
    const int ch = (7 + n / m.hop_every * step) % 80;
    made.push_back({t0, ch});
    const double f0 = (2400.4 + ch) * 1e6 - kHz, chips = 1 << m.sf;
    double ph = 0, at = t0;
    size_t i = size_t(t0 * kFs);
    for (const Sym &s : seq) {
      const double end = at + s.len * m.symbol_s();
      for (; double(i) / kFs < end; i++) {
        const double u = std::fmod(s.value + (double(i) / kFs - at) * kBw, chips), f = (s.down ? 0.5 - u / chips : u / chips - 0.5) * kBw + f0;
        ph = std::fmod(ph + 2 * M_PI * f / kFs, 2 * M_PI);
        x[i] += std::polar(level, float(ph));
      }
      at = end;
    }
  }
  return made;
}

int main() {
  std::vector<cf> x(size_t(kFs * kSeconds) / 65536 * 65536);
  std::minstd_rand rng(1);
  std::vector<float> noise(1 << 20);
  std::normal_distribution<float> g(0, 0.01f);
  for (float &v : noise)
    v = g(rng);
  for (size_t i = 0; i < x.size(); i += 4096) { // (stretches of one long noise, from anywhere in it)
    const size_t from = rng() % (noise.size() - 8192);
    for (size_t k = 0; k < 4096; k++)
      x[i + k] = {noise[from + k], noise[from + 4096 + k]};
  }
  for (int n = 0; n < 150; n++) { // wide bursts of 0.2 ms, 20 MHz: noise held for 4 samples, around 2412, 2437 or 2462 MHz
    const size_t at = size_t(rng()) % (x.size() - 16000);
    const double f = (std::array{2412., 2437., 2462.}[size_t(n % 3)] * 1e6 - kHz) / kFs * 2 * M_PI;
    for (size_t k = 0; k < 16000; k++)
      x[at + k] += 10.f * cf(noise[at % 500000 + k / 4], noise[at % 500000 + 200000 + k / 4]) * std::polar(1.f, float(std::fmod(f * double(k), 2 * M_PI)));
  }
  const uint16_t ids[2] = {0x1235, 0x2A47};
  const auto fast = add_link(x, 250, ids[0], 0.02f, 37, 0.0101), slow = add_link(x, 50, ids[1], 0.01f, 23, 0.0052);

  void *v = ev_new();
  std::vector<char> text(65536);
  const auto json = [&] { return ev_json(v, text.data(), text.size()) ? std::string(text.data()) : std::string(); };
  const auto number = [](const std::string &s, const std::string &key, size_t from = 0) {
    const size_t at = s.find("\"" + key + "\":", from);
    return at == std::string::npos ? NAN : std::atof(s.c_str() + at + key.size() + 3);
  };
  std::vector<std::array<float, 80>> rows;
  std::array<float, 80> r;
  for (size_t i = 0; i < x.size(); i += 65536) {
    ev_feed(v, reinterpret_cast<const float *>(&x[i]), 65536, kFs, kHz);
    for (int wait = 0; number(json(), "now") < double(i) / kFs - 0.05 && wait < 5000; wait++) // (not faster than it can)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    while (ev_row(v, r.data()))
      rows.push_back(r);
  }
  for (int wait = 0; number(json(), "now") < double(x.size()) / kFs - 1e-6 && wait < 5000; wait++)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  const std::string s = json();
  std::printf("%s\n", s.c_str());
  CHECK(number(s, "channels") == 80);
  CHECK(number(s, "dropped") == 0);
  const std::vector<Made> *made[2] = {&fast, &slow};
  for (int k = 0; k < 2; k++) {
    char id[16];
    std::snprintf(id, sizeof id, "\"%04X\"", ids[k]);
    const size_t at = s.find(id);
    CHECK(at != std::string::npos);
    if (at == std::string::npos)
      continue;
    CHECK(number(s, "rate", at) == (k ? 50 : 250));
    CHECK(number(s, "packets", at) >= 0.85 * double(made[k]->size()));
    CHECK(number(s, "arm", at) == 1);
    CHECK(s.compare(s.find("\"sticks\":", at), 26, "\"sticks\":[100,300,700,900]") == 0);
  }
  CHECK(std::count(s.begin(), s.end(), '{') == 3); // these two and no other
  // The map: each packet's middle lies in a row that has it at its channel
  const double row_s = 65536 / kFs;
  int looked = 0, there = 0;
  for (int k = 0; k < 2; k++)
    for (const Made &p : *made[k]) {
      const size_t i = size_t((p.t + mode_for(k ? 50 : 250)->burst_s() / 2) / row_s);
      if (i < rows.size())
        looked++, there += rows[i][size_t(p.channel)] >= 0.7f;
    }
  int marked = 0;
  for (const auto &q : rows)
    for (float c : q)
      marked += c >= 0.7f;
  std::printf("hop map: %zu rows, %d of %d packets at their place, %d marks\n", rows.size(), there, looked, marked);
  CHECK(looked > 200 && there >= 0.85 * looked);
  // Another frequency: everything anew, no link left
  ev_feed(v, reinterpret_cast<const float *>(x.data()), 65536, kFs, 5180e6);
  for (int wait = 0; number(json(), "channels") != 0 && wait < 2000; wait++)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  CHECK(json().find("\"links\":[]") != std::string::npos);
  ev_free(v);
  std::printf(g_fail ? "%d FAILED\n" : "all passed\n", g_fail);
  return g_fail != 0;
}
