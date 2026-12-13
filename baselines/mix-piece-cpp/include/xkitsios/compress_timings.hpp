#pragma once

namespace xkitsios {

/// Optional per-call breakdown of compress() (seconds). Pass a pointer to compress() to fill it.
///   segmentation  phase 1: building the PLA segments from the points
///   grouping      phase 2: merging/grouping segments that share b and overlapping slope ranges
///                 (Sim-Piece: merge per b; Mix-Piece: merge per b + merge across b)
///   encoding      phase 3: serialising the groups and Zstandard
struct CompressTimings {
    double segmentation = 0;
    double grouping = 0;
    double encoding = 0;
};

}  // namespace xkitsios
