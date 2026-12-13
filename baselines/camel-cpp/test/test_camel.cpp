// Single test/benchmark executable: measures the Camel (double precision)
// compression ratio over a list of files and verifies the round trip.
//
//   test_camel [options] FILE...
//   test_camel [options] --list files.txt
//
// Each file holds one floating-point value per line; gzip-compressed files
// (.csv.gz, .gz) are read transparently when built with zlib (CAMEL_HAVE_ZLIB). Following the original
// Java test, values are processed in blocks (default 1000); a trailing
// partial block is ignored and the ratio is averaged over all blocks.
//
// Output (CSV): file, compression ratio, compression throughput (MB/s),
// decompression throughput (MB/s), RMSE.
//   ratio      = compressed bits / (64 * number of values)   (smaller is better)
//   throughput = uncompressed bytes (8 per value) / 1e6 / seconds spent *only* inside the
//                compressor / decompressor calls (file reading, parsing and verification
//                are not timed)
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "camel/camel_compressor.hpp"
#include "camel/camel_decompressor.hpp"

#ifdef CAMEL_HAVE_ZLIB
#include <zlib.h>
#endif

namespace {

struct Options {
    std::vector<std::string> files;
    std::size_t blockSize = 1000;
    int decimals = 3;
    bool strict = false;
    bool javaSize = false;  // report the size tracked by Java's getSize() instead of real size
};

struct FileResult {
    std::string name;
    std::size_t values = 0;
    std::size_t blocks = 0;
    std::size_t skippedLines = 0;
    double trueBits = 0;     // real encoded size (end bit + byte padding included)
    double trackedBits = 0;  // Java Camel.getSize() accounting
    double sqErrSum = 0;     // sum of squared errors over all values of full blocks
    double compSeconds = 0;  // time spent in compression only
    double compLastSeconds = 0;  // time spent in compression of last element only
    double decSeconds = 0;   // time spent in decompression only
    std::size_t lossy = 0;   // values off by more than half a unit of the last decimal
    bool ok = false;         // at least one block processed
};

void usage(const char* argv0) {
    std::fprintf(stderr,
                 "Usage: %s [--block-size N] [--decimals D] [--strict] [--java-size] [--list FILE] [FILE...]\n"
                 "  --block-size N  values per block (default 1000)\n"
                 "  --decimals D    Camel DECIMAL_MAX_COUNT, 1..4 (default 3)\n"
                 "  --strict        exit with status 1 if any value is not reproduced within\n"
                 "                  0.5 * 10^-D\n"
                 "  --java-size     ratio from the original Camel.getSize() accounting\n"
                 "                  (omits ~1 bit/value) instead of the real encoded size\n"
                 "  --list FILE     text file with one data file path per line ('#' = comment)\n",
                 argv0);
}

bool parseArgs(int argc, char** argv, Options& opt) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&](const char* what) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "missing value for %s\n", what);
                return nullptr;
            }
            return argv[++i];
        };
        if (a == "--block-size") {
            const char* v = next("--block-size");
            if (!v) return false;
            opt.blockSize = static_cast<std::size_t>(std::strtoull(v, nullptr, 10));
            if (opt.blockSize < 2) {
                std::fprintf(stderr, "--block-size must be >= 2\n");
                return false;
            }
        } else if (a == "--decimals") {
            const char* v = next("--decimals");
            if (!v) return false;
            opt.decimals = std::atoi(v);
        } else if (a == "--strict") {
            opt.strict = true;
        } else if (a == "--java-size") {
            opt.javaSize = true;
        } else if (a == "--list") {
            const char* v = next("--list");
            if (!v) return false;
            std::ifstream in(v);
            if (!in) {
                std::fprintf(stderr, "cannot open list file: %s\n", v);
                return false;
            }
            std::string line;
            while (std::getline(in, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ' ||
                                         line.back() == '\t'))
                    line.pop_back();
                std::size_t s = 0;
                while (s < line.size() && (line[s] == ' ' || line[s] == '\t')) ++s;
                line.erase(0, s);
                if (!line.empty() && line[0] != '#') opt.files.push_back(line);
            }
        } else if (a == "-h" || a == "--help") {
            return false;
        } else if (!a.empty() && a[0] == '-' && a.size() > 1) {
            std::fprintf(stderr, "unknown option: %s\n", a.c_str());
            return false;
        } else {
            opt.files.push_back(a);
        }
    }
    return !opt.files.empty();
}

