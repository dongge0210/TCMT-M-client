#pragma once

#include <cmath>

namespace tcmt {

// Wide sanity band for temperature readings. It is deliberately broad enough
// for 0 C, sub-zero ambient probes, and the odd out-of-spec sensor value, but
// still rejects obvious bit-pattern sentinels (for example 5 K or 0xFFFF K).
constexpr double kTemperatureMinC = -100.0;
constexpr double kTemperatureMaxC = 1000.0;

inline bool IsPlausibleTemperature(double celsius) {
    return std::isfinite(celsius) &&
           celsius >= kTemperatureMinC &&
           celsius <= kTemperatureMaxC;
}

} // namespace tcmt
