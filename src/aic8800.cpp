// SPDX-License-Identifier: GPL-2.0-only
#include "aic8800.h"

#include <array>
#include <cerrno>
#include <chrono>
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

#ifdef __aarch64__
#include <arm_neon.h>
#endif

#include "aic8800_fw.h"

extern char **environ;

namespace wsdr {
namespace {
// aic8800/firmware/stream.c, and the firmware it was made for
constexpr uint32_t kCode = 0x171000, kRes = 0x174000, kPar = 0x174800, kMagic = 0x174ff0;
constexpr uint32_t kVersion = 0x12001c, kHook = 0x152984, kOrig = 0x152519; // the "read memory" command's handler
constexpr uint32_t kFilter = 0x40320060; // 0: no Wi-Fi frames, which would land in the ring and crash the firmware
constexpr double kClock = 240e6;
constexpr uint32_t kId = 0x1748fc; // a number of ours that the chip puts into every packet of the stream
constexpr size_t kHeader = 64, kSlot = 32768, kSlots = 64; // a packet's header (its words: stream.c); the driver's ring
enum { H_NUMBER = 1, H_CHUNK, H_ID };
constexpr unsigned long kCall = _IOWR('a', 1, uint32_t);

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

// Two samples a 16-bit half would be simplest; it is a word of four: from the top nibble down I0 I2 I1 I3 Q0 Q2 Q1 Q3, 0..15 for -15..15
void Aic8800Rx::unpack(const uint8_t *raw, int8_t *iq, size_t samples) {
  size_t i = 0;
#ifdef __aarch64__
  static const uint8_t order[32] = {3, 1, 2, 0, 19, 17, 18, 16, 7, 5, 6, 4, 23, 21, 22, 20, 11, 9, 10, 8, 27, 25, 26, 24, 15, 13, 14, 12, 31, 29, 30, 28};
  const uint8x16_t o0 = vld1q_u8(order), o1 = vld1q_u8(order + 16), top = vdupq_n_u8(0xf0), mid = vdupq_n_u8(120);
  for (; i + 16 <= samples; i += 16) { // a nibble n is 16 n - 120: the top ones in place, the low ones shifted up
    const uint8x16_t v = vld1q_u8(raw + i);
    const uint8x16x2_t t = {{vsubq_u8(vandq_u8(v, top), mid), vsubq_u8(vshlq_n_u8(v, 4), mid)}};
    vst1q_u8(reinterpret_cast<uint8_t *>(iq) + 2 * i, vqtbl2q_u8(t, o0));
    vst1q_u8(reinterpret_cast<uint8_t *>(iq) + 2 * i + 16, vqtbl2q_u8(t, o1));
  }
#endif
  const auto s8 = [](unsigned n) { return static_cast<int8_t>(16 * static_cast<int>(n) - 120); };
  for (raw += i, iq += 2 * i; i + 4 <= samples; i += 4, raw += 4, iq += 8) {
    const uint8_t q13 = raw[0], q02 = raw[1], i13 = raw[2], i02 = raw[3];
    iq[0] = s8(i02 >> 4), iq[1] = s8(q02 >> 4);
    iq[2] = s8(i13 >> 4), iq[3] = s8(q13 >> 4);
    iq[4] = s8(i02 & 15), iq[5] = s8(q02 & 15);
    iq[6] = s8(i13 & 15), iq[7] = s8(q13 & 15);
  }
}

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
  if (!present())
    throw std::runtime_error("no AIC8800D80 with the driver of aic8800/ (aic8800/tools/sdr-up.sh; this needs root)");
  const std::string dev = interface();
  if (dev.empty())
    throw std::runtime_error("the AIC8800D80 has no network interface");
  run({"iw", "dev", dev, "set", "freq", std::to_string(std::lround(c.mhz)), "HT20"});
  if (_mem < 0 && (_mem = ::open("/dev/aicsdr", O_RDWR | O_CLOEXEC)) < 0)
    throw std::runtime_error(std::string("/dev/aicsdr: ") + std::strerror(errno));
  if (get(kVersion) != 0x06090101 || get(kHook - 4) != 0x400 || get(kHook) != kOrig)
    throw std::runtime_error("another firmware than the one this knows, or its last stream has not ended: aic8800/tools/sdr-up.sh again");
  const auto &fw = aic8800_fw::stream;
  put(kCode, fw, sizeof fw);
  for (size_t i = 0; i < sizeof fw / 4; i++)
    if (get(kCode + static_cast<uint32_t>(4 * i)) != fw[i])
      throw std::runtime_error("the program did not arrive whole in the chip");
}

void Aic8800Rx::start(const Aic8800Config &c) {
  stop();
  prepare(c);
  const double full = static_cast<double>(std::lround(c.mhz)) * 1e6 * 4 / 250; // the converter's clock is made from the carrier (measured: measure())
  _fs = full / (c.half ? 2 : 4);
  const double cycles = 16384 * kClock / _fs;
  const uint32_t whole = static_cast<uint32_t>(cycles), par[8] = {0xffffffff, c.width, c.source, c.half ? 0x40u : 0x60u, whole,
                                                                   static_cast<uint32_t>((cycles - whole) * 4294967296.0), c.count ? 1u : 0u, 0};
  put(kPar, par, sizeof par);
  _id = static_cast<uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count());
  put(kId, _id);
  if ((_iq = ::open("/dev/aiciq", O_RDWR | O_CLOEXEC)) < 0)
    throw std::runtime_error(std::string("/dev/aiciq: ") + std::strerror(errno));
  if (void *m = ::mmap(nullptr, kSlot * kSlots, PROT_READ, MAP_SHARED, _iq, 0); m != MAP_FAILED)
    _ring = static_cast<const uint8_t *>(m);
  else
    throw std::runtime_error(std::string("/dev/aiciq: no ring (an older driver than this?): ") + std::strerror(errno));
  _filter = get(kFilter);
  put(kFilter, 0);
  put(kHook, kCode | 1);
  _last = 0, _blocks = 0, _running = true;
  _call = std::thread([fd = _mem] {
    uint32_t v = kMagic;
    ::ioctl(fd, kCall, &v);
  });
}

