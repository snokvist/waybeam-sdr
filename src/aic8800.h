// SPDX-License-Identifier: GPL-2.0-only
// The AIC8800D80 on SDIO (the built-in Wi-Fi of a Radxa Zero 3W and other RK3566 boards) as a receiver: 4+4-bit I/Q without a gap,
// one antenna. Receive only.
//
// It needs the driver and the firmware build of aic8800/: aic8800/tools/sdr-up.sh, which takes the Wi-Fi away until sdr-down.sh.
// Root. What runs on the chip: aic8800/firmware/stream.c.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>

#include "aic8800_unpack.h"

namespace wsdr {

struct Aic8800Config {
  double mhz = 5660;   // whole, 2350..2850 or 4850..6150
  bool fast = false;   // 40 MS/s, not 20
  unsigned gain = 255; // 255: automatic. 0..15: fixed, from the least to the most: that entry of the chip's gain table whatever its AGC picks
  uint32_t source = 0x00f10010; // where in the receiver the samples are taken (FINDINGS)
  uint32_t width = 0xffffffff;  // its bandwidth word; all ones: as the driver tuned it
  bool count = false;  // a test: a number in place of the first four of every 256 samples (aic8800_count_ok)
};

class Aic8800Rx {
public:
  static constexpr size_t kPacket = 30976; // samples

  struct Stats { // after stop(), from the chip
    uint32_t packets = 0, sent = 0, dropped = 0; // dropped: with no buffer free
    uint32_t end = 0;                            // 2: as stop() asked. 1: the host took no packet for 0.2 s (some 200 dropped then).
                                                 // 3: the chip's MAC did not come back from a hop: aic8800/tools/sdr-up.sh again
    uint32_t late = 0;                           // times the chip did not keep up with its recorder: each a new start of it, and
                                                 // a gap in the blocks' sample numbers
    double half_us = 0, worst_us = 0;            // from a half's end until it was packed, on average and at worst: it has to be
                                                 // under the half's own time, 16384 samples
    uint32_t queue = 0;                          // the most packets that waited, of 6
    double worst_send_us = 0, seconds = 0;
    uint32_t tuned = 0, refused = 0;             // of hop_now(): done, and not (tune_error says why of the last)
    uint32_t tune_error = 0;                     // 1: no frequency for it, 2: the chip's MAC did not come to rest in 1 ms (nothing changed)
    double idle_us = 0, tuned_us = 0, tune_us = 0; // the last one: until the MAC rested, until tuned, until it was back
  };
  struct Block {
    uint64_t sample = 0; // its first one's number: more than kPacket after the last block's where packets were lost, where the
                         // chip did not keep up (Stats::late), or after a hop
    uint32_t packet = 0;
    uint32_t mhz = 0;    // where its samples were taken: all of them, a hop begins a block
    uint32_t tuned = 0;  // hops and changes of gain done before it
    uint8_t gain = 255;  // as Aic8800Config::gain, for its samples
    uint8_t agc = 0;     // what the chip's AGC last chose, dB (with a fixed gain it still chooses, to no effect)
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
  static constexpr double rate_of(bool fast) { return fast ? 40e6 : 20e6; } // samples a second, at any frequency (measured)
  // Another frequency for the running stream, from any thread but not during start() or stop(). True says only that the chip was
  // told (it takes some 5 ms); false: no stream yet, or a driver that does not know this. Whether it tuned the blocks say: from the
  // first with Block::mhz of the new one on; some 1 ms of samples are missing. One that the chip refused
  // changes nothing but Stats::refused (the MAC was in a frame for longer than the chip waits: ask again). Any frequency of both bands.
  bool hop_now(double mhz);
  // Another gain for the running stream, as Aic8800Config::gain; else as hop_now(): Block::gain says from where on
  bool set_gain(unsigned gain);
  // The next packet, waiting up to 0.2 s for it; nullptr: none came. It is where the driver received it, no copy: kPacket bytes,
  // 4+4 bits (aic8800_unpack()) or the count, good until the call after. The driver holds 64 packets, so read on a thread of its own.
  const uint8_t *next(Block &b);
  bool read(Block &b, int8_t *iq); // the same, as I Q I Q, signed 8 bits: 2 * kPacket bytes
  Stats stop();
  Rate measure(const Aic8800Config &c); // not while it streams

private:
  int _mem = -1, _iq = -1;
  const uint8_t *_ring = nullptr; // the driver's, of /dev/aiciq
  std::thread _call; // sits in the chip's answer, which comes at the stream's end
  bool _running = false;
  uint32_t _filter = 0, _last = 0, _id = 0;
  std::atomic<bool> _began{false}; // a packet has come: the chip's program has the chip, and takes hop_now()'s words (next() sets it,
                                   // on the reader's thread)
  uint64_t _blocks = 0;

  uint32_t get(uint32_t addr);
  void put(uint32_t addr, const void *data, size_t bytes);
  void put(uint32_t addr, uint32_t v) { put(addr, &v, 4); }
  void enter();
  void begin(const Aic8800Config &c);
  void prepare(const Aic8800Config &c);
  void call(const uint32_t *par, size_t words);
  bool tell(unsigned number);
  void leave();
  void release();
};

// A packet of an Aic8800Config::count stream: right?
bool aic8800_count_ok(const uint8_t *raw, uint64_t sample);

} // namespace wsdr
