// SPDX-License-Identifier: GPL-2.0-only
// Receiver where there can be no AIC8800D80 (receiver_aic8800.cpp and aic8800.cpp: Linux only)
#include "aic8800.h"
#include "receiver.h"
namespace wsdr {
Aic8800Rx::~Aic8800Rx() = default;
void Receiver::aic_open() {
  set_state(RxState::Closed);
  throw OpenError(OpenError::NotFound, "AIC8800D80: Linux only");
}
void Receiver::aic_worker() {}
} // namespace wsdr
