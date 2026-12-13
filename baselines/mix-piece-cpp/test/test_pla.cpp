// Directory benchmark for Mix-Piece / Sim-Piece (port of benchmarks/TestPLA.java).
//
// Each series is split into blocks of --block points (default 1000) that are compressed and decompressed
// independently; all figures are totals over the blocks.
// For every *.csv.gz file in a directory, and for every absolute error bound (epsilon), the series is compressed and
// decompressed and the following is reported:
//   ratio        original bytes / compressed bytes   (original = points * bytes-per-point, default 4: values only, no timestamps)
//   comp MB/s    original bytes / compression time    (MB = 1e6 bytes, best of --reps runs)
//   group MB/s   original bytes / time of phase 2 only (grouping/merging of segments), compression side
//   decomp MB/s  original bytes / decompression time  (same convention)
//   nrmse        sqrt(mean((x - x')^2)) / (max(x) - min(x))
//   maxerr/eps   max |x - x'| / epsilon; up to 1.1 is expected (float rounding of b, eps). Rows above
//                that are still printed, and marked EXCEEDS_1.1eps in the status column.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "time_series_reader.hpp"
#include "xkitsios/mix_piece.hpp"
#include "xkitsios/sim_piece.hpp"

namespace fs = std::filesystem;
using xkitsios::Point;

namespace {

constexpr double kTolerance = 1.1;  // same slack as the Java test

struct Options {
    std::string dir;
    std::vector<double> eps{0.05, 0.005, 0.0005, 0.00005};  // absolute error bounds
    int reps = 3;
    bool mix = true, sim = true;
    std::string csvOut;
    size_t blockSize = 1000;   // points per independently compressed block (0 = whole series)
    double bytesPerPoint = 4;  // 4 bytes per value; timestamps are not counted
    char delimiter = ',';
    bool recursive = false;
};

struct Algo {
    std::string name;
    std::function<std::vector<uint8_t>(const std::vector<Point>&, double, xkitsios::CompressTimings*)> compress;
    std::function<std::vector<Point>(const std::vector<uint8_t>&)> decompress;
};

struct Result {
    std::string file, algo;
    double eps = 0;
    size_t points = 0, compBytes = 0;
    double ratio = 0, compMBs = 0, groupMBs = 0, decompMBs = 0, nrmse = 0, maxErrOverEps = 0;
    bool ok = false;
    std::string status;
};

void usage(const char* prog) {
    std::printf(
        "Usage: %s <directory> [options]\n"
        "  Compresses/decompresses every *.csv.gz file in <directory> and reports compression ratio,\n"
        "  compression/decompression throughput and NRMSE.\n\n"
        "Options:\n"
        "  --eps  e1,e2,...     absolute error bounds   (default 0.05,0.005,0.0005,0.00005)\n"
        "  --algo mix|sim|both  algorithms to run                           (default both)\n"
        "  --block N            points per independently compressed block  (default 1000, 0 = whole file)\n"
        "  --reps N             timed repetitions, best time is used        (default 3)\n"
        "  --bytes-per-point B  bytes per original point for ratio/MB/s     (default 4)\n"
        "  --delimiter C        CSV delimiter                               (default ,)\n"
        "  --recursive          also scan sub-directories\n"
        "  --csv FILE           additionally write the results as CSV\n"
        "  -h, --help           this message\n",
        prog);
}

std::vector<double> parseList(const std::string& s) {
    std::vector<double> v;
    std::stringstream ss(s);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        if (tok.empty()) continue;
        char* end = nullptr;
        double d = std::strtod(tok.c_str(), &end);
        if (*end != '\0' || !(d > 0)) throw std::runtime_error("bad --eps value: " + tok);
        v.push_back(d);
    }
    if (v.empty()) throw std::runtime_error("--eps needs at least one value");
    return v;
}

bool parseArgs(int argc, char** argv, Options& o) {
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto need = [&](const char* name) -> std::string {
            if (i + 1 >= argc) throw std::runtime_error(std::string("missing value for ") + name);
            return argv[++i];
        };
        if (a == "-h" || a == "--help") return false;
        else if (a == "--eps") o.eps = parseList(need("--eps"));
        else if (a == "--block") o.blockSize = static_cast<size_t>(std::max(0L, std::atol(need("--block").c_str())));
        else if (a == "--reps") o.reps = std::max(1, std::atoi(need("--reps").c_str()));
        else if (a == "--bytes-per-point") o.bytesPerPoint = std::atof(need("--bytes-per-point").c_str());
        else if (a == "--csv") o.csvOut = need("--csv");
        else if (a == "--recursive") o.recursive = true;
        else if (a == "--delimiter") {
            std::string d = need("--delimiter");
            o.delimiter = (d == "\\t" || d == "tab") ? '\t' : d.empty() ? ',' : d[0];
        } else if (a == "--algo") {
            std::string v = need("--algo");
            if (v == "mix") o.sim = false;
            else if (v == "sim") o.mix = false;
            else if (v != "both") throw std::runtime_error("--algo must be mix, sim or both");
        } else if (!a.empty() && a[0] == '-') throw std::runtime_error("unknown option " + a);
        else if (o.dir.empty()) o.dir = a;
        else throw std::runtime_error("unexpected argument " + a);
    }
    if (o.dir.empty()) throw std::runtime_error("missing <directory>");
    if (!(o.bytesPerPoint > 0)) throw std::runtime_error("--bytes-per-point must be > 0");
    return true;
}

