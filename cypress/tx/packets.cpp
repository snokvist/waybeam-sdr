// SPDX-License-Identifier: GPL-2.0-only
// ExpressLRS 3.x packets at 50 Hz for send.py, with fpvNOW's own packet code (build.sh takes it from a checkout):
//   packets NAME SECONDS PHRASE [CHANNEL]     NAME.json .lib .pick .pkt, and .truth: what is in each packet
// Sticks in the middle, throttle at the bottom, disarmed, the first stick slowly moving; no telemetry; a sync packet at each pass of the sync channel.
// CHANNEL: all on that one (0 .. 79), no hops and no sync packet.
// Take a phrase of its own for tests: what is bound to a real one will answer to this.
#include "elrs.h"
#include "elrs_follow.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
namespace studio { std::mutex &fftw_plan_mutex() { static std::mutex m; return m; } }
using namespace studio::elrs;
static void file(const std::string &n, const void *p, size_t b) { FILE *f = fopen(n.c_str(), "wb"); fwrite(p, 1, b, f); fclose(f); }
int main(int argc, char **v) {
  if (argc < 4) return puts("packets NAME SECONDS PHRASE [CHANNEL]"), 2;
  const std::string name = v[1]; const int N = int(atof(v[2]) * 50), fixed = argc > 4 ? atoi(v[4]) : -1;
  const Mode &m = *mode_for(50); const Uid uid = uid_of_phrase(v[3]); const uint16_t seed = uint16_t(((uid[4] << 8 | uid[5]) ^ 3) & 0x3FFF); const auto seq = hop_sequence(uid);
  std::vector<uint32_t> lib; std::vector<uint8_t> pick;
  // 32 tones of 256 words: twice the same 128, 89 starts and a piece's rest. The PSM takes the two in turn: a piece must not contain the
  // last word of the one before it, which the player still stops at until the PSM has written the new one.
  const int kAmp = 900; // (950 is the most that is not cut)
  for (int r = 0; r < 32; r++) {
    const double f = 2.4e6 + (r - 15.5) * kBw / 32;
    for (int n = 0; n < 256; n++) { const double p = 2 * M_PI * f * (n & 127) / 40e6; lib.push_back(uint32_t(std::lround(kAmp * std::cos(p))) << 16 | (uint32_t(std::lround(kAmp * std::sin(p))) & 0xffff)); }
    for (int b = 0; b < 128; b++) { double e = 9; int best = 0; for (int n = 0; n < 89; n++) { double d = std::fmod(f * n / 40e6 - (b + .5) / 128 + 8, 1.0); d = std::min(d, 1 - d); if (d < e) e = d, best = n; } pick.push_back(uint8_t(best)); }
  }
  lib.resize(8192), pick.resize(4992);
  std::vector<uint32_t> pkt(size_t(64 * N)); std::map<int, int> los; std::vector<int> order; std::string truth;
  for (int k = 0; k < N; k++) {
    const int index = k / m.hop_every, ch = fixed >= 0 ? fixed : seq[size_t(index % kHopLength)];
    if (!los.count(ch)) los[ch] = int(order.size()), order.push_back(2398 + ch);
    uint8_t b[kBytes] = {0}; const int stick = (k * 16 + 5) & 1023;
    if (fixed < 0 && ch == kSyncChannel && k % m.hop_every == 0) { const uint8_t s[kBytes] = {kSync, uint8_t(index % kHopLength), uint8_t(k), 9 << 4 | 0 << 1 | 1, uid[3], uid[4], uid[5], 0}; std::copy(s, s + kBytes, b); }
    // sticks centred but the third, the throttle, at the bottom; byte 6: AUX1 (armed) low; the first stick moves, to tell packets apart
    else { const uint64_t w = uint64_t(stick) | 512ull << 10 | 0ull << 20 | 512ull << 30; for (int j = 0; j < 5; j++) b[1 + j] = uint8_t(w >> (8 * j)); b[6] = uint8_t(k % 7 << 3); } // "hybrid" switches: AUX2 to AUX8 in turn, all low
    set_crc(b, seed);
 std::vector<int> sy; symbols_from_bytes(b, m, sy);
    uint32_t *p = &pkt[size_t(64 * k)]; int n = 0; const auto put = [&](int val, unsigned fl) { p[4 + n++] = uint32_t(val << (16 - m.sf)) | fl << 16; };
    for (int i = 0; i < m.preamble; i++) put(0, 0);
    put(8, 0), put(16, 0), put(0, 1), put(0, 1), put(64, 3);
    for (int i = 0; i < m.fine_syms; i++) put(1, 0);
    for (int s : sy) put(s, 0);
    // a UID that ends in an even byte has every chirp mirrored ("InvertIQ" is its last bit)
    if (!(uid[5] & 1))
      for (int i = 0; i < n; i++) p[4 + i] ^= 1u << 16;
    // the frequency's jump at the border before each symbol, in chips: the PSM corrects the phase by it
    for (int i = 0, last = 0; i < n; i++) {
      const int S = 1 << m.sf, val = int((p[4 + i] & 0xffff) >> (16 - m.sf)), fl = int(p[4 + i] >> 16), len = fl & 2 ? S / 4 : S, from = fl & 2 ? (val - S / 4 + S) % S : val;
      const int first = fl & 1 ? S - from : from; int end = from + len; if (end > S) end -= S;
      if (i) p[4 + i] |= uint32_t(uint16_t((first - last) * 4)) << 16;
      last = fl & 1 ? S - end : end;
    }
    p[0] = uint32_t(los[ch]), p[1] = uint32_t(n), p[2] = 208u | 314u << 16, p[3] = 0;
    char t[80]; snprintf(t, sizeof t, "%d %.1f ", k, 2400.4 + ch); truth += t; for (int j = 0; j < kBytes; j++) snprintf(t, sizeof t, "%02x", b[j]), truth += t; truth += "\n";
    if (!k) printf("%d symbols, %.3f ms, seed %04x, chirps %s\n", n, m.burst_s() * 1e3, seed, uid[5] & 1 ? "as usual" : "mirrored");
  }
  if (order.size() > 80) return puts("too many channels"), 1;
  file(name + ".lib", lib.data(), 4 * lib.size()), file(name + ".pick", pick.data(), pick.size()), file(name + ".pkt", pkt.data(), 4 * pkt.size()), file(name + ".truth", truth.data(), truth.size());
  FILE *f = fopen((name + ".json").c_str(), "w"); fprintf(f, "{\"los\":["); for (size_t i = 0; i < order.size(); i++) fprintf(f, "%s%d", i ? "," : "", order[i]);
  fprintf(f, "],\"packets\":%d,\"slot_us\":%d}\n", N, m.slot_us); fclose(f);
}
