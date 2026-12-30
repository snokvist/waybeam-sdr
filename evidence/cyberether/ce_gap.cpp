// SPDX-License-Identifier: GPL-2.0-only
// stall the reader for 0.4 s at 40 MS/s (the ring holds 0.25 s): the hole must show, at its true length
#include <SoapySDR/Device.hpp>
#include <SoapySDR/Errors.hpp>
#include <SoapySDR/Formats.hpp>
#include <complex>
#include <cstdio>
#include <unistd.h>
#include <vector>
int main() {
  auto *d = SoapySDR::Device::make("driver=wsdr");
  d->setSampleRate(SOAPY_SDR_RX, 0, 40e6); d->setGainMode(SOAPY_SDR_RX, 0, false); d->setGain(SOAPY_SDR_RX, 0, 30);
  auto *s = d->setupStream(SOAPY_SDR_RX, SOAPY_SDR_CS16); d->activateStream(s);
  std::vector<std::complex<short>> b(16384); void *p[1] = {b.data()};
  long long end = 0, n = 0; int ovf = 0;
  for (int i = 0; i < 8000; i++) {
    int f; long long t; const int k = d->readStream(s, p, 16384, f, t, 500000);
    if (k == SOAPY_SDR_OVERFLOW) { ovf++; std::printf("overflow after read %d\n", i); continue; }
    if (k < 0) continue;
    if (end && std::abs(t - end) > 12) std::printf("read %d: jump of %.3f ms (%.2f banks)\n", i, (t - end) / 1e6, (t - end) / 204800.);
    end = t + k * 25ll; n += k;
    if (i == 2000 || i == 5000) usleep(400000);
  }
  std::printf("overflows %d, now minus the last sample %.0f us\n", ovf, (d->getHardwareTime() - end) / 1e3);
  d->closeStream(s); SoapySDR::Device::unmake(d);
}
