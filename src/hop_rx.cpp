// SPDX-License-Identifier: GPL-2.0-only
#include "hop_rx.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <utility>

#include "receiver.h"

namespace wsdr {
namespace {
constexpr int kDown = 8, kTaps = 64;      // 40 to 5 MS/s
constexpr double kReach = 17, kBeside = 1; // MHz from the synthesizer's carrier at which a channel is heard well: not at its very middle
constexpr double kPlanS = 0.09;           // orders are made so long ahead (LiveHops::kAheadUs)
constexpr int kFirstByte = 1, kLastByte = 12;
double carrier(int byte) { return 2407 + 5 * byte; }
bool hears(int byte, double mhz) { // (mhz: where the signal is)
  const double d = std::abs(mhz - carrier(byte)); return d >= kBeside && d <= kReach; }

// Low-pass: flat to 1.2 MHz, and what would fold onto that is 70 dB down (Kaiser window)
const std::array<float, kTaps> &taps() {
  static const std::array<float, kTaps> t = [] {
    std::array<float, kTaps> h{};
    const auto i0 = [](double x) { double s = 1, a = 1; for (int k = 1; k < 30; k++) a *= x / (2 * k), s += a * a; return s; };
    double sum = 0;
    for (int k = 0; k < kTaps; k++) {
      const double u = k - (kTaps - 1) / 2.0, w = 2 * 2.5 / 40;
      h[static_cast<size_t>(k)] = static_cast<float>(std::sin(M_PI * w * u) / (M_PI * u) * i0(7 * std::sqrt(1 - std::pow(2 * u / (kTaps - 1), 2))));
      sum += static_cast<double>(h[static_cast<size_t>(k)]);
    }
    for (float &v : h)
      v = static_cast<float>(static_cast<double>(v) / sum);
    return h;
  }();
  return t;
}
} // namespace

void HopRx::start(const HopRxConfig &c) {
  stop();
  if (c.centres_mhz.empty() || c.first < 0 || c.first >= static_cast<int>(c.centres_mhz.size()))
    throw std::runtime_error("HopRxConfig: no such entry");
  for (const double f : c.centres_mhz)
    if (f < 2399 || f > 2480)
      throw std::runtime_error("HopRxConfig: a frequency outside 2399 to 2480 MHz");
  _c = c;
  OpenOpts o;
  o.pid = kPid8812bu, o.bus = c.bus, o.port = c.port, o.channel = 36, o.bw = 40, o.thermal_track = false; // (calibrated on 5 GHz, then tuned: devourer's own order)
  _s = std::make_unique<Session>(std::make_shared<Logger>());
  _s->open(o);
  if (!_s->superspeed())
    throw std::runtime_error("this needs a USB 3 port");
  _s->tune(1, 40, 1); // 2.4 GHz, 40 MHz wide, byte 3
  _igi = Receiver::igi_for(c.gain, false);
  _stop = false, _begun = false, _made = 0, _newest = 0, _trace.clear(), _st = {}, _dead.clear(), _entry = c.first, _planned_byte = 3;
  _in.clear(), _hops.clear(), _tuned.clear(), _asked.clear(), _bytes.clear(), _replan = false, _out.clear(), _orders.q.clear(), _orders.again = 0;
  _hops.push_back({0, c.first});
  _work = std::thread([this] { work(); });
  _stream = std::thread([this] { stream(); });
}

void HopRx::stop() {
  _stop = true;
  _cv.notify_all();
  for (std::thread *t : {&_stream, &_work})
    if (t->joinable())
      t->join();
  _s.reset();
}

void HopRx::fault(const std::string &why) {
  std::lock_guard<std::mutex> l(_m);
  _dead = why;
  _out_cv.notify_all();
}

void HopRx::stream() {
  for (int row = 0; !_stop;) {
    StreamCfg c;
    c.la.rate_sel = 1, c.depth = 256, c.la.igi = _igi, c.la.no_cca = true, c.la.dfir = Receiver::dfir_for(40, 1, false), c.la.dma_type = kDmaBothPaths;
    c.guard_us = 4, c.live_igi = &_igi, c.drop_late = true, c.skip_late_us = 204.8 - 4 - 180, c.rxdma_pulse_us = 100, c.hops = &_orders;
    c.drain_ms = row ? 10 : 30;
    bool first = true;
    uint64_t base = 0;     // the run's first sample
    uint32_t hops = 0;
    StreamStats ss;
    try {
      ss = Stream8822b(*_s, c).run([&](const uint8_t *b, const BankInfo &bi) {
        std::lock_guard<std::mutex> l(_m);
        if (!_begun)
          _begun = true, _arm0 = _run_arm = bi.arm_us, _run_at = 0;
        if (first) { // (after a restart too the chip's clock has gone on: what was lost in between is silence)
          first = false, base = _run_at + static_cast<uint64_t>(bi.arm_us - _run_arm) * 40; // (from the run before: runs of more than 71 minutes count their
          // banks, below, so that what is more than that is not lost)
          while (base + (uint64_t{40} << 31) < _newest)
            base += uint64_t{40} << 32;
          _run_arm = bi.arm_us, _run_at = base;
          _tuned.push_back({base, bi.start_byte});
        }
        if (bi.hops != hops) {
          // (the time nearest to this bank's: the register turns over)
          const uint64_t here = base + static_cast<uint64_t>(bi.seq) * Stream8822b::kBankSamples;
          const uint64_t at = here + static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(bi.hop_us - (_arm0 + static_cast<uint32_t>(here / 40)))) * 40);
          // (the byte it is on now is that of the order done last)
          for (; hops != bi.hops && !_asked.empty(); hops++) {
            const auto [want, byte] = std::pair(_asked.front(), _bytes.front());
            _asked.pop_front(), _bytes.pop_front();
            const double late = (static_cast<double>(at) - want) / 40;
            if (hops + 1 == bi.hops) {
              _tuned.push_back({at, byte});
              if (_trace.size() < 100000)
                _trace.push_back({at / kDown, byte});
              _st.late += late > 50, _st.late_max_us = std::max(_st.late_max_us, late);
            }
          }
          hops = bi.hops;
        }
        _st.end_max_us = std::max(_st.end_max_us, bi.end_us);
        if (_in.size() > 5000) // (1 s)
          throw std::runtime_error("this computer does not keep up");
        _newest = base + static_cast<uint64_t>(bi.seq) * Stream8822b::kBankSamples;
        _in.push_back({std::vector<uint8_t>(b, b + Stream8822b::kBankBytes), _newest});
        _cv.notify_one();
        row = 0;
        return true;
      }, &_stop);
    } catch (const std::exception &e) {
      ss.error = e.what();
    }
    if (_stop)
      break;
    {
      // Orders the chip had not done are lost: the plan begins anew from where the synthesizer is
      std::scoped_lock l(_m, _orders.m);
      _st.restarts++, _st.error = ss.error, _orders.q.clear(), _asked.clear(), _bytes.clear();
      for (Hop &h : _hops)
        h.planned = false;
      _replan = true;
    }
    if (++row > 20)
      return fault("the stream does not start: " + ss.error);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

// With _m held. now40: the newest sample there is. An order for each hop that leaves what the synthesizer hears
void HopRx::plan(uint64_t now40) {
  const auto order = [&](uint64_t at40, size_t next, double mhz) {
    int best = -1;
    size_t most = 0;
    for (int b = kFirstByte; b <= kLastByte; b++) {
      if (!hears(b, mhz))
        continue;
      size_t n = 1;
      for (size_t i = next; i < _hops.size() && hears(b, _c.centres_mhz[static_cast<size_t>(_hops[i].entry)] + _c.beside_mhz); i++)
        n++;
      if (n > most || (n == most && std::abs(carrier(b) - mhz) < std::abs(carrier(best) - mhz)))
        best = b, most = n;
    }
    _planned_byte = best, _st.retunes++;
    _asked.push_back(static_cast<double>(at40)), _bytes.push_back(best);
    std::lock_guard<std::mutex> l(_orders.m);
    _orders.q.push_back({_arm0 + static_cast<uint32_t>(at40 / 40), static_cast<uint8_t>(best)});
  };
  if (_replan && !_tuned.empty()) {
    _replan = false, _planned_byte = _tuned.back().second;
    const double f = _c.centres_mhz[static_cast<size_t>(_entry)] + _c.beside_mhz;
    if (!hears(_planned_byte, f))
      order(now40, 0, f);
  }
  for (size_t i = 0; i < _hops.size(); i++) {
    Hop &h = _hops[i];
    if (h.planned)
      continue;
    const uint64_t at = h.at * kDown;
    if (static_cast<double>(at) > static_cast<double>(now40) + kPlanS * 40e6)
      break;
    h.planned = true;
    const double f = _c.centres_mhz[static_cast<size_t>(h.entry)] + _c.beside_mhz;
    if (!hears(_planned_byte, f))
      order(std::max(at, now40), i + 1, f);
  }
}

void HopRx::work() {
  constexpr size_t kIn = Stream8822b::kBankSamples;
  const auto &h = taps();
  std::vector<float> re(kIn + kTaps), im(kIn + kTaps); // the last kTaps of the bank before, then this one
  std::array<std::complex<float>, 400> turn; // the shifts are whole 0.1 MHz: 400 samples and it begins again
  std::vector<std::complex<float>> y(kIn / kDown);
  uint64_t next = 0; // the 40 MS/s sample that is to come
  int byte = 3, tenths = 1 << 30;
  for (;;) {
    Bank b;
    std::deque<Hop> hops;
    std::deque<std::pair<uint64_t, int>> tuned;
    size_t silence = 0;
    int entry;
    {
      std::unique_lock<std::mutex> l(_m);
      _cv.wait(l, [&] { return _stop || !_in.empty(); });
      if (_stop)
        return;
      b = std::move(_in.front()), _in.pop_front();
      plan((_in.empty() ? b.at : _in.back().at) + kIn);
      const uint64_t end = b.at + kIn;
      while (!_tuned.empty() && _tuned.front().first < end)
        tuned.push_back(_tuned.front()), _tuned.pop_front();
      if (_tuned.empty() && !tuned.empty()) // (plan() looks at where it is)
        _tuned.push_back({end, tuned.back().second});
      while (!_hops.empty() && _hops.front().at * kDown < end)
        hops.push_back(_hops.front()), _hops.pop_front();
      entry = _entry;
      if (!hops.empty())
        _entry = hops.back().entry;
      _st.hops += static_cast<unsigned>(hops.size());
      if (b.at < next)
        continue; // (cannot be: the chip's clock went back)
      silence = static_cast<size_t>((b.at - next) / kDown), _st.dropped += static_cast<unsigned>((b.at - next) / kIn);
      if (silence > 5000000 * 2)
        silence = 5000000 * 2;
    }
    if (b.at != next)
      std::fill(re.begin(), re.begin() + kTaps, 0.f), std::fill(im.begin(), im.begin() + kTaps, 0.f);
    const auto set = [&] {
      const int t = static_cast<int>(std::lround(10 * (_c.centres_mhz[static_cast<size_t>(entry)] - carrier(byte))));
      if (t != tenths) {
        tenths = t;
        for (int i = 0; i < 400; i++)
          turn[static_cast<size_t>(i)] = std::polar(1.f, static_cast<float>(-2 * M_PI * ((static_cast<long>(i) * t) % 400) / 400));
      }
    };
    double power = 0;
    const int shift = _c.antenna ? 24 : 0;
    for (size_t i = 0; i < kIn;) {
      size_t to = kIn;
      while (!tuned.empty() && tuned.front().first <= b.at + i)
        byte = tuned.front().second, tuned.pop_front();
      while (!hops.empty() && hops.front().at * kDown <= b.at + i)
        entry = hops.front().entry, hops.pop_front();
      if (!tuned.empty())
        to = std::min<size_t>(to, tuned.front().first - b.at);
      if (!hops.empty())
        to = std::min<size_t>(to, hops.front().at * kDown - b.at);
      set();
      for (size_t m = (b.at + i) % 400; i < to; i++, m = m == 399 ? 0 : m + 1) {
        uint64_t w;
        std::memcpy(&w, b.d.data() + 8 * i, 8);
        const float x = static_cast<float>(la_i(w >> shift)) / 2048, q = static_cast<float>(la_q(w >> shift)) / 2048;
        const float c = turn[m].real(), s = turn[m].imag();
        re[kTaps + i] = x * c - q * s, im[kTaps + i] = x * s + q * c;
        power += static_cast<double>(x * x + q * q);
      }
    }
    for (size_t k = 0; k < y.size(); k++) {
      float a = 0, c = 0;
      const float *pr = re.data() + kDown * k + kDown, *pi = im.data() + kDown * k + kDown;
      for (size_t j = 0; j < kTaps; j++)
        a += h[j] * pr[j], c += h[j] * pi[j];
      y[k] = {a, c};
    }
    std::copy(re.end() - kTaps, re.end(), re.begin()), std::copy(im.end() - kTaps, im.end(), im.begin());
    next = b.at + kIn;
    std::lock_guard<std::mutex> l(_m);
    _out.insert(_out.end(), silence, {});
    _out.insert(_out.end(), y.begin(), y.end());
    _made = next / kDown;
    _st.level_db = 10 * std::log10(power / kIn + 1e-12);
    if (_out.size() > 10000000) // (2 s that nobody read)
      _dead = "the samples are not being read";
    _out_cv.notify_all();
  }
}

size_t HopRx::read(std::complex<float> *x, size_t n) {
  std::unique_lock<std::mutex> l(_m);
  _out_cv.wait_for(l, std::chrono::milliseconds(100), [&] { return !_out.empty() || !_dead.empty(); });
  if (!_dead.empty())
    throw std::runtime_error(_dead);
  n = std::min(n, _out.size());
  std::copy_n(_out.begin(), n, x);
  _out.erase(_out.begin(), _out.begin() + static_cast<long>(n));
  return n;
}

bool HopRx::hop_at(uint64_t sample, int entry) {
  if (entry < 0 || entry >= static_cast<int>(_c.centres_mhz.size()))
    return false;
  std::lock_guard<std::mutex> l(_m);
  _hops.push_back({sample, entry});
  return true;
}
void HopRx::hop_now(int entry) {
  std::lock_guard<std::mutex> l(_m);
  // (orders the chip has already are done at their time: this one's comes after them)
  _hops.clear();
  _hops.push_back({_made, entry});
}
void HopRx::set_gain(double gain) { _igi = Receiver::igi_for(gain, false); }
uint64_t HopRx::position() { std::lock_guard<std::mutex> l(_m); return _made; }
std::vector<std::pair<uint64_t, int>> HopRx::tunings() { std::lock_guard<std::mutex> l(_m); return std::exchange(_trace, {}); }
HopRx::Stats HopRx::stats() {
  std::lock_guard<std::mutex> l(_m);
  Stats s = _st;
  s.again = _orders.again;
  return s;
}

} // namespace wsdr
