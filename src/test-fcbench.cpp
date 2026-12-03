// C++ counterpart of TestFCBenchDataset.testCrDecimalsInBlocks + CompressUtils (Gibbon only).
//
//  * every dataset is split in blocks of 1000 values, each block compressed independently
//  * for each epsilon in {0.00005, 0.0005, 0.005, 0.05}
//  * k and f of block i+1 come from getK()/getBestMode() of block i (initial k=3, f=1);
//    like the Java test, they also carry over from one epsilon to the next
//  * ONLY the compression (addValue loop + close) and decompression (readValue loop) are
//    timed; reading/parsing the file, compressor construction, and verification are not.
//
// Usage: ./test-fcbench [-d dataset_dir] [-b block_size] [file.csv.gz ...]
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include <iostream>

#include "gibbon/GibbonCompressor.hpp"
#include "gibbon/GibbonDecompressor.hpp"

// ---- Datasets ----------------------------------------------------------------------
static const char* DEFAULT_DIR = "./datasets";

// static const std::vector<std::string> FILENAMES = {
//      "acs_wht_f32.csv.gz",
//      "astro_mhd_f64.csv.gz",
//      "astro_pt_f64.csv.gz",
//      "citytemp_f32.csv.gz",
//      "g24_78_usb2_f32.csv.gz",
//      "hdr_night_f32.csv.gz",
//      "hdr_palermo_f32.csv.gz",
//      "hst_wfc3_ir_f32.csv.gz",
//      "hst_wfc3_uvis_f32.csv.gz",
//      "jane_street_f64.csv.gz",
//      "jw_mirimage_f32.csv.gz",
//      "msg_bt_f64.csv.gz",
//      "num_brain_f64.csv.gz",
//      "num_control_f64.csv.gz",
//      "nyc_taxi2015_f64.csv.gz",
//      "phone_gyro_f64.csv.gz",
//      "rsim_f32.csv.gz",
//      "solar_wind_f32.csv.gz",
//      "spain_gas_price_f64.csv.gz",
//      "ts_gas_f32.csv.gz",
//      "turbulence_f32.csv.gz",
//      "wave_f32.csv.gz",
//      "wesad_chest_f64.csv.gz",
// };

static const std::vector<std::string> FILENAMES = {
    "astro_mhd_f64.csv.gz",
    "citytemp_f32.csv.gz",
};

static const double EPSILONS[] = {0.00005, 0.0005, 0.005, 0.05};
// ------------------------------------------------------------------------------------

using Clock = std::chrono::steady_clock;

// Equivalent of the static state in CompressUtils.
struct Stats {
    long long compressionTimeNs = 0;
    long long compressionTimeLastNs = 0;
    long long decompressionTimeNs = 0;
    int xors = 0;
    double error = 0;
    double squareError = 0;
};

struct BlockResult {
    long long compressedSize;
    int k;
    int bestMode;
};

static std::string expandHome(const std::string& p) {
    if (!p.empty() && p[0] == '~') {
        const char* home = std::getenv("HOME");
        if (!home) home = std::getenv("USERPROFILE");  // Windows
        if (home) return std::string(home) + p.substr(1);
    }
    return p;
}

// One value per line; gzopen reads both gzip and plain files.
static std::vector<float> loadFloats(const std::string& path) {
    gzFile gz = gzopen(path.c_str(), "rb");
    if (!gz) throw std::runtime_error("cannot open " + path);
    gzbuffer(gz, 1 << 20);
    std::vector<float> out;
    std::string line;
    auto flushLine = [&] {
        if (line.empty()) return;
        char* end = nullptr;
        double v = std::strtod(line.c_str(), &end);  // parsed as double then cast, like Java
        if (end != line.c_str()) out.push_back(static_cast<float>(v));
        line.clear();
    };
    char buf[1 << 16];
    int n;
    while ((n = gzread(gz, buf, sizeof buf)) > 0)
        for (int i = 0; i < n; i++) {
            if (buf[i] == '\n') flushLine();
            else line.push_back(buf[i]);
        }
    flushLine();
    gzclose(gz);
    return out;
}

