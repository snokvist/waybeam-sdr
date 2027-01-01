// SPDX-License-Identifier: GPL-2.0-only
// An AIC8800D80 as an analog video transmitter (PAL, FM), on the board and as root, after ../tools/sdr-up.sh with this repository's driver and with no
// receiver running. Pictures come on stdin, 720 x 576 of 4 bytes (R G B -), 25 a second:
//   ffmpeg -re -i clip.mp4 -vf "scale=720:576,setsar=1,fps=25" -pix_fmt rgb0 -f rawvideo - | vtx 5805 --seconds 2              inside the chip only
//   ... | vtx 5805 --seconds 2 --output 1                                                                                     ON THE AIR
//   vtx 5805 --bars ...        colour bars with a moving block, no stdin
//   vtx --dump FILE --frames N [--bars]      the packets into a file, on any machine
// --amp: the tone's amplitude, 1 to 0x200 (0x100): the power. --offset: MHz between the chip's own frequency and the picture's carrier (0). --mono: no colour.
// --tap FILE: what the recorder heard inside the chip at the end, 16384 samples at 40 MS/s. The newest picture is the one that is sent: one that is late is shown
// twice, one too many not at all. 10 s at most, by the chip's program. Which rules apply to sending is for you to know.
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "pal.h"

using namespace aicv;

namespace {

constexpr int kW = 720, kChain = 20;
constexpr uint32_t kCode = 0x171000, kRes = 0x174000, kPar = 0x174800, kMagic = 0x174FF0, kVersion = 0x12001C, kHook = 0x152984, kOrig = 0x152519, kFilter = 0x40320060, kSynth = 0x40342010, kTap = 0x110000;
struct Feed {
  uint64_t data;
  uint32_t packets, room;
};
const unsigned long kCall = _IOWR('a', 1, uint32_t), kFeed = _IOWR('a', 4, Feed);
std::atomic<bool> g_stop{false};

struct Fail {
  std::string what;
};

class Chip {
public:
  Chip() : _f(::open("/dev/aicsdr", O_RDWR | O_CLOEXEC)) {
    if (_f < 0)
      throw Fail{"no /dev/aicsdr: ../tools/sdr-up.sh, as root"};
  }
  ~Chip() { ::close(_f); }
  std::vector<uint32_t> read(uint32_t at, size_t n) {
    std::vector<uint32_t> w(n);
    for (size_t i = 0; i < n;) {
      const size_t k = std::min<size_t>(n - i, 256);
      const ssize_t r = ::pread(_f, &w[i], k * 4, at + i * 4);
      if (r <= 0)
        throw Fail{"the chip does not answer"};
      i += static_cast<size_t>(r) / 4;
    }
    return w;
  }
  void write(uint32_t at, const std::vector<uint32_t> &w) {
    if (::pwrite(_f, w.data(), w.size() * 4, at) != static_cast<ssize_t>(w.size() * 4))
      throw Fail{"the chip does not take data"};
  }
  bool call() {
    uint32_t v = kMagic;
    return ::ioctl(_f, kCall, &v) == 0;
  }
  bool feed(const uint8_t *p, int n) { // false: the program takes no more
    Feed a{reinterpret_cast<uint64_t>(p), static_cast<uint32_t>(n), 0};
    return ::ioctl(_f, kFeed, &a) == 0;
  }

private:
  int _f;
};

// Eight bars, under them a grey ramp, a block that crosses in two seconds and a row of fine lines
void bars(std::vector<uint8_t> &px, uint32_t frame) {
  const int at = static_cast<int>(frame % 50) * (kW - 40) / 50;
  for (int y = 0; y < kRows; y++)
    for (int x = 0; x < kW; x++) {
      uint8_t *p = &px[static_cast<size_t>(y * kW + x) * 4];
      const int b = 7 - x / 90;
      uint8_t g = static_cast<uint8_t>(y < 440 ? x * 255 / kW : y < 510 ? (x >= at && x < at + 40 ? 235 : 40) : x / 180 == 0 ? (x / 12 & 1) * 255 : x / 180 == 1 ? (x / 6 & 1) * 255 : x / 180 == 2 ? (x / 3 & 1) * 255 : (x / 2 & 1) * 255);
      if (y < 360)
        p[0] = b & 2 ? 191 : 0, p[1] = b & 4 ? 191 : 0, p[2] = b & 1 ? 191 : 0;
      else
        p[0] = p[1] = p[2] = g;
      p[3] = 255;
    }
}

// The newest picture that has come, from a thread of its own
class Pictures {
public:
  explicit Pictures(bool made) : _made(made), _now(static_cast<size_t>(kW * kRows) * 4), _in(_now.size()) {
    if (!made)
      _t = std::thread([this] { read(); });
  }
  ~Pictures() {
    _end = true;
    if (_t.joinable())
      _t.join();
  }
  bool first() { // until there is one
    for (int i = 0; !_made && i < 500 && !_count && !_over && !g_stop; i++)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return _made || _count;
  }
  bool over() const { return _over; }
  void take(std::vector<uint8_t> &to, uint32_t frame) {
    if (_made)
      return bars(to, frame);
    std::lock_guard<std::mutex> l(_m);
    to = _now;
  }
  uint32_t count() const { return _count; }

private:
  void read() {
    while (!_end && !g_stop) {
      for (size_t got = 0; got < _in.size();) {
        pollfd p{0, POLLIN, 0};
        if (_end || g_stop)
          return;
        if (::poll(&p, 1, 50) <= 0)
          continue;
        const ssize_t r = ::read(0, &_in[got], _in.size() - got);
        if (r <= 0) {
          _over = true;
          return;
        }
        got += static_cast<size_t>(r);
      }
      std::lock_guard<std::mutex> l(_m);
      _now.swap(_in), _count++;
    }
  }
  const bool _made;
  std::vector<uint8_t> _now, _in;
  std::atomic<bool> _end{false}, _over{false};
  std::atomic<uint32_t> _count{0};
  std::mutex _m;
  std::thread _t;
};

// The packets of frame after frame to SEND, 20 at a time, each picture taken when its first field begins; until SEND says no more
template <class F> void stream(const Pal &pal, Pictures &pictures, uint32_t frames, F &&send) {
  std::vector<uint8_t> px(static_cast<size_t>(kW * kRows) * 4);
  alignas(64) static uint8_t out[kChain * kPacket];
  int n = 0;
  for (uint32_t f = 0; f < frames && !g_stop; f++) {
    pictures.take(px, f);
    for (int k = 0; k < kRows; k++) {
      const int row = Pal::order(k);
      pal.line(Pal::number(f, row), &px[static_cast<size_t>(row * kW) * 4], kW, out + n * kPacket);
      if (++n == kChain) {
        n = 0;
        if (!send(out, kChain))
          return;
      }
    }
  }
}

struct Setup {
  uint32_t lines, output, amp, turns, nops, rate;
  double offset;
};
constexpr const char *kWhy[] = {"?", "all lines sent", "stopped by a message", "the host's lines did not come", "no lines came at all", "the SDIO part was not as expected"};

// One run: the program's results
std::vector<uint32_t> run(Chip &c, const Setup &s, const Pal &pal, Pictures &pictures) {
  const auto word = [&](double level) { return static_cast<uint32_t>(unit(level, s.offset)) & 0x3fff; };
  c.write(kPar, {s.lines, s.output, s.amp, s.turns, s.nops, s.rate, word(0), word(-1), word(-0.1464), word(-0.5), word(-0.8536)});
  c.write(kRes, std::vector<uint32_t>(24, 0));
  c.write(kHook, {kCode | 1});
  bool answered = false;
  std::thread call([&] { answered = c.call(); });
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  sched_param p{};
  p.sched_priority = 20;
  sched_setscheduler(0, SCHED_FIFO, &p); // (the encoder and the bus before all else: the chip has 8 ms of lines)
  stream(pal, pictures, s.lines / kLines + 3, [&](const uint8_t *b, int n) { return c.feed(b, n); });
  p.sched_priority = 0;
  sched_setscheduler(0, SCHED_OTHER, &p);
  call.join();
  c.write(kHook, {kOrig});
  if (!answered)
    throw Fail{"the chip did not answer after the run: sdr-down.sh"};
  return c.read(kRes, 24);
}

} // namespace

