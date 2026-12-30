// SPDX-License-Identifier: GPL-2.0-only
// The one thing elrs.cpp wants of wsdr-studio's dsp.h, so that it can stay as it is there.
#pragma once
#include <mutex>

namespace studio {
std::mutex &fftw_plan_mutex(); // FFTW's planner is not thread-safe: every plan is made and destroyed under this lock (src/elrs_links.cpp)
} // namespace studio
