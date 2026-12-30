// SPDX-License-Identifier: GPL-2.0-only
// ce_probe: what CyberEther 2.1.0's SoapySDR backend does (devices/soapy/stream.cc, sweep.cc), without CyberEther.
// Same calls in the same order, same 16384-sample reads, same test of the timestamps. Receive only.
//   g++ -O2 -std=c++20 ce_probe.cpp -o ce_probe -lSoapySDR
//   ce_probe stream rate=40e6 freq=5180e6 secs=10 [ch=2] [fmt=CS16] [agc=1] [dc=0] [bw=0 (no setBandwidth), or Hz]
//   ce_probe hop    rate=20e6 hops=60 list=5180e6,5200e6,... [n=4096 samples kept per hop] [settle=1e-3]
//   ce_probe cycle  rate=40e6 n=20            (deactivate/close/setup/activate)
#include <SoapySDR/Device.hpp>
#include <SoapySDR/Errors.hpp>
#include <SoapySDR/Formats.hpp>
#include <sys/resource.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>
using clk = std::chrono::steady_clock;
static double now() { return std::chrono::duration<double>(clk::now().time_since_epoch()).count(); }
static double cpu() {
  rusage u{};
  getrusage(RUSAGE_SELF, &u);
  return u.ru_utime.tv_sec + u.ru_stime.tv_sec + (u.ru_utime.tv_usec + u.ru_stime.tv_usec) * 1e-6;
}
static double pct(std::vector<double> v, double p) {
  if (v.empty()) return NAN;
  std::sort(v.begin(), v.end());
  return v[std::min(v.size() - 1, static_cast<size_t>(p * v.size()))];
}
// CyberEther's timestampOf(): samples it believes were lost, from timeNs alone
struct Clock {
  std::optional<unsigned long long> next;
  unsigned long long anchor = 0;
  long long anchor_ns = 0;
  unsigned long long events = 0, samples = 0;
  double worst = 0, back = 0;
  void reset() { next.reset(); }
  bool take(bool timed, long long t, unsigned long long n, double rate) {
    bool jump = false;
    if (!next && !timed) return false;
    if (!next) {
      next = 0; anchor = 0; anchor_ns = t;
    } else if (timed) {
      const double drift = (double(t - anchor_ns) - double(*next - anchor) * 1e9 / rate) * rate * 1e-9;
      worst = std::max(worst, drift); back = std::min(back, drift);
      if (drift >= 0.5) { *next += std::llround(drift); events++; samples += std::llround(drift); jump = true; }
      anchor = *next; anchor_ns = t;
    }
    *next += n;
    return jump;
  }
};
int main(int argc, char **argv) {
  std::map<std::string, std::string> o{{"rate", "40e6"}, {"freq", "5180e6"}, {"secs", "10"}, {"ch", "1"}, {"fmt", "CF32"}, {"agc", "0"}, {"dc", "1"},
                                      {"bw", "1"}, {"gain", "30"}, {"n", "20"}, {"hops", "60"}, {"list", "5180e6,5200e6,5220e6,5240e6"},
                                      {"keep", "4096"}, {"settle", "1e-3"}, {"args", "driver=wsdr"}};
  const std::string mode = argc > 1 ? argv[1] : "stream";
  for (int i = 2; i < argc; i++) {
    const std::string a = argv[i];
    const auto e = a.find('=');
    o[a.substr(0, e)] = a.substr(e + 1);
  }
  const double rate = std::stod(o["rate"]), secs = std::stod(o["secs"]), settle = std::stod(o["settle"]);
  const size_t ch = std::stoul(o["ch"]);
  auto *d = SoapySDR::Device::make(o["args"]);
  if (o["dc"] == "0") d->setDCOffsetMode(SOAPY_SDR_RX, 0, false);
  for (size_t c = 0; c < ch; c++) d->setSampleRate(SOAPY_SDR_RX, c, rate);
  if (o["bw"] != "0") for (size_t c = 0; c < ch; c++) d->setBandwidth(SOAPY_SDR_RX, c, o["bw"] == "1" ? rate : std::stod(o["bw"]));
  for (size_t c = 0; c < ch; c++) d->setFrequency(SOAPY_SDR_RX, c, std::stod(o["freq"]));
  for (size_t c = 0; c < ch; c++) d->setGainMode(SOAPY_SDR_RX, c, o["agc"] == "1");
  if (o["agc"] != "1") for (size_t c = 0; c < ch; c++) d->setGain(SOAPY_SDR_RX, c, std::stod(o["gain"]));
  const double got = d->getSampleRate(SOAPY_SDR_RX, 0);
  std::vector<size_t> chans(ch);
  for (size_t c = 0; c < ch; c++) chans[c] = c;
  const std::string fmt = o["fmt"];
  const size_t bytes = fmt == "CS16" ? 4 : 8;
  auto *s = d->setupStream(SOAPY_SDR_RX, fmt, chans);
  std::vector<std::vector<char>> buf(ch, std::vector<char>(16384 * bytes));
  std::vector<void *> p;
  for (auto &b : buf) p.push_back(b.data());
  if (mode == "cycle") {
    std::vector<double> first, stop;
    int bad = 0;
    for (int k = 0; k < std::stoi(o["n"]); k++) {
      const double t0 = now();
      if (d->activateStream(s)) bad++;
      size_t n = 0;
      double f = -1;
      while (now() - t0 < 0.4) {
        int fl = 0; long long t = 0;
        const int r = d->readStream(s, p.data(), 16384, fl, t, 50000);
        if (r > 0) { if (f < 0) f = now() - t0; n += r; }
      }
      if (f < 0) bad++; else first.push_back(f * 1e3);
      const double t1 = now();
      d->deactivateStream(s);
      d->closeStream(s);
      stop.push_back((now() - t1) * 1e3);
      s = d->setupStream(SOAPY_SDR_RX, fmt, chans);
    }
    std::printf("cycle n=%s bad=%d first_sample_ms p50=%.1f max=%.1f stop_ms p50=%.1f max=%.1f\n", o["n"].c_str(), bad, pct(first, .5), pct(first, 1), pct(stop, .5), pct(stop, 1));
  } else if (mode == "hop") {
    std::vector<double> list;
    std::stringstream ss(o["list"]);
    for (std::string x; std::getline(ss, x, ',');) list.push_back(std::stod(x));
    const size_t keep = std::stoul(o["keep"]), guard = static_cast<size_t>(std::ceil(settle * got));
    std::vector<double> total, stop_ms, tune_ms, start_ms, first_ms, rest_ms;
    unsigned long long disc = 0, failed = 0, dropped = 0;
    bool on = false;
    for (int h = 0; h < std::stoi(o["hops"]); h++) {
      const double t0 = now();
      if (on) d->deactivateStream(s);
      const double t1 = now();
      d->setFrequency(SOAPY_SDR_RX, 0, list[h % list.size()]);
      d->setGain(SOAPY_SDR_RX, 0, std::stod(o["gain"]));
      const double t2 = now();
      if (d->activateStream(s)) { failed++; continue; }
      on = true;
      const double t3 = now();
      const long long cutoff = d->getHardwareTime();
      Clock ck;
      size_t have = 0, skip = guard;
      int tries = 0;
      double tf = 0;
      while (have < keep) {
        int fl = 0; long long t = 0;
        const int r = d->readStream(s, p.data(), std::min<size_t>(16384, keep - have), fl, t, 100000);
        if (r == SOAPY_SDR_OVERFLOW) { have = 0; disc++; ck.reset(); if (++tries > 8) break; continue; }
        if (r <= 0) { if (now() - t3 > 2) break; continue; }
        if (!tf) tf = now();
        if (ck.take(fl & SOAPY_SDR_HAS_TIME, t, r, got)) { have = 0; disc++; dropped += r; if (++tries > 8) break; continue; } // sweep.cc: Discontinuity
        size_t stale = 0;
        if (t < cutoff) stale = std::min<size_t>(r, std::ceil((cutoff - t) * 1e-9 * got));
        const size_t set = std::min(skip, r - stale);
        skip -= set;
        have += r - stale - set;
      }
      if (have < keep) failed++;
      const double t4 = now();
      if (h) { total.push_back((t4 - t0) * 1e3); stop_ms.push_back((t1 - t0) * 1e3); tune_ms.push_back((t2 - t1) * 1e3); start_ms.push_back((t3 - t2) * 1e3); first_ms.push_back((tf - t3) * 1e3); rest_ms.push_back((t4 - tf) * 1e3); }
    }
    std::printf("hop rate=%.1f keep=%zu hops=%zu total_ms p50=%.1f p95=%.1f max=%.1f | stop=%.1f set=%.2f start=%.2f first_sample=%.1f capture=%.2f | discontinuities=%llu failed_hops=%llu samples_lost_per_hop=%.0f\n",
                got / 1e6, keep, total.size(), pct(total, .5), pct(total, .95), pct(total, 1), pct(stop_ms, .5), pct(tune_ms, .5), pct(start_ms, .5), pct(first_ms, .5), pct(rest_ms, .5), disc, failed, (pct(total, .5) / 1e3) * got - keep);
    d->deactivateStream(s);
  } else {
    Clock ck;
    unsigned long long n = 0, over = 0, to = 0, err = 0, frozen = 0, clip = 0;
    double pw = 0;
    long run = 0;
    int16_t li = 0, lq = 0;
    if (d->activateStream(s)) { std::printf("activate failed\n"); return 1; }
    const double t0 = now();
    double first = 0, c0 = 0;
    while (now() - t0 < secs + first) {
      int fl = 0; long long t = 0;
      const int r = d->readStream(s, p.data(), 16384, fl, t, 50000);
      if (r > 0) {
        if (!first) { first = now() - t0; c0 = cpu(); }
        n += r;
        ck.take(fl & SOAPY_SDR_HAS_TIME, t, r, got);
        if (fmt == "CS16") { // runs of one repeated sample: the LA frozen (only with dc=0 and the frequency on the 5 MHz raster)
          const auto *x = reinterpret_cast<const int16_t *>(p[0]);
          for (int i = 0; i < r; i++) {
            if (x[2 * i] == li && x[2 * i + 1] == lq) { if (++run == 32) frozen++; } else run = 0;
            li = x[2 * i]; lq = x[2 * i + 1];
            clip += std::abs(li) > 32700 || std::abs(lq) > 32700;
            pw += double(li) * li + double(lq) * lq;
          }
        }
      } else if (r == SOAPY_SDR_OVERFLOW) { over++; ck.reset(); }
      else if (r == SOAPY_SDR_TIMEOUT) to++;
      else if (++err > 20) break;
    }
    const double el = now() - t0 - first, c = cpu() - c0;
    d->deactivateStream(s);
    std::printf("stream %s ch=%zu rate=%.1f agc=%s dc=%s bwcall=%s reported_bw=%.1f | first=%.0f ms avg=%.4f MS/s over=%llu timeouts=%llu err=%llu | cpu=%.0f %% of a core | time_jumps=%llu (%.1f/s) phantom_lost=%llu max_drift=%.2f min_drift=%.2f",
                fmt.c_str(), ch, got / 1e6, o["agc"].c_str(), o["dc"].c_str(), o["bw"].c_str(), d->getBandwidth(SOAPY_SDR_RX, 0) / 1e6, first * 1e3, n / el / 1e6, over, to, err, 100 * c / el, ck.events, ck.events / el, ck.samples, ck.worst, ck.back);
    if (fmt == "CS16") std::printf(" | frozen_runs=%llu (%.0f/s) clip=%.4f %% rms=%.1f dBFS", frozen, frozen / el, 100. * clip / n, 10 * std::log10(pw / n / 32768. / 32768.));
    std::printf("\n");
  }
  d->closeStream(s);
  SoapySDR::Device::unmake(d);
}
