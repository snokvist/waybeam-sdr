// SPDX-License-Identifier: GPL-2.0-only
// wsdr_seq: how fast an 8812BU changes channel when its own CPU does it (seq8822b.S), seen in the samples across the hop.
// Receive only. Each run: the sample ring is started, the hop written --at us after it, the ring stopped before it wraps.
//   wsdr_seq --out F [--pid 0xb812 --bus B --port P] [--chans 2,10] [--rate 1] [--runs 100] [--at 60] [--late 0] [--gain 30]
// --chans: the synthesizer's channel byte, 2407 + 5 * byte MHz (any the synthesizer takes, not only Wi-Fi's); each run to
//   the next one. --late: the ring starts so many us after the hop (to look past the ring's length)
// F: per run 8 int32 (from, to, rate_sel, ring start us, hop start us, hop end us, ring stop us, samples), then the ring
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "cpu88xx.h"
#include "la88xx.h"
#include "receiver.h"
#include "seq8822b.h"
#include "session.h"

using namespace wsdr;

namespace {
constexpr uint32_t kBlock = 0x1000, kEntries = 0x1100;
struct Entry {
  uint32_t when, reg, val, done;
};
uint32_t rf_read(Reg &r, int path, int addr) { return r.r32(static_cast<uint16_t>((path ? 0x2c00 : 0x2800) + addr * 4)) & 0xFFFFF; }
} // namespace

int main(int argc, char **argv) {
  std::string out;
  OpenOpts o;
  o.pid = kPid8812bu, o.channel = 36, o.bw = 40, o.thermal_track = false; // (calibrated on 5 GHz, then tuned: devourer's own order)
  std::vector<int> chans = {2, 10};
  int rate = 1, runs = 100, at = 60, late = 0;
  double gain = 30;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string k = argv[i], v = argv[i + 1];
    if (k == "--out") out = v;
    else if (k == "--bus") o.bus = std::stoi(v);
    else if (k == "--port") o.port = v;
    else if (k == "--rate") rate = std::stoi(v);
    else if (k == "--runs") runs = std::stoi(v);
    else if (k == "--at") at = std::stoi(v);
    else if (k == "--late") late = std::stoi(v);
    else if (k == "--gain") gain = std::stod(v);
    else if (k == "--chans") {
      chans.clear();
      std::stringstream s(v);
      for (std::string t; std::getline(s, t, ',');)
        chans.push_back(std::stoi(t));
    } else return std::fprintf(stderr, "unknown %s\n", k.c_str()), 2;
  }
  if (out.empty() || chans.empty())
    return std::fprintf(stderr, "--out FILE\n"), 2;
  Session s(std::make_shared<Logger>());
  La8822b *la = nullptr;
  int rc = 0;
  try {
    s.open(o);
    Reg &r = s.reg();
    s.tune(1, 40, 1); // 2.4 GHz, 40 MHz wide, centre byte 3
    const uint32_t a18 = rf_read(r, 0, 0x18), b18 = rf_read(r, 1, 0x18);
    std::printf("superspeed %d, RF18 A %05x B %05x, 0x958 %08x 0x860 %08x 0x838 %08x RF BE %05x\n", s.superspeed(), a18, b18, r.r32(0x958),
                r.r32(0x860), r.r32(0x838), rf_read(r, 0, 0xbe));
    s.tune(7, 40, 1); // (what else a full tune changes within the band)
    std::printf("byte 9:      RF18 A %05x B %05x, 0x958 %08x 0x860 %08x 0x838 %08x RF BE %05x\n", rf_read(r, 0, 0x18), rf_read(r, 1, 0x18),
                r.r32(0x958), r.r32(0x860), r.r32(0x838), rf_read(r, 0, 0xbe));
    La8822b ring(r);
    la = &ring;
    ring.snapshot();
    Cpu8822b cpu(r);
    cpu.load(seq8822b_bin, seq8822b_bin_len);
    LaRingCfg c;
    c.rate_sel = rate, c.igi = Receiver::igi_for(gain, false), c.no_cca = true, c.dfir = 40, c.dma_type = 4;
    ring.configure(c);
    const uint32_t zero[8] = {};
    cpu.dmem_write(kBlock, zero, sizeof zero);
    cpu.start();
    (void)r.r32(0x0568);
    FILE *f = std::fopen(out.c_str(), "wb");
    if (!f)
      throw std::runtime_error("cannot write " + out);
    const auto lssi = [](uint32_t rf18, int ch) { return (0x18u << 20) | (rf18 & ~0xffu) | static_cast<uint32_t>(ch); };
    const int span = static_cast<int>(16384 * (1 << rate) / 80); // us the ring holds
    std::vector<uint64_t> buf(16384);
    uint32_t go = 0;
    for (int k = -1; k < runs; k++) { // (-1: onto the first channel)
      const int to = chans[static_cast<size_t>(k + 1) % chans.size()], from = chans[static_cast<size_t>(std::max(k, 0)) % chans.size()];
      const uint32_t t_hop = static_cast<uint32_t>(late > 0 ? 20 : 20 + at), t_arm = static_cast<uint32_t>(late > 0 ? t_hop + static_cast<uint32_t>(late) : 20);
      const Entry arm{t_arm, 0x7c0u | 0x80000000u, 0xcb, 0}, h1{t_hop, 0xc90, lssi(a18, to), 0}, h2{t_hop, 0xe90, lssi(b18, to), 0},
          stop{t_arm + static_cast<uint32_t>(span - 6), 0x7c0u | 0x80000000u, 0, 0};
      std::vector<Entry> e = late > 0 ? std::vector<Entry>{h1, h2, arm, stop} : std::vector<Entry>{arm, h1, h2, stop};
      cpu.dmem_write(kEntries, e.data(), e.size() * sizeof(Entry));
      const uint32_t n = static_cast<uint32_t>(e.size());
      cpu.dmem_write(kBlock + 16, &n, 4);
      cpu.dmem_write(kBlock + 4, &++go, 4);
      std::this_thread::sleep_for(std::chrono::microseconds(e.back().when + 500));
      uint32_t blk[5];
      for (int t = 0;; t++) {
        cpu.dmem_read(kBlock, blk, sizeof blk);
        if (blk[2] == go)
          break;
        if (t > 50)
          throw std::runtime_error("the sequence did not end: magic " + hex32(blk[0]) + " go " + hex32(blk[1]) + " done " + hex32(blk[2]));
      }
      cpu.dmem_read(kEntries, e.data(), e.size() * sizeof(Entry));
      if (k < 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        continue;
      }
      r.sram_read(La8822b::kRingOcp, buf.data(), La8822b::kRingBytes);
      const Entry &ea = late > 0 ? e[2] : e[0], &e1 = late > 0 ? e[0] : e[1], &e2 = late > 0 ? e[1] : e[2];
      const int32_t h[8] = {from, to, rate, static_cast<int32_t>(ea.done), static_cast<int32_t>(e1.done), static_cast<int32_t>(e2.done),
                            static_cast<int32_t>(e[3].done), 16384};
      std::fwrite(h, sizeof h, 1, f);
      std::fwrite(buf.data(), 8, buf.size(), f);
      if (k == 0)
        std::printf("first run: ring %d, hop %d to %d, stop %d us; RF18 now A %05x B %05x\n", h[3], h[4], h[5], h[6], rf_read(r, 0, 0x18), rf_read(r, 1, 0x18));
    }
    std::fclose(f);
    cpu.halt();
    ring.restore();
    std::printf("%d runs\n", runs);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "%s\n", e.what());
    rc = 1;
  }
  (void)la;
  return rc;
}
