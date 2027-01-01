// SPDX-License-Identifier: GPL-2.0-only
// An AIC8800D80 as an analog video transmitter (PAL, FM), on the board and as root, after ../tools/sdr-up.sh with this repository's driver and with no
// receiver running. Pictures come on stdin, 720 x 576 of 4 bytes (R G B -), 25 a second:
//   ffmpeg -re -i clip.mp4 -vf "scale=720:576,setsar=1,fps=25" -pix_fmt rgb0 -f rawvideo - | vtx 5805 --seconds 2              inside the chip only
//   ... | vtx 5805 --seconds 2 --output 1                                                                                     ON THE AIR
//   ffmpeg -re -i clip.mp4 -f rawvideo - | vtx 5805 --yuv 1280x720 ...      a video's own size and form (yuv420p), no conversion by ffmpeg
//   vtx 5805 --bars ...        colour bars with a moving block, no stdin
//   vtx --dump FILE --frames N [--bars]      the packets into a file, on any machine
// --amp: the tone's amplitude, 1 to 0x200 (0x100): the power. --offset: MHz between the chip's own frequency and the picture's carrier (0). --mono: no colour.
// --tap FILE: what the recorder heard inside the chip at the end, 16384 samples at 40 MS/s. The newest picture is the one that is sent: one that is late is shown
// twice, one too many not at all; after the last one it stays until the time is over. Exit 0: all sent, or ended by hand. 10 s at most, by the chip's program. Which rules apply to sending is for you to know.
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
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
  void begin() { _begun = false; }
  bool feed(const uint8_t *p, int n) { // false: the program takes no more
    Feed a{reinterpret_cast<uint64_t>(p), static_cast<uint32_t>(n), 0};
    for (int i = 0; ::ioctl(_f, kFeed, &a) != 0; i++) {
      if (errno != EAGAIN || _begun || i == 300) // (the call's thread may not be there yet)
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return _begun = true;
  }

private:
  int _f;
  bool _begun = false;
};

// A receiver has /dev/aiciq open, and so has another run of this or of ../tx/tone.py. Without it this would wait for their end, and send then
struct Alone {
  int f = ::open("/dev/aiciq", O_RDWR | O_CLOEXEC);
  Alone() {
    if (f < 0)
      throw Fail{errno == EBUSY ? "a receiver or another run has the chip" : "no /dev/aiciq: ../tools/sdr-up.sh, as root"};
  }
  ~Alone() { ::close(f); }
};

std::string interface() { // the chip's, which another adapter may have kept from being wlan0
  std::error_code e;
  for (const auto &d : std::filesystem::directory_iterator("/sys/class/net", e))
    if (std::filesystem::canonical(d.path() / "device/driver", e).filename() == "aicwf_sdio")
      return d.path().filename();
  throw Fail{"no interface of the chip's: ../tools/sdr-up.sh"};
}

using Image = std::vector<uint8_t>;

// Eight bars, under them a grey ramp, a block that crosses in two seconds and a row of fine lines
std::shared_ptr<const Image> bars(uint32_t frame) {
  static const Image still = [] {
    Image px(static_cast<size_t>(kW * kRows) * 4, 255);
    for (int y = 0; y < kRows; y++)
      for (int x = 0; x < kW; x++) {
        uint8_t *p = &px[static_cast<size_t>(y * kW + x) * 4];
        const int b = 7 - x / 90, fine[4] = {12, 6, 3, 2};
        if (y < 360)
          p[0] = b & 2 ? 191 : 0, p[1] = b & 4 ? 191 : 0, p[2] = b & 1 ? 191 : 0;
        else
          p[0] = p[1] = p[2] = static_cast<uint8_t>(y < 440 ? x * 255 / kW : y < 510 ? 40 : (x / fine[x / 180] & 1) * 255);
      }
    return px;
  }();
  auto px = std::make_shared<Image>(still);
  const int at = static_cast<int>(frame % 50) * (kW - 40) / 50;
  for (int y = 440; y < 510; y++)
    std::fill_n(&(*px)[static_cast<size_t>(y * kW + at) * 4], 40 * 4, uint8_t{235});
  return px;
}

