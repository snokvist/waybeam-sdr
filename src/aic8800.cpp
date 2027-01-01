// SPDX-License-Identifier: GPL-2.0-only
#include "aic8800.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "aic8800_fw.h"

extern char **environ;

namespace wsdr {
namespace {
// aic8800/firmware/stream.c, and the firmware it was made for
constexpr uint32_t kCode = aic8800_fw::stream_at, kRes = 0x174000, kPar = 0x174800, kMagic = 0x174ff0;
constexpr uint32_t kVersion = 0x12001c, kHook = 0x152984, kOrig = 0x152519; // the "read memory" command's handler
constexpr uint32_t kFilter = 0x40320060; // 0: no Wi-Fi frames, which would land in the ring and crash the firmware
constexpr double kClock = 240e6;
constexpr uint32_t kId = 0x1748fc; // a number of ours that the chip puts into every packet of the stream
constexpr size_t kHeader = 64, kSlot = 32768, kSlots = 64; // a packet's header (its words: stream.c); the driver's ring
enum { H_NUMBER = 1, H_CHUNK, H_ID, H_MHZ = 6, H_TUNED, H_GAIN, H_PARTS, H_SUB };
constexpr unsigned long kCall = _IOWR('a', 1, uint32_t), kTell = _IOW('a', 2, uint64_t), kSend = _IOW('a', 3, uint64_t[2]);

// A number for the chip's program as it takes it (stream.c): digits of base 6, the first first, each as 1..6 in bits 3, 2 and 0 of
// a byte, a 7 the same way after them, then zeros. The first digit makes the sum of them all a multiple of 6. `digits` without it
void digits_of(uint64_t v, int digits, uint8_t *out) {
  unsigned sum = 0;
  for (int i = digits; i > 0; i--, v /= 6)
    out[i] = static_cast<uint8_t>(v % 6), sum += out[i];
  out[0] = static_cast<uint8_t>((6 - sum % 6) % 6);
  for (int i = 0; i <= digits; i++)
    out[i] = static_cast<uint8_t>(((out[i] + 1) & 6) << 1 | ((out[i] + 1) & 1));
  out[digits + 1] = 13;
}

// What `iw` takes: the driver's list of Wi-Fi channels. For those the firmware changes channel by itself
bool listed(long mhz) {
  return (mhz >= 2412 && mhz <= 2472 && (mhz - 2412) % 5 == 0) || (mhz >= 5180 && mhz <= 5320 && (mhz - 5180) % 20 == 0) ||
         (mhz >= 5500 && mhz <= 5720 && (mhz - 5500) % 20 == 0) || (mhz >= 5745 && mhz <= 5825 && (mhz - 5745) % 20 == 0);
}
// A listed one in the same band, from where the program goes on
long anchor(long mhz) { return mhz < 4000 ? 2437 : 5745; }

void run(std::vector<std::string> a) {
  std::vector<char *> v;
  for (auto &s : a)
    v.push_back(s.data());
  v.push_back(nullptr);
  pid_t pid = -1;
  int st = 0;
  if (const int e = posix_spawnp(&pid, v[0], nullptr, nullptr, v.data(), environ))
    throw std::runtime_error(a[0] + ": " + std::strerror(e));
  if (::waitpid(pid, &st, 0) < 0 || st != 0)
    throw std::runtime_error(a[0] + " " + a[1] + " ... failed");
}

std::string interface() {
  std::string name;
  if (DIR *d = ::opendir("/sys/class/net")) {
    while (const dirent *e = ::readdir(d)) {
      char to[256];
      const std::string p = std::string("/sys/class/net/") + e->d_name + "/device/driver";
      if (const ssize_t n = ::readlink(p.c_str(), to, sizeof to); n > 0 && std::string(to, static_cast<size_t>(n)).ends_with("/aicwf_sdio"))
        name = e->d_name;
    }
    ::closedir(d);
  }
  return name;
}

} // namespace

bool Aic8800Rx::present() { return ::access("/dev/aicsdr", F_OK) == 0 && ::access("/dev/aiciq", F_OK) == 0; }

Aic8800Rx::~Aic8800Rx() {
  try {
    stop();
  } catch (const std::exception &) {
  }
  release();
}

void Aic8800Rx::leave() {
  if (_ring)
    ::munmap(const_cast<uint8_t *>(_ring), kSlot * kSlots);
  _ring = nullptr;
  if (_iq >= 0)
    ::close(_iq);
  _iq = -1;
}

void Aic8800Rx::release() {
  leave();
  if (_mem >= 0)
    ::close(_mem);
  _mem = -1;
}

uint32_t Aic8800Rx::get(uint32_t addr) {
  uint32_t v = 0;
  if (::pread(_mem, &v, 4, addr) != 4)
    throw std::runtime_error(std::string("the chip does not answer: ") + std::strerror(errno));
  return v;
}

void Aic8800Rx::put(uint32_t addr, const void *data, size_t bytes) {
  if (::pwrite(_mem, data, bytes, addr) != static_cast<ssize_t>(bytes))
    throw std::runtime_error(std::string("the chip does not take data: ") + std::strerror(errno));
}

// Tuned, and the program loaded, but not started
void Aic8800Rx::prepare(const Aic8800Config &c) {
  const std::string dev = interface();
  if (dev.empty())
    throw std::runtime_error("the AIC8800D80 has no network interface");
  const long mhz = std::lround(c.mhz);
  if (mhz < 2350 || mhz > 6150 || (mhz > 2850 && mhz < 4850))
    throw std::runtime_error("the AIC8800D80 is tuned to 2350..2850 or 4850..6150 MHz");
  run({"iw", "dev", dev, "set", "freq", std::to_string(listed(mhz) ? mhz : anchor(mhz)), "HT20"});
  if (_mem < 0 && (_mem = ::open("/dev/aicsdr", O_RDWR | O_CLOEXEC)) < 0)
    throw std::runtime_error(std::string("/dev/aicsdr: ") + std::strerror(errno));
  uint32_t hook = get(kHook); // (answered, so no stream runs)
  if (hook == (kCode | 1) || hook == 0x171001) // the last one's program was killed: the driver ended its stream, but this was left
                                               // (0x171001: by a build from before the program was moved)
    put(kHook, hook = kOrig);
  if (get(kVersion) != 0x06090101 || get(kHook - 4) != 0x400 || hook != kOrig)
    throw std::runtime_error("another firmware than the one this knows: aic8800/tools/sdr-up.sh again");
  const auto &fw = aic8800_fw::stream;
  put(kCode, fw, sizeof fw);
  for (size_t i = 0; i < sizeof fw / 4; i++)
    if (get(kCode + static_cast<uint32_t>(4 * i)) != fw[i])
      throw std::runtime_error("the program did not arrive whole in the chip");
  // The rest of the way by the program: the firmware's own change of channel, for any MHz. Also for a channel of the list: after
  // a hop the chip is elsewhere than the driver thinks, and "set freq" to where the driver thinks it is does nothing (measured)
  {
    const uint32_t par[9] = {0, 0, 0, 0, 0, 0, 2, static_cast<uint32_t>(mhz), c.gain < 16 ? c.gain : 255}, filter = get(kFilter);
    put(kFilter, 0); // no Wi-Fi frames on their way to the host while the chip's clocks change
    std::this_thread::sleep_for(std::chrono::milliseconds(5)); // and those on their way are there
    call(par, 9);
    put(kFilter, filter);
    if (const uint32_t e = get(kRes + 4 * 12))
      throw std::runtime_error("the chip does not tune to " + std::to_string(mhz) + " MHz (" + std::to_string(e) +
                               (e == 3 ? ": its MAC did not come back, aic8800/tools/sdr-up.sh again)" : ": aic8800.h, tune_error)"));
  }
}

// The program for something short of its own: it answers when that is done
void Aic8800Rx::call(const uint32_t *par, size_t words) {
  put(kPar, par, 4 * words);
  put(kRes, 0u);
  put(kHook, kCode | 1);
  uint32_t v = kMagic;
  const int e = ::ioctl(_mem, kCall, &v);
  put(kHook, kOrig);
  if (e != 0 || get(kRes) != 0x600d)
    throw std::runtime_error("no answer from the chip's program");
}

bool Aic8800Rx::hop_now(double mhz) { return tell(static_cast<unsigned>(std::lround(mhz))); }
bool Aic8800Rx::set_gain(unsigned gain) { return tell(gain < 16 ? gain : 255); }

// A number for the running stream's program, which does it at once: under 256 a gain, else MHz
bool Aic8800Rx::tell(unsigned m) {
  if (!_running || !_began || m >= 7776)
    return false;
  uint8_t b[8] = {};
  uint64_t w = 0;
  digits_of(m, 5, b);
  std::memcpy(&w, b, 8); // (the lowest byte goes first)
  std::lock_guard telling(_telling); // after a number that is on its way
  {
    std::lock_guard lock(_mutex);
    _later.clear(); // the chip drops those it has as well
  }
  return ::ioctl(_mem, kTell, &w) == 0;
}

bool Aic8800Rx::hop_at(uint64_t by, double mhz) {
  const long m = std::lround(mhz);
  const auto lead = static_cast<uint64_t>(kLead * rate_of(_fast));
  if (!_running || !_began || m < 2350 || m > 2850)
    return false;
  {
    std::lock_guard lock(_mutex);
    if (_later.size() >= 8)
      return false;
    _later.push_back({static_cast<uint32_t>((by > lead ? by - lead : 0) >> 8 & 0x7fff), static_cast<uint32_t>(m)});
  }
  _wake.notify_one();
  return true;
}

// The chip takes a digit at a time, and the driver leaves it 0.3 ms for each: not on the caller's thread
void Aic8800Rx::teller() {
  for (;;) {
    {
      std::unique_lock lock(_mutex);
      _wake.wait(lock, [this] { return _quit || !_later.empty(); });
      if (_quit)
        return;
    }
    std::lock_guard telling(_telling);
    uint8_t b[16] = {};
    {
      std::lock_guard lock(_mutex);
      if (_later.empty()) // (hop_now() came between)
        continue;
      digits_of(uint64_t{_later.front().at} * 7776 + _later.front().mhz, 11, b);
      _later.pop_front();
    }
    if (::ioctl(_mem, kSend, b) != 0) { // (the stream has ended, or an older driver: stop() says what the chip did)
    }
  }
}

// The packets' device, which one program can have at a time: first of all, so that a second one is told, and does not wait in the
// driver for the first one's stream to end
void Aic8800Rx::enter() {
  leave();
  if (!present())
    throw std::runtime_error("no AIC8800D80 with the driver of aic8800/ (aic8800/tools/sdr-up.sh)");
  if ((_iq = ::open("/dev/aiciq", O_RDWR | O_CLOEXEC)) < 0)
    throw std::runtime_error(errno == EBUSY ? "the AIC8800D80 is in use by another program" : std::string("/dev/aiciq: ") + std::strerror(errno) + (errno == EACCES ? " (this needs root)" : ""));
}

void Aic8800Rx::start(const Aic8800Config &c) {
  stop();
  enter();
  try {
    begin(c);
  } catch (...) {
    leave(); // (the next one opens it again)
    throw;
  }
}

void Aic8800Rx::begin(const Aic8800Config &c) {
  prepare(c);
  const uint32_t par[12] = {0xffffffff, c.width, c.source, c.fast ? 0x40u : 0x60u, static_cast<uint32_t>(16384 * kClock / rate_of(c.fast)), c.count ? 1u : 0u, 0,
                            static_cast<uint32_t>(std::lround(c.mhz)), c.gain < 16 ? c.gain : 255, c.in_place ? 1u : 0u,
                            static_cast<uint32_t>(c.still), c.renew};
  put(kPar, par, sizeof par);
  _id = static_cast<uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count());
  put(kId, _id);
  if (void *m = ::mmap(nullptr, kSlot * kSlots, PROT_READ, MAP_SHARED, _iq, 0); m != MAP_FAILED)
    _ring = static_cast<const uint8_t *>(m);
  else
    throw std::runtime_error(std::string("/dev/aiciq: no ring (an older driver than this?): ") + std::strerror(errno));
  _filter = get(kFilter);
  put(kFilter, 0);
  put(kHook, kCode | 1);
  _last = 0, _blocks = 0, _began = false, _running = true, _fast = c.fast, _quit = false;
  _later.clear();
  _call = std::thread([fd = _mem] {
    uint32_t v = kMagic;
    ::ioctl(fd, kCall, &v);
  });
  _teller = std::thread([this] { teller(); });
}

