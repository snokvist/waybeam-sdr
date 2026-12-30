// SPDX-License-Identifier: GPL-2.0-only
// ExpressLRS 2.4 GHz, the LoRa rates: one burst of samples -> symbols -> the 8 packet bytes -> stick values.
// What the bits go through was measured on a link (wifi-sdr FINDINGS "Two adapters at once"); the SX1280's
// "long interleaved 4/8" coding is not in its data sheet:
//   symbol value - 1 (the leading symbols of the SF >= 7 rates carry 2 bits less: value / 4, rounded);
//   Gray (v ^ v >> 1); the bits of all symbols in a row, low bit first: bit b of codeword c is number
//   16 * b + c; a codeword is LoRa's Hamming(8,4), b0 its top bit; two codewords a byte, low half first;
//   LoRa's whitening; then the ExpressLRS packet: type (2 bits) and the CRC's top 6 bits in byte 0, four
//   10-bit sticks in bytes 1..5, the switches in byte 6, the CRC's low byte in byte 7.
// The 14-bit CRC starts from a seed made of the link's binding phrase, so the seed a packet's CRC is right
// with (seed_of) is the same for every packet of one link and tells links apart; seed_matches says whether
// it is a given phrase's.
#pragma once

#include <array>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace studio::elrs {

constexpr double kBw = 812500.0; // every LoRa rate's chirp bandwidth, Hz
constexpr int kBytes = 8, kFullBytes = 13; // a packet; one of the 8-channel rates (333 and 100 Hz)

struct Mode {
  int rate_hz;      // packets a second
  int sf;           // a symbol is 2^sf chips of 1 / kBw
  int preamble;     // up-chirps before the sync word
  int payload_syms; // after the sync word, the 2.25 down-chirps and fine_syms
  int short_syms;   // leading payload symbols that carry sf - 2 bits
  int fine_syms;    // extra up-chirps of value 1 after the down-chirps (SF 5 and 6)
  int hop_every;    // packets on one channel
  int bytes = kBytes;
  int slot_us = 0;  // from one packet to the next
  int code = 8;     // bits a codeword of 4: 8, or 6 (a wrong bit is seen then, not corrected)
  double symbol_s() const { return double(1 << sf) / kBw; }
  double burst_s() const { return (preamble + 4.25 + fine_syms + payload_syms) * symbol_s(); }
};
const Mode *mode_for(int rate_hz); // 50, 100, 150, 250, 333, 500; nullptr for the others (the FLRC ones)

// The payload's symbol values for m.bytes bytes, and back. bytes_from_symbols corrects one wrong bit a codeword
// (fixed counts them) and fails on more.
void symbols_from_bytes(const uint8_t *bytes, const Mode &m, std::vector<int> &syms);
bool bytes_from_symbols(const int *syms, const Mode &m, uint8_t *bytes, int *fixed = nullptr);

uint16_t crc14(const uint8_t *data, size_t n, uint16_t seed);
uint16_t seed_of(const uint8_t bytes[kBytes]);             // the seed this packet's CRC is right with
void set_crc(uint8_t bytes[kBytes], uint16_t seed);        // (tests, and a transmitter's side)
uint16_t crc16(const uint8_t *data, size_t n, uint16_t seed);
// A packet of 13 bytes (their CRC has 16 bits) as the one of 8 that says the same: four sticks on the same scale, channel 5,
// link statistics or a sync packet; what has no place in it is kData. Returns its seed, in the same 14 bits
uint16_t from_full(const uint8_t full[kFullBytes], uint8_t bytes[kBytes]);
std::array<uint8_t, 6> uid_of_phrase(const std::string &phrase);
// Is seed the phrase's? The firmware's OTA version is folded into the seed: 3 in its low bits, 4 eight bits further up.
bool seed_matches(uint16_t seed, const std::string &phrase, int *ota_version = nullptr);

enum : int { kSticks = 0, kData = 1, kSync = 2, kTelemetry = 3 }; // byte 0's low 2 bits
inline int packet_type(const uint8_t bytes[kBytes]) { return bytes[0] & 3; }
void sticks_of(const uint8_t bytes[kBytes], int ch[4]); // 0..1023 each; a stick packet's

// One burst's samples to its payload symbols. Not for two threads at once: one Demod each.
class Demod {
public:
  struct Info {
    double first_sample = 0; // where in x the preamble begins
    double cfo_hz = 0;       // the burst's carrier against f_off_hz
    float sharp = 0;         // the weakest payload symbol's peak, as its share of that symbol's spectrum
    bool mirrored = false;   // its chirps run the other way: a link whose UID ends in an even byte
  };
  Demod(const Mode &m, double fs); // fs: 20, 40 or 80 MS/s (a multiple of 5); throws std::invalid_argument
  ~Demod();
  Demod(const Demod &) = delete;
  Demod &operator=(const Demod &) = delete;
  // x[0..n): one burst, at least 4 preamble chirps and the whole payload inside; f_off_hz: its channel's centre
  // in these samples. False when no preamble and sync word are found on that channel (a burst a channel away
  // is not taken: its carrier offset is out of range). A burst folded in from outside the span sits on a
  // channel like any other: the caller tells those by level. The sync word is looked for in the first `head` samples (0: in all),
  // and only where it is found the rest is filtered: most bursts of a rate's length are Wi-Fi's.
  bool run(const std::complex<float> *x, size_t n, double f_off_hz, std::vector<int> &syms, Info *info = nullptr, size_t head = 0);
  // The same burst as two antennas have it, z's power times `weigh` (which makes their noise alike): each symbol from both
  bool run(const std::complex<float> *x, const std::complex<float> *z, float weigh, size_t n, double f_off_hz, std::vector<int> &syms, Info *info = nullptr, size_t head = 0);
  // The same while the burst still comes in: open() once, then go_on() each time there is more of it, x[0..have) of the n samples it is to
  // have in the end. Each symbol is read as soon as it is there, so little is left to do after the last one. To the same result as run(), which is one step.
  // syms: the same one each time, it holds what has been read so far.
  // way: how the link's chirps run, where that is known (by the last bit of its UID): the others are not looked for, and the sync word is
  // looked for along the way too. That goes best when the preamble begins a whole number of symbols into x.
  // With Way::Any nothing is done before `head` samples are there: without a head, all of it at the end.
  enum class Step { More, No, Read };
  enum class Way { Any, Usual, Mirrored };
  void open(size_t n, double f_off_hz, size_t head = 0, Way way = Way::Any);
  Step go_on(const std::complex<float> *x, size_t have, std::vector<int> &syms, Info *info = nullptr);

private:
  struct Impl;
  std::unique_ptr<Impl> _d;
  Step go_on(const std::complex<float> *x, const std::complex<float> *z, size_t have, std::vector<int> &syms, Info *info);
};

