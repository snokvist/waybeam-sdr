// SPDX-License-Identifier: GPL-2.0-only
// ExpressLRS for the CyberEther flowgraph elrs-80ms.yml: fpvNOW's Scanner (elrs/) behind a few C calls, for elrs_view.py. Receive only.
// ev_feed() copies the samples and returns; a thread of its own scans them, so CyberEther's display never waits for it. If the thread falls
// behind, samples are left out (and counted), and the display goes on.
// Besides the packets it makes the hop map: a row of 80 values (ExpressLRS's channels, 2400.4 + k MHz) for each 65536 samples, the lost ones too. A packet that was
// read, checksum right, is 0.7 to 1 (a level for each radio); anything else is its power over the channel's floor, 0 to 0.45.
#include "elrs/dsp.h"
#include "elrs/elrs.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <fftw3.h>

namespace studio {
std::mutex &fftw_plan_mutex() {
  static std::mutex m;
  return m;
}
} // namespace studio

namespace {

using cf = std::complex<float>;
using namespace studio::elrs;
constexpr int kCh = 80, kFft = 4096;
constexpr size_t kPiece = 65536;  // (the Scanner's most at 80 MS/s)
constexpr size_t kQueue = 256;    // pieces waiting at most: 0.2 s at 80 MS/s
constexpr size_t kRows = 1800;    // of the map, kept: 1.5 s at 80 MS/s
constexpr double kDelay = 0.35;   // s: the map is shown this late, when the packets in it have been read
constexpr double kGone = 20;      // s without a packet: a radio leaves the list

struct Piece {
  std::vector<cf> x;
  double fs, hz;
  uint64_t lost; // samples missing just before it
};
using Row = std::array<float, kCh>;

struct Link {
  int rate = 0, ota = 0, colour = 0, arm = -1;
  int sticks[4] = {-1, -1, -1, -1};
  uint64_t packets = 0, answers = 0;
  double last = 0, mhz = 0;
  float db = 0;
  std::deque<double> recent; // the last 2 s
};

struct View {
  std::mutex m;
  std::condition_variable cv;
  std::deque<Piece> queue;
  std::vector<std::vector<cf>> spare;
  bool stop = false;
  uint64_t fed = 0, dropped = 0, lost = 0; // lost: since the last piece queued
  // from here on the results, also under m
  std::deque<Row> rows; // the newest last
  uint64_t rows_made = 0, rows_given = 0;
  double row_s = 0, now = 0;
  std::map<uint16_t, Link> links;
  bool unread = false;
  int channels = 0, colours = 0;
  double busy = 0; // the thread's share of a core
  // the thread's own
  Scanner scan;
  double fs = 0, hz = 0;
  std::array<float, kCh> floor{};
  std::vector<float> win = std::vector<float>(kFft);
  cf *buf = nullptr;
  fftwf_plan plan = nullptr;
  std::thread th;

  View() {
    for (int i = 0; i < kFft; i++)
      win[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * M_PI * i / kFft));
    buf = reinterpret_cast<cf *>(fftwf_alloc_complex(kFft));
    {
      std::lock_guard<std::mutex> g(studio::fftw_plan_mutex());
      plan = fftwf_plan_dft_1d(kFft, reinterpret_cast<fftwf_complex *>(buf), reinterpret_cast<fftwf_complex *>(buf), FFTW_FORWARD, FFTW_MEASURE);
    }
    th = std::thread([this] { run(); });
  }
  ~View() {
    {
      std::lock_guard<std::mutex> g(m);
      stop = true;
    }
    cv.notify_all();
    th.join();
    std::lock_guard<std::mutex> g(studio::fftw_plan_mutex());
    fftwf_destroy_plan(plan);
    fftwf_free(buf);
  }

