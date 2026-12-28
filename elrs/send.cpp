// SPDX-License-Identifier: GPL-2.0-only
// Bench: an ExpressLRS transmitter on an 8812BU (src/fw/elrstx8822b.S), its packets made by elrs-pocket's Packer, as a radio sends them: sticks that change
// with each packet, sync packets, slots left out for answers. TRANSMITS, 30 s at most, or with --dry 1 only works a packet out and compares it.
//   send --bus B --port P --phrase P [--rate 500] [--ratio 128] [--seconds 6] [--truth F] [--dry 1] [--gain 22] [--radius 17 --ci 22.9 --cq 17.5]
// Always disarmed, throttle at the bottom. Channels 0 to 9 and 75 to 79 stay silent (elrstx8822b.S). A phrase of its own: what is bound to a real one would follow.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include "cpu88xx.h"
#include "elrstx8822b.h"
#include "packet.h"
#include "session.h"
namespace studio { std::mutex &fftw_plan_mutex() { static std::mutex m; return m; } }
using namespace studio::elrs;
using namespace wsdr;
namespace {
struct Piece { uint32_t n, f, ph, s; };
uint32_t fq(double turns_a_sample) { return uint32_t(int64_t(std::llround(turns_a_sample * 4294967296.0))); }
// The chirps in exact arithmetic: what the chip has to come to. Times in 1/13 samples (200 ns), 80 a chip
struct Chirps {
  double chip, start, end = 0; int r = 0; std::vector<Piece> out; bool any = false; // frequencies: turns a sample
  Chirps(int chips, bool mirrored) : chip((mirrored ? -1 : 1) * kBw / chips / 5e6), start((mirrored ? 1 : -1) * kBw / 2 / 5e6) {}
  void piece(double from, int n, bool down = false) {
    const double c = down ? -chip : chip, unit = c / 80, s = 13 * unit; const int len = 80 * n, count = (len - r + 12) / 13;
    // (the chip adds the packet's place beside the carrier, less 1.5 steps of an up-chirp's slope)
    out.push_back({uint32_t(count), fq(from + unit * r - 1.5 * s + 1.5 * 13 * chip / 80), any ? fq((end - from) / 13 * (13 - r)) : 0, fq(s)});
    r += 13 * count - len, end = from + c * n, any = true;
  }
  void symbol(int v, int chips) { piece(start + chip * v, chips - v); if (v) piece(start, v); }
};
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
} // namespace
int main(int argc, char **argv) {
  OpenOpts o; o.pid = kPid8812bu, o.channel = 36, o.thermal_track = false;
  std::string phrase, truth; int rate = 500, ratio = -1, gain = 22, radius = 17, dry = 0; double sec = 6, ci = 22.9, cq = 17.5;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string k = argv[i], v = argv[i + 1];
    if (k == "--bus") o.bus = std::stoi(v); else if (k == "--port") o.port = v; else if (k == "--phrase") phrase = v; else if (k == "--gain") gain = std::stoi(v); else if (k == "--seconds") sec = std::stod(v);
    else if (k == "--rate") rate = std::stoi(v); else if (k == "--ratio") ratio = std::stoi(v); else if (k == "--truth") truth = v;
    else if (k == "--radius") radius = std::stoi(v); else if (k == "--ci") ci = std::stod(v); else if (k == "--cq") cq = std::stod(v); else if (k == "--dry") dry = std::stoi(v); else return std::fprintf(stderr, "unknown %s\n", k.c_str()), 2;
  }
  if (o.bus < 0 || phrase.empty() || !(sec > 0 && sec <= 30) || gain < 0 || gain > 31 || !mode_for(rate)) return std::fprintf(stderr, "wants --bus, --port, --phrase, --rate 50 100 150 250 333 500, --seconds up to 30\n"), 2;
  int rc = 0;
  try {
    Packer pack(phrase, rate, ratio < 0 ? usual_ratio(rate) : ratio); pack.begin(0); const Mode &m = pack.mode(); const int chips = 1 << m.sf; const bool mir = pack.mirrored();
    Chirps head(chips, mir); for (int i = 0; i < m.preamble; i++) head.symbol(0, chips);
    head.symbol(8, chips), head.symbol(16, chips); for (int i = 0; i < 2; i++) head.piece(-head.start, chips, true); head.piece(-head.start, chips / 4, true); for (int i = 0; i < m.fine_syms; i++) head.symbol(1, chips);
    if (head.out.size() > 31) throw std::logic_error("head");
    struct Place { uint32_t w[16] = {}; }; int silent = 0; uint32_t syms0[12] = {}; double off0 = 0;
    FILE *f = truth.empty() ? nullptr : std::fopen(truth.c_str(), "w");
    const auto make = [&](unsigned k) { // slot k's place
      crsf::Channels c = crsf::at_rest(); c[0] = uint16_t(crsf::kLow + k * 7 % 1600), c[1] = uint16_t(crsf::kLow + k * 13 % 1600), c[3] = uint16_t(crsf::kLow + k * 29 % 1600); // (throttle and AUX1 stay low)
      uint8_t b[kFullBytes]; Packer::Packet p; pack.packet(k, c, b, p); const int ch = pack.los()[p[0]] - 2398; const int lo = int(std::lround((2400.4 + ch - 2407) / 5)); const double off = 2400.4 + ch - (2407 + 5 * lo);
      const bool ans = pack.answer(k), out = lo < 1 || lo > 13; silent += out && !ans; Place q; q.w[0] = k << 16 | uint32_t(ans || out ? 0 : lo), q.w[1] = fq(off / 5) - uint32_t(int32_t(std::lround(1.5 * 13 * head.chip / 80 * 4294967296.0))); std::copy(p.begin() + 1, p.end(), q.w + 2);
      if (k == 1) std::copy(p.begin() + 1, p.end(), syms0), off0 = off; // (0 is an answer's)
      if (f) { std::fprintf(f, "%u %d %s ", k, ch, ans ? "answer" : out ? "silent" : "sent"); for (int i = 0; i < m.bytes; i++) std::fprintf(f, "%02x", b[i]); std::fprintf(f, "\n"); }
      return q; };
    Session s(std::make_shared<Logger>()); s.open(o); if (!s.superspeed()) throw std::runtime_error("needs USB 3");
    s.tune(7, 20); Reg &r = s.reg(); const uint32_t port = 0xc90;
    const auto rf = [&](uint32_t a) { return r.r32(uint16_t(0x2800 + a * 4)) & 0xfffff; }; const auto rfp = [&](uint32_t a, uint32_t v) { r.w32(uint16_t(port), a << 20 | (v & 0xfffff)); };
    const uint16_t bb[] = {0x808, 0xcb0, 0xeb0, 0xcb4, 0xeb4, 0xcbc, 0xebc}; std::map<uint16_t, uint32_t> was; for (uint16_t a : bb) was[a] = r.r32(a);
    const uint32_t m0 = rf(0), v58 = rf(0x58), vdf = rf(0xdf), a18 = rf(0x18), b18 = r.r32(0x2c00 + 0x18 * 4) & 0xfffff;
    const auto lssi = [&](uint32_t a, uint32_t v) { return a << 20 | (v & 0xfffff); }; const auto idac = [&](double i, double q) { return 0x58u << 20 | uint32_t(std::lround(i)) << 14 | uint32_t(std::lround(q)) << 8 | (v58 & 0xfd); };
    std::vector<uint32_t> d(0xa00 / 4); // the block, the lists, the words, the head
    const auto list = [&](size_t at, std::vector<std::pair<uint32_t, uint32_t>> l) { if (l.size() > 15) throw std::logic_error("list"); for (size_t i = 0; i < l.size(); i++) d[at / 4 + 2 * i] = l[i].first, d[at / 4 + 2 * i + 1] = l[i].second; };
    list(0x100, {{0x808, was[0x808] & ~(3u << 28)}, {port, lssi(0xdf, vdf | 0x10)}, {port, idac(ci, cq)}, {0xcb0, 0x77777777}, {0xeb0, 0x77777777}, {0xcb4, (was[0xcb4] & ~0xffffu) | 0x7777}, {0xeb4, (was[0xeb4] & ~0xffffu) | 0x7777},
                 {0xcbc, (was[0xcbc] & ~0xfffu) | 0x209}, {0xebc, (was[0xebc] & ~0xfffu) | 0x830}, {port, lssi(0, (m0 & ~0xf001fu) | 2u << 16 | uint32_t(gain))}});
    list(0x180, {{port, idac(ci, cq)}, {port, lssi(0, m0)}, {0xebc, was[0xebc]}, {0xcbc, was[0xcbc]}, {0xeb4, was[0xeb4]}, {0xcb4, was[0xcb4]}, {0xeb0, was[0xeb0]}, {0xcb0, was[0xcb0]}, {port, lssi(0x58, v58)}, {port, lssi(0xdf, vdf)}, {0x808, was[0x808]}});
    for (int k = 0; k < 256; k++) d[0x400 / 4 + size_t(k)] = idac(ci + radius * std::cos(2 * M_PI * (k + .5) / 256), cq + radius * std::sin(2 * M_PI * (k + .5) / 256));
    std::memcpy(&d[0x800 / 4], head.out.data(), head.out.size() * sizeof(Piece));
    const unsigned slots = unsigned(sec * 1e6 / m.slot_us); constexpr unsigned kPlaces = 256, kAtOnce = 7, kSpare = 32; const unsigned stock = std::min(slots, kPlaces - kSpare - kAtOnce);
    d[1] = 1, d[4] = dry ? 1 : 0, d[5] = dry ? 2 : slots, d[6] = uint32_t(m.slot_us), d[7] = lssi(0x18, a18 & ~0xffu), d[8] = lssi(0x18, b18 & ~0xffu), d[9] = port, d[10] = 0xff, d[14] = ~0u, d[17] = uint32_t(1000000 / m.slot_us), d[19] = uint32_t(dry);
    d[24] = uint32_t(m.payload_syms), d[25] = uint32_t(chips), d[26] = fq(head.start), d[27] = fq(head.chip), d[28] = fq(head.chip / 80), d[29] = fq(13 * head.chip / 80), d[30] = uint32_t(head.r), d[31] = fq(head.end), d[32] = uint32_t(head.out.size());
    std::vector<Place> ring(kPlaces); for (Place &q : ring) q.w[0] = 0xffff0000; // (slot 65535 on channel byte 0: nothing)
    for (unsigned k = 0; k < stock; k++) ring[k] = make(k);
    Cpu8822b cpu(r); cpu.load(elrstx8822b_bin, elrstx8822b_bin_len); cpu.dmem_write(0x2400, ring.data(), ring.size() * 64); cpu.dmem_write(0x1000, d.data(), d.size() * 4);
    { std::vector<Place> q(kPlaces); cpu.dmem_read(0x2400, q.data(), q.size() * 64); std::vector<uint32_t> e(d.size()); cpu.dmem_read(0x1000, e.data(), e.size() * 4); if (std::memcmp(q.data(), ring.data(), ring.size() * 64) || e != d) throw std::runtime_error("the chip's memory reads back wrong"); }
    uint32_t st[40]; const auto state = [&] { cpu.dmem_read(0x1000, st, sizeof st); };
    if (dry) {
      cpu.start(); (void)r.r32(0x568); std::this_thread::sleep_for(std::chrono::milliseconds(20)); state();
      for (int i = 0; i < m.payload_syms; i++) head.symbol(int(syms0[i / 4] >> (8 * (i % 4)) & 0xff), chips);
      std::vector<Piece> got(head.out.size() + 1); cpu.dmem_read(0x1a00, got.data(), got.size() * sizeof(Piece)); cpu.halt();
      const uint32_t off = fq(off0 / 5) - uint32_t(int32_t(std::lround(1.5 * 13 * (mir ? -1 : 1) * kBw / chips / 5e6 / 80 * 4294967296.0))); size_t bad = 0; int64_t wf = 0, wp = 0, n = 0; double turns = 0;
      for (size_t i = 0; i < head.out.size(); i++) { const Piece &a = got[i], &b = head.out[i]; const int64_t df = int32_t(a.f - off - b.f), dp = int32_t(a.ph - b.ph); wf = std::max(wf, std::abs(df)), wp = std::max(wp, std::abs(dp)), n += a.n; bad += a.n != b.n || std::abs(int64_t(int32_t(a.s - b.s))) > 1; turns += (double(df) * a.n + double(dp)) / 4294967296.0; }
      std::printf("dry, %d Hz%s: done %u, %zu pieces, %lld samples (%.1f us; %.1f is right), %zu wrong, end mark %u, frequency within %.3f Hz, phase within %.6f turns, all together %.6f turns; made in %u us\n", rate, mir ? ", mirrored" : "", st[2], head.out.size(), static_cast<long long>(n), double(n) * .2, m.burst_s() * 1e6, bad, got.back().n, double(wf) / 4294967296.0 * 5e6, double(wp) / 4294967296.0, turns, st[18]);
    } else {
      cpu.start(); (void)r.r32(0x568); state(); double t0 = 0; const auto clock = [&] { const double a = now_s(); const uint32_t t = r.r32(0x568); const double b = now_s(); if (b - a < 150e-6) t0 = (a + b) / 2 - int32_t(t - st[3]) * 1e-6; }; while (t0 == 0) clock();
      // new packets for places whose slots are over, in the silence right after one: at other times the chip's CPU would be held up while it plays
      unsigned put = stock, held = 0; const double T = m.slot_us * 1e-6, quiet = T - m.burst_s() - 60e-6;
      const auto ahead = [&] { for (unsigned i = put; i < std::min(slots, put + kAtOnce); i++) if (ring[i % kPlaces].w[0] >> 16 != (i & 0xffff)) ring[i % kPlaces] = make(i); }; ahead();
      for (unsigned j = 1; put < slots;) {
        const double t = t0 + j * T + m.burst_s() + 12e-6; std::this_thread::sleep_until(std::chrono::steady_clock::time_point(std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(t - 80e-6)))); while (now_s() < t) {}
        const double late = now_s() - t; if (late > 40e-6) { held++, j = unsigned((now_s() - t0) / T) + 1; continue; }
        if (put + kAtOnce + kSpare <= j + kPlaces) { const unsigned n = std::min({kAtOnce, slots - put, kPlaces - put % kPlaces}); std::vector<Place> q(ring.begin() + put % kPlaces, ring.begin() + put % kPlaces + n); if (put + n + kSpare > j + kPlaces) throw std::logic_error("a place that is still in use"); /* (each place's slot is over, and its new number is far off: the chip looks at none of them while they are written) */ cpu.dmem_write(0x2400 + 64 * (put % kPlaces), q.data(), 64 * n); put += n; if (now_s() - t > quiet) held += 1000; clock(); }
        ahead();
        j++;
      }
      std::this_thread::sleep_until(std::chrono::steady_clock::time_point(std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(t0 + slots * T + 0.02)))); state(); cpu.halt();
      std::printf("%d Hz%s: %u of %u slots sent (%d silent for their channel), %u late, a packet and off again %u to %u us (%.1f is a packet's), made in %u us at most; held up %u times, over the silence %u times%s\n", rate, mir ? ", mirrored" : "", st[12], slots, silent, st[11], st[14], st[15], m.burst_s() * 1e6, st[18], held % 1000, held / 1000, st[2] == 1 ? "" : " NOT ENDED");
    }
    for (uint16_t a : bb) r.w32(a, was[a]);
    rfp(0, m0), rfp(0x58, v58), rfp(0xdf, vdf); if (f) std::fclose(f);
  } catch (const std::exception &x) { std::fprintf(stderr, "%s\n", x.what()); rc = 1; }
  return rc;
}
