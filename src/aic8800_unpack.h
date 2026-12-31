// SPDX-License-Identifier: GPL-2.0-only
// The AIC8800D80's samples as its program packs them (aic8800/firmware/stream.c), 4+4 bits, to I Q I Q of signed 8 bits.
// Four samples are a word, from the top nibble down I0 I2 I1 I3 Q0 Q2 Q1 Q3; a nibble n of 0..15 stands for 16 n - 120.
#pragma once

#include <cstddef>
#include <cstdint>

#ifdef __aarch64__
#include <arm_neon.h>
#endif

namespace wsdr {

// samples: a multiple of 4; iq: 2 * samples bytes
inline void aic8800_unpack(const uint8_t *raw, int8_t *iq, size_t samples) {
  size_t i = 0;
#ifdef __aarch64__
  static const uint8_t order[32] = {3, 1, 2, 0, 19, 17, 18, 16, 7, 5, 6, 4, 23, 21, 22, 20, 11, 9, 10, 8, 27, 25, 26, 24, 15, 13, 14, 12, 31, 29, 30, 28};
  const uint8x16_t o0 = vld1q_u8(order), o1 = vld1q_u8(order + 16), top = vdupq_n_u8(0xf0), mid = vdupq_n_u8(120);
  for (; i + 16 <= samples; i += 16) { // the top nibbles are 16 n in place, the low ones shifted up
    const uint8x16_t v = vld1q_u8(raw + i);
    const uint8x16x2_t t = {{vsubq_u8(vandq_u8(v, top), mid), vsubq_u8(vshlq_n_u8(v, 4), mid)}};
    vst1q_u8(reinterpret_cast<uint8_t *>(iq) + 2 * i, vqtbl2q_u8(t, o0));
    vst1q_u8(reinterpret_cast<uint8_t *>(iq) + 2 * i + 16, vqtbl2q_u8(t, o1));
  }
#endif
  const auto s8 = [](unsigned n) { return static_cast<int8_t>(16 * static_cast<int>(n) - 120); };
  for (raw += i, iq += 2 * i; i + 4 <= samples; i += 4, raw += 4, iq += 8) {
    const uint8_t q13 = raw[0], q02 = raw[1], i13 = raw[2], i02 = raw[3];
    iq[0] = s8(i02 >> 4), iq[1] = s8(q02 >> 4);
    iq[2] = s8(i13 >> 4), iq[3] = s8(q13 >> 4);
    iq[4] = s8(i02 & 15), iq[5] = s8(q02 & 15);
    iq[6] = s8(i13 & 15), iq[7] = s8(q13 & 15);
  }
}

} // namespace wsdr