  // One row of the map: each channel's power in four short spectra spread over the piece, over the channel's floor
  Row row(const std::vector<cf> &x) {
    Row r{};
    const size_t step = std::max<size_t>(x.size() / 4, 1);
    for (size_t at = 0; at + kFft <= x.size(); at += step) {
      for (size_t i = 0; i < kFft; i++)
        buf[i] = x[at + i] * win[i];
      fftwf_execute(plan);
      for (int k = 0; k < kCh; k++) {
        const double mid = (2400.4e6 + k * 1e6 - hz) / fs * kFft, half = 0.4e6 / fs * kFft;
        const int a = int(std::ceil(mid - half)), z = int(std::floor(mid + half));
        if (a < -kFft / 2 || z >= kFft / 2)
          continue;
        float p = 0;
        for (int b = a; b <= z; b++)
          p += std::norm(buf[(b + kFft) % kFft]);
        r[size_t(k)] = std::max(r[size_t(k)], p);
      }
    }
    for (size_t k = 0; k < kCh; k++) {
      if (r[k] <= 0)
        continue;
      const float db = 10 * std::log10(r[k]);
      if (floor[k] == 0)
        floor[k] = db;
      floor[k] += db < floor[k] ? 0.05f * (db - floor[k]) : 0.002f * std::min(db - floor[k], 3.f); // (near the quietest: down quickly, up slowly)
      r[k] = std::clamp((db - floor[k] - 6) / 40, 0.f, 1.f) * 0.45f;
    }
    return r;
  }

  void run() {
    std::vector<Packet> pk;
    uint64_t at = 0; // samples since the last reset, the lost ones too
    auto idle_from = std::chrono::steady_clock::now();
    for (;;) {
      Piece p;
      {
        std::unique_lock<std::mutex> g(m);
        cv.wait(g, [&] { return stop || !queue.empty(); });
        if (stop)
          return;
        p = std::move(queue.front());
        queue.pop_front();
      }
      const auto began = std::chrono::steady_clock::now();
      if (p.fs != fs || p.hz != hz) {
        fs = p.fs, hz = p.hz, at = 0, floor.fill(0);
        scan.reset(fs, hz);
        std::lock_guard<std::mutex> g(m);
        rows.clear(), links.clear(), rows_made = rows_given = 0, now = 0, row_s = double(kPiece) / fs, colours = 0, channels = scan.channels();
      } else if (p.lost) {
        scan.gap(p.lost), at += p.lost;
      }
      const uint64_t from = at / kPiece;
      at += p.x.size();
      pk.clear();
      scan.feed(p.x.data(), p.x.size(), double(at) / fs, double(at) / fs, pk);
      const Row r = row(p.x);
      const auto done = std::chrono::steady_clock::now();
      const double took = std::chrono::duration<double>(done - began).count(), whole = std::chrono::duration<double>(done - std::exchange(idle_from, done)).count();
      std::lock_guard<std::mutex> g(m);
      busy += 0.002 * (took / std::max(whole, 1e-9) - busy);
      now = double(at) / fs, unread = scan.unread();
      const uint64_t upto = (at + kPiece - 1) / kPiece; // (rows; the last may still grow)
      if (upto > rows_made + kRows)
        rows.clear(), rows_made = upto - kRows;
      while (rows_made < upto)
        rows.emplace_back(Row{}), rows_made++;
      while (rows.size() > kRows)
        rows.pop_front();
      for (uint64_t i = std::max(from, rows_made - rows.size()); i < upto; i++) {
        Row &to = rows[size_t(i - (rows_made - rows.size()))];
        for (size_t k = 0; k < kCh; k++)
          to[k] = std::max(to[k], r[k]);
      }
      for (const Packet &q : pk)
        take(q);
      std::erase_if(links, [&](const auto &l) { return now - l.second.last > kGone; });
      if (spare.size() < 8)
        spare.push_back(std::move(p.x));
    }
  }

  void take(const Packet &p) {
    auto [it, fresh] = links.try_emplace(p.seed);
    Link &l = it->second;
    if (fresh)
      l.colour = colours++ % 3;
    l.rate = p.rate_hz, l.last = p.t, l.mhz = p.mhz, l.packets++;
    if (p.ota)
      l.ota = p.ota;
    l.db += (l.packets == 1 ? 1.f : 0.05f) * (p.db - l.db);
    l.recent.push_back(p.t);
    if (p.type == kSticks) {
      sticks_of(p.bytes, l.sticks);
      l.arm = (p.bytes[6] & 0x80) != 0;
    } else if (p.type == kTelemetry) {
      l.answers++;
    }
    const int k = int(std::lround(p.mhz - 2400.4));
    if (k < 0 || k >= kCh || row_s <= 0)
      return;
    const long first = long(std::floor(p.t / row_s)), last = long(std::floor((p.t + mode_for(p.rate_hz)->burst_s()) / row_s));
    const long oldest = long(rows_made) - long(rows.size());
    for (long i = std::max(first, oldest); i <= last && i < long(rows_made); i++)
      rows[size_t(i - oldest)][size_t(k)] = 1.f - 0.15f * float(l.colour);
  }
};

} // namespace

