// SPDX-License-Identifier: GPL-2.0-only
// wsdr_tone: a bare carrier from an 8812BU, for measurements with a second one. TRANSMITS, for --seconds (30 at most).
//   wsdr_tone --bus B --port P --ch 7 [--gain 0] [--seconds 10]     --ch: 2407 + 5 * ch MHz (1..13)
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <string>
#include <thread>

#include "jaguar2/RtlJaguar2Device.h"
#include "session.h"

static std::atomic<bool> g_stop{false};
int main(int argc, char **argv) {
  wsdr::OpenOpts o;
  o.pid = wsdr::kPid8812bu, o.channel = 36, o.thermal_track = false;
  int ch = 7, gain = 0;
  double sec = 10;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string k = argv[i], v = argv[i + 1];
    if (k == "--bus") o.bus = std::stoi(v);
    else if (k == "--port") o.port = v;
    else if (k == "--ch") ch = std::stoi(v);
    else if (k == "--gain") gain = std::stoi(v);
    else if (k == "--seconds") sec = std::stod(v);
    else return 2;
  }
  if (o.bus < 0 || ch < 1 || ch > 13 || gain < 0 || gain > 31 || !(sec > 0 && sec <= 30))
    return std::fprintf(stderr, "wants --bus, --ch 1..13, --gain 0..31, --seconds up to 30\n"), 2;
  for (int s : {SIGINT, SIGTERM, SIGHUP})
    std::signal(s, [](int) { g_stop = true; });
  try {
    wsdr::Session s(std::make_shared<Logger>());
    s.open(o);
    s.tune(ch, 20);
    auto *dev = dynamic_cast<RtlJaguar2Device *>(s.radio());
    if (!dev)
      throw std::runtime_error("not an 8812BU");
    dev->StartCwTone(static_cast<uint8_t>(gain));
    std::printf("tone on\n"), std::fflush(stdout);
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(sec);
    while (!g_stop && std::chrono::steady_clock::now() < end)
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    dev->StopCwTone();
    std::printf("tone off\n");
  } catch (const std::exception &e) {
    return std::fprintf(stderr, "%s\n", e.what()), 1;
  }
}
