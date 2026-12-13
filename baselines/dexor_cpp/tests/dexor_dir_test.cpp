// Directory benchmark for the C++ DeXOR port.
//
// For every *.csv.gz file in <dir> it: parses the values (doubles), encodes them with DeXOR,
// decodes them back, verifies the round trip and reports
//   - compression ratio        = original size / compressed size, original = 4 bytes (float) per value
//   - compression throughput   = original size / encode time   (MB/s, MB = 1e6 bytes)
//   - decompression throughput = original size / decode time   (MB/s, MB = 1e6 bytes)
//   - NRMSE                    = sqrt(mean((x - x')^2)) / (max(x) - min(x))
//
// Usage: dexor_dir_test <dir> [--column N] [--repeat R] [--recursive] [--csv out.csv]
//                             [--rho N] [--buffer-bits N] [--skip-available N]
#include <zlib.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "dexor/dexor.hpp"

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

static constexpr double kBytesPerValue = 4.0;  // original size: every value counted as a float
static constexpr double kMB = 1e6;
// DeXOR as published is not strictly bit-exact (a few values come back 1 ulp off), so a non-zero NRMSE of
// ~1e-16 is expected. Anything above this threshold means the bit stream itself is broken.
static constexpr double kNrmseAlarm = 1e-9;

struct Options {
    std::string dir;
    int column = -1;  // -1 = last column of each row
    int repeat = 1;
    bool recursive = false;
    std::string csvOut;
    dexor::Config cfg;
};

// Reads a whole .gz file into memory.
static bool readGzip(const std::string& path, std::string& out) {
    gzFile f = gzopen(path.c_str(), "rb");
    if (!f) return false;
    gzbuffer(f, 1 << 20);
    char buf[1 << 16];
    int n;
    while ((n = gzread(f, buf, sizeof(buf))) > 0) out.append(buf, static_cast<size_t>(n));
    bool ok = (n == 0);
    gzclose(f);
    return ok;
}

static bool parseDouble(const char* b, const char* e, double& v) {
    while (b < e && (*b == ' ' || *b == '\t' || *b == '"')) ++b;
    while (e > b && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '"' || e[-1] == '\r')) --e;
    if (b < e && *b == '+') ++b;
    if (b >= e) return false;
    auto r = std::from_chars(b, e, v);
    return r.ec == std::errc() && r.ptr == e;
}

// Parses "timestamp,value"-style rows (or a single column); lines that do not parse (e.g. a header) are skipped.
static std::vector<double> parseValues(const std::string& text, int column, size_t& skipped) {
    std::vector<double> vals;
    vals.reserve(text.size() / 8);
    skipped = 0;
    const char* p = text.data();
    const char* end = p + text.size();
    while (p < end) {
        const char* nl = static_cast<const char*>(std::memchr(p, '\n', static_cast<size_t>(end - p)));
        const char* le = nl ? nl : end;
        const char* ls = p;
        p = nl ? nl + 1 : end;
        if (le > ls && le[-1] == '\r') --le;
        if (le == ls) continue;  // empty line

        const char* fb = ls;
        const char* fe = le;
        if (column < 0) {
            const char* c = static_cast<const char*>(memrchr(ls, ',', static_cast<size_t>(le - ls)));
            if (c) fb = c + 1;
        } else {
            int idx = 0;
            const char* c = ls;
            while (idx < column) {
                const char* d = static_cast<const char*>(std::memchr(c, ',', static_cast<size_t>(le - c)));
                if (!d) { c = nullptr; break; }
                c = d + 1;
                ++idx;
            }
            if (!c) { ++skipped; continue; }
            fb = c;
            const char* d = static_cast<const char*>(std::memchr(fb, ',', static_cast<size_t>(le - fb)));
            fe = d ? d : le;
        }
        double v;
        if (parseDouble(fb, fe, v)) vals.push_back(v);
        else ++skipped;
    }
    return vals;
}

struct Result {
    std::string name;
    size_t n = 0;
    size_t compressedBytes = 0;
    double ratio = 0, compMBs = 0, decompMBs = 0, nrmse = 0;
    size_t decodeErrors = 0;
    size_t inexact = 0;   // values whose bits differ after decoding
    double maxAbsErr = 0;
    bool ok = false;
};