// The newest picture: of stdin, from a thread of its own, or the bars
class Pictures {
public:
  Pictures(bool made, size_t bytes) : _made(made), _bytes(bytes) {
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
  std::shared_ptr<const Image> take(uint32_t frame) {
    if (_made)
      return bars(frame);
    std::lock_guard<std::mutex> l(_m);
    return _now;
  }
  uint32_t count() const { return _count; }

private:
  void read() {
    while (!_end && !g_stop) {
      auto in = std::make_shared<Image>(_bytes);
      for (size_t got = 0; got < in->size();) {
        pollfd p{0, POLLIN, 0};
        if (_end || g_stop)
          return;
        if (::poll(&p, 1, 50) <= 0)
          continue;
        const ssize_t r = ::read(0, &(*in)[got], in->size() - got);
        if (r <= 0) {
          _over = true;
          return;
        }
        got += static_cast<size_t>(r);
      }
      std::lock_guard<std::mutex> l(_m);
      _now = std::move(in), _count++;
    }
  }
  const bool _made;
  const size_t _bytes;
  std::shared_ptr<const Image> _now;
  std::atomic<bool> _end{false}, _over{false};
  std::atomic<uint32_t> _count{0};
  std::mutex _m;
  std::thread _t;
};

// The packets of frame after frame to SEND, 20 at a time in their order; two threads make them, up to kAhead pieces before they are sent, so that the
// bus never waits for the sums. A picture is taken when its first piece is begun. Until SEND says no more
struct Form { // of a picture on stdin: 720 x 576 of R G B -, or yuv420p of WIDTH x HEIGHT
  int width = 0, height = 0;
  size_t bytes() const { return width ? static_cast<size_t>(width) * height * 3 / 2 : static_cast<size_t>(kW * kRows) * 4; }
};
constexpr int kPieces = (kRows + kChain - 1) / kChain, kAhead = 6, kMakers = 2;
template <class F> void stream(const Pal &pal, Pictures &pictures, const Form &form, uint32_t frames, F &&send) {
  struct Piece {
    alignas(64) uint8_t b[kChain * kPacket];
    std::atomic<uint32_t> ready{0}; // the number of the piece it has, + 1
  };
  static std::array<Piece, kAhead> ring;
  for (Piece &p : ring)
    p.ready = 0;
  const uint32_t all = frames * kPieces;
  std::mutex m;
  std::condition_variable cv;
  uint32_t next = 0, sent = 0;
  bool end = false;
  std::shared_ptr<const Image> image;
  const auto make = [&] {
    for (;;) {
      std::unique_lock<std::mutex> l(m);
      cv.wait(l, [&] { return end || next == all || next < sent + kAhead; });
      if (end || next == all)
        return;
      const uint32_t i = next++, f = i / kPieces;
      const int part = static_cast<int>(i % kPieces);
      if (part == 0)
        image = pictures.take(f);
      const std::shared_ptr<const Image> px = image;
      l.unlock();
      Piece &to = ring[i % kAhead];
      for (int k = part * kChain; k < std::min(kRows, (part + 1) * kChain); k++) {
        const int row = Pal::order(k);
        uint8_t *packet = to.b + (k - part * kChain) * kPacket;
        if (form.width) {
          const size_t w = static_cast<size_t>(form.width), h = static_cast<size_t>(form.height), at = (2 * static_cast<size_t>(row) + 1) * h / (2 * kRows);
          const uint8_t *luma = px->data(), *cb = luma + w * h, *cr = cb + w * h / 4;
          pal.line(Pal::number(f, row), luma + at * w, cb + at / 2 * (w / 2), cr + at / 2 * (w / 2), form.width, packet);
        } else
          pal.line(Pal::number(f, row), &(*px)[static_cast<size_t>(row * kW) * 4], kW, packet);
      }
      to.ready.store(i + 1, std::memory_order_release);
      to.ready.notify_one();
    }
  };
  std::vector<std::thread> makers;
  for (int i = 0; i < kMakers; i++)
    makers.emplace_back(make);
  sched_param p{};
  const auto hurry = [&p](int by) { // (the bus before all else: the chip has 8 ms of lines. Without the right to it: as it is)
    p.sched_priority = by;
    sched_setscheduler(0, by ? SCHED_FIFO : SCHED_OTHER, &p);
  };
  hurry(20);
  for (uint32_t i = 0; i < all && !g_stop; i++) {
    Piece &from = ring[i % kAhead];
    for (uint32_t r; (r = from.ready.load(std::memory_order_acquire)) != i + 1;)
      from.ready.wait(r);
    if (!send(from.b, static_cast<int>(i % kPieces) == kPieces - 1 ? kRows - (kPieces - 1) * kChain : kChain))
      break;
    {
      std::lock_guard<std::mutex> l(m);
      sent = i + 1;
    }
    cv.notify_all();
  }
  hurry(0);
  {
    std::lock_guard<std::mutex> l(m);
    end = true;
  }
  cv.notify_all();
  for (std::thread &t : makers)
    t.join();
}

struct Setup {
  uint32_t lines, output, amp, rate;
  double offset;
};
constexpr const char *kWhy[] = {"refused: the settings", "all lines sent", "stopped by a message", "the host's lines did not come", "no lines came at all", "the SDIO part was not as expected", "the processor's timer does not count 240 MHz", "the transmitter's clock was not found", "refused: the output stage is on already, sdr-down.sh"};

// One run: the program's results
std::vector<uint32_t> run(Chip &c, const Setup &s, const Pal &pal, Pictures &pictures, const Form &form) {
  const auto word = [&](double level) { return static_cast<uint32_t>(unit(level, s.offset)) & 0x3fff; };
  c.write(kPar, {s.lines, s.output, s.amp, s.rate, word(0), word(-1), word(-0.1464), word(-0.5), word(-0.8536)});
  c.write(kRes, std::vector<uint32_t>(24, 0));
  c.write(kHook, {kCode | 1});
  bool answered = false;
  c.begin();
  std::thread call([&] { answered = c.call(); });
  std::this_thread::sleep_for(std::chrono::milliseconds(5));
  stream(pal, pictures, form, s.lines / kLines + 3, [&](const uint8_t *b, int n) { return c.feed(b, n); });
  call.join();
  if (!answered) {
    try {
      c.write(kHook, {kOrig});
    } catch (const Fail &) {
    }
    throw Fail{s.output ? "the chip does not answer: THE CARRIER MAY BE ON. sdr-down.sh now; if that fails, take the board's power away" : "the chip does not answer: sdr-down.sh"};
  }
  c.write(kHook, {kOrig});
  return c.read(kRes, 24);
}

} // namespace

