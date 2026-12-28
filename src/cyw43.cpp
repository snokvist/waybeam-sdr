// SPDX-License-Identifier: GPL-2.0-only
#include "cyw43.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <thread>

#include <dirent.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include "cyw43_fw.h"

extern char **environ;

namespace wsdr {
namespace {

// The chip's memory while it streams (cypress/firmware/stream.c)
constexpr uint32_t kPsm = 0x22000, kTune = 0x24000, kCtl = 0x25000, kFreq = kCtl + 0x100, kQ = kCtl + 0xe00, kLog = kCtl + 0xf00, kCode = 0x26000,
                   kHook = 0x27000, kMbox = 0x27800, kRing = 0x28000, kRingBytes = 0x40000;
constexpr uint32_t kMagic = 0x57534452, kIoctl = 0x81a3c9, kIoctlAt = 0x5ca24; // wlc_ioctl, and the firmware's pointer to it
enum : uint32_t { kWritten = kCtl + 4, kLate = kCtl + 8, kSeq = kCtl + 16, kDone = kCtl + 20, kHopFreq = kCtl + 24, kGain = kCtl + 48, kError = kCtl + 56,
                  kQueued = kCtl + 80 };
enum : uint32_t { kRead32 = 1, kWrite32 = 3 };

// The chip's gain table (ROM 0x8902b0, 0x8903e0, as cyw43-fun lists it): switch, LNA1, LNA2, gm, TIA, digital; 4 bits each
constexpr uint32_t kGains[33] = {0x182000, 0x182001, 0x182011, 0x182021, 0x182031, 0x182041, 0x182051, 0x182061, 0x182151, 0x82151, 0x82161,
                                 0x83151,  0x83161,  0x84151,  0x84161,  0x85151,  0x85161,  0x55151,  0x55161,  0x05151, 0x05161, 0x05351,
                                 0x05361,  0x05362,  0x05363,  0x05364,  0x05374,  0x05384,  0x05394,  0x053a4,  0x053a5, 0x053a6, 0x053a7};

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// A program without a shell; wait: for its end
int run(std::vector<std::string> a, bool wait) {
  std::vector<char *> v;
  for (auto &s : a)
    v.push_back(s.data());
  v.push_back(nullptr);
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
  pid_t pid = -1;
  const int e = posix_spawnp(&pid, v[0], &fa, nullptr, v.data(), environ);
  posix_spawn_file_actions_destroy(&fa);
  if (e)
    throw std::runtime_error(a[0] + ": " + std::strerror(e));
  int st = 0;
  if (wait)
    ::waitpid(pid, &st, 0);
  else
    std::thread([pid] { int s; ::waitpid(pid, &s, 0); }).detach();
  return st;
}

// What the firmware writes into the radio for each channel: 14 rows of 33, the first two the channel and its MHz
using Table = std::array<std::array<uint16_t, 33>, 13>;
Table channel_table() {
  const char *file = "/lib/firmware/brcm/brcmfmac43439-sdio.bin";
  std::ifstream f(file, std::ios::binary);
  const std::vector<char> b((std::istreambuf_iterator<char>(f)), {});
  Table t;
  for (size_t at = 0; at + sizeof t <= b.size(); at += 2) {
    std::memcpy(t.data(), &b[at], sizeof t);
    bool ok = true;
    for (int k = 0; k < 13 && ok; k++)
      ok = t[static_cast<size_t>(k)][0] == k + 1 && t[static_cast<size_t>(k)][1] == 2412 + 5 * k;
    if (ok)
      return t;
  }
  throw std::runtime_error(std::string("no channel table in ") + file);
}

// The registers for a carrier of f MHz (after cyw43-fun's cyw_radio_tune): 31 of the radio, and from 32 on 10 of the PHY, which
// tell it the ratio of the carrier to its sample clock
std::array<uint16_t, 48> tune_values(const Table &t, int f) {
  const size_t k = f <= 2412 ? 0 : static_cast<size_t>(std::min(12, (f - 2412 + 2) / 5)); // the nearest channel, only the divider differs
  const auto &row = t[k];
  const uint32_t div = (static_cast<uint32_t>(row[0x14]) << 16 | row[0x15]) + static_cast<uint32_t>((f - row[1]) * 21028); // 2^20 / 49.8667 a MHz
  std::array<uint16_t, 48> v{};
  for (size_t i = 0; i < 31; i++)
    v[i] = row[i + 2];
  v[15] = static_cast<uint16_t>(f), v[18] = static_cast<uint16_t>(div >> 16), v[19] = static_cast<uint16_t>(div);
  const uint32_t u = static_cast<uint32_t>(f), d5 = u % 5 ? 1 : 5, q = static_cast<uint32_t>(((245760ull << 16) + u / 2) / u);
  uint32_t g = 1;
  while (!(u & g) && g < 256)
    g <<= 1;
  const uint32_t r[10] = {(u * 4 + 5) / 10, (2621440 + u / 2) / u, q >> 16, q & 0xffff, q >> 16, q & 0xffff,
                          u / std::min(g, 128u) / (u % 3 ? 1 : 3) / d5, 1280 / g / d5, 0x1800 | u / 5, (u % 5 * 65536 + 2) / 5};
  for (size_t i = 0; i < 10; i++)
    v[32 + i] = static_cast<uint16_t>(r[i]);
  return v;
}
} // namespace

std::string Cyw43Rx::find(std::string *ifname) {
  const std::string base = "/sys/kernel/debug/ieee80211";
  std::string dir;
  if (DIR *d = ::opendir(base.c_str())) {
    while (const dirent *e = ::readdir(d)) {
      const std::string p = base + "/" + e->d_name;
      if (e->d_name[0] == '.' || ::access((p + "/wsdr_ring").c_str(), F_OK) != 0)
        continue;
      if (DIR *n = ::opendir(("/sys/class/ieee80211/" + std::string(e->d_name) + "/device/net").c_str())) {
        while (const dirent *i = ::readdir(n))
          if (i->d_name[0] != '.') {
            dir = p;
            if (ifname)
              *ifname = i->d_name;
          }
        ::closedir(n);
      }
    }
    ::closedir(d);
  }
  return dir;
}

bool Cyw43Rx::present() { return !find(nullptr).empty(); }

void Cyw43Rx::open() {
  close();
  _dir = find(&_if);
  if (_dir.empty())
    throw std::runtime_error("no CYW43439 with the driver of cypress/ (cypress/tools/sdr-up.sh; this needs root)");
  _ops = ::open((_dir + "/wsdr_ops").c_str(), O_RDWR | O_CLOEXEC);
  _ring = ::open((_dir + "/wsdr_ring").c_str(), O_RDWR | O_CLOEXEC);
  if (_ops < 0 || _ring < 0)
    throw std::runtime_error(_dir + ": " + std::strerror(errno));
}

void Cyw43Rx::close() {
  if (_ops >= 0)
    ::close(_ops);
  if (_ring >= 0)
    ::close(_ring);
  _ops = _ring = -1;
}

Cyw43Rx::~Cyw43Rx() {
  try {
    stop();
  } catch (const std::exception &) {
  }
  close();
}

void Cyw43Rx::ops(const std::vector<Op> &o, uint32_t *r, size_t n) {
  if (::pwrite(_ops, o.data(), o.size() * sizeof(Op), 0) < 0 || (n && ::pread(_ops, r, 4 * n, 0) != static_cast<ssize_t>(4 * n)))
    throw std::runtime_error(std::string("the chip does not answer: ") + std::strerror(errno));
}

uint32_t Cyw43Rx::get(uint32_t addr) {
  uint32_t v = 0;
  ops({{kRead32, addr, 1}}, &v, 1);
  return v;
}

void Cyw43Rx::put(uint32_t addr, const void *data, size_t bytes) {
  std::vector<uint32_t> w((bytes + 3) / 4);
  std::memcpy(w.data(), data, bytes);
  std::vector<Op> o;
  for (size_t i = 0; i < w.size(); i++) {
    o.push_back({kWrite32, addr + static_cast<uint32_t>(4 * i), w[i]});
    if (o.size() == 1024 || i + 1 == w.size())
      ops(o), o.clear();
  }
}

// The driver loads the chip's firmware anew; its debugfs directory gets another name
void Cyw43Rx::reset() {
  const std::string old = find(nullptr);
  if (old.empty())
    throw std::runtime_error("the chip is gone: cypress/tools/sdr-up.sh again");
  close();
  std::ofstream(old + "/reset") << "1";
  const double t = now_s();
  while (now_s() - t < 8) {
    sleep_ms(100);
    if (const std::string d = find(&_if); !d.empty() && d != old) {
      sleep_ms(300);
      run({"ip", "link", "set", _if, "up"}, true);
      run({"iw", "dev", _if, "set", "power_save", "off"}, true);
      return;
    }
  }
  throw std::runtime_error("the chip did not come back after a reset");
}

void Cyw43Rx::start(const Cyw43Config &c) {
  if (c.centres_mhz.empty() || c.centres_mhz.size() > 80 || c.first < 0 || static_cast<size_t>(c.first) >= c.centres_mhz.size() || c.shift < 2 || c.shift > 5)
    throw std::runtime_error("Cyw43Config: 1 to 80 centres, first one of them, shift 2 to 5");
  for (const int f : c.centres_mhz)
    if (f < 2400 || f > 2480)
      throw std::runtime_error("Cyw43Config: a centre outside 2400 to 2480 MHz");
  stop();
  for (int n = 0;; n++) {
    try {
      open();
      begin(c);
      return;
    } catch (const std::exception &) {
      if (n == 3 || find(nullptr).empty())
        throw;
      reset();
    }
  }
}

void Cyw43Rx::begin(const Cyw43Config &c) {
  namespace fw = cyw43_fw;
  static const Table table = channel_table();
  // The hook in place of the pointer. Is it there, a stream has run since the firmware was loaded: load it anew
  if (const uint32_t p = get(kIoctlAt); p != kIoctl)
    throw std::runtime_error(p == (kHook | 1) ? "the chip has streamed since its last start" : "another firmware than 7.95.75 is loaded");
  const uint32_t none[8] = {0};
  put(kMbox, none, sizeof none);
  put(kHook, fw::hook, sizeof fw::hook);
  put(kCode, fw::stream, sizeof fw::stream);
  size_t psm = 0;
  const auto program = [&](const auto &w) { put(kPsm, w, sizeof w), psm = sizeof w; };
  c.count ? program(fw::count) : c.shift == 2 ? program(fw::ddc2) : c.shift == 3 ? program(fw::ddc3) : c.shift == 4 ? program(fw::ddc4) : program(fw::ddc5);

  const auto first = tune_values(table, c.centres_mhz[static_cast<size_t>(c.first)] - 5);
  put(kTune, first.data(), sizeof first);
  std::vector<uint16_t> hops;
  for (const int f : c.centres_mhz) {
    const auto v = tune_values(table, f - 5);
    for (const size_t i : {29u, 26u, 27u, 30u, 15u, 18u, 19u}) // radio 0x3c, 0x45, 0x46, 0x86, 0x55, 0x4e, 0x4f: all that differ
      hops.push_back(v[i]);
    hops.push_back(0);
    hops.insert(hops.end(), v.begin() + 32, v.begin() + 42);
    hops.insert(hops.end(), 2, 0);
  }
  uint32_t ctl[64] = {0};
  ctl[9] = 8; // capture source: 20 MS/s
  ctl[12] = kGains[std::clamp(c.gain, 0, 32)];
  ctl[15] = static_cast<uint32_t>(psm);
  put(kCtl, ctl, sizeof ctl);
  put(kFreq, hops.data(), 2 * hops.size());
  const uint32_t empty[128] = {0};
  put(kQ, empty, sizeof empty);

  ops({{kWrite32, kMbox + 4, kCode | 1}, {kWrite32, kIoctlAt, kHook | 1}, {kWrite32, kMbox, kMagic}});
  // Any request to the firmware runs it. The request itself is never answered: the driver gives up on it after 2.5 s
  for (double t = now_s(), asked = 0; !get(kWritten);) {
    if (now_s() - t > 1.5)
      throw std::runtime_error("the program on the chip did not start");
    if (get(kError))
      throw std::runtime_error("the filter program did not load");
    if (now_s() - asked > 0.5)
      run({"iw", "dev", _if, "info"}, false), asked = now_s();
  }
  const uint32_t ring[3] = {kRing, kRingBytes, kWritten};
  if (::write(_ring, ring, sizeof ring) != sizeof ring)
    throw std::runtime_error(std::string("wsdr_ring: ") + std::strerror(errno));
  _put = _seq = 0, _entries = c.centres_mhz.size(), _running = true;
  _last = now_s();
}

size_t Cyw43Rx::read(int8_t *iq, size_t n) {
  const ssize_t r = ::read(_ring, iq, n);
  if (r < 0)
    throw std::runtime_error(errno == EPIPE ? "samples were lost: not read within 26 ms" : std::string("wsdr_ring: ") + std::strerror(errno));
  if (r > 0) {
    _last = now_s();
  } else {
    if (const uint32_t e = get(kError))
      throw std::runtime_error("the program on the chip stopped, error " + std::to_string(e));
    if (now_s() - _last > 0.5)
      throw std::runtime_error("the chip sends no more samples");
  }
  return static_cast<size_t>(r);
}

void Cyw43Rx::stop() {
  if (!_running)
    return;
  _running = false;
  ops({{kWrite32, kCtl, 1}});
  sleep_ms(20);
}

bool Cyw43Rx::hop_at(uint64_t sample, int entry) {
  if (entry < 0 || static_cast<size_t>(entry) >= _entries)
    throw std::runtime_error("hop_at: no such centre");
  if (_put - get(kCtl + 88) >= kQueue)
    return false;
  const uint32_t at = kQ + 8 * (_put & 31);
  _put++;
  ops({{kWrite32, at, static_cast<uint32_t>(sample / 2)}, {kWrite32, at + 4, static_cast<uint32_t>(entry)}, {kWrite32, kQueued, _put}});
  return true;
}

void Cyw43Rx::hop_now(int entry) {
  if (entry < 0 || static_cast<size_t>(entry) >= _entries)
    throw std::runtime_error("hop_now: no such centre");
  ops({{kWrite32, kHopFreq, static_cast<uint32_t>(entry)}, {kWrite32, kSeq, ++_seq}});
  for (const double t = now_s(); get(kDone) != _seq;)
    if (now_s() - t > 0.5)
      throw std::runtime_error("the chip does not hop");
}

void Cyw43Rx::set_gain(int gain) { ops({{kWrite32, kGain, kGains[std::clamp(gain, 0, 32)]}}); }

uint64_t Cyw43Rx::position() { return get(kWritten) / 2; } // (32 bits of bytes: it wraps after 7 minutes)

Cyw43Rx::Hopped Cyw43Rx::hopped(unsigned k) {
  uint32_t v[2];
  ops({{kRead32, kLog + 8 * (k & 31), 1}, {kRead32, kLog + 8 * (k & 31) + 4, 1}}, v, 2);
  return {2ull * v[0], (v[1] & 0xffff) / _mhz};
}

Cyw43Rx::Stats Cyw43Rx::stats() {
  std::vector<Op> o;
  for (const uint32_t i : {2u, 3u, 8u, 14u, 16u, 22u})
    o.push_back({kRead32, kCtl + 4 * i, 1});
  uint32_t v[6];
  ops(o, v, 6);
  Stats s;
  s.move_late = v[0], s.move_behind = v[1], s.hop_us = v[2] / _mhz, s.error = v[3], s.chip_behind = v[4] & 0xffff, s.chip_late = v[4] >> 16, s.hops = v[5];
  return s;
}

} // namespace wsdr
