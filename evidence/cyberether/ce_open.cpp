// SPDX-License-Identifier: GPL-2.0-only
// ce_open DEVICE_STRING: how long the open takes, at which USB speed, and a second of samples at the fastest rate. Receive only.
#include <SoapySDR/Device.hpp>
#include <SoapySDR/Formats.hpp>
#include <chrono>
#include <complex>
#include <cstdio>
#include <vector>
int main(int, char **v) {
  const auto t0 = std::chrono::steady_clock::now(); auto s = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
  try {
    auto *d = SoapySDR::Device::make(std::string(v[1])); const double to = s();
    const auto r = d->listSampleRates(SOAPY_SDR_RX, 0); d->setSampleRate(SOAPY_SDR_RX, 0, r.back());
    auto *st = d->setupStream(SOAPY_SDR_RX, SOAPY_SDR_CS16); d->activateStream(st);
    std::vector<std::complex<short>> b(16384); void *p[1] = {b.data()}; long n = 0; const double t1 = s();
    while (s() - t1 < 1) { int f; long long t; int k = d->readStream(st, p, 16384, f, t, 100000); if (k > 0) n += k; }
    std::printf("open %.1f s, %s, fastest %.1f MS/s, read %.1f MS\n", to, d->getHardwareInfo()["link"].c_str(), r.back() / 1e6, n / 1e6);
    d->closeStream(st); SoapySDR::Device::unmake(d);
  } catch (std::exception &e) { std::printf("after %.1f s: %s\n", s(), e.what()); }
}
