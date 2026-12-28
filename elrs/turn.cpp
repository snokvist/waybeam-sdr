// SPDX-License-Identifier: GPL-2.0-only
// Bench: how soon an 8812BU hears again after it has sent. TRANSMITS bursts of 0.2 ms; its own samples run from the middle of each burst on.
//   turn --bus B --port P --out F [--lo 8] [--hop BYTE] [--runs 40] [--gain 22] [--rxgain 20] [--ofdm 1]     --hop: to another carrier as well when the burst ends
// F: as wsdr_seq's: 8 int32 (lo, lo after, 1, ring start, burst end, all back, ring stop, 16384), then the ring
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <thread>
#include <vector>
#include "cpu88xx.h"
#include "la88xx.h"
#include "receiver.h"
#include "seq8822b.h"
#include "session.h"
using namespace wsdr;
struct Entry { uint32_t when, reg, val, done; };
int main(int argc, char **argv) {
  OpenOpts o; o.pid = kPid8812bu, o.channel = 36, o.bw = 40, o.thermal_track = false; std::string out; int lo = 8, hop = -1, runs = 40, gain = 22, ofdm = 1; double rxg = 20, ci = 22.9, cq = 17.5;
  for (int i = 1; i + 1 < argc; i += 2) { const std::string k = argv[i], v = argv[i + 1]; if (k == "--bus") o.bus = std::stoi(v); else if (k == "--port") o.port = v; else if (k == "--out") out = v; else if (k == "--lo") lo = std::stoi(v); else if (k == "--hop") hop = std::stoi(v); else if (k == "--runs") runs = std::stoi(v); else if (k == "--gain") gain = std::stoi(v); else if (k == "--rxgain") rxg = std::stod(v); else if (k == "--ofdm") ofdm = std::stoi(v); else return 2; }
  try {
    Session s(std::make_shared<Logger>()); s.open(o); s.tune(7, 40, 1); Reg &r = s.reg(); La8822b ring(r); ring.snapshot(); Cpu8822b cpu(r); cpu.load(seq8822b_bin, seq8822b_bin_len);
    LaRingCfg c; c.rate_sel = 1, c.igi = Receiver::igi_for(rxg, false), c.no_cca = true, c.dfir = 40, c.dma_type = 4; ring.configure(c);
    const auto rf = [&](uint32_t a) { return r.r32(uint16_t(0x2800 + a * 4)) & 0xfffff; }; const auto lssi = [](uint32_t a, uint32_t v) { return a << 20 | (v & 0xfffff); };
    const uint32_t a18 = rf(0x18), m0 = rf(0), v58 = rf(0x58), vdf = rf(0xdf); std::map<uint16_t, uint32_t> was; for (uint16_t a : {0x808, 0xcb0, 0xeb0, 0xcb4, 0xeb4, 0xcbc, 0xebc}) was[a] = r.r32(a);
    std::printf("receiving: RF00 %05x, 808 %08x cb0 %08x cb4 %08x cbc %08x ebc %08x\n", m0, was[0x808], was[0xcb0], was[0xcb4], was[0xcbc], was[0xebc]);
    const auto idac = [&](double i, double q) { return 0x58u << 20 | uint32_t(std::lround(i)) << 14 | uint32_t(std::lround(q)) << 8 | (v58 & 0xfd); }; std::vector<uint32_t> w(256); for (int k = 0; k < 256; k++) w[size_t(k)] = idac(ci + 17 * std::cos(2 * M_PI * k / 256), cq + 17 * std::sin(2 * M_PI * k / 256));
    const uint32_t n = 500; std::vector<uint8_t> ph(n); for (uint32_t k = 0; k < n; k++) ph[k] = uint8_t(-32 * int(k)); // (-0.625 MHz)
    const uint32_t zero[8] = {}; cpu.dmem_write(0x1000, zero, 32); cpu.dmem_write(0x1400, w.data(), 1024); cpu.dmem_write(0x1800, &n, 4); cpu.dmem_write(0x1804, ph.data(), n); r.w32(0xc90, lssi(0x18, (a18 & ~0xffu) | uint32_t(lo))); r.w32(0xe90, lssi(0x18, (a18 & ~0xffu) | uint32_t(lo)));
    std::vector<Entry> e; const auto put = [&](uint32_t t, uint32_t a, uint32_t v) { e.push_back({t, a, v, 0}); }; const uint32_t P = 0xc90;
    put(10, P, lssi(0x18, (a18 & ~0xffu) | uint32_t(lo))); put(40, 0x808, ofdm ? was[0x808] : was[0x808] & ~(3u << 28)); put(0, P, lssi(0xdf, vdf | 0x10)); put(0, P, idac(ci, cq)); put(0, 0xcb0, 0x77777777); put(0, 0xeb0, 0x77777777); put(0, 0xcb4, (was[0xcb4] & ~0xffffu) | 0x7777); put(0, 0xeb4, (was[0xeb4] & ~0xffffu) | 0x7777);
    put(0, 0xcbc, (was[0xcbc] & ~0xfffu) | 0x209); put(0, 0xebc, (was[0xebc] & ~0xfffu) | 0x830); put(0, P, lssi(0, (m0 & ~0xf001fu) | 2u << 16 | uint32_t(gain)));
    put(80, P | 0x40000000u, 0x80201800); if (!ofdm) put(0, 0x808, was[0x808]); put(0, 0x7c0u | 0x80000000u, 0xcb); const size_t arm = e.size() - 1; put(0, P | 0x40000000u, 0x80201800); const size_t b2 = e.size() - 1;
    put(0, P, idac(ci, cq)); put(0, P, lssi(0, m0)); for (uint16_t a : {0xebc, 0xcbc, 0xeb4, 0xcb4, 0xeb0, 0xcb0}) put(0, a, was[a]); put(0, P, lssi(0x58, v58)); put(0, P, lssi(0xdf, vdf)); if (hop >= 0) put(0, P, lssi(0x18, (a18 & ~0xffu) | uint32_t(hop))); const size_t back = e.size() - 1;
    put(180 + 402, 0x7c0u | 0x80000000u, 0); cpu.dmem_write(0x1100, e.data(), e.size() * 16); const uint32_t ne = uint32_t(e.size()); cpu.dmem_write(0x1010, &ne, 4); cpu.start(); (void)r.r32(0x568);
    FILE *f = std::fopen(out.c_str(), "wb"); std::vector<uint64_t> buf(16384);
    for (uint32_t go = 1; go <= uint32_t(runs); go++) {
      cpu.dmem_write(0x1004, &go, 4); std::this_thread::sleep_for(std::chrono::microseconds(1200)); std::vector<Entry> d(e.size()); cpu.dmem_read(0x1100, d.data(), d.size() * 16); r.sram_read(La8822b::kRingOcp, buf.data(), La8822b::kRingBytes);
      const int32_t h[8] = {lo, hop >= 0 ? hop : lo, 1, int32_t(d[arm].done), int32_t(d[b2].done), int32_t(d[back].done), int32_t(d.back().done), 16384}; std::fwrite(h, 32, 1, f); std::fwrite(buf.data(), 8, 16384, f); if (go == 1) std::printf("ring %d, burst ends %d, receiving again %d, stop %d us\n", h[3], h[4], h[5], h[6]);
    }
    std::fclose(f); cpu.halt(); ring.restore();
  } catch (const std::exception &x) { std::fprintf(stderr, "%s\n", x.what()); return 1; }
}
