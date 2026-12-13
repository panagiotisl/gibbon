#pragma once
// Port of util/TimeSeriesReader + util/TimeSeries, reading gzip-compressed CSV via zlib.
//
// Accepted layouts (one point per line, delimiter configurable):
//   timestamp,value[,ignored...]   -> column 0 is the timestamp, column 1 the value
//   value                          -> single column, the timestamp is the line index
// A non-numeric first line is treated as a header and skipped.
//
// The compressors need strictly increasing integer timestamps in [0, 2^31-1]. If the file's
// timestamps do not satisfy that, they are replaced by 0..n-1 and `reindexed` is set.
#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "xkitsios/point.hpp"

struct TimeSeries {
    std::vector<xkitsios::Point> data;
    double min = 0, max = 0;
    bool reindexed = false;

    double range() const { return max - min; }
};

namespace detail {

inline std::string readGzip(const std::string& path) {
    gzFile f = gzopen(path.c_str(), "rb");
    if (!f) throw std::runtime_error("cannot open " + path);
    gzbuffer(f, 1 << 18);
    std::string out;
    char chunk[1 << 16];
    int n;
    while ((n = gzread(f, chunk, sizeof chunk)) > 0) out.append(chunk, static_cast<size_t>(n));
    int errnum = 0;
    const char* msg = gzerror(f, &errnum);
    std::string err = (errnum != Z_OK && errnum != Z_STREAM_END && msg) ? msg : "";
    gzclose(f);
    if (n < 0 || !err.empty()) throw std::runtime_error("gzip read error in " + path + (err.empty() ? "" : ": " + err));
    return out;
}

// Parses a double occupying [begin, end) of a NUL-terminated buffer; end must point at a delimiter,
// whitespace or the terminator.
inline bool parseDouble(char* begin, char* end, double& out) {
    char saved = *end;
    *end = '\0';
    char* stop = nullptr;
    out = std::strtod(begin, &stop);
    bool ok = stop != begin;
    while (ok && *stop == ' ') stop++;
    ok = ok && stop == end;
    *end = saved;
    return ok;
}

}  // namespace detail

inline TimeSeries readTimeSeries(const std::string& path, char delimiter = ',') {
    std::string buf = detail::readGzip(path);
    TimeSeries ts;
    std::vector<double> rawTs;
    bool allIntegral = true;
    bool sawData = false;
    size_t lineNo = 0;

    char* p = buf.data();
    char* const bufEnd = buf.data() + buf.size();
    while (p < bufEnd) {
        char* le = static_cast<char*>(std::memchr(p, '\n', static_cast<size_t>(bufEnd - p)));
        if (!le) le = bufEnd;
        char* next = le + 1;
        lineNo++;
        char* e = le;
        if (e > p && e[-1] == '\r') e--;
        if (e == p) {  // empty line
            p = next;
            continue;
        }

        char* d = static_cast<char*>(std::memchr(p, delimiter, static_cast<size_t>(e - p)));
        double t = 0, v = 0;
        bool ok;
        if (!d) {
            ok = detail::parseDouble(p, e, v);
            t = static_cast<double>(rawTs.size());
        } else {
            char* d2 = static_cast<char*>(std::memchr(d + 1, delimiter, static_cast<size_t>(e - d - 1)));
            ok = detail::parseDouble(p, d, t) && detail::parseDouble(d + 1, d2 ? d2 : e, v);
        }
        if (!ok) {
            if (!sawData) {  // header line
                p = next;
                continue;
            }
            throw std::runtime_error(path + ": cannot parse line " + std::to_string(lineNo));
        }
        if (!std::isfinite(v)) throw std::runtime_error(path + ": non-finite value on line " + std::to_string(lineNo));
        sawData = true;
        if (t != std::floor(t)) allIntegral = false;
        rawTs.push_back(t);
        ts.data.emplace_back(0, v);
        p = next;
    }
    if (ts.data.empty()) throw std::runtime_error(path + ": no data");

    bool valid = allIntegral;
    for (size_t i = 0; valid && i < rawTs.size(); i++) {
        if (rawTs[i] < 0 || rawTs[i] > 2147483647.0) valid = false;
        else if (i > 0 && rawTs[i] <= rawTs[i - 1]) valid = false;
    }
    ts.reindexed = !valid;
    ts.min = ts.max = ts.data[0].value;
    for (size_t i = 0; i < ts.data.size(); i++) {
        ts.data[i].timestamp = valid ? static_cast<int64_t>(rawTs[i]) : static_cast<int64_t>(i);
        ts.min = std::min(ts.min, ts.data[i].value);
        ts.max = std::max(ts.max, ts.data[i].value);
    }
    return ts;
}