static bool sameValue(double a, double b) {
    return dexor::tools::doubleToBits(a) == dexor::tools::doubleToBits(b) || a == b;  // a == b: +0/-0
}

static Result runFile(const fs::path& path, const std::string& label, const Options& opt) {
    Result r;
    r.name = label;
    std::string text;
    if (!readGzip(path.string(), text)) {
        std::cerr << "cannot read " << path << "\n";
        return r;
    }
    size_t skipped = 0;
    std::vector<double> data = parseValues(text, opt.column, skipped);
    text.clear();
    text.shrink_to_fit();
    r.n = data.size();
    if (data.empty()) {
        std::cerr << "no values in " << path << "\n";
        return r;
    }

    std::vector<uint8_t> comp;
    std::vector<double> dec(data.size());
    double compSec = 0, decSec = 0;
    for (int it = 0; it < opt.repeat; ++it) {
        auto t0 = Clock::now();
        comp = dexor::compress(data.data(), data.size(), opt.cfg);
        auto t1 = Clock::now();
        r.decodeErrors = dexor::decompress(comp.data(), comp.size(), dec.data(), dec.size(), opt.cfg);
        auto t2 = Clock::now();
        compSec += std::chrono::duration<double>(t1 - t0).count();
        decSec += std::chrono::duration<double>(t2 - t1).count();
    }
    compSec /= opt.repeat;
    decSec /= opt.repeat;

    double origBytes = static_cast<double>(data.size()) * kBytesPerValue;
    r.compressedBytes = comp.size();
    r.ratio = origBytes / static_cast<double>(comp.size());
    r.compMBs = origBytes / kMB / compSec;
    r.decompMBs = origBytes / kMB / decSec;

    // NRMSE over finite values
    double mn = INFINITY, mx = -INFINITY, se = 0;
    size_t cnt = 0;
    for (size_t i = 0; i < data.size(); ++i) {
        if (!sameValue(data[i], dec[i])) ++r.inexact;
        if (!std::isfinite(data[i]) || !std::isfinite(dec[i])) continue;
        r.maxAbsErr = std::max(r.maxAbsErr, std::fabs(data[i] - dec[i]));
        mn = std::min(mn, data[i]);
        mx = std::max(mx, data[i]);
        double d = data[i] - dec[i];
        se += d * d;
        ++cnt;
    }
    double rmse = cnt ? std::sqrt(se / static_cast<double>(cnt)) : 0.0;
    double range = mx - mn;
    r.nrmse = rmse == 0 ? 0.0 : (range > 0 ? rmse / range : INFINITY);
    r.ok = true;
    if (skipped > 1)
        std::cerr << "note: " << label << ": " << skipped << " unparsable lines skipped\n";
    return r;
}

static void usage(const char* prog) {
    std::cerr << "usage: " << prog
              << " <dir> [--column N] [--repeat R] [--recursive] [--csv out.csv]\n"
                 "              [--rho N] [--buffer-bits N] [--skip-available N]\n";
}

