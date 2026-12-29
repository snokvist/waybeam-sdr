// SPDX-License-Identifier: GPL-2.0-only
// Bench: what else sets the level of the carrier an 8812BU turns with RF 0x58? TRANSMITS: a tone of 1.5 ms for each line of --cfg:
//   NAME [flip REG:BIT | set REG=HEX | gain=N | ci=X cq=Y r=Z | bb REG=HEX]...   RF registers of the path; each put back after its tone
//   probe --bus B --port P --cfg F --mark M [--path 1] [--lo 13] [--off -0.6] [--gain 20] [--slot-ms 5] [--dump 1]
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <time.h>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include "cpu88xx.h"
#include "seq8822b.h"
#include "session.h"
using namespace wsdr;
constexpr uint32_t kBlock = 0x1000, kEntries = 0x1100, kWords = 0x1400, kSamples = 0x1800;
struct Entry { uint32_t when, reg, val, done; };
int main(int argc, char **argv) {
  OpenOpts o; o.pid = kPid8812bu, o.channel = 36, o.thermal_track = false; std::string cfg, mark; int path = 1, lo = 13, gain = 20, dump = 0; double off = -0.6, slot = 5, ci0 = 50.2, cq0 = 8.7, r0 = 8;
  for (int i = 1; i + 1 < argc; i += 2) { const std::string k = argv[i], v = argv[i + 1];
    if (k == "--bus") o.bus = std::stoi(v); else if (k == "--port") o.port = v; else if (k == "--cfg") cfg = v; else if (k == "--mark") mark = v; else if (k == "--path") path = std::stoi(v); else if (k == "--lo") lo = std::stoi(v);
    else if (k == "--off") off = std::stod(v); else if (k == "--gain") gain = std::stoi(v); else if (k == "--slot-ms") slot = std::stod(v); else if (k == "--dump") dump = std::stoi(v); else if (k == "--ci") ci0 = std::stod(v); else if (k == "--cq") cq0 = std::stod(v); else if (k == "--r") r0 = std::stod(v); else return 2; }
  std::ifstream in(cfg); std::vector<std::string> lines; for (std::string l; std::getline(in, l);) if (!l.empty()) lines.push_back(l);
  try {
    Session s(std::make_shared<Logger>()); s.open(o); s.tune(7, 20); Reg &r = s.reg(); const uint32_t port = path ? 0xe90 : 0xc90, rd = path ? 0x2c00 : 0x2800;
    const auto rf = [&](uint32_t a) { return r.r32(uint16_t(rd + a * 4)) & 0xfffff; }; const auto lssi = [](uint32_t a, uint32_t v) { return a << 20 | (v & 0xfffff); };
    const uint32_t a18 = r.r32(0x2800 + 0x18 * 4) & 0xfffff; std::vector<uint32_t> R(256); for (uint32_t a = 0; a < 256; a++) R[a] = rf(a);
    if (dump) for (uint32_t a = 0; a < 256; a++) std::printf("%s%02x:%05x%s", a % 8 ? " " : "RF ", a, R[a], a % 8 == 7 ? "\n" : "");
    const uint16_t bb[] = {0x808, 0xcb0, 0xeb0, 0xcb4, 0xeb4, 0xcbc, 0xebc}; std::map<uint16_t, uint32_t> was; for (uint16_t a : bb) was[a] = r.r32(a);
    Cpu8822b cpu(r); cpu.load(seq8822b_bin, seq8822b_bin_len); const uint32_t zero[8] = {}; cpu.dmem_write(kBlock, zero, sizeof zero);
    const uint32_t n = 7500; std::vector<uint8_t> ph(n); for (uint32_t k = 0; k < n; k++) ph[k] = uint8_t(std::lround(256 * (off * 0.2 * k - std::floor(off * 0.2 * k))) & 255);
    cpu.dmem_write(kSamples, &n, 4); cpu.dmem_write(kSamples + 4, ph.data(), n); r.w32(0xc90, lssi(0x18, (a18 & ~0xffu) | uint32_t(lo))); r.w32(0xe90, lssi(0x18, (a18 & ~0xffu) | uint32_t(lo)));
    FILE *times = mark.empty() ? nullptr : std::fopen((mark + ".log").c_str(), "w"); cpu.start(); (void)r.r32(0x568); double wc = -1, wq = -1, wr = -1; uint32_t go = 0, low = 0x58; if (!mark.empty()) std::fclose(std::fopen((mark + ".go").c_str(), "w"));
    auto t = std::chrono::steady_clock::now() + std::chrono::milliseconds(4); (void)low;
    for (const std::string &line : lines) {
      std::istringstream is(line); std::string name, w; is >> name; int g = gain; double ci = ci0, cq = cq0, rr = r0; std::vector<std::pair<uint32_t, uint32_t>> x, y; uint32_t df = R[0xdf] | 0x10, m0 = R[0], lo58 = R[0x58] & 0xfd;
      while (is >> w) {
        if (w == "flip") { is >> w; const uint32_t a = uint32_t(std::stoul(w, nullptr, 16)), b = uint32_t(std::stoul(w.substr(w.find(':') + 1))); if (a == 0xdf) df ^= 1u << b; else if (a == 0) m0 ^= 1u << b; else if (a == 0x58) lo58 ^= 1u << b; else x.push_back({a, R[a] ^ 1u << b}); }
        else if (w == "set") { is >> w; const uint32_t a = uint32_t(std::stoul(w, nullptr, 16)), v = uint32_t(std::stoul(w.substr(w.find('=') + 1), nullptr, 16)); if (a == 0xdf) df = v; else if (a == 0x58) lo58 = v; else x.push_back({a, v}); }
        else if (w == "bb") { is >> w; y.push_back({uint32_t(std::stoul(w, nullptr, 16)), uint32_t(std::stoul(w.substr(w.find('=') + 1), nullptr, 16))}); }
        else if (w.rfind("gain=", 0) == 0) g = std::stoi(w.substr(5)); else if (w.rfind("ci=", 0) == 0) ci = std::stod(w.substr(3)); else if (w.rfind("cq=", 0) == 0) cq = std::stod(w.substr(3)); else if (w.rfind("r=", 0) == 0) rr = std::stod(w.substr(2));
      }
      const auto idac = [&](double i, double q) { return 0x58u << 20 | uint32_t(std::clamp(std::lround(i), 0l, 63l)) << 14 | uint32_t(std::clamp(std::lround(q), 0l, 63l)) << 8 | lo58; };
      if (ci != wc || cq != wq || rr != wr || lo58 != low) { std::vector<uint32_t> word(256); for (int k = 0; k < 256; k++) word[size_t(k)] = idac(ci + rr * std::cos(2 * M_PI * k / 256), cq + rr * std::sin(2 * M_PI * k / 256)); cpu.dmem_write(kWords, word.data(), 1024); wc = ci, wq = cq, wr = rr, low = lo58; }
      std::vector<Entry> e; const auto put = [&](uint32_t w0, uint32_t a, uint32_t v) { e.push_back({w0, a, v, 0}); };
      put(10, 0x808, was[0x808] & ~(3u << 28)); put(0, port, lssi(0xdf, df)); put(0, port, idac(ci, cq)); for (uint16_t a : {0xcb0, 0xeb0}) put(0, a, 0x77777777); for (uint16_t a : {0xcb4, 0xeb4}) put(0, a, (was[a] & ~0xffffu) | 0x7777);
      put(0, 0xcbc, (was[0xcbc] & ~0xfffu) | 0xb); put(0, 0xebc, (was[0xebc] & ~0xfffu) | 0x830); for (auto &p : y) put(0, p.first, p.second); put(0, port, lssi(0, (m0 & ~0xf001fu) | 2u << 16 | uint32_t(g))); for (auto &p : x) put(0, port, lssi(p.first, p.second));
      put(80, port | 0x40000000u, 0x80200000u + kSamples); for (auto p = x.rbegin(); p != x.rend(); ++p) put(0, port, lssi(p->first, R[p->first])); put(0, port, lssi(0, R[0])); for (uint16_t a : {0xebc, 0xcbc, 0xeb4, 0xcb4, 0xeb0, 0xcb0}) put(0, a, was[a]); put(0, port, lssi(0x58, R[0x58])); put(0, port, lssi(0xdf, R[0xdf])); put(0, 0x808, was[0x808]);
      if (e.size() > 47) throw std::runtime_error("too many writes: " + line);
      cpu.dmem_write(kEntries, e.data(), e.size() * 16); const uint32_t ne = uint32_t(e.size()); cpu.dmem_write(kBlock + 16, &ne, 4); std::this_thread::sleep_until(t); if (std::chrono::steady_clock::now() > t + std::chrono::milliseconds(1)) std::printf("late %s\n", name.c_str());
      cpu.dmem_write(kBlock + 4, &++go, 4); if (times) { timespec q; clock_gettime(CLOCK_REALTIME, &q); std::fprintf(times, "%s %.7f\n", name.c_str(), double(q.tv_sec) + 1e-9 * double(q.tv_nsec)); } t += std::chrono::microseconds(int64_t(slot * 1000)); std::this_thread::sleep_for(std::chrono::microseconds(1900));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(3)); cpu.halt(); if (times) std::fclose(times); std::printf("%zu configurations\n", lines.size());
  } catch (const std::exception &x) { std::fprintf(stderr, "%s\n", x.what()); return 1; }
}
