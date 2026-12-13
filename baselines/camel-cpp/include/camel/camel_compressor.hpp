// Camel double-precision compressor (C++ port of yyy.ts.compress.camel.Camel,
// without the index trees). One instance compresses one block of values.
#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "camel/bit_stream.hpp"

namespace camel {

class CamelCompressor {
public:
    // Largest number of decimal digits the format can represent (2-bit field).
    static constexpr int kMaxSupportedDecimals = 4;

    // `decimalMaxCount` is DECIMAL_MAX_COUNT from Camel.java (1..4, default 3):
    // values with more decimals are rounded to this many digits.
    explicit CamelCompressor(int decimalMaxCount = 3);

    // Values must be added in order. The first value is stored in full.
    void addValue(double value);

    // Terminates the block (writes the end bit and pads to a byte boundary).
    void close();

    // Equivalent of Java Camel.getSize(): bits as *tracked* by the original
    // code. It omits the end bit, byte padding and 1 bit per non-first value,
    // so it is slightly optimistic; use writtenBits()/bytes() for real size.
    std::int64_t size() const { return size_; }

    // Bits actually written to the stream so far (after close(): incl. padding).
    std::size_t writtenBits() const { return out_.writtenBits(); }

    // Encoded bytes (complete after close()).
    const std::vector<std::uint8_t>& bytes() const { return out_.buffer(); }

private:
    void writeFirst(std::uint64_t rawBits);
    void compressValue(double value);
    void compressIntegerValue(std::int64_t intValue, int intSignal);
    void compressDecimalValue(std::int64_t decimalValue, int decimalCount);
    // Returns {decimal digit count (1..decimalMaxCount), decimal part as integer}.
    std::pair<int, std::int64_t> calDecimalCount(double value) const;

    BitOutputStream out_;
    int decimalMaxCount_;
    bool first_ = true;
    std::int64_t storedVal_ = 0;
    std::int64_t size_ = 0;
};

}  // namespace camel
