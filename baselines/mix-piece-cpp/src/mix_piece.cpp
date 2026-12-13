#include "xkitsios/mix_piece.hpp"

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

// State of one compress()/decompress() call (static fields in the Java version).
struct State {
    double epsilon = 0;
    int32_t globalMinB = 0;  // the Java static is never reset; it starts at 0 for every call here
    int64_t lastTimeStamp = 0;
    std::vector<Segment> perB, perA, rest;
};

enum class Quant { Ceil, Floor };

double quantization(double value, double epsilon, Quant mode) {
    if (mode == Quant::Ceil) return static_cast<double>(detail::d2i(std::ceil(value / epsilon))) * epsilon;
    return static_cast<double>(detail::d2i(std::floor(value / epsilon))) * epsilon;
}

std::vector<Segment> buildSegments(const std::vector<Point>& points, State& st) {
    std::vector<Segment> segments;
    size_t currentIdx = 0;
    while (currentIdx < points.size()) {
        // Build one segment with ceil-quantized b and one with floor-quantized b, keep the longer.
        const double bCeil = quantization(points[currentIdx].value, st.epsilon, Quant::Ceil);
        const double bFloor = quantization(points[currentIdx].value, st.epsilon, Quant::Floor);
        size_t currentCeilIdx = detail::createSegment(currentIdx, points, st.epsilon, bCeil, segments);
        size_t currentFloorIdx = detail::createSegment(currentIdx, points, st.epsilon, bFloor, segments);
        if (currentCeilIdx > currentFloorIdx) {
            segments.pop_back();  // drop floor
            currentIdx = currentCeilIdx;
        } else if (currentCeilIdx < currentFloorIdx) {
            segments.erase(segments.end() - 2);  // drop ceil
            currentIdx = currentFloorIdx;
        } else {
            const double firstValue = points[currentIdx].value;
            if (static_cast<double>(detail::javaRound(firstValue / st.epsilon)) ==
                std::ceil(firstValue / st.epsilon))
                segments.pop_back();
            else
                segments.erase(segments.end() - 2);
            currentIdx = currentFloorIdx;
        }
        st.globalMinB = detail::d2i(std::min(static_cast<double>(st.globalMinB), segments.back().b / st.epsilon));
    }
    return segments;
}

void mergePerB(std::vector<Segment>& segments, std::vector<Segment>& merged, std::vector<Segment>& unmerged) {
    double aMinTemp = -DBL_MAX;
    double aMaxTemp = DBL_MAX;
    double b = std::numeric_limits<double>::quiet_NaN();
    std::vector<int64_t> timestamps;

    auto flush = [&]() {
        if (timestamps.size() == 1)
            unmerged.emplace_back(timestamps[0], aMinTemp, aMaxTemp, b);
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
                unmerged.push_back(segments[i - 1]);
            else
                flush();
            timestamps.clear();
            timestamps.push_back(s.initTimestamp);
            aMinTemp = s.aMin;
            aMaxTemp = s.aMax;
        }
    }
    if (!timestamps.empty()) flush();
}

// Merges the leftovers of mergePerB across different b values, by slope range only.
void mergeAll(std::vector<Segment>& segments, std::vector<Segment>& merged, std::vector<Segment>& unmerged) {
    double aMinTemp = -DBL_MAX;
    double aMaxTemp = DBL_MAX;
    std::vector<double> bValues;
    std::vector<int64_t> timestamps;

    auto flush = [&]() {
        if (timestamps.size() == 1)
            unmerged.emplace_back(timestamps[0], aMinTemp, aMaxTemp, bValues[0]);
        else
            for (size_t j = 0; j < timestamps.size(); j++)
                merged.emplace_back(timestamps[j], aMinTemp, aMaxTemp, bValues[j]);
    };

    std::stable_sort(segments.begin(), segments.end(),
                     [](const Segment& x, const Segment& y) { return x.aMin < y.aMin; });
    for (size_t i = 0; i < segments.size(); i++) {
        const Segment& s = segments[i];
        if (s.aMin <= aMaxTemp && s.aMax >= aMinTemp) {
            timestamps.push_back(s.initTimestamp);
            aMinTemp = std::max(aMinTemp, s.aMin);
            aMaxTemp = std::min(aMaxTemp, s.aMax);
            bValues.push_back(s.b);
        } else {
            if (timestamps.size() == 1)
                unmerged.push_back(segments[i - 1]);
            else
                flush();
            timestamps.clear();
            timestamps.push_back(s.initTimestamp);
            aMinTemp = s.aMin;
            aMaxTemp = s.aMax;
            bValues.clear();
            bValues.push_back(s.b);
        }
    }
    if (!timestamps.empty()) flush();
}