const uint8_t *Aic8800Rx::next(Block &b) {
  const uint8_t *p = nullptr;
  uint32_t h[11];
  do { // a packet of the stream before this one can still come: not ours
    uint32_t slot = 0;
    pollfd f{_iq, POLLIN, 0};
    if (_iq < 0 || ::poll(&f, 1, 200) <= 0)
      return nullptr;
    if (::read(_iq, &slot, sizeof slot) != static_cast<ssize_t>(sizeof slot) || slot >= kSlots)
      throw std::runtime_error(std::string("/dev/aiciq: ") + std::strerror(errno));
    p = _ring + slot * kSlot;
    std::memcpy(h, p, sizeof h);
  } while (h[H_ID] != _id);
  _blocks += h[H_CHUNK] - _last; // (the chip's number of it has 32 bits of 256 samples)
  _last = h[H_CHUNK];
  b.packet = h[H_NUMBER], b.sample = _blocks * 256 + h[H_SUB], b.samples = h[H_PARTS] * 256, b.mhz = h[H_MHZ], b.tuned = h[H_TUNED];
  b.gain = static_cast<uint8_t>(h[H_GAIN]), b.agc = static_cast<uint8_t>(h[H_GAIN] >> 8);
  _began = true;
  return p + kHeader;
}

bool Aic8800Rx::read(Block &b, int8_t *iq) {
  const uint8_t *raw = next(b);
  if (raw)
    aic8800_unpack(raw, iq, b.samples);
  return raw;
}

