// Port of algorithms.DeXOR.DeXORTools. Java numeric semantics (Math.round, saturating
// (long) casts, Double.toString) are reproduced so that the bit stream is identical.
#pragma once
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

namespace dexor {
namespace tools {

// Thrown when a power of ten outside the lookup table is requested (the Java version
// would raise ArrayIndexOutOfBounds). The encoder turns it into the exception path.
struct PowerOutOfRange {};

constexpr double equal_eps = 1e-23;
constexpr double integer_eps = 1e-6;
constexpr int off = 23;

inline const int* costTable() {
    static const int cost[] = {0, 4, 7, 10, 14, 17, 20, 24, 27, 30, 34, 37,
                               40, 44, 47, 50, 54, 57, 60, 64, 67, 70, 74, 77};
    return cost;
}

inline double getP10(int pow) {
    static const double P10[] = {
        1e-23, 1e-22, 1e-21, 1e-20, 1e-19, 1e-18, 1e-17, 1e-16, 1e-15, 1e-14, 1e-13, 1e-12,
        1e-11, 1e-10, 1e-9,  1e-8,  1e-7,  1e-6,  1e-5,  1e-4,  1e-3,  1e-2,  1e-1,  1,
        1e1,   1e2,   1e3,   1e4,   1e5,   1e6,   1e7,   1e8,   1e9,   1e10,  1e11,  1e12,
        1e13,  1e14,  1e15,  1e16,  1e17,  1e18,  1e19,  1e20,  1e21,  1e22,  1e23,  1e24, 1e25};
    int idx = pow + off;
    if (idx < 0 || idx >= 49) throw PowerOutOfRange{};
    return P10[idx];
}

inline int getP2(int pow) { return 1 << pow; }  // Java table: 2^0 .. 2^11

// Java (long) cast of a double: NaN -> 0, saturating.
inline int64_t d2l(double v) {
    if (std::isnan(v)) return 0;
    if (v >= 9223372036854775807.0) return std::numeric_limits<int64_t>::max();
    if (v <= -9223372036854775808.0) return std::numeric_limits<int64_t>::min();
    return static_cast<int64_t>(v);
}

// Java Math.round(double): floor(x + 1/2) computed exactly, saturating.
inline int64_t javaRound(double x) {
    if (std::isnan(x)) return 0;
    double f = std::floor(x);
    if (x - f >= 0.5) f += 1.0;
    return d2l(f);
}

inline int comp(double a, double b, double eps) {
    double delta = a - b;
    if (delta >= eps) return 1;
    if (delta <= -eps) return -1;
    return 0;
}

inline int comp(double a, double b) {
    double delta = a - b;
    if (delta > equal_eps) return 1;
    if (delta < -equal_eps) return -1;
    return 0;
}

inline bool isInt(double value) {
    return comp(value, static_cast<double>(javaRound(value)), equal_eps) == 0;
}

inline bool isInt(double value, double eps) {
    return comp(value, static_cast<double>(javaRound(value)), eps) == 0;
}

inline bool isEnd(double value, int end) {
    double alpha = value / getP10(end);
    double beta = value / getP10(end - 1);
    return isInt(alpha) && !isInt(beta);
}

// Number of characters after the '.' in Java's Double.toString(value), negated.
// (Java: index - (s.length() - 1), and Double.toString always contains a '.' for finite values.)
// Java prints 1e-3 <= |v| < 1e7 in plain notation ("123.45", "100.0") and everything else as
// "d.dddE<exp>"; the shortest round-trip digits come from std::to_chars.
inline int javaToStringFracLen(double value) {
    char tmp[48];
    auto r = std::to_chars(tmp, tmp + sizeof(tmp), value, std::chars_format::scientific);
    const char* e = tmp;  // "-1.2345e-05" / "5e+00"
    while (e < r.ptr && *e != 'e') ++e;
    int ndig = 0;  // significant digits
    for (const char* c = tmp; c < e; ++c)
        if (*c >= '0' && *c <= '9') ++ndig;
    const char* q = e + 1;
    bool neg = false;
    if (q < r.ptr && (*q == '-' || *q == '+')) { neg = (*q == '-'); ++q; }
    int exp10 = 0;
    for (; q < r.ptr; ++q) exp10 = exp10 * 10 + (*q - '0');
    if (neg) exp10 = -exp10;

    double a = std::fabs(value);
    int after;
    if (a >= 1e-3 && a < 1e7) {
        if (exp10 >= 0) {
            int intLen = exp10 + 1;
            after = ndig > intLen ? ndig - intLen : 1;  // "100.0" -> 1
        } else {
            after = (-exp10 - 1) + ndig;  // "0.00123"
        }
    } else {
        int absE = exp10 < 0 ? -exp10 : exp10;
        int elen = (exp10 < 0 ? 1 : 0) + (absE >= 100 ? 3 : absE >= 10 ? 2 : 1);
        int frac = ndig > 1 ? ndig - 1 : 1;
        after = frac + 1 + elen;  // digits after '.', 'E', exponent
    }
    return -after;
}

inline int getEnd_HP(double value, int last_end) {
    if (isEnd(value, last_end)) return last_end;
    return javaToStringFracLen(value);
}

inline int getEnd(double value, int last_end) {
    if (comp(value, 0, equal_eps) == 0) return 0;
    if (last_end < -12) return getEnd_HP(value, last_end);
    int q = last_end;
    double vq = value / getP10(q);
    if (isInt(vq, integer_eps)) {
        vq = value / getP10(q + 1);
        while (isInt(vq, integer_eps)) {
            q++;
            vq = value / getP10(q + 1);
        }
        return q;
    } else {
        q--;
        vq = value / getP10(q);
        while (!isInt(vq, integer_eps)) {
            q--;
            vq = value / getP10(q);
        }
        return q;
    }
}

inline int decimalBits(int dp) { return costTable()[dp]; }

inline int64_t truncate(double value) {
    if (isInt(value)) return javaRound(value);
    if (value > equal_eps) return d2l(std::floor(value + integer_eps));  // rounding error
    if (value < -equal_eps) return d2l(std::ceil(value - integer_eps));
    return 0;
}

inline uint64_t doubleToBits(double d) {
    uint64_t u;
    std::memcpy(&u, &d, sizeof(u));
    return u;
}
inline double bitsToDouble(uint64_t u) {
    double d;
    std::memcpy(&d, &u, sizeof(d));
    return d;
}

// Bits st..ed (1-based, 1 = MSB) of v.
inline uint64_t segment(uint64_t v, int st, int ed) {
    int len = ed - st + 1;
    uint64_t mask = (uint64_t(1) << len) - 1;
    return (v >> (64 - ed)) & mask;
}

}  // namespace tools
}  // namespace dexor
