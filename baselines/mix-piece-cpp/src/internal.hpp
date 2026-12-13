#pragma once
// Pieces shared by Sim-Piece and Mix-Piece: Java-compatible numeric helpers, the segment type
// (SimPieceSegment and MixPieceSegment are identical in the Java code), the angle-based
// segment construction and the reconstruction of points from segments.
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "xkitsios/point.hpp"

namespace xkitsios {
namespace detail {

// ---- Java numeric semantics --------------------------------------------------------------
inline int32_t d2i(double v) {  // (int) v
    if (std::isnan(v)) return 0;
    if (v >= 2147483647.0) return INT32_MAX;
    if (v <= -2147483648.0) return INT32_MIN;
    return static_cast<int32_t>(v);
}
inline int64_t d2l(double v) {  // (long) v
    if (std::isnan(v)) return 0;
    if (v >= 9223372036854775807.0) return INT64_MAX;
    if (v <= -9223372036854775808.0) return INT64_MIN;
    return static_cast<int64_t>(v);
}
inline int64_t javaRound(double v) { return d2l(std::floor(v + 0.5)); }  // Math.round (ties up)
inline int32_t l2i(int64_t v) { return static_cast<int32_t>(static_cast<uint32_t>(v)); }  // (int) long

// ---- Segment -----------------------------------------------------------------------------
struct Segment {
    int64_t initTimestamp;
    double aMin, aMax, a, b;

    Segment(int64_t t, double a_, double b_) : Segment(t, a_, a_, b_) {}
    Segment(int64_t t, double aMin_, double aMax_, double b_)
        : initTimestamp(t), aMin(aMin_), aMax(aMax_), a((aMin_ + aMax_) / 2), b(b_) {}
};

// ---- Input validation (the Java code silently misbehaves on these) ----------------------------
inline void validateInput(const std::vector<Point>& pts, double error) {
    if (pts.empty()) throw std::invalid_argument("empty time series");
    if (!(error > 0) || !std::isfinite(error)) throw std::invalid_argument("error must be positive and finite");
    int64_t prev = -1;
    double maxAbs = 0;
    for (const Point& p : pts) {
        if (p.timestamp < 0 || p.timestamp > INT32_MAX)
            throw std::invalid_argument("timestamps must be in [0, 2^31-1]");
        if (p.timestamp <= prev) throw std::invalid_argument("timestamps must be strictly increasing");
        if (!std::isfinite(p.value)) throw std::invalid_argument("values must be finite");
        maxAbs = std::max(maxAbs, std::fabs(p.value));
        prev = p.timestamp;
    }
    // Note: if max|value| / error exceeds ~1e9 the 32-bit quantized offsets overflow (as in the Java
    // code) and the reconstruction error bound no longer holds; callers can detect that by checking.
    (void)maxAbs;
}

// ---- Segment construction (SimPiece/MixPiece.createSegment) ---------------------------------
// b is the already-quantized starting value. Returns the index of the first point not covered.
inline size_t createSegment(size_t startIdx, const std::vector<Point>& points, double epsilon, double b,
                            std::vector<Segment>& segments) {
    const int64_t initTimestamp = points[startIdx].timestamp;
    const size_t n = points.size();
    if (startIdx + 1 == n) {
        segments.emplace_back(initTimestamp, -DBL_MAX, DBL_MAX, b);
        return startIdx + 1;
    }
    const double dt1 = static_cast<double>(points[startIdx + 1].timestamp - initTimestamp);
    double aMax = ((points[startIdx + 1].value + epsilon) - b) / dt1;
    double aMin = ((points[startIdx + 1].value - epsilon) - b) / dt1;
    if (startIdx + 2 == n) {
        segments.emplace_back(initTimestamp, aMin, aMax, b);
        return startIdx + 2;
    }

    for (size_t idx = startIdx + 2; idx < n; idx++) {
        const double upValue = points[idx].value + epsilon;
        const double downValue = points[idx].value - epsilon;
        const double dt = static_cast<double>(points[idx].timestamp - initTimestamp);

        const double upLim = aMax * dt + b;
        const double downLim = aMin * dt + b;
        if (downValue > upLim || upValue < downLim) {
            segments.emplace_back(initTimestamp, aMin, aMax, b);
            return idx;
        }
        if (upValue < upLim) aMax = std::max((upValue - b) / dt, aMin);
        if (downValue > downLim) aMin = std::min((downValue - b) / dt, aMax);
    }
    segments.emplace_back(initTimestamp, aMin, aMax, b);
    return n;
}

// ---- Reconstruction (toPoints) -----------------------------------------------------------
inline std::vector<Point> segmentsToPoints(std::vector<Segment>& segments, int64_t lastTimeStamp) {
    if (segments.empty()) throw std::runtime_error("corrupt input: no segments");
    std::stable_sort(segments.begin(), segments.end(),
                     [](const Segment& x, const Segment& y) { return x.initTimestamp < y.initTimestamp; });
    int64_t cur = segments.front().initTimestamp;
    std::vector<Point> points;
    if (lastTimeStamp >= cur) points.reserve(static_cast<size_t>(lastTimeStamp - cur + 1));

    for (size_t i = 0; i + 1 < segments.size(); i++) {
        const Segment& s = segments[i];
        while (cur < segments[i + 1].initTimestamp) {
            points.emplace_back(cur, s.a * static_cast<double>(cur - s.initTimestamp) + s.b);
            cur++;
        }
    }
    const Segment& last = segments.back();
    while (cur <= lastTimeStamp) {
        points.emplace_back(cur, last.a * static_cast<double>(cur - last.initTimestamp) + last.b);
        cur++;
    }
    return points;
}

}  // namespace detail
}  // namespace xkitsios
