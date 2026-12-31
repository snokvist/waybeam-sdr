// SPDX-License-Identifier: GPL-2.0-only
// The AIC8800D80 on SDIO (the built-in Wi-Fi of a Radxa Zero 3W and other RK3566 boards) as a receiver: 4+4-bit I/Q without a gap,
// one antenna. Receive only.
//
// It needs the driver and the firmware build of aic8800/: aic8800/tools/sdr-up.sh, which takes the Wi-Fi away until sdr-down.sh.
// Root. What runs on the chip: aic8800/firmware/stream.c.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>

#include "aic8800_unpack.h"

namespace wsdr {

struct Aic8800Config {
  double mhz = 5660;   // a Wi-Fi channel's, as the driver allows it. The sample rate is a 250th of it: 22.64 MS/s here
  bool half = false;   // twice the samples
  uint32_t source = 0x00f00010; // where in the receiver the samples are taken. 0x00f10010 is over full scale here (FINDINGS)
  uint32_t width = 0xffffffff;  // its bandwidth word; all ones: as the driver tuned it
  bool count = false;  // a test: numbers in place of samples (aic8800_count_ok)
};

class Aic8800Rx {
public:
  static constexpr size_t kPacket = 23040; // samples

  struct Stats { // after stop(), from the chip
    uint32_t packets = 0, sent = 0, dropped = 0; // dropped: with no buffer free
    uint32_t end = 0;                            // 2: as stop() asked. 1: the host took no packet for 0.2 s (some 200 dropped then)
    uint32_t late = 0;                           // halves of the ring taken too late: what was in them is not to be trusted
    double worst_us = 0;                         // from a half's end until it was packed
    uint32_t queue = 0;                          // the most packets that waited, of 8
    double worst_send_us = 0, seconds = 0;
  };
  struct Block {
    uint64_t sample = 0; // its first one's number: more than kPacket after the last block's where packets were lost
    uint32_t packet = 0;
  };
  struct Rate {
    double msps[8]; // measured over 8 lengths of time, each twice the one before
  };

  Aic8800Rx() = default;
  ~Aic8800Rx();
  Aic8800Rx(const Aic8800Rx &) = delete;
  Aic8800Rx &operator=(const Aic8800Rx &) = delete;

  static bool present(); // is the driver of aic8800/ there, with a chip?

  void start(const Aic8800Config &c); // throws std::runtime_error
  double rate() const { return _fs; } // samples a second
  // The next packet, waiting up to 0.2 s for it; nullptr: none came. It is where the driver received it, no copy: kPacket bytes,
  // 4+4 bits (aic8800_unpack()) or the count, good until the call after. The driver holds 64 packets, so read on a thread of its own.
  const uint8_t *next(Block &b);
  bool read(Block &b, int8_t *iq); // the same, as I Q I Q, signed 8 bits: 2 * kPacket bytes
  Stats stop();
  Rate measure(const Aic8800Config &c, double fs); // not while it streams; fs: about what is expected

private:
  int _mem = -1, _iq = -1;
  const uint8_t *_ring = nullptr; // the driver's, of /dev/aiciq
  std::thread _call; // sits in the chip's answer, which comes at the stream's end
  double _fs = 0;
  bool _running = false;
  uint32_t _filter = 0, _last = 0, _id = 0;
  uint64_t _blocks = 0;

  uint32_t get(uint32_t addr);
  void put(uint32_t addr, const void *data, size_t bytes);
  void put(uint32_t addr, uint32_t v) { put(addr, &v, 4); }
  void prepare(const Aic8800Config &c);
  void leave();
  void release();
};

// A packet of an Aic8800Config::count stream: right?
bool aic8800_count_ok(const uint8_t *raw, uint64_t sample);

} // namespace wsdr
