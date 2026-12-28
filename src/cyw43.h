// SPDX-License-Identifier: GPL-2.0-only
// The CYW43439 (SDIO: the built-in Wi-Fi of an M5Stack Cardputer Zero) as a 2.4 GHz receiver: 5 MS/s of 8-bit I/Q without a
// gap, and hops that begin at a given sample. Receive only.
//
// It needs the driver of cypress/ and the chip at 164 MHz: cypress/tools/sdr-up.sh, which takes the Wi-Fi away until
// sdr-down.sh. Root (the driver's files are in debugfs). What runs on the chip: cypress/firmware/.
#pragma once

#include <cstdint>
#include <string>
#include <sys/types.h>
#include <vector>

namespace wsdr {

struct Cyw43Config {
  // Where to tune, in whole MHz (the sample clock is made from the carrier, and its ratio wants whole numbers), 2400 to 2480;
  // hops name an entry. The samples' 0 Hz is there; the receiver itself is tuned 5 MHz lower.
  std::vector<int> centres_mhz{2440};
  int first = 0;     // the entry to begin on
  int gain = 26;     // 0..32, 3 dB each. From 22 on the receiver's own noise is what is heard; 26 for weak signals
  int shift = 4;     // 2..5: which 8 of the sum's 13 bits are kept, 6 dB each. 4 fits every gain up to 30
  bool count = false; // a test: every second sample is a running 16-bit number instead (cyw43_count_ok)
};

class Cyw43Rx {
public:
  static constexpr double kFs = 5e6;
  static constexpr int kQueue = 32; // hops the chip can hold

  struct Stats {
    unsigned chip_behind = 0, chip_late = 0; // the filter program behind the radio: samples of 4096, and times lapped (after stop())
    unsigned move_behind = 0, move_late = 0; // the chip's CPU behind that, in pairs of samples, of 4096
    unsigned hops = 0;                       // from the queue
    double hop_us = 0;                       // the last one's retune
    unsigned error = 0;                      // of the program on the chip; 0: none
  };
  struct Hopped {
    uint64_t sample = 0; // where it began, modulo 2^33
    double us = 0;       // how long the retune took
  };

  Cyw43Rx() = default;
  ~Cyw43Rx();
  Cyw43Rx(const Cyw43Rx &) = delete;
  Cyw43Rx &operator=(const Cyw43Rx &) = delete;

  static bool present(); // is the driver of cypress/ there, with a chip?

  // Loads the chip and starts the stream; about 1 s, some more when the chip has to be started anew first (after each
  // stream). Throws std::runtime_error.
  void start(const Cyw43Config &c);
  // I Q I Q, signed 8 bits: up to n bytes (at least 512, in units of that), waiting up to 0.1 s; 0: none came. From sample 0 on
  // without a gap. The chip holds 26 ms: read on a thread of its own. Throws when that was not enough, or the chip failed.
  size_t read(int8_t *iq, size_t n);
  void stop(); // the chip's Wi-Fi firmware stands still from start() on; the next start() revives it

  // From one thread at a time, also while another reads:
  bool hop_at(uint64_t sample, int entry); // in order; a sample already past: at once. False: the queue is full
  void hop_now(int entry);                 // within some ms; the queued ones are void
  void set_gain(int gain);
  uint64_t position();                     // samples made so far, modulo 2^31 (7 minutes)
  Hopped hopped(unsigned k);               // the k-th queued hop, one of the last 32 done (stats().hops)
  Stats stats();

private:
  struct Op {
    uint32_t op, addr, val;
  };
  std::string _dir; // the driver's debugfs directory
  std::string _if;  // the network interface
  int _ops = -1, _ring = -1;
  bool _running = false;
  uint32_t _put = 0, _seq = 0;
  size_t _entries = 0;
  double _mhz = 163.2; // the chip's CPU
  double _last = 0;    // when the last samples came

  static std::string find(std::string *ifname);
  void open();
  void close();
  void reset();
  void begin(const Cyw43Config &c);
  void ops(const std::vector<Op> &o, uint32_t *r = nullptr, size_t n = 0);
  uint32_t get(uint32_t addr);
  void put(uint32_t addr, const void *data, size_t bytes);
};

// The next word of a Cyw43Config::count stream after `last` (the pair of samples at iq)?
inline bool cyw43_count_ok(const int8_t *iq, uint16_t &last) {
  const uint16_t v = static_cast<uint16_t>(static_cast<uint8_t>(iq[2]) | static_cast<uint8_t>(iq[3]) << 8);
  const bool ok = v == static_cast<uint16_t>(last + 1);
  last = v;
  return ok;
}

} // namespace wsdr
