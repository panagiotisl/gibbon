// Round-trip demo: compress a synthetic time series with every case layout f=0..3,
// decompress it, and verify the error bound.
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

#include "gibbon/GibbonCompressor.hpp"
#include "gibbon/GibbonDecompressor.hpp"

int main() {
    const double epsilon = 0.01;
    const int n = 100000;

    std::mt19937 rng(42);
    std::normal_distribution<float> noise(0.0f, 0.02f);
    std::vector<float> data(n);
    for (int i = 0; i < n; i++) {
        data[i] = 20.0f + 5.0f * std::sin(i * 0.001f) + (i % 5000 < 800 ? 0.0f : noise(rng));
    }

    int failures = 0;
    for (int f = 0; f < 4; f++) {
        // First pass with k=2 to pick a good k from the median quantization residual.
        gibbon::GibbonCompressor probe(epsilon, 2, f);
        for (float v : data) probe.addValue(v);
        probe.close();
        const int k = probe.getK();

        gibbon::GibbonCompressor comp(epsilon, k, f);
        for (float v : data) comp.addValue(v);
        const std::vector<uint8_t> bytes = comp.close();

        gibbon::GibbonDecompressor dec(bytes, epsilon);
        double maxErr = 0;
        int count = 0;
        for (int i = 0; i < n; i++) {
            auto v = dec.readValue();
            if (!v) break;
            maxErr = std::fmax(maxErr, std::fabs(static_cast<double>(*v) - data[i]));
            count++;
        }
        const bool ok = count == n && maxErr <= epsilon * 1.0001;
        if (!ok) failures++;
        std::printf("f=%d k=%d  %zu -> %zu bytes (%.2f bits/value)  maxErr=%.6f  %s\n", f, k,
                    data.size() * sizeof(float), bytes.size(), 8.0 * bytes.size() / n, maxErr,
                    ok ? "OK" : "FAIL");
    }
    return failures == 0 ? 0 : 1;
}
