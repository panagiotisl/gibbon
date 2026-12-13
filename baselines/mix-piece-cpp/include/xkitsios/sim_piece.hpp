#pragma once
#include <cstdint>
#include <vector>

#include "xkitsios/compress_timings.hpp"
#include "xkitsios/point.hpp"

namespace xkitsios {

/// Sim-Piece: lossy time-series compression with a maximum absolute error bound.
///
/// Requirements on the input (violations throw std::invalid_argument):
///   * non-empty, strictly increasing timestamps in [0, 2^31 - 1]
///   * finite values (if max|value| / error exceeds ~1e9 the 32-bit offsets overflow and the bound is lost)
/// The decompressed series contains one point for every integer timestamp between the
/// first and the last one (as in the Java implementation).
class SimPiece {
public:
    /// If `timings` is non-null it receives the time spent in each phase of this call.
    static std::vector<uint8_t> compress(const std::vector<Point>& points, double error,
                                         CompressTimings* timings = nullptr);
    static std::vector<Point> decompress(const std::vector<uint8_t>& binary);
};

}  // namespace xkitsios