std::vector<fs::path> listFiles(const Options& o) {
    std::vector<fs::path> files;
    auto consider = [&](const fs::directory_entry& e) {
        if (!e.is_regular_file()) return;
        std::string name = e.path().filename().string();
        if (name.size() > 7 && name.compare(name.size() - 7, 7, ".csv.gz") == 0) files.push_back(e.path());
    };
    if (o.recursive) for (auto& e : fs::recursive_directory_iterator(o.dir)) consider(e);
    else for (auto& e : fs::directory_iterator(o.dir)) consider(e);
    std::sort(files.begin(), files.end());
    return files;
}

using Clock = std::chrono::steady_clock;
double secondsSince(Clock::time_point t0) { return std::chrono::duration<double>(Clock::now() - t0).count(); }

std::vector<std::vector<Point>> makeBlocks(const std::vector<Point>& data, size_t blockSize) {
    std::vector<std::vector<Point>> blocks;
    const size_t step = blockSize == 0 ? data.size() : blockSize;
    for (size_t i = 0; i < data.size(); i += step)
        blocks.emplace_back(data.begin() + i, data.begin() + std::min(data.size(), i + step));
    return blocks;
}

// The series is split into blocks that are compressed/decompressed independently; sizes, times and
// errors are totals over all blocks. Never throws: failures are reported in Result::status.
Result runOne(const Algo& algo, const TimeSeries& ts, const std::vector<std::vector<Point>>& blocks,
              const std::string& file, double eps, const Options& o) {
    Result r;
    r.file = file;
    r.algo = algo.name;
    r.eps = eps;
    r.points = ts.data.size();

    const double origBytes = static_cast<double>(r.points) * o.bytesPerPoint;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    r.ratio = r.compMBs = r.groupMBs = r.decompMBs = r.nrmse = r.maxErrOverEps = nan;

    std::vector<std::vector<uint8_t>> bins(blocks.size());
    double bestC = std::numeric_limits<double>::infinity();
    double bestG = std::numeric_limits<double>::infinity();  // phase 2 (grouping) only
    try {
        for (int i = 0; i < o.reps; i++) {
            xkitsios::CompressTimings t, total;
            auto t0 = Clock::now();
            for (size_t b = 0; b < blocks.size(); b++) {
                bins[b] = algo.compress(blocks[b], eps, &t);
                total.grouping += t.grouping;
            }
            bestC = std::min(bestC, secondsSince(t0));
            bestG = std::min(bestG, total.grouping);
        }
    } catch (const std::exception& e) {
        r.status = std::string("ERROR(compress): ") + e.what();
        return r;
    }
    for (const auto& b : bins) r.compBytes += b.size();
    r.ratio = origBytes / static_cast<double>(r.compBytes);
    r.compMBs = origBytes / 1e6 / bestC;
    r.groupMBs = origBytes / 1e6 / bestG;

    std::vector<std::vector<Point>> decs(blocks.size());
    double bestD = std::numeric_limits<double>::infinity();
    try {
        for (int i = 0; i < o.reps; i++) {
            auto t0 = Clock::now();
            for (size_t b = 0; b < blocks.size(); b++) decs[b] = algo.decompress(bins[b]);
            bestD = std::min(bestD, secondsSince(t0));
        }
    } catch (const std::exception& e) {
        r.status = std::string("ERROR(decompress): ") + e.what();
        return r;
    }
    r.decompMBs = origBytes / 1e6 / bestD;

    // A decompressed block has one point per integer timestamp, so align on timestamps.
    size_t matched = 0;
    double se = 0, maxErr = 0;
    for (size_t b = 0; b < blocks.size(); b++) {
        size_t idx = 0;
        for (const Point& d : decs[b]) {
            if (idx >= blocks[b].size()) break;
            const Point& orig = blocks[b][idx];
            if (d.timestamp != orig.timestamp) continue;
            double e = d.value - orig.value;
            se += e * e;
            maxErr = std::max(maxErr, std::fabs(e));
            idx++;
        }
        matched += idx;
    }

    const double rmse = std::sqrt(se / static_cast<double>(r.points));
    r.nrmse = ts.range() > 0 ? rmse / ts.range() : (rmse == 0 ? 0.0 : nan);
    r.maxErrOverEps = maxErr / eps;
    if (matched != ts.data.size()) r.status = "MISMATCH(points)";
    else if (r.maxErrOverEps > kTolerance) r.status = "EXCEEDS_1.1eps";
    else r.status = "ok";
    r.ok = r.status == "ok";
    return r;
}

}  // namespace

