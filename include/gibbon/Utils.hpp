#pragma once

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace gibbon {

inline int32_t floatToIntBits(float f) {
    return std::isnan(f) ? 0x7fc00000 : std::bit_cast<int32_t>(f);
}

inline int roundToInt(double x) {
    if (!(std::fabs(x) < 1e9)) return 0;        // NaN, ±inf, or absurdly large
    return static_cast<int>(std::lround(x));    // nearest integer, ties away from zero
}

inline uint32_t shr(uint32_t x, int n) { return x >> (n & 31); }
inline uint32_t shl(uint32_t x, int n) { return x << (n & 31); }

}  // namespace gibbon
