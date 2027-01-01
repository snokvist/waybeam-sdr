// SPDX-License-Identifier: GPL-2.0-only
// Pictures as PAL lines for video.c: each of a frame's 576 picture lines a packet of 704 points, a point being a frequency of the transmitter for 18 of
// its 240 MHz cycles, every eighth for 30 (../tx/place.h). A packet has the colour burst and the picture; the sync and the blank lines are the chip's own. The levels, the filters' idea
// and the frame's order are those of fpvNOW's sim/transmitter.cpp (the same authors), which its decoder and real goggles' channels were the measure for.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace aicv {

constexpr int kPoints = 704, kLines = 625, kRows = 576, kPacket = 1536, kWide = 1024;
constexpr double kLine = 64e-6, kFirst = 1368 / 240e6; // a line; the first point, after the sync's leading edge
constexpr double kStep = 160e6 / 32768;                                     // Hz of a point's unit
constexpr double kFsc = 4433618.75, kSync = 1.5e6, kMiddle = 0.8;           // the sync's depth on the carrier; the level (0 blanking, -1 sync) that is on it
#include "uneven.h"
constexpr int kFieldLine[2] = {22, 312 + 22};                               // the lines of the frame (from a field's first broad pulse) with the lower and the upper field's first row

// The header of the SDIO part: length, type and its check
inline uint32_t sdio_header(int length) {
  uint8_t b[3] = {static_cast<uint8_t>(length), static_cast<uint8_t>(length >> 8 & 15), 1}, c = 0;
  for (uint8_t x : b) {
    c ^= x;
    for (int i = 0; i < 8; i++)
      c = static_cast<uint8_t>(c << 1 ^ (c & 0x80 ? 7 : 0));
  }
  return b[0] | b[1] << 8 | b[2] << 16 | static_cast<uint32_t>(c) << 24;
}

inline int16_t unit(double level, double offset_hz) { return static_cast<int16_t>(std::lround((offset_hz + (level - kMiddle) * kSync) / kStep)); }

