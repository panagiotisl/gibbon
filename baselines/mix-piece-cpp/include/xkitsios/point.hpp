#pragma once
#include <cstdint>

namespace xkitsios {

/// A time-series point (port of io.github.xkitsios.Point).
struct Point {
    int64_t timestamp = 0;
    double value = 0.0;

    Point() = default;
    Point(int64_t t, double v) : timestamp(t), value(v) {}
};

}  // namespace xkitsios