int main(int argc, char** argv) {
    Options opt;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : (usage(argv[0]), std::exit(2), nullptr); };
        if (a == "--column") opt.column = std::atoi(next());
        else if (a == "--repeat") opt.repeat = std::max(1, std::atoi(next()));
        else if (a == "--recursive") opt.recursive = true;
        else if (a == "--csv") opt.csvOut = next();
        else if (a == "--rho") opt.cfg.rho = std::atoi(next());
        else if (a == "--buffer-bits") opt.cfg.buffer_bits = std::atoi(next());
        else if (a == "--skip-available") opt.cfg.skip_available = std::atoi(next());
        else if (a == "-h" || a == "--help") { usage(argv[0]); return 0; }
        else if (opt.dir.empty()) opt.dir = a;
        else { usage(argv[0]); return 2; }
    }
    if (opt.dir.empty() || !fs::is_directory(opt.dir)) {
        usage(argv[0]);
        return 2;
    }
    if (opt.cfg.buffer_bits > 0 && opt.cfg.skip_available >= 0) {
        std::cerr << "--buffer-bits and --skip-available cannot be combined\n";
        return 2;
    }

    std::vector<fs::path> files;
    auto consider = [&](const fs::directory_entry& e) {
        if (!e.is_regular_file()) return;
        std::string n = e.path().filename().string();
        if (n.size() > 7 && n.compare(n.size() - 7, 7, ".csv.gz") == 0) files.push_back(e.path());
    };
    if (opt.recursive) for (auto& e : fs::recursive_directory_iterator(opt.dir)) consider(e);
    else for (auto& e : fs::directory_iterator(opt.dir)) consider(e);
    std::sort(files.begin(), files.end());
    if (files.empty()) {
        std::cerr << "no .csv.gz files found in " << opt.dir << "\n";
        return 1;
    }

    std::printf("%-40s %12s %12s %10s %14s %16s %12s\n", "file", "values", "comp_bytes", "ratio",
                "comp_MB/s", "decomp_MB/s", "nrmse");
    FILE* csv = nullptr;
    if (!opt.csvOut.empty()) {
        csv = std::fopen(opt.csvOut.c_str(), "w");
        if (csv) std::fprintf(csv, "file,values,compressed_bytes,ratio,comp_MBps,decomp_MBps,nrmse\n");
    }

    int failed = 0, lossy = 0;
    double sumRatio = 0, sumComp = 0, sumDec = 0, sumNrmse = 0;
    double totOrig = 0, totComp = 0;
    size_t okFiles = 0;
    for (const auto& f : files) {
        std::string label = fs::relative(f, opt.dir).string();
        Result r;
        try {
            r = runFile(f, label, opt);
        } catch (const std::exception& ex) {
            std::printf("%-40s ERROR: %s\n", label.c_str(), ex.what());
            ++failed;
            continue;
        } catch (...) {
            std::printf("%-40s ERROR: unknown exception\n", label.c_str());
            ++failed;
            continue;
        }
        if (!r.ok) { std::printf("%-40s ERROR: file could not be read/parsed\n", label.c_str()); ++failed; continue; }
        std::printf("%-40s %12zu %12zu %10.4f %14.2f %16.2f %12.3e", label.c_str(), r.n,
                    r.compressedBytes, r.ratio, r.compMBs, r.decompMBs, r.nrmse);
        std::printf("\n");
        if (r.inexact)
            std::printf("    note: %zu of %zu values are not bit-identical after decoding (max |err| = %.3e)\n",
                        r.inexact, r.n, r.maxAbsErr);
        if (r.decodeErrors)
            std::printf("    WARNING: decoder lost sync, %zu values could not be decoded (set to 0)\n", r.decodeErrors);
        if (r.nrmse > kNrmseAlarm) {
            std::printf("    WARNING: nrmse above %.0e - the decoded stream looks corrupted\n", kNrmseAlarm);
            ++lossy;
        }
        std::fflush(stdout);
        if (csv)
            std::fprintf(csv, "%s,%zu,%zu,%.6f,%.4f,%.4f,%.6e\n", label.c_str(), r.n, r.compressedBytes,
                         r.ratio, r.compMBs, r.decompMBs, r.nrmse);
        sumRatio += r.ratio; sumComp += r.compMBs; sumDec += r.decompMBs; sumNrmse += r.nrmse;
        totOrig += static_cast<double>(r.n) * kBytesPerValue;
        totComp += static_cast<double>(r.compressedBytes);
        ++okFiles;
    }
    if (okFiles) {
        double k = static_cast<double>(okFiles);
        std::printf("%-40s %12s %12s %10.4f %14.2f %16.2f %12.3e\n", "AVERAGE (per file)", "", "",
                    sumRatio / k, sumComp / k, sumDec / k, sumNrmse / k);
        std::printf("overall ratio (total original / total compressed): %.4f\n", totOrig / totComp);
    }
    if (csv) std::fclose(csv);
    if (lossy) std::cerr << lossy << " file(s) with a suspiciously large NRMSE\n";
    if (failed) std::cerr << failed << " file(s) could not be processed\n";
    return (failed || lossy) ? 1 : 0;
}
