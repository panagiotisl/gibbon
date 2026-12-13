#pragma once
#include <zstd.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace xkitsios {
namespace detail {

constexpr int kZstdLevel = 3;  // zstd-jni's Zstd.compress(byte[]) default

inline std::vector<uint8_t> zstdCompress(const std::vector<uint8_t>& src) {
    std::vector<uint8_t> dst(ZSTD_compressBound(src.size()));
    size_t n = ZSTD_compress(dst.data(), dst.size(), src.data(), src.size(), kZstdLevel);
    if (ZSTD_isError(n)) throw std::runtime_error(std::string("zstd compress: ") + ZSTD_getErrorName(n));
    dst.resize(n);
    return dst;
}

// The Java code guesses the original size as 2x the compressed size (a TODO in the source);
// here the exact size is read from the zstd frame header instead.
inline std::vector<uint8_t> zstdDecompress(const std::vector<uint8_t>& src) {
    unsigned long long size = ZSTD_getFrameContentSize(src.data(), src.size());
    if (size == ZSTD_CONTENTSIZE_ERROR || size == ZSTD_CONTENTSIZE_UNKNOWN)
        throw std::runtime_error("zstd decompress: unknown frame content size");
    std::vector<uint8_t> dst(static_cast<size_t>(size));
    size_t n = ZSTD_decompress(dst.data(), dst.size(), src.data(), src.size());
    if (ZSTD_isError(n)) throw std::runtime_error(std::string("zstd decompress: ") + ZSTD_getErrorName(n));
    dst.resize(n);
    return dst;
}

}  // namespace detail
}  // namespace xkitsios