const uint8_t *Aic8800Rx::next(Block &b) {
  const uint8_t *p = nullptr;
  uint32_t h[4];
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
  b.packet = h[H_NUMBER], b.sample = _blocks * 256;
  return p + kHeader;
}

bool Aic8800Rx::read(Block &b, int8_t *iq) {
  const uint8_t *raw = next(b);
  if (raw)
    unpack(raw, iq);
  return raw;
}

Aic8800Rx::Stats Aic8800Rx::stop() {
  Stats s;
  if (!_running)
    return s;
  _running = false;
  if (::write(_iq, "stop", 4) < 0) {
  }
  leave(); // the driver takes no more packets for a while; the program sees that and ends
  _call.join();
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  if (get(kRes) != 0x600d)
    throw std::runtime_error("the chip did not end its stream in order: aic8800/tools/sdr-up.sh again");
  uint32_t r[9];
  for (uint32_t i = 0; i < 9; i++)
    r[i] = get(kRes + 4 * i);
  put(kHook, kOrig);
  put(kFilter, _filter);
  s.packets = r[1], s.sent = r[2], s.dropped = r[3], s.late = r[4], s.queue = r[6];
  s.worst_us = r[5] / (kClock / 1e6), s.worst_send_us = r[7] / (kClock / 1e6), s.seconds = r[8] / 1e6;
  return s;
}

Aic8800Rx::Rate Aic8800Rx::measure(const Aic8800Config &c, double fs) {
  stop();
  prepare(c);
  const uint32_t par[8] = {0, c.width, c.source, c.half ? 0x40u : 0x60u, 60000, 0, 0, 1};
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

bool aic8800_count_ok(const uint8_t *raw, uint64_t sample) {
  for (size_t i = 0; i < Aic8800Rx::kPacket / 4; i++) {
    uint32_t v;
    std::memcpy(&v, raw + 4 * i, 4);
    if (v != static_cast<uint32_t>(sample / 4 + i))
      return false;
  }
  return true;
}

} // namespace wsdr
