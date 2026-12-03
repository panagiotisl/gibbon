#pragma once
// Shared dataset helpers for the test programs (not part of the library).
#include <zlib.h>

#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

inline std::string expandHome(const std::string& p) {
    if (!p.empty() && p[0] == '~') {
        const char* home = std::getenv("HOME");
        if (!home) home = std::getenv("USERPROFILE");  // Windows
        if (home) return std::string(home) + p.substr(1);
    }
    return p;
}

// One value per line; gzopen reads both gzip and plain files.
inline std::vector<float> loadFloats(const std::string& path) {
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
