// SPDX-License-Identifier: GPL-2.0-only
// wsdr_txtest — TRANSMITS with a MediaTek card through Receiver::tx_start: a tone, or packets of it with pauses. One JSON line a run.
//   wsdr_txtest --pid 0x7961 --freq HZ [--rate SPS] [--seconds S] [--tone HZ] [--amp 0..1] [--gain DB] [--runs N] [--ahead N]
//               [--packet SAMPLES --gap SAMPLES] [--rx-between]     which frequencies may be used is for you to know
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "receiver.h"

static volatile sig_atomic_t g_stop = 0;

int main(int argc, char **argv) {
  double freq = 0, rate = 3.2e6, seconds = 1, tone = 0.8e6, amp = 0.5, gain = 0;
  int pid = 0, runs = 1;
  uint32_t ahead = 262144;
  size_t packet = 0, gap = 0;
  bool rx = false;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    const auto v = [&] { return i + 1 < argc ? argv[++i] : (std::fprintf(stderr, "%s: a value\n", a.c_str()), std::exit(2), ""); };
    if (a == "--pid") pid = static_cast<int>(std::strtol(v(), nullptr, 0));
    else if (a == "--freq") freq = std::atof(v());
    else if (a == "--rate") rate = std::atof(v());
    else if (a == "--seconds") seconds = std::atof(v());
    else if (a == "--tone") tone = std::atof(v());
    else if (a == "--amp") amp = std::atof(v());
    else if (a == "--gain") gain = std::atof(v());
    else if (a == "--runs") runs = std::atoi(v());
    else if (a == "--ahead") ahead = static_cast<uint32_t>(std::atoi(v()));
    else if (a == "--packet") packet = std::strtoul(v(), nullptr, 0);
    else if (a == "--gap") gap = std::strtoul(v(), nullptr, 0);
    else if (a == "--rx-between") rx = true;
    else return std::fprintf(stderr, "unknown: %s\n", a.c_str()), 2;
  }
  if (!pid || !(freq > 0) || !(amp >= 0 && amp <= 1))
    return std::fprintf(stderr, "wsdr_txtest: --pid and --freq, please (the head of src/wsdr_txtest.cpp)\n"), 2;
  std::signal(SIGINT, [](int) { g_stop = 1; });
  std::signal(SIGTERM, [](int) { g_stop = 1; });
  using clk = std::chrono::steady_clock;
  int bad = 0;
  try {
    auto log = std::make_shared<Logger>();
    wsdr::Receiver r(log);
    r.open(static_cast<uint16_t>(pid));
    for (int k = 0; k < runs && !g_stop; k++) {
      if (rx) { // a receive stream first: it leaves the loader's direction switched off
        wsdr::RxSettings s = r.settings();
        s.freq = freq;
        s.rate_sel = 1;
        r.set(s);
        r.start([](const uint8_t *, size_t, const wsdr::BankMeta &) {});
        std::this_thread::sleep_for(std::chrono::milliseconds(900));
        const auto st = r.status();
        r.stop();
        std::printf("{\"rx\":%d,\"banks\":%llu,\"restarts\":%u,\"error\":\"%s\"} ", k, static_cast<unsigned long long>(st.banks), static_cast<unsigned>(st.restarts), st.error.c_str());
      }
      const uint64_t want = static_cast<uint64_t>(seconds * rate);
      std::vector<int16_t> iq(2 * (packet ? packet : 32768));
      uint64_t at = 0, sent = 0;
      const auto t0 = clk::now();
      r.tx_start(rate, gain, ahead, freq);
      const double start_ms = std::chrono::duration<double, std::milli>(clk::now() - t0).count();
      auto next = clk::now();
      std::string err;
      while (at < want && !g_stop) {
        for (size_t i = 0; i < iq.size() / 2; i++) {
          const double p = 2 * M_PI * std::fmod(tone / rate * static_cast<double>(at + i), 1.0);
          iq[2 * i] = static_cast<int16_t>(std::lrint(32767 * amp * std::cos(p)));
          iq[2 * i + 1] = static_cast<int16_t>(std::lrint(32767 * amp * std::sin(p)));
        }
        for (size_t done = 0; done < iq.size() / 2 && !g_stop;) {
          const long n = r.tx_write(&iq[2 * done], iq.size() / 2 - done, 500000);
          if (n <= 0) {
            err = n < 0 ? "write: " + std::string(std::strerror(errno)) : "write: no room for 0.5 s";
            break;
          }
          done += static_cast<size_t>(n);
          sent += static_cast<uint64_t>(n);
        }
        if (!err.empty())
          break;
        at += iq.size() / 2;
        if (packet) {
          at += gap;
          next += std::chrono::nanoseconds(static_cast<int64_t>((packet + gap) / rate * 1e9));
          std::this_thread::sleep_until(next);
        }
      }
      const auto t = r.tx_stop();
      const bool ok = err.empty() && t.end == 1 && t.samples == sent;
      bad += !ok;
      std::printf("{\"run\":%d,\"ok\":%s,\"sent\":%llu,\"samples\":%llu,\"end\":%u,\"gaps\":%u,\"start_ms\":%.1f,\"s\":%.3f,\"error\":\"%s\"}\n", k, ok ? "true" : "false",
                  static_cast<unsigned long long>(sent), static_cast<unsigned long long>(t.samples), static_cast<unsigned>(t.end), static_cast<unsigned>(t.gaps), start_ms,
                  std::chrono::duration<double>(clk::now() - t0).count(), err.c_str());
      std::fflush(stdout);
    }
  } catch (const std::exception &e) {
    std::printf("{\"error\":\"%s\"}\n", e.what());
    return 1;
  }
  return bad != 0;
}
