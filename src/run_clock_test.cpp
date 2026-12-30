// SPDX-License-Identifier: GPL-2.0-only
// Offline test of RunClock (run_clock.h): steady to half a sample in a read of two banks, on stamps as CaptureClock makes them.
#include "run_clock.h"

#include <cstdio>
#include <random>
#include <string>

using namespace wsdr;

static int bad = 0;
static void check(const std::string &what, bool ok, const std::string &got = {}) {
  std::printf("%s %s %s\n", ok ? "ok  " : "FAIL", what.c_str(), ok ? "" : got.c_str());
  bad += !ok;
}

int main() {
  constexpr size_t kN = 8192;
  constexpr double kEpoch = 1798640000.123; // (now: where a double has steps of 238 ns)
  for (const double fs : {2.5e6, 5e6, 10e6, 20e6, 40e6, 80e6})
    for (const double ppm : {-20., 0., 20.}) { // the card's crystal against the PC's clock
      std::mt19937 rng(1);
      std::exponential_distribution<double> late(1 / 15e-6); // the host's delay
      CaptureClock cc(kN / fs, false);
      RunClock rc(kN);
      double worst = 0, off = 0;
      long long prev[2] = {};
      const int banks = static_cast<int>(20 * fs / kN), settled = banks / 2;
      for (int k = 0; k < banks; k++) {
        const double cap = 100 + k * (kN / fs) * (1 + ppm * 1e-6);
        BankMeta m;
        m.gen = 7;
        m.fs = fs;
        m.t_utc = cc.stamp(cap + kN / fs + 50e-6 + late(rng), 50, 0) + kEpoch;
        if (k && rc.breaks(m))
          worst = 1e9;
        rc.take(m);
        const long long t = rc.at(0);
        if (k >= 2) // a read of 16384: CyberEther's test
        {
          const double drift = static_cast<double>(t - prev[k & 1]) * fs / 1e9 - 2. * kN;
          worst = std::max(worst, k < 50 ? drift : std::abs(drift)); // (the first banks may correct a late one, backwards)
        }
        prev[k & 1] = t;
        if (k > settled)
          off = std::max(off, std::abs(static_cast<double>(t - RunClock::ns_of(kEpoch)) * 1e-9 - cap));
      }
      const std::string n = std::to_string(fs / 1e6).substr(0, 4) + " MS/s, " + std::to_string(static_cast<int>(ppm)) + " ppm";
      check(n + ": steady to half a sample", worst < 0.5, std::to_string(worst) + " samples");
      check(n + ": follows the clock", off < 60e-6, std::to_string(off * 1e6) + " us off");
    }
  // the run's first bank is read late: right again within a few banks, no read starts before the one it follows, no forward jump
  for (const double fs : {2.5e6, 20e6, 40e6, 80e6})
    for (const double held : {150e-6, 600e-6, 3e-3}) {
      CaptureClock cc(kN / fs, false);
      RunClock rc(kN);
      double worst = 0, off = 0;
      long long prev = 0;
      bool back = false;
      for (int k = 0; k < 200; k++) {
        const double cap = 100 + k * (kN / fs);
        BankMeta m;
        m.gen = 7;
        m.fs = fs;
        m.t_utc = cc.stamp(std::max(cap, 100 + held) + kN / fs, 0, 0) + kEpoch;
        rc.take(m);
        const long long t = rc.at(0);
        if (k) {
          back = back || t <= prev;
          worst = std::max(worst, static_cast<double>(t - prev) * fs / 1e9 - kN);
        }
        prev = t;
        if (k >= 150)
          off = std::abs(static_cast<double>(t - RunClock::ns_of(kEpoch)) * 1e-9 - cap);
      }
      const std::string n = std::to_string(fs / 1e6).substr(0, 4) + " MS/s, first bank " + std::to_string(static_cast<int>(held * 1e6)) + " us late";
      check(n + ": never backwards", !back);
      check(n + ": no forward jump", worst < 0.25, std::to_string(worst) + " samples");
      check(n + ": right again", off < RunClock::kLate + 1e-6, std::to_string(off * 1e6) + " us off");
    }
  // holes, a new run, a clock that is set
  const double fs = 20e6, bank = kN / fs;
  RunClock rc(kN);
  BankMeta m;
  m.gen = 1;
  m.fs = fs;
  m.t_utc = kEpoch;
  check("the first bank starts a run", rc.breaks(m));
  rc.take(m);
  const long long t0 = rc.at(0);
  check("ns_of", t0 == RunClock::ns_of(kEpoch) && std::abs(static_cast<double>(t0 - 1798640000123000000)) < 240, std::to_string(t0));
  check("within a bank", rc.at(1001) - t0 == 50050);
  m.t_utc = kEpoch + bank;
  check("the next bank follows on", !rc.breaks(m));
  rc.take(m);
  m.gap = 1; // one bank missing
  m.t_utc = kEpoch + 3 * bank;
  check("a missing bank is a break", rc.breaks(m));
  rc.take(m);
  check("... of its full length", std::abs(static_cast<double>(rc.at(0) - t0) - 3 * bank * 1e9) < 20, std::to_string(rc.at(0) - t0));
  m.gap = 0;
  m.t_utc = kEpoch + 4 * bank + 1;
  check("a clock set by a second is a break", rc.breaks(m));
  rc.take(m);
  check("... and is taken over", std::abs(static_cast<double>(rc.at(0) - t0) - (4 * bank + 1) * 1e9) < 300);
  { // the system clock is set back by 5 ms: caught up with, but no read starts before the one it follows
    RunClock back(kN);
    BankMeta b;
    b.gen = 1;
    b.fs = 40e6;
    long long prev = 0;
    bool wrong = false;
    for (int k = 0; k < 400; k++) {
      b.t_utc = kEpoch + k * (kN / b.fs) - (k >= 100 ? 5e-3 : 0);
      wrong = wrong || (k && back.breaks(b));
      back.take(b);
      wrong = wrong || back.at(0) <= prev;
      prev = back.at(0);
    }
    check("a clock set back by 5 ms: never backwards", !wrong);
    check("... and caught up with", std::abs(static_cast<double>(prev - RunClock::ns_of(b.t_utc))) < 1e9 * RunClock::kLate + 300);
  }
  m.gen = 2;
  m.t_utc += bank;
  check("a new run is a break", rc.breaks(m));
  rc.take(m);
  m.gapped = true;
  m.t_utc += bank;
  check("gapped banks are separate", rc.breaks(m));
  std::printf("%s\n", bad ? "FAILED" : "all ok");
  return bad != 0;
}