Aic8800Rx::Stats Aic8800Rx::stop() {
  Stats s;
  if (!_running)
    return s;
  _running = false;
  {
    std::lock_guard lock(_mutex);
    _quit = true;
  }
  _wake.notify_one();
  _teller.join();
  if (::write(_iq, "stop", 4) < 0) { // the driver sends the chip a message, on which its program ends
  }
  leave();
  _call.join();
  if (get(kRes) != 0x600d)
    throw std::runtime_error("the chip did not end its stream in order (aic8800/tools/sdr-up.sh again, if the next one does not start)");
  uint32_t r[26];
  for (uint32_t i = 0; i < 26; i++)
    r[i] = get(kRes + 4 * i);
  put(kHook, kOrig);
  put(kFilter, _filter);
  s.packets = r[1], s.sent = r[2], s.dropped = r[3], s.late = r[4], s.queue = r[6];
  s.half_us = r[17] ? 256.0 * r[16] / r[17] / (kClock / 1e6) : 0;
  s.worst_us = r[5] / (kClock / 1e6), s.worst_send_us = r[7] / (kClock / 1e6), s.seconds = r[8] / 1e6, s.end = r[9];
  s.tuned = r[11] & 0xffff, s.refused = r[11] >> 16, s.tune_error = r[12], s.idle_us = r[13], s.tuned_us = r[14], s.tune_us = r[15];
  s.ring = static_cast<int>((r[18] - r[19] + 16384) % 32768) - 16384; // (of the ring's 32768 samples)
  s.placed = r[20] & 0xffff, s.waited = r[20] >> 16, s.stretches = r[21];
  s.off_sum = static_cast<int>(r[22]), s.off_min = static_cast<int>(r[24]), s.off_max = static_cast<int>(r[25]);
  if (const double n = r[21]; n > 0)
    s.off_rms = std::sqrt(std::max(0.0, r[23] / n - (s.off_sum / n) * (s.off_sum / n)));
  return s;
}