// A packet found in a span's samples.
struct Packet {
  double t = 0;      // where its preamble begins (s), on the clock of feed's t_end ...
  double t_utc = 0;  // ... and on that of feed's utc_end
  double mhz = 0;    // its channel (2400.4 + k)
  double dur_us = 0; // the burst, as the detector saw it
  int rate_hz = 0;
  uint16_t seed = 0; // the seed its CRC is right with: its link's
  float db = 0;      // the burst over its channel's noise floor
  uint8_t bytes[kBytes] = {0};
  uint8_t full[kFullBytes] = {0}; // as it was sent, at an 8-channel rate (its telemetry has more than bytes can say)
  int type = 0; // what it is (kSticks ..), in ExpressLRS 4 too, where byte 0 alone does not say it
  double cfo_hz = 0; // its carrier against its channel's (Demod::Info)
  int ota = 0;  // its link's OTA version, 3 or 4; 0: not known yet (no sync packet so far; one of version 3)
  int nonce = -1; // its link's packet counter, 0 .. 255, with it; -1: not known (the Scanner does not say it, fpvNOW's ElrsSlots does)
};

// A whole span's samples to the packets of the ExpressLRS links in it. A short-time spectrum gives the power in
// each of the band's channels (2400.4 + k MHz, k = 0..79) every 51.2 us; a narrow burst of a rate's length on one
// channel is demodulated. A seed counts as a link from its third packet (after 7 s without one it starts again):
// before that, and for a burst that does not decode (not on a 2.5 MHz span: most are on no channel of it), missed()
// counts.
// The seed a packet reads as is its link's in ExpressLRS 3 with "hybrid" switches. With "wide" switches a stick packet's
// CRC also takes in its place in the hop, 1 to the hop interval, in byte 0: it reads as seed ^ place << 8, and two of one
// hop give the seed. In ExpressLRS 4 every packet but a sync packet takes in the link's packet counter: it reads as
// seed ^ counter (8 bits). A sync packet always reads as the link's own seed, and carries the bytes of the UID the seed is
// made of, so it proves itself: such a link is known from its first one (about every 5 s, without a receiver much more
// often, on 2440.4 MHz). Until then the packets, which look like a family of links, are held back. Packet::seed is the
// link's. (Version 4 from its source, and tried on made packets only.)
// Weak packets: a burst is seen by itself only from about 9 dB over the noise in its channel, and can be read at -3 (250 Hz)
// to -9 dB (50 Hz). So a link that is known is followed: its packets come at even times, so the power of each channel is
// summed over the whole of the next one's, and the few channels that stand out are tried. A packet found so counts only if it
// is that link's.
class Scanner {
public:
  Scanner();
  ~Scanner();
  Scanner(const Scanner &) = delete;
  Scanner &operator=(const Scanner &) = delete;
  // fs: 2.5, 5, 10, 20, 40 or 80 MS/s (anything else finds nothing); centre_hz: the samples' centre frequency.
  void reset(double fs, double centre_hz);
  // A link expected by its phrase (the seed of its sync packets): it counts from its first packet, not its third. Kept over a reset.
  // other: a second such seed (a phrase has one in ExpressLRS 3 and one in 4)
  void expect(uint16_t seed, int other = -1);
  // Contiguous samples, in order; t_end, utc_end: the times (s) just after the last one, on two clocks.
  // (at 80 MS/s not more than 65536 samples at a time, or weak 50 Hz packets are out of the ring when they are looked for)
  // z: the same from a second antenna, or none (all the time, or never, between two resets). A strong packet is read from the one
  // that hears it better, a weak one from both
  void feed(const std::complex<float> *x, size_t n, double t_end, double utc_end, std::vector<Packet> &out, const std::complex<float> *z = nullptr);
  // Samples were lost before the next feed: no burst spans the hole (the channels' floors and the links stay).
  // (lost: how many, when that is known. When it is not, weak packets are looked for again only after the next strong one)
  void gap(uint64_t lost = 0);
  uint64_t missed(int rate_hz) const; // bursts of that rate's length that gave no packet, since the Scanner was made
  // Is there a link at one of the rates that are not read (F1000, F500, D500, D250: FLRC, not LoRa)? Told by its bursts of
  // 0.39 ms, which begin on a beat of 1 ms and hop: at 9 dB over the noise or more, within 2 s. (The idea of telling a link so
  // is fpvDROID's, its pull request #216)
  bool unread() const;
  int channels() const;               // of the 80, those inside the span (+-0.4 MHz each)

private:
  struct Impl;
  std::unique_ptr<Impl> _d;
};

} // namespace studio::elrs
