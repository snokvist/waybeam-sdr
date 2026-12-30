// SPDX-License-Identifier: GPL-2.0-only
// ce_churn N SEED [level]: N stop / change / start rounds as CyberEther makes them (rate, band and gain at random), each reading 1 to 40 ms.
// Faults show on stderr (stray packets, starts that came to nothing, restarts); here: starts without samples, overflows, the times.
// CE_SERIAL=8812CU CE_MAX_RATE=5e6: another adapter than the 8812BU, and its highest rate.
// level: instead, the noise level of the first 4096 samples after a hop against 60 ms later, per frequency (dB, median). Receive only.
#include <SoapySDR/Device.hpp>
#include <SoapySDR/Errors.hpp>
#include <SoapySDR/Formats.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <vector>
static double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
int main(int c, char **v) {
  const int n = std::atoi(v[1]);
  std::mt19937 g(std::atoi(v[2]));
  auto *d = SoapySDR::Device::make(std::string("driver=wsdr,serial=") + (std::getenv("CE_SERIAL") ? std::getenv("CE_SERIAL") : "8812BU"));
  auto *s = d->setupStream(SOAPY_SDR_RX, SOAPY_SDR_CF32);
  std::vector<std::complex<float>> b(16384);
  void *p[1] = {b.data()};
  std::vector<double> rates{2.5e6, 5e6, 10e6, 20e6, 40e6};
  if (const char *m = std::getenv("CE_MAX_RATE")) std::erase_if(rates, [&](double r) { return r > std::atof(m); });
  const std::vector<double> freqs{2412e6, 2437e6, 2462e6, 5180e6, 5240e6, 5500e6, 5745e6, 5825e6};
  std::vector<double> first, stop;
  std::map<double, std::vector<double>> early;
  int empty = 0, over = 0, err = 0;
  // median power of 64-sample blocks: a frame does not count, the noise does
  const auto db = [&](int k) {
    std::vector<double> q;
    for (int i = 0; i + 64 <= k; i += 64) { double e = 0; for (int j = 0; j < 64; j++) e += std::norm(b[i + j]); q.push_back(e / 64); }
    std::nth_element(q.begin(), q.begin() + q.size() / 4, q.end());
    return 10 * std::log10(q[q.size() / 4] + 1e-20);
  };
  for (int i = 0; i < n; i++) {
    const double fs = c > 3 ? 20e6 : rates[g() % rates.size()], f = freqs[g() % freqs.size()];
    d->setSampleRate(SOAPY_SDR_RX, 0, fs);
    d->setBandwidth(SOAPY_SDR_RX, 0, fs);
    d->setFrequency(SOAPY_SDR_RX, 0, f);
    d->setGainMode(SOAPY_SDR_RX, 0, c > 3 ? false : g() % 3 == 0);
    d->setGain(SOAPY_SDR_RX, 0, c > 3 ? 40 : 20 + g() % 20);
    const double t0 = now();
    if (d->activateStream(s)) err++;
    const double dur = c > 3 ? 0.06 : 0.001 * (1 + g() % 40);
    double t1 = 0, lv = 0;
    int fl; long long t;
    while (now() - t0 < 1.0 && (!t1 || now() - t1 < dur)) {
      const int r = d->readStream(s, p, t1 ? 16384 : 4096, fl, t, 100000);
      if (r > 0 && !t1) { t1 = now(); first.push_back((t1 - t0) * 1e3); if (c > 3) lv = db(r); }
      if (r == SOAPY_SDR_OVERFLOW) over++; else if (r < 0 && r != SOAPY_SDR_TIMEOUT) { err++; break; }
    }
    if (!t1) empty++;
    if (c > 3 && t1) { const int r = d->readStream(s, p, 16384, fl, t, 100000); if (r > 4096) early[f].push_back(lv - db(r)); }
    const double t2 = now();
    d->deactivateStream(s);
    stop.push_back((now() - t2) * 1e3);
  }
  std::sort(first.begin(), first.end()); std::sort(stop.begin(), stop.end());
  if (first.empty()) return std::puts("no samples at all"), 1;
  std::printf("rounds %d, without samples %d, overflows %d, errors %d; first sample ms p50 %.1f p95 %.1f max %.1f; stop ms p50 %.1f max %.1f\n", n, empty, over, err,
              first[first.size() / 2], first[first.size() * 95 / 100], first.back(), stop[stop.size() / 2], stop.back());
  for (auto &[f, x] : early) { std::sort(x.begin(), x.end()); std::printf("  %.0f MHz: first 4096 samples %+.2f dB against 60 ms later (median of %zu; %+.2f to %+.2f)\n", f / 1e6, x[x.size() / 2], x.size(), x.front(), x.back()); }
  d->closeStream(s);
  SoapySDR::Device::unmake(d);
}