// Parses one line as a double, like Java's Double.parseDouble: surrounding
// whitespace is ignored, anything else that is not a number is rejected.
bool parseDouble(const std::string& line, double& out) {
    const char* b = line.c_str();
    while (*b == ' ' || *b == '\t' || *b == '\r' || *b == '\n') ++b;
    if (*b == '\0') return false;
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(b, &end);
    if (end == b) return false;
    while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n') ++end;
    if (*end != '\0') return false;
    out = v;
    return true;
}

// Calls onLine(line) for every line of the file. Gzip files are decompressed on the fly
// (zlib's gzread also passes plain files through unchanged, so one code path serves both).
template <class F>
bool forEachLine(const std::string& path, F onLine) {
#ifdef CAMEL_HAVE_ZLIB
    gzFile f = gzopen(path.c_str(), "rb");
    if (!f) return false;
    gzbuffer(f, 1 << 20);
    std::vector<char> chunk(1 << 20);
    std::string line;
    int n;
    while ((n = gzread(f, chunk.data(), static_cast<unsigned>(chunk.size()))) > 0) {
        const char* p = chunk.data();
        const char* end = p + n;
        while (p < end) {
            const char* nl = static_cast<const char*>(std::memchr(p, '\n', static_cast<std::size_t>(end - p)));
            if (!nl) {
                line.append(p, end);
                break;
            }
            line.append(p, nl);
            onLine(line);
            line.clear();
            p = nl + 1;
        }
    }
    // n < 0 is a read error; a truncated archive ends with n == 0 but Z_BUF_ERROR.
    int errnum = Z_OK;
    gzerror(f, &errnum);
    const bool readError = n < 0 || (errnum != Z_OK && errnum != Z_STREAM_END);
    if (!readError && !line.empty()) onLine(line);
    gzclose(f);
    if (readError) {
        std::fprintf(stderr, "error: failed to read (corrupt gzip?) %s\n", path.c_str());
        return false;
    }
    return true;
#else
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    if (in.peek() == 0x1f) {  // gzip magic number
        std::fprintf(stderr,
                     "error: %s looks gzip-compressed but this build has no zlib "
                     "(rebuild with zlib / -DCAMEL_HAVE_ZLIB -lz)\n",
                     path.c_str());
        return false;
    }
    std::string line;
    while (std::getline(in, line)) onLine(line);
    return true;
#endif
}

bool readValues(const std::string& path, std::vector<double>& values, std::size_t& skipped) {
    return forEachLine(path, [&](const std::string& line) {
        double v;
        if (parseDouble(line, v)) values.push_back(v);
        else ++skipped;
    });
}

FileResult processFile(const std::string& path, const Options& opt) {
    FileResult r;
    r.name = path;
    std::vector<double> values;
    if (!readValues(path, values, r.skippedLines)) {
        std::fprintf(stderr, "error: cannot read %s\n", path.c_str());
        return r;
    }
    r.values = values.size();
    const double tolerance = 0.5 * std::pow(10.0, -opt.decimals) + 1e-12;

    using Clock = std::chrono::steady_clock;
    for (std::size_t start = 0; start + opt.blockSize <= values.size(); start += opt.blockSize) {
        const double* in = values.data() + start;

        // ---- compression (timed) ----
        const auto t0 = Clock::now();
        camel::CamelCompressor comp(opt.decimals);
        for (std::size_t i = 0; i < opt.blockSize - 1; ++i) comp.addValue(in[i]);
        const auto t00 = Clock::now();
        comp.addValue(in[opt.blockSize - 1]);
        comp.close();
        const auto t1 = Clock::now();

        // ---- decompression (timed) ----
        const auto t2 = Clock::now();
        camel::CamelDecompressor dec(comp.bytes());
        const std::vector<double> out = dec.decompress(opt.blockSize);
        const auto t3 = Clock::now();

        r.compSeconds += std::chrono::duration<double>(t1 - t0).count();
        r.compLastSeconds += std::chrono::duration<double>(t1 - t00).count();
        r.decSeconds += std::chrono::duration<double>(t3 - t2).count();
        r.trueBits += static_cast<double>(comp.writtenBits());
        r.trackedBits += static_cast<double>(comp.size());

        // ---- verification (not timed) ----
        for (std::size_t i = 0; i < opt.blockSize; ++i) {
            const bool same = (out[i] == in[i]) || (std::isnan(out[i]) && std::isnan(in[i]));
            const double err = same ? 0.0 : out[i] - in[i];
            r.sqErrSum += err * err;
            if (std::fabs(err) > tolerance || (!same && std::isnan(err))) ++r.lossy;
        }
        ++r.blocks;
    }
    r.ok = r.blocks > 0;
    return r;
}

