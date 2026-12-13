// Helpers that reproduce the exact Java numeric semantics the original Camel
// implementation relies on ((int) casts, Math.round, doubleToLongBits, ...).
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace camel::jcompat {

// Java `(int) double`: truncates toward zero, saturates, NaN -> 0.
inline std::int32_t d2i(double x) {
    if (std::isnan(x)) return 0;
    if (x >= 2147483647.0) return std::numeric_limits<std::int32_t>::max();
    if (x <= -2147483648.0) return std::numeric_limits<std::int32_t>::min();
    return static_cast<std::int32_t>(x);
}

// Java `Math.round(double)`: floor(x + 1/2) computed exactly, saturating, NaN -> 0.
inline std::int64_t round(double x) {
    if (std::isnan(x)) return 0;
    const double f = std::floor(x);
    const double r = (x - f >= 0.5) ? f + 1.0 : f;
    if (r >= 9223372036854775808.0) return std::numeric_limits<std::int64_t>::max();
    if (r <= -9223372036854775808.0) return std::numeric_limits<std::int64_t>::min();
    return static_cast<std::int64_t>(r);
}

// Java `(int) longValue`: keeps the low 32 bits (two's complement wrap).
inline std::int32_t wrapToInt(std::int64_t v) {
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(static_cast<std::uint64_t>(v)));
}

// Java unary minus on an int (wraps instead of being undefined behaviour).
inline std::int32_t negate(std::int32_t v) {
    return static_cast<std::int32_t>(0u - static_cast<std::uint32_t>(v));
}

inline std::uint64_t doubleToRawLongBits(double d) {
    std::uint64_t u;
    std::memcpy(&u, &d, sizeof u);
    return u;
}

// Java `Double.doubleToLongBits`: like the raw version but NaNs are canonical.
inline std::uint64_t doubleToLongBits(double d) {
    if (std::isnan(d)) return 0x7ff8000000000000ULL;
    return doubleToRawLongBits(d);
}

inline double longBitsToDouble(std::uint64_t u) {
    double d;
    std::memcpy(&d, &u, sizeof d);
    return d;
}

}  // namespace camel::jcompat
