// SPDX-License-Identifier: GPL-2.0-only
// The AIC8800D80 on SDIO (the built-in Wi-Fi of a Radxa Zero 3W and other RK3566 boards) as a receiver: 4+4-bit I/Q without a gap,
// one antenna. Receive only.
//
// It needs the driver and the firmware build of aic8800/: aic8800/tools/sdr-up.sh, which takes the Wi-Fi away until sdr-down.sh.
// Root. What runs on the chip: aic8800/firmware/stream.c.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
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
  bool in_place = false; // hop_at() without a new start of the recorder: only the 0.15 ms of the tune are missing. 20 MS/s
                         // only. Off: a tune at its sample starts the recorder anew and loses what its ring held, 0.5 to 1.3 ms.
                         // The recorder stands still while the chip tunes, and the chip's program counts that in by its own
                         // clock: what it is off adds up in Block::sample from tune to tune, until a tune by a new start
  int still = -138;      // in_place: 240ths of a microsecond that the recorder stands still beyond what the program times.
                         // Measured on the chip (aic8800/FINDINGS.md): Stats::off_sum and on say what is left of it
  unsigned renew = 128;  // in_place: after so many tunes one by a new start, which sets the count right. 0: never. What the
                         // count is off until then (Stats::off_min, off_max; FINDINGS.md, "Where the limits are"): every
                         // Block::sample is off by it; beyond 200 samples ahead or 256 behind, up to that many samples next
                         // to a tune's hole are of the frequency on its other side; beyond 512 behind, old samples come at
                         // the end of every 16384. Seen with an ExpressLRS link at 500 Hz: 57 behind to 217 ahead. Up to
                         // 128 a stretch has 8 tunes that waited for a frame at the most, which cannot make 512 by themselves
};

class Aic8800Rx {
public:
  static constexpr size_t kPacket = 30976; // samples, at most: Block::samples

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
    uint32_t placed = 0, waited = 0; // tunes in place, and those of them that waited for a Wi-Fi frame (timed to 3 us only:
                                     // each leaves up to 62 samples in the count, and counts as 16 tunes towards `renew`)
    uint32_t stretches = 0;          // runs of tunes in place, each ended by a new start of the recorder or by the stream's
    int off_sum = 0, off_min = 0, off_max = 0; // end: how far the recorder was from the chip's count at those ends, in samples
    double off_rms = 0;              // (as `ring`: with what a stop takes), summed, the least and the most, rms around the mean
    int ring = 0; // samples between where the recorder stopped and where the chip's count has it then: the same few in every
                  // stream (what a stop takes). After in_place tunes: that, and what the count is off since the last new start
  };
  struct Block {
    uint64_t sample = 0; // its first one's number, to the sample also after a hop: more than the last block's end where packets
                         // were lost, where the chip did not keep up (Stats::late), or after a hop
    uint32_t samples = kPacket; // fewer: hop_at() ended it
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
  // Another frequency from the sample `by` on, by the chip itself: it begins to tune kLead before (to 256 samples), and the
  // blocks say how it went: one ends where the tune began (Block::samples), the next is the first of the new frequency. Only
  // within 2350 to 2850 MHz, where a tune switches none of the chip's clocks. Up to 0.3 s ahead (0.15 at 40 MS/s), in the order
  // of their samples, 6 can wait in the chip; one whose sample has passed is done at once. It returns at once: the chip is told
  // on a thread of this, which takes about 4 ms a tune. False: no stream, no such frequency, or 8 wait to be told. What the chip
  // refused (Stats::refused) is not done. hop_now() and set_gain() drop those that wait, and wait themselves for one that is
  // being told (up to 4 ms).
  bool hop_at(uint64_t by, double mhz);
  static constexpr double kLead = 0.2e-3; // s: a tune within 2.4 GHz takes 0.13 ms (measured)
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
  bool _fast = false;
  struct Later {
    uint32_t at, mhz;
  };
  std::thread _teller;         // tells the chip what hop_at() was given
  std::mutex _mutex, _telling; // _later and _quit; one number for the chip at a time
  std::condition_variable _wake;
  std::deque<Later> _later;
  bool _quit = false;

  uint32_t get(uint32_t addr);
  void put(uint32_t addr, const void *data, size_t bytes);
  void put(uint32_t addr, uint32_t v) { put(addr, &v, 4); }
  void enter();
  void begin(const Aic8800Config &c);
  void prepare(const Aic8800Config &c);
  void call(const uint32_t *par, size_t words);
  bool tell(unsigned number);
  void teller();
  void leave();
  void release();
};

// A packet of an Aic8800Config::count stream: right?
bool aic8800_count_ok(const uint8_t *raw, uint64_t sample, size_t samples = Aic8800Rx::kPacket);

} // namespace wsdr
