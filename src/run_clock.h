// SPDX-License-Identifier: GPL-2.0-only
// RunClock: BankMeta::t_utc made steady, for clients that find missing samples by comparing time stamps (SoapySDR's timeNs).
//
// t_utc is each bank's own estimate and moves by up to tens of us within a run (CaptureClock), and as seconds since 1970 in a double it
// has steps of 238 ns: 10 samples at 40 MS/s. A client that expects the next read where the last one ended (CyberEther 2.1.0:
// to half a sample) sees samples missing all the time. Here the time is counted from the run's samples, in ns, and only drawn towards t_utc:
// by at most kSlew samples a bank, so two banks (a read of 16384) stay below half a sample. Banks that are missing
// (BankMeta::gap) are counted, so a real hole keeps its full length.
// Backwards it goes faster once it is more than kLate ahead (the run's first bank was read late): a quarter of a bank per bank, so a read never
// starts before the one it follows; clients look for time that is missing, not for too little of it.
// A new run, or a t_utc more than kStep ahead or kBack behind (the system clock was set), starts over at t_utc. So does, now and then, a card
// whose crystal is more than kSlew slower than the system clock (24 ppm; at 30 ppm once in 3 minutes): 802.11 allows 20.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "receiver.h"

namespace wsdr {

class RunClock {
public:
  static constexpr double kSlew = 0.2;    // samples a bank: 24 ppm
  static constexpr double kTau = 0.5;     // s: how fast a small difference is taken in
  static constexpr double kLate = 50e-6;  // s
  static constexpr double kStep = 1e-3, kBack = 10e-3; // s
  explicit RunClock(size_t bank_samples) : _len(bank_samples) {}
  // m does not follow on in time from the bank before
  bool breaks(const BankMeta &m) const { return fresh(m) || m.gap || jumps(ahead(m)); }
  void take(const BankMeta &m) {
    const double e = fresh(m) ? 0 : ahead(m);
    if (fresh(m) || jumps(e)) {
      _t0 = ns_of(m.t_utc);
      _n = 0;
      _off = 0;
    } else {
      const double most = kSlew * 1e9 / m.fs, bank = static_cast<double>(_len) * 1e9 / m.fs;
      _n += (1ull + m.gap) * _len;
      _off += e < -kLate * 1e9 ? std::max(e, -bank / 4) : std::clamp(e * bank / (kTau * 1e9), -most, most);
    }
    _gen = m.gen;
    _fs = m.fs;
  }
  // ns since the Unix epoch, of sample pos of the bank last taken
  long long at(size_t pos) const { return _t0 + std::llround(static_cast<double>(_n + pos) * 1e9 / _fs + _off); }
  // s (as a double holds it: 238 ns steps) -> ns
  static long long ns_of(double t) { return static_cast<long long>(std::floor(t)) * 1000000000 + std::llround((t - std::floor(t)) * 1e9); }

private:
  static bool jumps(double e) { return e > kStep * 1e9 || e < -kBack * 1e9; }
  bool fresh(const BankMeta &m) const { return m.gen != _gen || m.fs != _fs || m.gapped; } // (gapped: every bank is a separate capture)
  // t_utc against where the samples say m starts, ns
  double ahead(const BankMeta &m) const {
    return static_cast<double>(ns_of(m.t_utc) - _t0) - static_cast<double>(_n + (1ull + m.gap) * _len) * 1e9 / _fs - _off;
  }
  size_t _len;
  uint32_t _gen = 0;
  double _fs = 0, _off = 0; // _off: ns drawn towards t_utc so far
  long long _t0 = 0;        // the run's start, ns
  uint64_t _n = 0;          // samples from there to the bank last taken
};

} // namespace wsdr
