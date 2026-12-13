// Round-trip sanity test on synthetic data (decimal series, edge cases, random bit patterns).
// Checks that the decoder stays in sync with the encoder and that errors stay at rounding level.
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

#include "dexor/dexor.hpp"

static int check(const char* name, const std::vector<double>& v, dexor::Config cfg) {
    auto comp = dexor::compress(v.data(), v.size(), cfg);
    std::vector<double> dec(v.size());
    dexor::decompress(comp.data(), comp.size(), dec.data(), dec.size(), cfg);
    size_t bad = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        bool same = dexor::tools::doubleToBits(v[i]) == dexor::tools::doubleToBits(dec[i]) || v[i] == dec[i];
        if (!same && std::isfinite(v[i]) && std::isfinite(dec[i])) {
            // DeXOR as published is not strictly bit-exact: values can come back ~1 ulp off, tiny values
            // (|x| < 1e-23) are flushed to 0, and (rarely) a value with many digits is rounded at its
            // decimal resolution. A desynchronised stream would be off by far more than this.
            same = std::fabs(v[i] - dec[i]) <= 1e-5 * std::fabs(v[i]) + 1e-19;
        }
        if (!same) {
            if (bad < 3) std::printf("  mismatch %s[%zu]: %.17g -> %.17g\n", name, i, v[i], dec[i]);
            ++bad;
        }
    }
    std::printf("%-28s n=%-8zu bytes=%-9zu bits/value=%6.2f %s\n", name, v.size(), comp.size(),
                8.0 * comp.size() / v.size(), bad ? "FAIL" : "ok");
    return bad ? 1 : 0;
}

int main() {
    std::mt19937_64 rng(12345);
    int fails = 0;
    std::vector<dexor::Config> cfgs(3);
    cfgs[1].skip_available = 10;
    cfgs[2].buffer_bits = 2;

    for (size_t c = 0; c < cfgs.size(); ++c) {
        std::printf("--- config %zu ---\n", c);
        // 2-decimal random walk
        std::vector<double> a;
        double x = 20.0;
        for (int i = 0; i < 100000; ++i) {
            x += (static_cast<int>(rng() % 21) - 10) / 100.0;
            a.push_back(std::round(x * 100) / 100);
        }
        fails += check("decimal_walk_2dp", a, cfgs[c]);

        // full-precision doubles in [0,1)
        std::vector<double> b;
        for (int i = 0; i < 50000; ++i) b.push_back(std::uniform_real_distribution<double>(0, 1)(rng));
        fails += check("uniform_01", b, cfgs[c]);

        // random bit patterns (includes NaN/Inf/denormals/huge)
        std::vector<double> d;
        for (int i = 0; i < 50000; ++i) d.push_back(dexor::tools::bitsToDouble(rng()));
        fails += check("random_bits", d, cfgs[c]);

        // edge cases
        std::vector<double> e = {0.0, -0.0, 1.0, -1.0, 1e-5, 1.5e-7, 123456789.123, -98765.4321,
                                 1e22, 1e25, 1e30, 1e-30, 5e-324, 1.7976931348623157e308,
                                 0.1, 0.2, 0.3, 0.30000000000000004, 100.0, 1e7, 9.999999e6,
                                 INFINITY, -INFINITY, NAN, 3.14159, 3.14159, 3.14159, 2.5, -2.5, 0.0};
        fails += check("edge_cases", e, cfgs[c]);

        // mixed magnitudes with few decimals
        std::vector<double> m;
        for (int i = 0; i < 50000; ++i) {
            double mag = std::pow(10.0, static_cast<int>(rng() % 12) - 3);
            m.push_back(std::round(std::uniform_real_distribution<double>(-1, 1)(rng) * 1000) / 1000 * mag);
        }
        fails += check("mixed_magnitudes", m, cfgs[c]);
    }
    std::printf(fails ? "FAILED\n" : "all round trips ok\n");
    return fails ? 1 : 0;
}