extern "C" {

void *ev_new() { return new View; }
void ev_free(void *v) { delete static_cast<View *>(v); }

void ev_feed(void *h, const float *iq, size_t n, double fs, double hz) {
  View &v = *static_cast<View *>(h);
  const cf *x = reinterpret_cast<const cf *>(iq);
  for (size_t i = 0; i < n; i += kPiece) {
    const size_t k = std::min(kPiece, n - i);
    std::vector<cf> b;
    {
      std::lock_guard<std::mutex> g(v.m);
      v.fed += k;
      if (v.queue.size() >= kQueue) {
        v.dropped += k, v.lost += k;
        continue;
      }
      if (!v.spare.empty())
        b = std::move(v.spare.back()), v.spare.pop_back();
    }
    b.assign(x + i, x + i + k);
    {
      std::lock_guard<std::mutex> g(v.m);
      v.queue.push_back({std::move(b), fs, hz, std::exchange(v.lost, 0)});
    }
    v.cv.notify_one();
  }
}

// So many samples were lost before the next ev_feed(), in the radio or on the way here
void ev_gap(void *h, uint64_t lost) {
  View &v = *static_cast<View *>(h);
  std::lock_guard<std::mutex> g(v.m);
  v.lost += lost;
}

// The next row of the hop map (80 values), some 0.35 s late. Returns its number (from 1, 65536 samples each); 0: there is none yet
int ev_row(void *h, float *out) {
  View &v = *static_cast<View *>(h);
  std::lock_guard<std::mutex> g(v.m);
  const uint64_t oldest = v.rows_made - v.rows.size(), late = v.row_s > 0 ? uint64_t(kDelay / v.row_s) : 0;
  if (v.rows.empty() || v.rows_made < late || v.rows_given + late >= v.rows_made)
    return 0;
  v.rows_given = std::max({v.rows_given, oldest, v.rows_made - late > 200 ? v.rows_made - late - 200 : 0});
  const Row &r = v.rows[size_t(v.rows_given++ - oldest)];
  std::copy(r.begin(), r.end(), out);
  return int(v.rows_given);
}

// What was heard, as JSON. Returns its length; 0: it does not fit
size_t ev_json(void *h, char *out, size_t size) {
  View &v = *static_cast<View *>(h);
  std::lock_guard<std::mutex> g(v.m);
  char b[512];
  std::snprintf(b, sizeof b, "{\"now\":%.3f,\"channels\":%d,\"unread\":%s,\"fed\":%llu,\"dropped\":%llu,\"busy\":%.3f,\"links\":[", v.now, v.channels,
                v.unread ? "true" : "false", static_cast<unsigned long long>(v.fed), static_cast<unsigned long long>(v.dropped), v.busy);
  std::string s = b;
  bool more = false;
  for (auto &[id, l] : v.links) {
    while (!l.recent.empty() && l.recent.front() < v.now - 2)
      l.recent.pop_front();
    const double span = std::clamp(v.now, 0.1, 2.0);
    std::snprintf(b, sizeof b,
                  "%s{\"id\":\"%04X\",\"rate\":%d,\"ota\":%d,\"heard\":%.0f,\"db\":%.1f,\"mhz\":%.1f,\"packets\":%llu,\"answers\":%llu,\"arm\":%d,\"sticks\":[%d,%d,%d,%d],\"age\":%.2f}",
                  more ? "," : "", id, l.rate, l.ota, std::min(100.0, 100.0 * double(l.recent.size()) / (span * l.rate)), double(l.db), l.mhz,
                  static_cast<unsigned long long>(l.packets), static_cast<unsigned long long>(l.answers), l.arm, l.sticks[0], l.sticks[1], l.sticks[2], l.sticks[3], v.now - l.last);
    s += b, more = true;
  }
  s += "]}";
  if (s.size() + 1 > size)
    return 0;
  std::copy(s.c_str(), s.c_str() + s.size() + 1, out);
  return s.size();
}

} // extern "C"
