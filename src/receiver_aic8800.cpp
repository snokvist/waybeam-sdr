// SPDX-License-Identifier: GPL-2.0-only
// Receiver on the AIC8800D80 (a Radxa Zero 3W's own Wi-Fi, aic8800/): the same banks as from an adapter, path A alone.
// 40 MS/s and 20 are the chip's own; 10, 5 and 2.5 come of 20 by halving. Its 4 bits a value stay 4 bits' worth of noise.
// Tuned to whole MHz, so shift_hz is at most 0.5 MHz. Fixed gain: ten of the chip's steps, called 6 dB each (measured: 4 to 8).
// Another frequency goes to the running stream (Aic8800Rx::hop_now), and so does another gain, about 1 ms of samples missing; to and from 40 MS/s it starts
// anew (about 0.3 s). Either way a new gen, and also after samples were lost.
#include "receiver.h"

#include "aic8800.h"
#include "halve.h"
#include "stream88xx.h"

#include <unistd.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace wsdr {

void note_gen(uint32_t g);
uint32_t gen_max();
void raise_worker_priority();

void Receiver::aic_open() {
  if (!Aic8800Rx::present()) {
    set_state(RxState::Closed);
    throw OpenError(OpenError::NotFound, "no AIC8800D80 as a receiver here (aic8800/tools/sdr-up.sh)");
  }
  if (::access("/dev/aicsdr", R_OK | W_OK) != 0) {
    set_state(RxState::Closed);
    throw OpenError(OpenError::Permission, "the AIC8800D80 as a receiver needs root");
  }
  _aic = std::make_unique<Aic8800Rx>();
  _caps = {};
  _caps.pid = kPidAic8800;
  _caps.superspeed = true; // (as fast as a USB 3 link for every rate it has)
  _caps.chip = "AIC8800D80";
  _caps.min_rate_sel = 1;
  _caps.max_rate_sel = 5;
  _caps.gain_max = 54;
  _caps.gain_step = 6;
  _hw_channel = 0;
  _gen = gen_max(); // (the first run is numbered above every earlier one)
  _open = true;
  std::lock_guard<std::mutex> l(_m);
  _sweep.clear();
  _sweep_step = 0;
  _sweep_pass = 0;
  _set = normalized(_set);
  _st.state = RxState::Closed;
}