// CompressUtils.compress for GibbonCompressor/GibbonDecompressor.
static BlockResult compressBlock(gibbon::GibbonCompressor& compressor, const float* ts, size_t len,
                                 double epsilon, Stats& st) {
    // ---- compression (timed) ----
    auto start = Clock::now();
    for (size_t i = 0; i < (len - 1); i++) compressor.addValue(ts[i]);
    auto last = Clock::now();
    compressor.addValue(ts[len -1]);
    std::vector<uint8_t> compressed = compressor.close();
    auto end = Clock::now();
    st.compressionTimeNs += std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
    st.compressionTimeLastNs += std::chrono::duration_cast<std::chrono::nanoseconds>(end - last).count();
    st.xors += compressor.totalXors_;
    
    // ---- decompression (timed; decompressor construction excluded) ----
    gibbon::GibbonDecompressor d(compressed, epsilon);
    std::vector<float> decoded(len);
    start = Clock::now();
    for (size_t i = 0; i < len; i++) decoded[i] = d.nextValue();
    end = Clock::now();
    st.decompressionTimeNs += std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();

    // ---- error accounting and verification (untimed) ----
    const double factor = 1.01 * epsilon;
    for (size_t i = 0; i < len; i++) {
        const float dv = decoded[i];
        st.error += std::fabs(ts[i] - dv);
        // NOTE: mirrors the Java code, which squares the *running* error sum.
        st.squareError += st.error * st.error;
        if (!(std::fabs(static_cast<double>(ts[i]) - static_cast<double>(dv)) <= factor)) {
            std::fprintf(stderr, "Value did not match for index %zu: expected %.9g, got %.9g (tolerance %g)\n",
                         i, ts[i], dv, factor);
            std::exit(1);
        }
    }
    return {static_cast<long long>(compressed.size()), compressor.getK(), compressor.getBestMode()};
}

static void benchFile(const std::string& path, const std::string& label, size_t blockSize) {
    const std::vector<float> data = loadFloats(path);  // not timed
    if (data.empty()) { std::fprintf(stderr, "%s: no values\n", path.c_str()); std::exit(1); }

    BlockResult result{0, 3, 1};  // initial k=3, f=1 (shared across epsilons)
    for (double epsilon : EPSILONS) {
        Stats st;
        long long totalCompressedSize = 0, totalSize = 0, seriesSize = 0;
        size_t pos = 0, len, blocks = 0;
        while (true) {
            len = std::min(blockSize, data.size() - pos);
            if (len == 0) break;
            blocks++;
            totalSize += static_cast<long long>(len) * 4;
            seriesSize += static_cast<long long>(len);
            gibbon::GibbonCompressor compressor(epsilon, result.k, result.bestMode);
            result = compressBlock(compressor, data.data() + pos, len, epsilon, st);
            totalCompressedSize += result.compressedSize;
            pos += len;
        };

        const double n = static_cast<double>(seriesSize);
        const double cr = static_cast<double>(totalSize) / totalCompressedSize;
        const double compressionRate = 4 * 1e9 / ((st.compressionTimeNs / n) * 1024 * 1024);
        const double compressionRateLast = 4 * 1e9 / ((st.compressionTimeLastNs / n) * 1024 * 1024);
        const double decompressionRate = 4 * 1e9 / ((st.decompressionTimeNs / n) * 1024 * 1024);
        const long digits = std::lround(std::log10(1 / epsilon));
        const double mae = st.error / n;
        const double rmse = std::sqrt(st.squareError / (n * n));
        std::printf("GibbonCompressor\t%s\tDecimalDigitsPrecision: %ld\tCompressionRatio: %.2f\t"
                    "CompressionRate: %.4f\tDecompressionRate: %.4f\tMAE: %.10f\tRMSE: %.10f\tCompressionRateLast: %.4f\tBlocks: %ld\n",
                    label.c_str(), digits, cr, compressionRate, decompressionRate, mae, rmse, compressionRateLast, blocks);
        std::fflush(stdout);
    }
}

int main(int argc, char** argv) {
    std::string dir = DEFAULT_DIR;
    size_t blockSize = 1000;
    std::vector<std::string> files;
    for (int i = 1; i < argc; i++) {
        if (!std::strcmp(argv[i], "-d") && i + 1 < argc) dir = argv[++i];
        else if (!std::strcmp(argv[i], "-b") && i + 1 < argc) blockSize = std::max(1, std::atoi(argv[++i]));
        else files.emplace_back(argv[i]);
    }
    if (files.empty()) files = FILENAMES;

    // Build the lookup tables.
    gibbon::ZetaOutputBitStream::zetaKLength(0, 2);
    { gibbon::ZetaOutputBitStream w; w.writeZeta(0, 2); }

    for (const auto& f : files) {
        const std::string path = expandHome(f.find_first_of("/\\:") != std::string::npos ? f : dir + "/" + f);
        try {
            benchFile(path, f, blockSize);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "%s\n", e.what());
            return 1;
        }
    }
    return 0;
}