std::string baseName(const std::string& p) {
    const std::size_t pos = p.find_last_of("/\\");
    return pos == std::string::npos ? p : p.substr(pos + 1);
}

}  // namespace

int main(int argc, char** argv) {
    Options opt;
    if (!parseArgs(argc, argv, opt)) {
        usage(argv[0]);
        return 2;
    }
    if (opt.decimals < 1 || opt.decimals > camel::CamelCompressor::kMaxSupportedDecimals) {
        std::fprintf(stderr, "--decimals must be in 1..%d\n",
                     camel::CamelCompressor::kMaxSupportedDecimals);
        return 2;
    }

    constexpr double kMB = 1e6;  // 1 MB = 10^6 bytes
    auto mbps = [&](double bytes, double seconds) {
        return seconds > 0 ? bytes / kMB / seconds : 0.0;
    };

    std::printf("file,compression_ratio,compression_MBps,decompression_MBps,compressionlast_MBps,rmse\n");

    double sumBits = 0, sumOrig = 0, sumCompSec = 0, sumCompLastSec = 0, sumDecSec = 0, sumSq = 0;
    std::size_t okFiles = 0, totalLossy = 0, failedFiles = 0, totalValues = 0;

    for (const std::string& f : opt.files) {
        const FileResult r = processFile(f, opt);
        if (!r.ok) {
            const bool unreadable = (r.values == 0 && r.skippedLines == 0);
            std::fprintf(stderr, "skipped %s: %s\n", f.c_str(),
                         unreadable ? "empty or unreadable" : "fewer values than one block");
            ++failedFiles;
            continue;
        }
        if (r.skippedLines)
            std::fprintf(stderr, "note: %s: %zu unparsable line(s) skipped\n", f.c_str(),
                         r.skippedLines);
        const std::size_t n = r.blocks * opt.blockSize;
        const double origBits = static_cast<double>(n) * 32.0;
        const double bits = opt.javaSize ? r.trackedBits : r.trueBits;
        const double origBytes = static_cast<double>(n) * 4.0;
        std::printf("%s,%.4f,%.2f,%.2f,%.2f,%.6g\n", baseName(f).c_str(), origBits / bits,
                    mbps(origBytes, r.compSeconds), mbps(origBytes, r.decSeconds), mbps(origBytes, r.compLastSeconds),
                    std::sqrt(r.sqErrSum / static_cast<double>(n)));
        sumBits += bits;
        sumOrig += origBits;
        sumCompSec += r.compSeconds;
        sumCompLastSec += r.compLastSeconds;
        sumDecSec += r.decSeconds;
        sumSq += r.sqErrSum;
        totalValues += n;
        totalLossy += r.lossy;
        ++okFiles;
    }

    if (okFiles == 0) {
        std::fprintf(stderr, "No file contained a full block of %zu values.\n", opt.blockSize);
        return 1;
    }
    if (okFiles > 1) {
        const double origBytes = sumOrig / 8.0;
        std::printf("TOTAL,%.4f,%.2f,%.2f,%.6g\n", sumOrig / sumBits,
                    mbps(origBytes, sumCompSec), mbps(origBytes, sumDecSec),
                    std::sqrt(sumSq / static_cast<double>(totalValues)));
    }

    if (opt.strict && totalLossy > 0) {
        std::fprintf(stderr, "FAIL: %zu value(s) not reproduced within tolerance\n", totalLossy);
        return 1;
    }
    return failedFiles == opt.files.size() ? 1 : 0;
}
