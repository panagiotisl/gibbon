#include "xkitsios/sim_piece.hpp"

#include <algorithm>
#include <chrono>
#include <cfloat>
#include <cmath>
#include <limits>
#include <map>

#include "byte_io.hpp"
#include "internal.hpp"
#include "zstd_codec.hpp"

namespace xkitsios {
namespace {

using detail::ByteReader;
using detail::ByteWriter;
using detail::Segment;

double quantization(double value, double epsilon) {
    return static_cast<double>(detail::javaRound(value / epsilon)) * epsilon;
}

std::vector<Segment> buildSegments(const std::vector<Point>& points, double epsilon) {
    std::vector<Segment> segments;
    size_t currentIdx = 0;
    while (currentIdx < points.size()) {
        double b = quantization(points[currentIdx].value, epsilon);
        currentIdx = detail::createSegment(currentIdx, points, epsilon, b, segments);
    }
    return segments;
}

// Merges segments that share the same quantized b and have overlapping slope ranges.
std::vector<Segment> mergePerB(std::vector<Segment>& segments) {
    double aMinTemp = -DBL_MAX;
    double aMaxTemp = DBL_MAX;
    double b = std::numeric_limits<double>::quiet_NaN();
    std::vector<int64_t> timestamps;
    std::vector<Segment> merged;
    merged.reserve(segments.size());

    auto flush = [&]() {
        if (timestamps.size() == 1)
            merged.emplace_back(timestamps[0], aMinTemp, aMaxTemp, b);
        else
            for (int64_t t : timestamps) merged.emplace_back(t, aMinTemp, aMaxTemp, b);
    };

    std::stable_sort(segments.begin(), segments.end(), [](const Segment& x, const Segment& y) {
        if (x.b != y.b) return x.b < y.b;
        return x.a < y.a;
    });
    for (size_t i = 0; i < segments.size(); i++) {
        const Segment& s = segments[i];
        if (b != s.b) {  // also true for the very first segment (b is NaN)
            flush();
            timestamps.clear();
            timestamps.push_back(s.initTimestamp);
            aMinTemp = s.aMin;
            aMaxTemp = s.aMax;
            b = s.b;
            continue;
        }
        if (s.aMin <= aMaxTemp && s.aMax >= aMinTemp) {
            timestamps.push_back(s.initTimestamp);
            aMinTemp = std::max(aMinTemp, s.aMin);
            aMaxTemp = std::min(aMaxTemp, s.aMax);
        } else {
            if (timestamps.size() == 1)
                merged.push_back(segments[i - 1]);
            else
                flush();
            timestamps.clear();
            timestamps.push_back(s.initTimestamp);
            aMinTemp = s.aMin;
            aMaxTemp = s.aMax;
        }
    }
    if (!timestamps.empty()) flush();
    return merged;
}

void writePerBSegments(const std::vector<Segment>& segments, double epsilon, ByteWriter& out) {
    // b -> (a -> timestamps)
    std::map<int32_t, std::map<double, std::vector<int64_t>>> input;
    for (const Segment& s : segments) {
        int32_t b = detail::l2i(detail::javaRound(s.b / epsilon));
        input[b][s.a].push_back(s.initTimestamp);
    }

    out.writeVarByte(static_cast<int32_t>(input.size()));
    if (input.empty()) return;
    int64_t previousB = input.begin()->first;
    out.writeVarByte(static_cast<int32_t>(previousB));
    for (auto& [bKey, aMap] : input) {
        out.writeVarByte(static_cast<int32_t>(bKey - previousB));
        previousB = bKey;
        out.writeVarByte(static_cast<int32_t>(aMap.size()));
        for (auto& [a, timestamps] : aMap) {
            out.writeFloat(static_cast<float>(a));
            std::sort(timestamps.begin(), timestamps.end());
            out.writeVarByte(static_cast<int32_t>(timestamps.size()));
            int64_t previousTS = 0;
            for (int64_t t : timestamps) {
                out.writeVarByte(static_cast<int32_t>(t - previousTS));
                previousTS = t;
            }
        }
    }
}

std::vector<Segment> readPerBSegments(ByteReader& in, double epsilon) {
    std::vector<Segment> segments;
    int32_t numB = in.readVarByte();
    if (numB == 0) return segments;
    int64_t previousB = in.readVarByte();
    for (int32_t i = 0; i < numB; i++) {
        int32_t b = static_cast<int32_t>(in.readVarByte() + previousB);
        previousB = b;
        int32_t numA = in.readVarByte();
        for (int32_t j = 0; j < numA; j++) {
            float a = in.readFloat();
            int32_t numTimestamps = in.readVarByte();
            int64_t timestamp = 0;
            for (int32_t k = 0; k < numTimestamps; k++) {
                timestamp += in.readVarByte();
                segments.emplace_back(timestamp, static_cast<double>(a),
                                      static_cast<double>(static_cast<float>(b * epsilon)));
            }
        }
    }
    return segments;
}

}  // namespace

std::vector<uint8_t> SimPiece::compress(const std::vector<Point>& points, double error, CompressTimings* timings) {
    using Clock = std::chrono::steady_clock;
    detail::validateInput(points, error);
    const double epsilon = error;
    const int64_t lastTimeStamp = points.back().timestamp;

    const auto t0 = Clock::now();
    std::vector<Segment> raw = buildSegments(points, epsilon);
    const auto t1 = Clock::now();
    std::vector<Segment> segments = mergePerB(raw);
    const auto t2 = Clock::now();

    ByteWriter out;
    out.writeFloat(static_cast<float>(epsilon));
    writePerBSegments(segments, epsilon, out);
    out.writeVarByte(static_cast<int32_t>(lastTimeStamp));
    std::vector<uint8_t> result = detail::zstdCompress(out.bytes());
    if (timings) {
        const auto t3 = Clock::now();
        timings->segmentation = std::chrono::duration<double>(t1 - t0).count();
        timings->grouping = std::chrono::duration<double>(t2 - t1).count();
        timings->encoding = std::chrono::duration<double>(t3 - t2).count();
    }
    return result;
}

std::vector<Point> SimPiece::decompress(const std::vector<uint8_t>& binary) {
    std::vector<uint8_t> raw = detail::zstdDecompress(binary);
    ByteReader in(raw);

    const double epsilon = static_cast<double>(in.readFloat());
    std::vector<Segment> segments = readPerBSegments(in, epsilon);
    const int64_t lastTimeStamp = in.readVarByte();
    return detail::segmentsToPoints(segments, lastTimeStamp);
}

}  // namespace xkitsios