void merge(std::vector<Segment>& segments, State& st) {
    std::vector<Segment> temp;
    mergePerB(segments, st.perB, temp);
    if (!temp.empty()) mergeAll(temp, st.perA, st.rest);
}

int64_t bIndex(const Segment& s, const State& st) { return detail::javaRound(s.b / st.epsilon) - st.globalMinB; }

void writePerBSegments(const std::vector<Segment>& segments, const State& st, ByteWriter& out) {
    std::map<int32_t, std::map<double, std::vector<int64_t>>> input;
    for (const Segment& s : segments) {
        int32_t b = detail::l2i(detail::javaRound(s.b / st.epsilon));
        input[b][s.a].push_back(s.initTimestamp);
    }

    out.writeVarByte(static_cast<int32_t>(input.size()));
    if (input.empty()) return;
    int64_t previousB = static_cast<int64_t>(input.begin()->first) - st.globalMinB;
    out.writeVarByte(static_cast<int32_t>(previousB));
    for (auto& [bKey, aMap] : input) {
        out.writeVarByte(static_cast<int32_t>(bKey - st.globalMinB - previousB));
        previousB = static_cast<int64_t>(bKey) - st.globalMinB;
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

void writePerASegments(const std::vector<Segment>& segments, const State& st, ByteWriter& out) {
    std::map<double, std::vector<Segment>> input;
    for (const Segment& s : segments) input[s.a].push_back(s);

    out.writeVarByte(static_cast<int32_t>(input.size()));
    for (auto& [a, group] : input) {
        out.writeFloat(static_cast<float>(a));
        out.writeVarByte(static_cast<int32_t>(group.size()));
        std::stable_sort(group.begin(), group.end(), [](const Segment& x, const Segment& y) { return x.b < y.b; });
        int64_t previousB = bIndex(group[0], st);
        out.writeVarByte(static_cast<int32_t>(previousB));
        for (const Segment& s : group) {
            out.writeVarByte(static_cast<int32_t>(bIndex(s, st) - previousB));
            previousB = bIndex(s, st);
            out.writeUInt(s.initTimestamp);
        }
    }
}

void writeRestSegments(std::vector<Segment>& segments, const State& st, ByteWriter& out) {
    out.writeVarByte(static_cast<int32_t>(segments.size()));
    if (segments.empty()) return;
    std::stable_sort(segments.begin(), segments.end(), [](const Segment& x, const Segment& y) { return x.b < y.b; });
    int64_t previousB = bIndex(segments[0], st);
    out.writeVarByte(static_cast<int32_t>(previousB));
    for (const Segment& s : segments) {
        out.writeVarByte(static_cast<int32_t>(bIndex(s, st) - previousB));
        previousB = bIndex(s, st);
        out.writeFloat(static_cast<float>(s.a));
        out.writeUInt(s.initTimestamp);
    }
}

double decodeB(int64_t b, double epsilon) { return static_cast<double>(static_cast<float>(b * epsilon)); }

std::vector<Segment> readPerBSegments(ByteReader& in, const State& st) {
    std::vector<Segment> segments;
    int32_t numB = in.readVarByte();
    if (numB == 0) return segments;
    int64_t previousB = in.readVarByte();
    for (int32_t i = 0; i < numB; i++) {
        int32_t b = static_cast<int32_t>(in.readVarByte() + st.globalMinB + previousB);
        previousB = static_cast<int64_t>(b) - st.globalMinB;
        int32_t numA = in.readVarByte();
        for (int32_t j = 0; j < numA; j++) {
            float a = in.readFloat();
            int32_t numTimestamps = in.readVarByte();
            int64_t timestamp = 0;
            for (int32_t k = 0; k < numTimestamps; k++) {
                timestamp += in.readVarByte();
                segments.emplace_back(timestamp, static_cast<double>(a), decodeB(b, st.epsilon));
            }
        }
    }
    return segments;
}

std::vector<Segment> readPerASegments(ByteReader& in, const State& st) {
    std::vector<Segment> segments;
    int32_t numA = in.readVarByte();
    for (int32_t i = 0; i < numA; i++) {
        float a = in.readFloat();
        int32_t numBT = in.readVarByte();
        int64_t previousB = in.readVarByte();
        for (int32_t j = 0; j < numBT; j++) {
            int32_t b = static_cast<int32_t>(in.readVarByte() + st.globalMinB + previousB);
            previousB = static_cast<int64_t>(b) - st.globalMinB;
            int64_t timestamp = in.readUInt();
            segments.emplace_back(timestamp, static_cast<double>(a), decodeB(b, st.epsilon));
        }
    }
    return segments;
}

std::vector<Segment> readUnmerged(ByteReader& in, const State& st) {
    std::vector<Segment> segments;
    int32_t num = in.readVarByte();
    if (num == 0) return segments;
    int64_t previousB = in.readVarByte();
    for (int32_t i = 0; i < num; i++) {
        int32_t b = static_cast<int32_t>(in.readVarByte() + st.globalMinB + previousB);
        previousB = static_cast<int64_t>(b) - st.globalMinB;
        float a = in.readFloat();
        int64_t timestamp = in.readUInt();
        segments.emplace_back(timestamp, static_cast<double>(a), decodeB(b, st.epsilon));
    }
    return segments;
}

}  // namespace

std::vector<uint8_t> MixPiece::compress(const std::vector<Point>& points, double error, CompressTimings* timings) {
    using Clock = std::chrono::steady_clock;
    detail::validateInput(points, error);
    State st;
    st.epsilon = error;
    st.lastTimeStamp = points.back().timestamp;

    const auto t0 = Clock::now();
    std::vector<Segment> raw = buildSegments(points, st);
    const auto t1 = Clock::now();
    merge(raw, st);
    const auto t2 = Clock::now();

    ByteWriter out;
    out.writeFloat(static_cast<float>(st.epsilon));
    out.writeVarByte(st.globalMinB);
    writePerBSegments(st.perB, st, out);
    writePerASegments(st.perA, st, out);
    writeRestSegments(st.rest, st, out);
    out.writeVarByte(static_cast<int32_t>(st.lastTimeStamp));
    std::vector<uint8_t> result = detail::zstdCompress(out.bytes());
    if (timings) {
        const auto t3 = Clock::now();
        timings->segmentation = std::chrono::duration<double>(t1 - t0).count();
        timings->grouping = std::chrono::duration<double>(t2 - t1).count();
        timings->encoding = std::chrono::duration<double>(t3 - t2).count();
    }
    return result;
}

std::vector<Point> MixPiece::decompress(const std::vector<uint8_t>& binary) {
    std::vector<uint8_t> raw = detail::zstdDecompress(binary);
    ByteReader in(raw);

    State st;
    st.epsilon = static_cast<double>(in.readFloat());
    st.globalMinB = in.readVarByte();
    st.perB = readPerBSegments(in, st);
    st.perA = readPerASegments(in, st);
    st.rest = readUnmerged(in, st);
    st.lastTimeStamp = in.readVarByte();

    std::vector<Segment> segments;
    segments.reserve(st.perB.size() + st.perA.size() + st.rest.size());
    segments.insert(segments.end(), st.perB.begin(), st.perB.end());
    segments.insert(segments.end(), st.perA.begin(), st.perA.end());
    segments.insert(segments.end(), st.rest.begin(), st.rest.end());
    return detail::segmentsToPoints(segments, st.lastTimeStamp);
}

}  // namespace xkitsios