int main(int argc, char **argv) {
  double mhz = 0, seconds = 1, offset = 0;
  uint32_t output = 0, amp = 0x100, frames = 2;
  bool made = false, mono = false;
  std::string dump, tap;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    const bool more = i + 1 < argc;
    if (a == "--bars") made = true;
    else if (a == "--mono") mono = true;
    else if (a == "--seconds" && more) seconds = std::atof(argv[++i]);
    else if (a == "--offset" && more) offset = std::atof(argv[++i]) * 1e6;
    else if (a == "--output" && more) output = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 0));
    else if (a == "--amp" && more) amp = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 0));
    else if (a == "--frames" && more) frames = static_cast<uint32_t>(std::atoi(argv[++i]));
    else if (a == "--dump" && more) dump = argv[++i];
    else if (a == "--tap" && more) tap = argv[++i];
    else if (a[0] != '-' && !mhz) mhz = std::atof(a.c_str());
    else {
      std::fprintf(stderr, "vtx: what is %s? See the top of vtx.cpp\n", a.c_str());
      return 2;
    }
  }
  for (int sig : {SIGINT, SIGTERM, SIGHUP})
    std::signal(sig, [](int) { g_stop = true; });
  if (std::abs(offset) > 10e6 || amp < 1 || amp > 0x200 || output > 4 || seconds <= 0 || seconds > 10 || (dump.empty() && mhz < 1000)) {
    std::fprintf(stderr, "vtx: MHZ; --seconds to 10, --amp to 0x200, --output 1 to 4, --offset within 10\n");
    return 2;
  }
  const Pal pal(offset, mono ? 0.f : 1.f);
  Pictures pictures(made);
  if (!pictures.first()) {
    std::fprintf(stderr, "vtx: no picture came\n");
    return 1;
  }
  if (!dump.empty()) {
    FILE *f = std::fopen(dump.c_str(), "wb");
    const auto t = std::chrono::steady_clock::now();
    bool ok = f;
    if (f) {
      stream(pal, pictures, frames, [&](const uint8_t *b, int n) { return ok = std::fwrite(b, kPacket, static_cast<size_t>(n), f) == static_cast<size_t>(n); });
      ok = std::fclose(f) == 0 && ok;
    }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
    std::printf("%u frames in %.3f s: %.0f %% of real time\n", frames, s, 100 * s * 25 / frames);
    return ok ? 0 : 1;
  }
  int r = 1;
  try {
    Chip c;
    if (c.read(kVersion, 1)[0] != 0x06090101 || c.read(kHook - 4, 1)[0] != 0x400)
      throw Fail{"another firmware than the one this knows: sdr-up.sh"};
    if (c.read(kHook, 1)[0] != kOrig)
      throw Fail{"a receiver has the chip, or was killed: sdr-up.sh again"};
    if (std::system(("iw dev wlan0 set freq " + std::to_string(std::lround(mhz)) + " HT20").c_str()))
      throw Fail{"no such channel"};
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    const double at = c.read(kSynth, 1)[0] / 4194304. * 1.25;
    bool there = false;
    for (double ref : {280, 320, 140, 160})
      there |= std::abs(at * ref - mhz) < 0.5;
    if (!there)
      throw Fail{"the chip is not on that frequency"};
    const std::string self = argv[0], dir = self.find('/') == std::string::npos ? "." : self.substr(0, self.rfind('/'));
    std::vector<uint32_t> code(1024);
    FILE *f = std::fopen((dir + "/video.bin").c_str(), "rb");
    const size_t got = f ? std::fread(code.data(), 1, 4096, f) : 0;
    if (f)
      std::fclose(f);
    if (!got)
      throw Fail{"no video.bin beside this program"};
    code.resize((got + 3) / 4);
    c.write(kCode, code);
    if (c.read(kCode, code.size()) != code)
      throw Fail{"the program did not arrive whole in the chip"};
    const uint32_t keep = c.read(kFilter, 1)[0];
    c.write(kFilter, {0}); // no Wi-Fi frames
    Setup s{40, 0, amp, 3, 0, 0, offset};
    try {
      // How long a point lasts with each delay, inside the chip only: 18 cycles are wanted
      int best = 1 << 30;
      uint32_t turns = 0, nops = 0;
      for (uint32_t t : {2u, 3u})
        for (uint32_t n = 0; n < 3 && !g_stop; n++) {
          s.turns = t, s.nops = n;
          Pictures black(true);
          const std::vector<uint32_t> q = run(c, s, pal, black);
          if (q[0] != 0x600D || !q[2])
            throw Fail{"the first silent run failed: why " + std::to_string(q[5])};
          const int off = std::abs(static_cast<int>(q[7]) - 764 * 18);
          std::fprintf(stderr, "delay %u + %u: %.3f cycles a point (%u to %u)\n", t, n, q[7] / 764., q[8], q[9]);
          if (off < best)
            best = off, turns = t, nops = n;
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
      if (best > 200)
        throw Fail{"no delay makes 18 cycles"};
      s = Setup{static_cast<uint32_t>(seconds * 15625), output ? 0x80 | output : 0, amp, turns, nops, tap.empty() ? 0u : 0x40u, offset};
      if (!g_stop) {
        const uint32_t before = pictures.count();
        const std::vector<uint32_t> q = run(c, s, pal, pictures);
        std::printf("{\"ran\": %s, \"on_air\": %s, \"ended\": \"%s\", \"lines\": %u, \"with_picture\": %u, \"black\": %u, \"too_late\": %u, \"late_cycles\": %u, \"points_cycles\": [%u, %u], \"waiting\": [%u, %u], \"work_cycles\": %u, "
                    "\"output_before\": \"%08x\", \"output_after\": \"%08x\", \"mac_back\": %s, \"buffers\": [%u, %u], \"pictures\": %u}\n",
                    q[0] == 0x600D ? "true" : "false", output ? "true" : "false", kWhy[q[5] < 6 ? q[5] : 0], q[1], q[2], q[3], q[4], q[6], q[8], q[9], q[10], q[11], q[12], q[13], q[14], q[15] ? "true" : "false", q[16], q[17], pictures.count() - before);
        r = q[0] == 0x600D && q[13] == q[14] && q[15] && q[16] == q[17] ? 0 : 1;
        if (r)
          std::fprintf(stderr, "the chip is not as it was before: sdr-down.sh\n");
        if (!tap.empty()) {
          const std::vector<uint32_t> w = c.read(kTap, 16384);
          if (FILE *o = std::fopen(tap.c_str(), "wb"))
            std::fwrite(w.data(), 4, w.size(), o), std::fclose(o);
        }
      }
    } catch (...) {
      c.write(kFilter, {keep});
      throw;
    }
    c.write(kFilter, {keep});
  } catch (const Fail &e) {
    std::fprintf(stderr, "vtx: %s\n", e.what.c_str());
    return 1;
  }
  return r;
}