Aic8800Rx::Rate Aic8800Rx::measure(const Aic8800Config &c) {
  stop();
  enter();
  struct Leave {
    Aic8800Rx &r;
    ~Leave() { r.leave(); }
  } leave_after{*this};
  prepare(c);
  const uint32_t par[7] = {0, c.width, c.source, c.fast ? 0x40u : 0x60u, 60000, 0, 1};
  double fs = rate_of(c.fast);
  put(kPar, par, sizeof par);
  put(kRes, 0u);
  _filter = get(kFilter);
  put(kFilter, 0);
  put(kHook, kCode | 1);
  uint32_t v = kMagic;
  const int e = ::ioctl(_mem, kCall, &v);
  if (e != 0 || get(kRes) != 0x600d)
    throw std::runtime_error("no answer from the probe");
  put(kHook, kOrig);
  put(kFilter, _filter);
  Rate r{};
  double t0 = 0, n0 = 0; // from one length of time to the next: a start takes some samples' time
  for (uint32_t k = 0; k < 8; k++) { // the ring's rounds are not counted: the nearest number to what is expected so far
    const double t = get(kRes + 4 * (8 + k)) / kClock, at = get(kRes + 4 * (16 + k)) & 0x7fff, n = at + 32768 * std::round((n0 + fs * (t - t0) - at) / 32768);
    fs = (n - n0) / (t - t0), t0 = t, n0 = n;
    r.msps[k] = fs / 1e6;
  }
  return r;
}

bool aic8800_count_ok(const uint8_t *raw, uint64_t sample, size_t samples) {
  for (size_t i = 0; i < samples / 4; i += 64) { // (the first word of every 256 samples is its number, the others are samples)
    uint32_t v;
    std::memcpy(&v, raw + 4 * i, 4);
    if (v != static_cast<uint32_t>(sample / 256 * 64 + i)) // (a number counts whole 256 samples: Block::sample has the rest too)
      return false;
  }
  return true;
}

} // namespace wsdr
