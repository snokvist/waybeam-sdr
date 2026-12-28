// SPDX-License-Identifier: GPL-2.0-only
// The 8812BU (8822B, USB 3) as a receiver that follows a hopping link in the 2.4 GHz band: 5 MS/s around one channel at a time, and hops that
// begin at a given sample. The same calls as Cyw43Rx (the Cardputer Zero's own chip), so what follows a link there does here.
// Receive only.
//
// The radio hears 40 MHz at once. A hop within them is only arithmetic; the synthesizer moves (about 20 us, by the program on the chip) when
// a channel lies outside, and then to where it can stay longest.
#pragma once

#include <atomic>
#include <complex>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "session.h"
#include "stream88xx.h"

namespace wsdr {

struct HopRxConfig {
  int bus = -1;
  std::string port;
  std::vector<double> centres_mhz{2440}; // hops name an entry; the samples' 0 Hz is there. 2399 to 2480
  int first = 0;      // the entry to begin on
  double gain = 30;   // dB, as Receiver's
  int antenna = 1;    // 0: A, 1: B
  double beside_mhz = 0; // what is listened for lies so far above each centre (ExpressLRS's channels from whole MHz: 0.4): kept off the carrier
};

class HopRx {
public:
  static constexpr double kFs = 5e6;
  struct Stats {
    unsigned hops = 0, retunes = 0; // retunes: hops for which the synthesizer moved
    unsigned late = 0;              // of these, done more than 50 us after their time
    double late_max_us = 0;         // the most
    unsigned again = 0;             // register transfers repeated
    unsigned restarts = 0, dropped = 0; // of the stream; banks of 0.2 ms that are silence in the samples
    double end_max_us = 0;          // slowest bank, from its due time (200.8: too late)
    double level_db = -99;          // both of the last samples' antennas together: 0 is full scale (all 40 MHz)
    std::string error;              // why it restarted last
  };
  HopRx() = default;
  ~HopRx() { stop(); }
  HopRx(const HopRx &) = delete;
  HopRx &operator=(const HopRx &) = delete;

  void start(const HopRxConfig &c); // some seconds. Throws
  // Samples in order from 0 on without a gap (what was lost is silence), full scale 1. Waits up to 0.1 s; 0: none came. Throws when the radio is gone
  size_t read(std::complex<float> *x, size_t n);
  void stop();

  // From one thread at a time, also while another reads:
  bool hop_at(uint64_t sample, int entry); // in order; a sample already past: at once
  void hop_now(int entry);                 // the queued ones are void
  void set_gain(double gain);
  uint64_t position();                     // samples made so far
  Stats stats();
  std::vector<std::pair<uint64_t, int>> tunings(); // the synthesizer's, since the last call: from this sample on, 2407 + 5 x MHz

private:
  struct Bank {
    std::vector<uint8_t> d;
    uint64_t at; // its first sample, at 40 MS/s
  };
  struct Hop {
    uint64_t at;
    int entry;
    bool planned = false;
  };
  HopRxConfig _c;
  std::unique_ptr<Session> _s;
  LiveHops _orders;
  std::atomic<int> _igi{0};
  std::atomic<bool> _stop{false};
  std::thread _stream, _work;
  std::mutex _m; // everything below
  std::condition_variable _cv, _out_cv;
  std::deque<Bank> _in;
  std::deque<Hop> _hops;
  int _entry = 0;          // now
  int _planned_byte = 0;   // the synthesizer's after all orders so far
  std::deque<std::pair<uint64_t, int>> _tuned; // where it is: from this 40 MS/s sample on, the channel byte
  std::deque<double> _asked;                   // the orders the chip has not done yet: their times, 40 MS/s samples
  std::deque<int> _bytes;                      // and their channel bytes
  bool _replan = false;                        // the stream has begun anew: the synthesizer is where its last order done has left it
  uint32_t _arm0 = 0;      // REG 0x568 at sample 0
  uint32_t _run_arm = 0;   // and at this run's first, which was
  uint64_t _run_at = 0;    // this sample at 40 MS/s: the register turns over each 71 minutes, the samples do not
  uint64_t _newest = 0;    // the last bank's
  std::vector<std::pair<uint64_t, int>> _trace;
  bool _begun = false;
  std::deque<std::complex<float>> _out;
  uint64_t _made = 0;      // at 5 MS/s
  Stats _st;
  std::string _dead;

  void stream();
  void work();
  void plan(uint64_t now40);
  void fault(const std::string &why);
};

} // namespace wsdr
