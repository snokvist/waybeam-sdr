// SPDX-License-Identifier: GPL-2.0-only
// Bench: ExpressLRS packets from an 8812BU, its carrier turned by its own CPU (src/fw/seq8822b.S). TRANSMITS, --count packets (2000 at most).
//   tx --bus B --port P --phrase P [--chan 21] [--rate 500] [--count 20] [--every-ms 10] [--gain 0] [--lo BYTE] [--radius 14] [--ci I --cq Q] [--flip 0|1] [--path 1]
// Sticks in the middle, throttle at the bottom, disarmed. One channel, 2400.4 + chan MHz. A phrase of its own: what is bound to a real one would answer.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "cpu88xx.h"
#include "elrs.h"
#include "seq8822b.h"
#include "session.h"
namespace studio { std::mutex &fftw_plan_mutex() { static std::mutex m; return m; } }
using namespace studio::elrs;
using namespace wsdr;
constexpr uint32_t kBlock = 0x1000, kEntries = 0x1100, kWords = 0x1400, kSamples = 0x1800, kEnd = 0xc000;
struct Entry { uint32_t when, reg, val, done; };
// A packet as phases in 1/256 turns, one each 200 ns, f_off from the carrier
static std::vector<uint8_t> phases(const Mode &m, const uint8_t *b, bool mirrored, double f_off) {
  struct S { int v; bool down; double len; }; std::vector<S> q; std::vector<int> sy; symbols_from_bytes(b, m, sy);
  for (int i = 0; i < m.preamble; i++) q.push_back({0, false, 1});
  q.push_back({8, false, 1}), q.push_back({16, false, 1}), q.push_back({0, true, 1}), q.push_back({0, true, 1}), q.push_back({0, true, .25});
  for (int i = 0; i < m.fine_syms; i++) q.push_back({1, false, 1});
  for (int s : sy) q.push_back({s, false, 1});
  const double T = m.symbol_s(), N = 1 << m.sf; std::vector<uint8_t> out; double ph = 0, t0 = 0; size_t k = 0; const double dt = 200e-9; const int over = 10;
  for (double t = 0; k < q.size(); t += dt) {
    double mid = 0;
    for (int o = 0; o < over; o++) { // (the phase in the middle of the 200 ns)
      const double u = t + o * dt / over; while (k < q.size() && u >= t0 + q[k].len * T) t0 += q[k].len * T, k++;
      if (k == q.size()) break;
      const double c = std::fmod(q[k].v + (u - t0) * kBw, N), f = (q[k].down != mirrored ? kBw / 2 - c * kBw / N : -kBw / 2 + c * kBw / N) + f_off;
      ph += f * dt / over; if (o == over / 2 - 1) mid = ph;
    }
    if (k < q.size()) out.push_back(uint8_t(std::lround(256 * (mid - std::floor(mid))) & 255));
  }
  return out;
}
int main(int argc, char **argv) {
  OpenOpts o; o.pid = kPid8812bu, o.channel = 36, o.thermal_track = false;
  std::string phrase, mark, gains; int chan = 21, rate = 500, count = 20, gain = 0, lo = -1, radius = 14, flip = 0, path = 1, grid = 0; double every = 10, ci = -1, cq = -1;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string k = argv[i], v = argv[i + 1];
    if (k == "--bus") o.bus = std::stoi(v); else if (k == "--port") o.port = v; else if (k == "--phrase") phrase = v; else if (k == "--chan") chan = std::stoi(v);
    else if (k == "--rate") rate = std::stoi(v); else if (k == "--count") count = std::stoi(v); else if (k == "--every-ms") every = std::stod(v); else if (k == "--gain") gain = std::stoi(v);
    else if (k == "--lo") lo = std::stoi(v); else if (k == "--radius") radius = std::stoi(v); else if (k == "--ci") ci = std::stod(v); else if (k == "--cq") cq = std::stod(v);
    else if (k == "--flip") flip = std::stoi(v); else if (k == "--path") path = std::stoi(v); else if (k == "--mark") mark = v; else if (k == "--gains") gains = v; else if (k == "--grid") grid = std::stoi(v); else return std::fprintf(stderr, "unknown %s\n", k.c_str()), 2;
  }
  const Mode *m = mode_for(rate);
  if (o.bus < 0 || phrase.empty() || !m || m->bytes != kBytes || chan < 0 || chan > 79 || count < 1 || count > 2000 || gain < 0 || gain > 31) return std::fprintf(stderr, "wants --bus, --port, --phrase, --rate 150, 250, 500, --chan 0..79, --count up to 2000\n"), 2;
  const double f = 2400.4 + chan; if (lo < 0) lo = std::clamp(int(std::lround((f - 2407) / 5)), 0, 14);
  const double off = (f - (2407 + 5 * lo)) * 1e6; if (std::abs(off) > 2.5e6) return std::fprintf(stderr, "too far from that carrier\n"), 2;
  const auto uid = uid_of_phrase(phrase); const uint16_t seed = uint16_t(((uid[4] << 8 | uid[5]) ^ 3) & 0x3FFF);
  uint8_t b[kBytes] = {0}; const uint64_t w = 512ull | 512ull << 10 | 0ull << 20 | 512ull << 30; for (int j = 0; j < 5; j++) b[1 + j] = uint8_t(w >> (8 * j)); set_crc(b, seed);
  std::vector<uint8_t> ph = phases(*m, b, !(uid[5] & 1), off); if (flip) for (uint8_t &x : ph) x = uint8_t(-x);
  if (grid) { ph.clear(); for (int k = 0; k < 256; k++) ph.insert(ph.end(), 100, uint8_t(k)); } // (--grid 1: 16 x 16 settings of the carrier, 20 us each)
  const uint32_t n = uint32_t(ph.size()); while (ph.size() % 4) ph.push_back(0);
  if (kSamples + 4 + ph.size() > kEnd) return std::fprintf(stderr, "%u samples do not fit\n", n), 2;
  std::printf("%.1f MHz: carrier %d, %+.1f MHz beside it; %u samples, %.3f ms\n", f, 2407 + 5 * lo, off / 1e6, n, n * .2e-3);
  int rc = 0;
  try {
    Session s(std::make_shared<Logger>()); s.open(o); if (!s.superspeed()) throw std::runtime_error("needs USB 3");
    s.tune(7, 20); Reg &r = s.reg(); const uint32_t port = path ? 0xe90 : 0xc90, rd = path ? 0x2c00 : 0x2800;
    const auto rf = [&](uint32_t a) { return r.r32(uint16_t(rd + a * 4)) & 0xfffff; }; const auto rfp = [&](uint32_t a, uint32_t v) { r.w32(uint16_t(port), a << 20 | (v & 0xfffff)); };
    const uint32_t a18 = r.r32(0x2800 + 0x18 * 4) & 0xfffff; // (the synthesizer is path A's)
    const uint16_t bb[] = {0x808, 0xcb0, 0xeb0, 0xcb4, 0xeb4, 0xcbc, 0xebc}; std::map<uint16_t, uint32_t> was; for (uint16_t a : bb) was[a] = r.r32(a);
    const uint32_t m0 = rf(0), v58 = rf(0x58), vdf = rf(0xdf);
    std::printf("RF 00 %05x 58 %05x df %05x; carrier's null as calibrated: %u %u\n", m0, v58, vdf, v58 >> 14 & 63, v58 >> 8 & 63);
    if (ci < 0) ci = v58 >> 14 & 63;
    if (cq < 0) cq = v58 >> 8 & 63;
    if (!grid && std::min({ci, 63 - ci, cq, 63 - cq}) < radius) throw std::runtime_error("the circle does not fit around that null");
    std::vector<uint32_t> word(256); const auto idac = [&](double i, double q) { return 0x58u << 20 | uint32_t(std::lround(i)) << 14 | uint32_t(std::lround(q)) << 8 | (v58 & 0xfd); };
    for (int k = 0; k < 256; k++) word[size_t(k)] = idac(ci + radius * std::cos(2 * M_PI * k / 256), cq + radius * std::sin(2 * M_PI * k / 256));
    if (grid) for (int k = 0; k < 256; k++) word[size_t(k)] = idac(k / 16 * 4 + 2, k % 16 * 4 + 2);
    Cpu8822b cpu(r); cpu.load(seq8822b_bin, seq8822b_bin_len); const uint32_t zero[8] = {}; cpu.dmem_write(kBlock, zero, sizeof zero);
    cpu.dmem_write(kWords, word.data(), 1024); cpu.dmem_write(kSamples, &n, 4); cpu.dmem_write(kSamples + 4, ph.data(), ph.size());
    std::vector<uint8_t> back(ph.size()); cpu.dmem_read(kSamples + 4, back.data(), back.size()); if (back != ph) throw std::runtime_error("the samples read back wrong");
    r.w32(0xc90, 0x18u << 20 | (a18 & ~0xffu) | uint32_t(lo)); r.w32(0xe90, 0x18u << 20 | (a18 & ~0xffu) | uint32_t(lo)); // (on the packet's carrier once and for all)
    // on: modulators off, the null first, the pins to the transmitter, RF to TX; then the packet; off in reverse
    std::vector<Entry> e; const auto put = [&](uint32_t t, uint32_t a, uint32_t v) { e.push_back({t, a, v, 0}); }; const auto lssi = [&](uint32_t a, uint32_t v) { return a << 20 | (v & 0xfffff); };
    put(10, 0x808, was[0x808] & ~(3u << 28)); put(0, port, lssi(0xdf, vdf | 0x10)); put(0, port, idac(ci, cq));
    put(0, 0xcb0, 0x77777777); put(0, 0xeb0, 0x77777777); put(0, 0xcb4, (was[0xcb4] & ~0xffffu) | 0x7777); put(0, 0xeb4, (was[0xeb4] & ~0xffffu) | 0x7777);
    put(0, 0xcbc, (was[0xcbc] & ~0xfffu) | 0x209); put(0, 0xebc, (was[0xebc] & ~0xfffu) | 0x830); put(0, port, lssi(0, (m0 & ~0xf001fu) | 2u << 16 | uint32_t(gain)));
    const size_t play = e.size(); put(60, port | 0x40000000u, 0x80200000u + kSamples); put(0, port, idac(ci, cq));
    put(0, port, lssi(0, m0)); for (uint16_t a : {0xebc, 0xcbc, 0xeb4, 0xcb4, 0xeb0, 0xcb0}) put(0, uint32_t(a), was[uint16_t(a)]);
    put(0, port, lssi(0x58, v58)); put(0, port, lssi(0xdf, vdf)); put(0, 0x808, was[0x808]);
    cpu.dmem_write(kEntries, e.data(), e.size() * sizeof(Entry)); const uint32_t ne = uint32_t(e.size()); cpu.dmem_write(kBlock + 16, &ne, 4);
    cpu.start(); (void)r.r32(0x568);
    if (!mark.empty()) std::fclose(std::fopen((mark + ".go").c_str(), "w"));
    std::vector<int> gs; for (size_t i = 0; i < gains.size();) { size_t u; gs.push_back(std::stoi(gains.substr(i), &u)); i += u + 1; } if (gs.empty()) gs.push_back(gain); // (--gains 0,8,16: --count packets at each)
    auto t = std::chrono::steady_clock::now(); uint32_t go = 0;
    for (int g : gs) for (int k = 0; k < count; k++) { if (!k) { const uint32_t v = lssi(0, (m0 & ~0xf001fu) | 2u << 16 | uint32_t(g & 31)); cpu.dmem_write(kEntries + uint32_t(play - 1) * 16 + 8, &v, 4); } cpu.dmem_write(kBlock + 4, &++go, 4); t += std::chrono::microseconds(int64_t(every * 1000)); std::this_thread::sleep_until(t); }
    uint32_t blk[5]; std::this_thread::sleep_for(std::chrono::milliseconds(80)); cpu.dmem_read(kBlock, blk, sizeof blk); cpu.dmem_read(kEntries, e.data(), e.size() * sizeof(Entry));
    std::printf("%d told, last done %u of %u; on in %u us, packet from %u to %u us, off by %u us\n", int(gs.size()) * count, blk[2], go, e[play - 1].done - e[0].done, e[play - 1].done, e[play].done, e.back().done);
    cpu.halt(); for (uint16_t a : bb) r.w32(a, was[a]); rfp(0, m0), rfp(0x58, v58), rfp(0xdf, vdf);
  } catch (const std::exception &x) { std::fprintf(stderr, "%s\n", x.what()); rc = 1; }
  return rc;
}