int main(int argc, char** argv) {
    Options o;
    try {
        if (!parseArgs(argc, argv, o)) {
            usage(argv[0]);
            return 0;
        }
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n\n", e.what());
        usage(argv[0]);
        return 2;
    }

    std::vector<Algo> algos;
    if (o.mix) algos.push_back({"Mix-Piece", xkitsios::MixPiece::compress, xkitsios::MixPiece::decompress});
    if (o.sim) algos.push_back({"Sim-Piece", xkitsios::SimPiece::compress, xkitsios::SimPiece::decompress});

    std::vector<fs::path> files;
    try {
        files = listFiles(o);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: cannot read directory %s: %s\n", o.dir.c_str(), e.what());
        return 2;
    }
    if (files.empty()) {
        std::fprintf(stderr, "error: no .csv.gz files found in %s\n", o.dir.c_str());
        return 2;
    }

    size_t nameWidth = 4;
    std::vector<std::string> names;
    for (auto& f : files) {
        std::string n = o.recursive ? fs::relative(f, o.dir).string() : f.filename().string();
        nameWidth = std::max(nameWidth, std::min<size_t>(n.size(), 48));
        names.push_back(n);
    }

    std::printf("%-*s %-9s %9s %9s %11s %9s %11s %11s %13s %10s %10s  %s\n", static_cast<int>(nameWidth), "file",
                "algo", "eps", "points", "comp_bytes", "ratio", "comp_MB/s", "group_MB/s", "decomp_MB/s", "nrmse",
                "maxerr/eps", "status");

    std::vector<Result> results;
    int skipped = 0;
    for (size_t fi = 0; fi < files.size(); fi++) {
        TimeSeries ts;
        try {
            ts = readTimeSeries(files[fi].string(), o.delimiter);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "SKIP %s: %s\n", names[fi].c_str(), e.what());
            skipped++;
            continue;
        }
        if (ts.reindexed)
            std::fprintf(stderr, "note: %s timestamps are not strictly increasing integers in [0, 2^31-1]; using 0..n-1 instead\n",
                         names[fi].c_str());

        const auto blocks = makeBlocks(ts.data, o.blockSize);
        for (const Algo& algo : algos) {
            for (double epsilon : o.eps) {
                Result r = runOne(algo, ts, blocks, names[fi], epsilon, o);
                std::printf("%-*s %-9s %9g %9zu %11zu %9.3f %11.1f %11.1f %13.1f %10.3e %10.3f  %s\n",
                            static_cast<int>(nameWidth), names[fi].substr(0, 48).c_str(), r.algo.c_str(), r.eps,
                            r.points, r.compBytes, r.ratio, r.compMBs, r.groupMBs, r.decompMBs, r.nrmse,
                            r.maxErrOverEps, r.status.c_str());
                std::fflush(stdout);
                results.push_back(std::move(r));
            }
        }
    }

    // Per algorithm / error bound averages over all files.
    struct Acc { double ratio = 0, c = 0, g = 0, d = 0, nrmse = 0; int n = 0; };
    std::map<std::pair<std::string, double>, Acc> acc;
    for (const Result& r : results) {
        if (r.status.rfind("ERROR", 0) == 0) continue;  // no metrics for failed runs
        Acc& a = acc[{r.algo, r.eps}];
        a.ratio += r.ratio; a.c += r.compMBs; a.g += r.groupMBs; a.d += r.decompMBs; a.nrmse += r.nrmse; a.n++;
    }
    std::printf("\nMean over files (%zu file(s) found, %d unreadable; runs with ERROR status excluded)\n", files.size(), skipped);
    std::printf("%-9s %9s %6s %9s %11s %11s %13s %10s\n", "algo", "eps", "files", "ratio", "comp_MB/s", "group_MB/s", "decomp_MB/s",
                "nrmse");
    for (const auto& [key, a] : acc)
        std::printf("%-9s %9g %6d %9.3f %11.1f %11.1f %13.1f %10.3e\n", key.first.c_str(), key.second, a.n, a.ratio / a.n,
                    a.c / a.n, a.g / a.n, a.d / a.n, a.nrmse / a.n);

    if (!o.csvOut.empty()) {
        std::ofstream csv(o.csvOut);
        if (!csv) {
            std::fprintf(stderr, "error: cannot write %s\n", o.csvOut.c_str());
            return 2;
        }
        csv << "file,algo,eps,points,comp_bytes,ratio,comp_MBps,group_MBps,decomp_MBps,nrmse,maxerr_over_eps,status\n";
        char line[512];
        for (const Result& r : results) {
            std::snprintf(line, sizeof line, "\"%s\",%s,%.10g,%zu,%zu,%.6f,%.3f,%.3f,%.3f,%.6e,%.6f,\"%s\"\n", r.file.c_str(),
                          r.algo.c_str(), r.eps, r.points, r.compBytes, r.ratio, r.compMBs, r.groupMBs, r.decompMBs, r.nrmse,
                          r.maxErrOverEps, r.status.c_str());
            csv << line;
        }
    }

    bool allOk = !results.empty() && std::all_of(results.begin(), results.end(), [](const Result& r) { return r.ok; });
    if (!allOk) std::fprintf(stderr, "\nWARNING: some files were unreadable, or some runs exceeded 1.1*eps / failed (see status column)\n");
    return allOk ? 0 : 1;
}