int main(int argc, char **argv) {
  double mhz = 0, seconds = 1, offset = 0;
  uint32_t output = 0, amp = 0x100, frames = 2;
  bool made = false, mono = false;
  std::string dump, tap;
  Form form;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    const bool more = i + 1 < argc;
    if (a == "--bars") made = true;
    else if (a == "--mono") mono = true;
    else if (a == "--yuv" && more && std::sscanf(argv[i + 1], "%dx%d", &form.width, &form.height) == 2 && form.width >= 160 && form.width <= 2048 && !(form.width & 1) && form.height >= 120 && form.height <= 2160 && !(form.height & 1)) i++;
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
  Pictures pictures(made, form.bytes());
  if (made)
    form = {}; // (the bars are R G B)
  if (!pictures.first()) {
    std::fprintf(stderr, "vtx: no picture came\n");
    return 1;
  }
  if (!dump.empty()) {
    FILE *f = std::fopen(dump.c_str(), "wb");
    const auto t = std::chrono::steady_clock::now();
    bool ok = f;
    if (f) {
      stream(pal, pictures, form, frames, [&](const uint8_t *b, int n) { return ok = std::fwrite(b, kPacket, static_cast<size_t>(n), f) == static_cast<size_t>(n); });
      ok = std::fclose(f) == 0 && ok;
    }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
    std::printf("%u frames in %.3f s: %.0f %% of real time\n", frames, s, 100 * s * 25 / frames);
    return ok ? 0 : 1;
  }
  int r = 1;
  try {
    Alone alone;
    Chip c;
    if (c.read(kVersion, 1)[0] != 0x06090101 || c.read(kHook - 4, 1)[0] != 0x400)
      throw Fail{"another firmware than the one this knows: sdr-up.sh"};
    if (c.read(kHook, 1)[0] != kOrig)
      throw Fail{"a receiver has the chip, or was killed: sdr-up.sh again"};
    if (std::system(("iw dev " + interface() + " set freq " + std::to_string(std::lround(mhz)) + " HT20").c_str()))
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
    const Setup s{static_cast<uint32_t>(seconds * 15625), output ? 0x80 | output : 0, amp, tap.empty() ? 0u : 0x40u, offset};
    try {
      if (!g_stop) {
        const uint32_t before = pictures.count();
        const std::vector<uint32_t> q = run(c, s, pal, pictures, form);
        std::printf("{\"ran\": %s, \"on_air\": %s, \"ended\": \"%s\", \"lines\": %u, \"with_picture\": %u, \"black\": %u, \"too_late\": %u, \"sync_late\": [%u, %u], \"points_late\": [%u, %u], \"first_point_late\": %u, \"waiting\": [%u, %u], \"work_cycles\": %u, "
                    "\"clock\": %u, \"output_before\": \"%08x\", \"output_after\": \"%08x\", \"mac_back\": %s, \"buffers\": [%u, %u], \"pictures\": %u}\n",
                    q[0] == 0x600D ? "true" : "false", output && q[1] ? "true" : "false", q[0] == 0x1D1E ? "the MAC did not come to rest" : kWhy[q[5] < 9 ? q[5] : 0], q[1], q[2], q[3], q[4], q[6], q[7], q[8], q[9], q[21], q[10], q[11], q[12], q[19], q[13], q[14], q[15] ? "true" : "false", q[16], q[17], pictures.count() - before);
        const bool as_before = (q[0] != 0x600D || q[13] == q[14]) && (!q[0] || q[15]) && q[16] == q[17];
        r = as_before && (q[5] == 1 || (g_stop && (q[5] == 2 || q[5] == 3))) ? 0 : 1; // all sent, or ended by hand
        if (!as_before)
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
