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

// Disk SMART readings have well-known sentinel encodings (0x00/0xFF bytes,
// 0x0000/0xFFFF words, zeroed NVMe pages). Valid drives stay inside this
// physical band; outliers like 0xFF or 253 from a normalized health byte are
// not temperatures at all.
inline bool IsPlausibleDiskTemperature(double celsius) {
    return IsPlausibleTemperature(celsius) &&
           celsius >= -40.0 &&
           celsius <= 125.0;
}

} // namespace tcmt
