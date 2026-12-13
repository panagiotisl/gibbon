#pragma once
#include <cstdint>
#include <vector>

#include "xkitsios/compress_timings.hpp"
#include "xkitsios/point.hpp"

namespace xkitsios {

/// Mix-Piece: lossy time-series compression with a maximum absolute error bound.
/// Same input requirements and output shape as SimPiece.
class MixPiece {
public:
    /// If `timings` is non-null it receives the time spent in each phase of this call.
    static std::vector<uint8_t> compress(const std::vector<Point>& points, double error,
                                         CompressTimings* timings = nullptr);
    static std::vector<Point> decompress(const std::vector<uint8_t>& binary);
};

}  // namespace xkitsios
