// DeXOR (Decimal-space XOR) lossless streaming compressor for doubles - C++ port.
#pragma once
#include <vector>

#include "dexor_config.hpp"
#include "dexor_decoder.hpp"
#include "dexor_encoder.hpp"

namespace dexor {

inline std::vector<uint8_t> compress(const double* data, size_t n, Config cfg = Config()) {
    Encoder enc(cfg);
    enc.reserve(n * 5 + 16);
    for (size_t i = 0; i < n; ++i) enc.encode(data[i]);
    enc.flush();
    return enc.bytes();
}

// Returns the number of values that could not be decoded (stream out of sync), normally 0.
inline size_t decompress(const uint8_t* bytes, size_t size, double* out, size_t n,
                       Config cfg = Config()) {
    Decoder dec(bytes, size, cfg);
    for (size_t i = 0; i < n; ++i) out[i] = dec.decode();
    return dec.error_count();
}

}  // namespace dexor
