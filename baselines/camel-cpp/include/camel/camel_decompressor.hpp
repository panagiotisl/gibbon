// Camel double-precision decompressor (C++ port of
// yyy.ts.compress.camel.CamelDecompressor).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "camel/bit_stream.hpp"

namespace camel {

class CamelDecompressor {
public:
    CamelDecompressor(const std::uint8_t* data, std::size_t size) : in_(data, size) {}
    explicit CamelDecompressor(const std::vector<std::uint8_t>& bytes)
        : in_(bytes.data(), bytes.size()) {}

    // Decodes exactly `count` values (the stream carries no length; the Java
    // version hard-codes 1000 = the block size). Call once per instance.
    std::vector<double> decompress(std::size_t count);

private:
    double nextValue();

    BitInputStream in_;
    std::int64_t storedVal_ = 0;
};

}  // namespace camel