void Receiver::aic_worker() {
  using clk = std::chrono::steady_clock;
  struct Done {
    Receiver *r;
    ~Done() {
      std::lock_guard<std::mutex> l(r->_m);
      r->_st.running = false;
    }
  } done{this};
  raise_worker_priority();
  constexpr size_t kBank = Stream8822b::kBankSamples;
  std::vector<uint64_t> bank(kBank);
  std::vector<int8_t> iq8(2 * Aic8800Rx::kPacket);
  int faults = 0;            // in a row
  uint64_t seq = 0;
  bool running = false; // the chip streams
  int at_mhz = 0;       // ... there
  unsigned at_gain = 255;
  bool at_fast = false; // ... at 40 MS/s
  const auto rest = [&] {
    if (running)
      try {
        _aic->stop();
      } catch (const std::exception &e) {
        std::fprintf(stderr, "wsdr: AIC8800D80: %s\n", e.what());
      }
    running = false;
  };
  const auto nap = [&](double s) {
    for (const auto end = clk::now() + std::chrono::duration<double>(s); _active && !_restart && clk::now() < end;)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  };
  while (_active) {
    for (;;) { // let a burst of setter calls settle
      clk::time_point last;
      {
        std::lock_guard<std::mutex> l(_m);
        last = _last_change;
      }
      if (!_active || clk::now() - last >= std::chrono::milliseconds(30))
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!_active)
      break;
    _restart = false;
    RxSettings cur;
    BankMeta meta;
    uint32_t sweep_id = 0;
    double dwell_s = 0, gap_s = 0, slot_start = 0, slot_end = 0, ahead = 0; // (grid: steady_now(), as in Receiver::worker)
    bool grid = false;
    {
      std::lock_guard<std::mutex> l(_m);
      cur = _set;
      if (!_sweep.empty()) {
        if (_grid.period_s > 0) {
          grid = true;
          const int64_t n = _grid.slot_at(utc_now(), _gap_s, SweepGrid::kMinListen, &slot_start);
          const auto len = static_cast<int64_t>(_sweep.size());
          _sweep_step = static_cast<size_t>(n % len);
          _sweep_pass = static_cast<uint32_t>(n / len);
          ahead = utc_ahead();
          slot_start -= ahead;
          slot_end = _grid.t0_utc + static_cast<double>(n + 1) * _grid.period_s - _gap_s - ahead;
        }
        meta.step = static_cast<int>(_sweep_step % _sweep.size());
        cur.freq = _sweep[static_cast<size_t>(meta.step)];
        meta.pass = _sweep_pass;
        sweep_id = _sweep_id;
        dwell_s = _dwell_s;
        gap_s = _gap_s;
      }
      meta.gen = ++_gen;
      note_gen(meta.gen);
      _recentre_at = {};
      meta.cfg = _cfg;
      _st.state = RxState::Starting;
      _st.step = meta.step;
      _st.pass = meta.pass;
    }
    const auto next_step = [&] {
      std::lock_guard<std::mutex> l(_m);
      if (_sweep_id == sweep_id && !_sweep.empty() && ++_sweep_step >= _sweep.size()) {
        _sweep_step = 0;
        _sweep_pass++;
      }
    };
    const int mhz = static_cast<int>(std::lround(cur.freq / 1e6));
    if (mhz < 2350 || mhz > 6150 || (mhz > 2850 && mhz < 4850)) {
      rest();
      {
        std::lock_guard<std::mutex> l(_m);
        _st.state = RxState::Error;
        _st.error = "AIC8800D80: " + std::to_string(mhz) + " MHz is outside its bands (2350-2850, 4850-6150 MHz)";
        _st.cfg = meta.cfg;
      }
      do
        nap(meta.step < 0 ? 1 : grid ? std::max(0.0, slot_end - steady_now()) : dwell_s + gap_s);
      while (_active && !_restart && meta.step < 0);
      if (_active && !_restart && meta.step >= 0 && !grid)
        next_step();
      continue;
    }
    std::string why;
    uint64_t run_banks = 0;
    try {
      const bool fast = cur.rate_sel == 1;
      const unsigned gain = cur.agc ? 255 : aic_gain(cur.gain_db); // (255: Aic8800Config::gain's automatic)
      const auto ask = [&](bool there) { return there ? _aic->set_gain(gain) : _aic->hop_now(mhz); }; // one thing at a time
      if (running && (fast != at_fast || ((mhz != at_mhz || gain != at_gain) && !ask(mhz == at_mhz))))
        rest();
      if (!running) {
        Aic8800Config c;
        c.mhz = mhz;
        c.fast = fast;
        c.gain = gain;
        running = true; // (a start that failed is stopped too)
        _aic->start(c);
      }
      at_mhz = mhz, at_gain = gain, at_fast = fast;
      const int halvings = std::max(0, cur.rate_sel - 2);
      Decimator<2> slower(halvings);
      size_t skip = halvings ? Decimator<2>::kStart : 0; // samples still short of input
      std::vector<int16_t> wide(halvings ? 2 * Aic8800Rx::kPacket : 0);
      static_assert(Aic8800Rx::kPacket % 8 == 0); // (a packet halves without a rest)
      meta.fs = rate_of(cur.rate_sel);
      meta.centre_hz = mhz * 1e6;
      meta.gain_db = applied_gain_db(cur);
      meta.shift_hz = cur.freq - meta.centre_hz;
      const double bank_s = static_cast<double>(kBank) / meta.fs;
      CaptureClock cc(bank_s, false);
      size_t fill = 0;
      uint64_t next = 0; // the sample that has to come
      bool first = true, came = false, step_done = false; // came: a packet, of whatever frequency
      const auto t_start = clk::now();
      auto t_data = t_start, t_asked = t_start;
      // (a stream that begins is waited for: only then can it be told another frequency, or its end)
      while ((!came || (_active && !_restart)) && !step_done && why.empty()) {
        if (meta.step >= 0 && !grid && clk::now() - t_start >= std::chrono::duration<double>(dwell_s)) {
          step_done = true;
          break;
        }
        Aic8800Rx::Block b;
        const uint8_t *p = _aic->next(b);
        if (!p) {
          if (clk::now() - t_data > std::chrono::seconds(1))
            why = "no samples for 1 s";
          continue;
        }
        came = true;
        t_data = clk::now();
        const double arrival = steady_now();
        if (const bool there = static_cast<int>(b.mhz) == mhz; !there || b.gain != gain) { // from before the hop
          if (t_data - t_start > std::chrono::milliseconds(300))
            why = "the chip did not take " + std::to_string(mhz) + " MHz or the gain";
          else if (t_data - t_asked > std::chrono::milliseconds(30)) // refused: it was in the middle of somebody's Wi-Fi frame
            t_asked = t_data, ask(there);
          continue;
        }
        if (grid && arrival < slot_start && !clock_stepped(ahead))
          continue;
        if (first) {
          first = false;
          std::lock_guard<std::mutex> l(_m);
          _st.state = RxState::Streaming;
          _st.error.clear();
          _st.gen = meta.gen;
          _st.cfg = meta.cfg;
          _st.channel = _hw_channel = channel_for(cur.freq, 20);
          _st.width = _hw_width = 20;
          _st.centre_hz = meta.centre_hz;
          _st.fs = meta.fs;
          _st.gapped = false;
        } else if (b.sample != next) {
          why = "samples lost (" + std::to_string(b.sample - next) + ")";
          break;
        }
        next = b.sample + Aic8800Rx::kPacket;
        aic8800_unpack(p, iq8.data(), Aic8800Rx::kPacket);
        size_t n = Aic8800Rx::kPacket;
        const int16_t *y = nullptr;
        if (halvings) {
          for (size_t k = 0; k < 2 * n; k++)
            wide[k] = static_cast<int16_t>(iq8[k] * 64); // (14 bits is what it takes)
          y = slower.push(wide.data(), n).data();
          n >>= halvings;
        }
        const size_t from = std::min(skip, n);
        skip -= from;
        for (size_t k = from; k < n && !step_done; k++) {
          bank[fill++] = halvings ? to_iq12(y[2 * k]) | to_iq12(y[2 * k + 1]) << 12
                                  : static_cast<uint64_t>(iq8[2 * k] * 16 & 0xfff) | static_cast<uint64_t>(iq8[2 * k + 1] * 16 & 0xfff) << 12;
          if (fill < kBank)
            continue;
          fill = 0;
          const double at = cc.stamp(arrival, static_cast<double>(n - 1 - k) / meta.fs * 1e6, 0);
          meta.t_utc = at + utc_ahead();
          if (grid && at >= slot_end) { // captured after the step's slot: not this step's
            step_done = true;
            std::lock_guard<std::mutex> l(_m);
            _st.late_steps += run_banks == 0;
            break;
          }
          meta.seq = seq++;
          run_banks++;
          {
            std::lock_guard<std::mutex> l(_m);
            _st.banks++;
            if (meta.step < 0 && _cfg == meta.cfg)
              meta.shift_hz = _set.freq - meta.centre_hz;
            if (_recentre_at != clk::time_point{} && clk::now() >= _recentre_at) {
              _recentre_at = {};
              _cfg++;
              _restart = true;
            }
          }
          _sink(reinterpret_cast<const uint8_t *>(bank.data()), kBank * 8, meta);
          step_done = grid && at + bank_s >= slot_end;
        }
      }
      if (step_done && !grid) {
        next_step();
        if (gap_s > 0)
          nap(gap_s); // (the chip goes on: its ring in the driver runs over, which the next step's first block starts behind)
      }
    } catch (const std::exception &e) {
      why = e.what();
    }
    if (run_banks > 0 || why.empty())
      faults = 0;
    if (why.empty())
      continue;
    if (why.rfind("samples lost", 0) != 0) // (after those the chip's stream is good)
      rest();
    const bool lost = !Aic8800Rx::present();
    {
      std::lock_guard<std::mutex> l(_m);
      _st.restarts++;
      _st.last_fault = _st.error = "AIC8800D80: " + why;
      _st.state = lost ? RxState::Lost : ++faults >= 5 ? RxState::Error : RxState::Starting;
      _st.gave_up = lost ? RxGaveUp::AdapterLost : faults >= 5 ? RxGaveUp::StreamFailing : RxGaveUp::None;
    }
    if (lost || faults >= 5)
      break;
    if (!running)
      nap(0.2);
  }
  rest();
}

} // namespace wsdr