class Pal {
public:
  // offset_hz: the picture's carrier over the chip's own; colour 0: black and white
  explicit Pal(double offset_hz, float colour = 1) : _offset(offset_hz), _colour(colour) {
    for (int p = 0; p < kPoints; p++) {
      const double wide = (p % 8 == 7 ? 30 : 18) / 240e6, t = kFirst + (p / 8 * 156 + p % 8 * 18) / 240e6 + wide / 2, a = 2 * M_PI * kFsc * t;
      _sin[p] = static_cast<float>(std::sin(a)), _cos[p] = static_cast<float>(std::cos(a));
      // the burst, and the picture's place: 720 pixels of 13.5 MHz from 132 after the sync
      const double b0 = 5.7e-6, b1 = b0 + 10 / kFsc;
      _burst[p] = t >= b0 && t < b1;
      _x[p] = static_cast<float>((t * 13.5e6 - 132) / 720); // 0 .. 1 in the picture
      if (_x[p] >= 0 && p < _p0) _p0 = p;
      if (_x[p] < 1 && t < 62.5e-6) _p1 = p + 1;
    }
  }
  // The line of the stream with this number (frames of 625, without an end) that shows ROW (0 .. 575) of frame F
  static uint32_t number(uint32_t frame, int row) { return frame * kLines + static_cast<uint32_t>(row & 1 ? kFieldLine[0] : kFieldLine[1]) + static_cast<uint32_t>(row >> 1); }
  // ... and the rows in the order in which they are sent: k = 0 .. 575
  static int order(int k) { return k < 288 ? 2 * k + 1 : 2 * (k - 288); }
  // A row of WIDTH pixels (at most kWide), 4 bytes each (R G B -), as that line's packet
  void line(uint32_t number, const uint8_t *px, int width, uint8_t *packet) const {
    alignas(64) float py[kWide], pu[kWide], pv[kWide];
    const int wide = std::min(width, kWide);
    const float white = 700.f / 300 / 255, cu = 0.493f * _colour, cv = 0.877f * _colour;
    for (int i = 0; i < wide; i++) { // (in loops of their own: these a processor does several at a time)
      const float r = px[4 * i] * white, g = px[4 * i + 1] * white, b = px[4 * i + 2] * white, l = 0.299f * r + 0.587f * g + 0.114f * b;
      py[i] = l, pu[i] = cu * (b - l), pv[i] = cv * (r - l);
    }
    levels(number, py, pu, pv, wide, packet);
  }
  // The same of a video's own row: WIDTH (even, at most 2 kWide) of Y and half as many of U and V, a byte each, BT.601's ranges
  void line(uint32_t number, const uint8_t *y, const uint8_t *cb, const uint8_t *cr, int width, uint8_t *packet) const {
    alignas(64) float py[kWide], pu[kWide], pv[kWide];
    const int half = std::min(width / 2, kWide);
    const float white = 700.f / 300 / 219, cu = 0.493f * 1.772f * 219 / 224 * white * _colour, cv = 0.877f * 1.402f * 219 / 224 * white * _colour;
    if (width > 900) { // (more than a line can show: two to one)
      for (int i = 0; i < half; i++)
        py[i] = (y[2 * i] + y[2 * i + 1] - 32) * (white / 2), pu[i] = (cb[i] - 128) * cu, pv[i] = (cr[i] - 128) * cv;
      levels(number, py, pu, pv, half, packet);
    } else {
      for (int i = 0; i < 2 * half; i++)
        py[i] = (y[i] - 16) * white, pu[i] = (cb[i / 2] - 128) * cu, pv[i] = (cr[i / 2] - 128) * cv;
      levels(number, py, pu, pv, 2 * half, packet);
    }
  }

private:
  void levels(uint32_t number, const float *py, const float *pu, const float *pv, int wide, uint8_t *packet) const {
    constexpr int kPad = 8;
    alignas(64) float y[kPoints + 2 * kPad] = {}, u[kPoints + 2 * kPad] = {}, v[kPoints + 2 * kPad] = {}, flat[kPoints + 2 * kTaps] = {}, out[kPoints];
    for (int p = _p0; p < _p1; p++) {
      const float x = std::clamp(_x[p] * static_cast<float>(wide) - 0.5f, 0.f, static_cast<float>(wide) - 1.001f);
      const int i = static_cast<int>(x);
      const float f = x - static_cast<float>(i);
      y[kPad + p] = py[i] + f * (py[i + 1] - py[i]), u[kPad + p] = pu[i] + f * (pu[i + 1] - pu[i]), v[kPad + p] = pv[i] + f * (pv[i + 1] - pv[i]);
    }
    static constexpr float h[7] = {0.1968f, 0.1747f, 0.1222f, 0.0673f, 0.0292f, 0.0100f, 0.0027f}; // (the colours: a bell, 1.3 MHz)
    const bool minus = number & 1;
    const double turned = 2 * M_PI * std::fmod(std::fmod(kFsc * kLine, 1.0) * number, 1.0);
    const float si = static_cast<float>(std::sin(turned)), co = static_cast<float>(std::cos(turned)), sign = minus ? -1.f : 1.f;
    const float bu = -0.35355f * _colour, bv = 0.35355f * _colour;
    for (int p = 0; p < kPoints; p++) {
      const float *a = u + kPad + p, *b = v + kPad + p;
      float fu = h[0] * a[0], fv = h[0] * b[0];
      for (int k = 1; k < 7; k++)
        fu += h[k] * (a[-k] + a[k]), fv += h[k] * (b[-k] + b[k]);
      fu += _burst[p] * bu, fv = sign * (fv + _burst[p] * bv);
      const float s = _sin[p] * co + _cos[p] * si, c = _cos[p] * co - _sin[p] * si;
      flat[kTaps + p] = y[kPad + p] + fu * s + fv * c;
    }
    for (int p = 0; p < kPoints; p++) { // (uneven.py)
      const float *a = flat + p, *w = kUneven[p % 8];
      float sum = 0;
      for (int k = 0; k <= 2 * kTaps; k++)
        sum += w[k] * a[k];
      out[p] = sum;
    }
    const uint32_t head[2] = {sdio_header(kPacket - 4), number};
    std::memset(packet, 0, kPacket);
    std::memcpy(packet, head, 8);
    out[kPoints - 1] = 0; // (stands until the next sync)
    uint16_t *to = reinterpret_cast<uint16_t *>(packet + 10); // 14 bits each, and no more: the two above them weaken the transmitter
    const float scale = static_cast<float>(kSync / kStep), zero = static_cast<float>((_offset - kMiddle * kSync) / kStep);
    for (int p = 0; p < kPoints; p++)
      to[p] = static_cast<uint16_t>(static_cast<int32_t>(std::lrintf(zero + scale * std::clamp(out[p], -1.f, 3.3f))) & 0x3fff);
  }

  double _offset;
  float _colour;
  int _p0 = kPoints, _p1 = 0;
  std::array<float, kPoints> _sin, _cos, _burst, _x;
};

} // namespace aicv
