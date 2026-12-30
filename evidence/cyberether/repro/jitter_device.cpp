// SPDX-License-Identifier: GPL-2.0-only
// Minimal repro, no hardware: a SoapySDR receiver whose samples never stop, but whose timeNs moves by JITTER_NS on
// every other read. CyberEther 2.1.0 then discards most samples while its SDR block shows Buffer Loss 0 % and no GAP.
//   g++ -O2 -shared -fPIC jitter_device.cpp -o jitterSupport.so -lSoapySDR
//   JITTER_NS=0   SOAPY_SDR_PLUGIN_PATH=$PWD cyberether jitter.yml     every sample is shown
//   JITTER_NS=500 SOAPY_SDR_PLUGIN_PATH=$PWD cyberether jitter.yml     (0.5 us: 5 samples at 10 MS/s)
#include <SoapySDR/Device.hpp>
#include <SoapySDR/Registry.hpp>
#include <algorithm>
#include <chrono>
#include <complex>
#include <cstdlib>
#include <random>
#include <thread>
using clk = std::chrono::steady_clock;
struct Jitter : SoapySDR::Device {
  double rate = 10e6, freq = 100e6;
  long long n = 0, reads = 0, jitter = std::getenv("JITTER_NS") ? std::atoll(std::getenv("JITTER_NS")) : 0;
  clk::time_point t0;
  std::vector<std::complex<float>> noise = [] { std::vector<std::complex<float>> v(1 << 16); std::mt19937 g; std::normal_distribution<float> d(0, .01f); for (auto &x : v) x = {d(g), d(g)}; return v; }();
  std::string getDriverKey() const override { return "jitter"; }
  size_t getNumChannels(const int d) const override { return d == SOAPY_SDR_RX; }
  SoapySDR::RangeList getFrequencyRange(const int, const size_t) const override { return {{1e6, 6e9}}; }
  SoapySDR::RangeList getSampleRateRange(const int, const size_t) const override { return {{10e6, 10e6}}; }
  void setFrequency(const int, const size_t, const double f, const SoapySDR::Kwargs &) override { freq = f; }
  double getFrequency(const int, const size_t) const override { return freq; }
  double getSampleRate(const int, const size_t) const override { return rate; }
  std::vector<std::string> getStreamFormats(const int, const size_t) const override { return {"CF32"}; }
  bool hasHardwareTime(const std::string &) const override { return true; }
  long long getHardwareTime(const std::string &) const override { return n * 100; }
  SoapySDR::Stream *setupStream(const int, const std::string &, const std::vector<size_t> &, const SoapySDR::Kwargs &) override { return reinterpret_cast<SoapySDR::Stream *>(this); }
  void closeStream(SoapySDR::Stream *) override {}
  int activateStream(SoapySDR::Stream *, const int, const long long, const size_t) override { t0 = clk::now(); n = 0; return 0; }
  int deactivateStream(SoapySDR::Stream *, const int, const long long) override { return 0; }
  int readStream(SoapySDR::Stream *, void *const *b, const size_t want, int &flags, long long &t, const long) override {
    const size_t k = std::min<size_t>(want, 8192);
    std::copy_n(noise.data(), k, static_cast<std::complex<float> *>(b[0]));
    flags = SOAPY_SDR_HAS_TIME;
    t = n * 100 + (reads++ & 1 ? jitter : 0); // (100 ns a sample)
    n += static_cast<long long>(k);
    std::this_thread::sleep_until(t0 + std::chrono::nanoseconds(n * 100));
    return static_cast<int>(k);
  }
};
static SoapySDR::KwargsList find(const SoapySDR::Kwargs &) { return {{{"driver", "jitter"}, {"label", "jitter"}, {"serial", "1"}}}; }
static SoapySDR::Device *make(const SoapySDR::Kwargs &) { return new Jitter; }
static SoapySDR::Registry reg("jitter", &find, &make, SOAPY_SDR_ABI_VERSION);
