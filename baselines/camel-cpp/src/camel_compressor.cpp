#include "camel/camel_compressor.hpp"

#include <cmath>
#include <stdexcept>
#include <string>

#include "camel/java_compat.hpp"

namespace camel {

namespace {

constexpr std::int64_t kPowers[] = {1LL, 10LL, 100LL, 1000LL, 10000LL, 100000LL};
// Camel.threshold: m is only derived when the decimal part reaches this value.
constexpr std::int64_t kThreshold[] = {5, 25, 125, 625};
// Camel.mValueBits: width of the "long" m code per decimal count.
constexpr int kMValueBits[] = {3, 5, 7, 10, 15};

}  // namespace

CamelCompressor::CamelCompressor(int decimalMaxCount) : decimalMaxCount_(decimalMaxCount) {
    if (decimalMaxCount < 1 || decimalMaxCount > kMaxSupportedDecimals) {
        throw std::invalid_argument("decimalMaxCount must be in 1.." +
                                    std::to_string(kMaxSupportedDecimals));
    }
}

void CamelCompressor::addValue(double value) {
    if (first_) {
        const auto [decimalCount, decimalValue] = calDecimalCount(value);
        // Quantise the first value to the same decimal grid as the others.
        const std::int64_t intPart = jcompat::d2i(std::fabs(value));
        const double sign = value < 0 ? -1.0 : 1.0;
        const double scaled =
            static_cast<double>(intPart * kPowers[decimalCount] + decimalValue);
        value = (sign * scaled) / static_cast<double>(kPowers[decimalCount]);
        writeFirst(jcompat::doubleToRawLongBits(value));
    } else {
        compressValue(value);
    }
}

void CamelCompressor::writeFirst(std::uint64_t rawBits) {
    first_ = false;
    // The integer part of the first value is the base for the integer deltas.
    storedVal_ = jcompat::d2i(jcompat::longBitsToDouble(rawBits));
    out_.writeBits(rawBits, 64);
    size_ += 64;
}

void CamelCompressor::close() {
    out_.writeBit(false);
    out_.flush();
}

void CamelCompressor::compressValue(double value) {
    const int intSignal = value < 0 ? 0 : 1;
    compressIntegerValue(jcompat::d2i(value), intSignal);
    const auto [decimalCount, decimalValue] = calDecimalCount(value);
    compressDecimalValue(decimalValue, decimalCount);
}

std::pair<int, std::int64_t> CamelCompressor::calDecimalCount(double value) const {
    double factor = 1.0;
    int decimalCount = 0;
    value = std::fabs(value);
    const double epsilon = 0.0000001;
    while (std::fabs(value * factor - static_cast<double>(jcompat::round(value * factor))) >
           epsilon) {
        factor *= 10.0;
        decimalCount++;
        // The Java loop never terminates for +-Infinity or |x| >= 2^63; stop
        // instead (the result is clamped to decimalMaxCount_ below anyway).
        if (std::isinf(factor)) break;
    }
    if (decimalCount == 0) decimalCount = 1;

    std::int64_t decimalValue;
    if (decimalCount > 0 && decimalCount <= decimalMaxCount_) {
        decimalValue = jcompat::round(value * static_cast<double>(kPowers[decimalCount])) %
                       kPowers[decimalCount];
    } else {
        decimalValue = jcompat::round(value * static_cast<double>(kPowers[decimalMaxCount_])) %
                       kPowers[decimalMaxCount_];
        decimalCount = decimalMaxCount_;
    }
    return {decimalCount, decimalValue};
}

void CamelCompressor::compressIntegerValue(std::int64_t intValue, int intSignal) {
    std::int32_t diff = jcompat::wrapToInt(intValue - storedVal_);

    // Sign bit: tells -0.x apart from +0.x.
    out_.writeBits(static_cast<std::uint32_t>(intSignal), 1);
    size_ += 2;
    if (diff >= -1 && diff <= 1) {
        out_.writeBits(static_cast<std::uint32_t>(diff + 1), 2);  // -1,0,1 -> 0,1,2
    } else {
        out_.writeBits(3, 2);  // escape: 11
        if (diff < 0) {
            out_.writeBit(false);
            diff = jcompat::negate(diff);
        } else {
            out_.writeBit(true);
        }
        size_ += 1;
        if (diff >= 2 && diff < 8) {
            out_.writeBits(0, 1);
            out_.writeBits(static_cast<std::uint32_t>(diff), 3);
            size_ += 4;
        } else {
            out_.writeBits(1, 1);
            // Only 16 bits are stored, exactly like the Java code, so integer
            // jumps of 65536 or more are not representable.
            out_.writeBits(static_cast<std::uint32_t>(diff), 16);
            size_ += 17;
        }
    }
    storedVal_ = intValue;
}

void CamelCompressor::compressDecimalValue(std::int64_t decimalValue, int decimalCount) {
    out_.writeBits(static_cast<std::uint32_t>(decimalCount - 1), 2);  // 00=1 .. 11=4 digits
    size_ += 2;

    const std::int64_t threshold = kThreshold[decimalCount - 1];
    std::int32_t m = static_cast<std::int32_t>(decimalValue);
    size_ += 1;
    if (decimalValue - threshold >= 0) {
        out_.writeBit(true);  // m derived: store the XOR of decimal and m
        m = static_cast<std::int32_t>(decimalValue % threshold);
        const std::uint64_t x =
            jcompat::doubleToLongBits(static_cast<double>(decimalValue) /
                                          static_cast<double>(kPowers[decimalCount]) +
                                      1) ^
            jcompat::doubleToLongBits(static_cast<double>(m) /
                                          static_cast<double>(kPowers[decimalCount]) +
                                      1);
        out_.writeBits(x >> (52 - decimalCount), decimalCount);
        size_ += decimalCount;
    } else {
        out_.writeBit(false);  // m is the decimal part itself
    }

    const auto um = static_cast<std::uint32_t>(m);
    if (decimalCount == 1) {
        out_.writeBits(um, 3);
        size_ += 3;
    } else if (decimalCount == 2) {
        if (m < 8) {
            out_.writeBits(0, 1);
            out_.writeBits(um, 3);
            size_ += 4;
        } else {
            out_.writeBits(1, 1);
            out_.writeBits(um, 5);
            size_ += 6;
        }
    } else if (decimalCount == 3) {
        if (m < 2) {
            out_.writeBits(0, 2);
            out_.writeBits(um, 1);
            size_ += 3;
        } else if (m < 8) {
            out_.writeBits(1, 2);
            out_.writeBits(um, 3);
            size_ += 5;
        } else if (m < 32) {
            out_.writeBits(2, 2);
            out_.writeBits(um, 5);
            size_ += 7;
        } else {
            out_.writeBits(3, 2);
            out_.writeBits(um, kMValueBits[decimalCount - 1]);
            size_ += 2 + kMValueBits[decimalCount - 1];
        }
    } else {
        if (m < 16) {
            out_.writeBits(0, 2);
            out_.writeBits(um, 4);
            size_ += 6;
        } else if (m < 64) {
            out_.writeBits(1, 2);
            out_.writeBits(um, 6);
            size_ += 8;
        } else if (m < 256) {
            out_.writeBits(2, 2);
            out_.writeBits(um, 8);
            size_ += 10;
        } else {
            out_.writeBits(3, 2);
            out_.writeBits(um, kMValueBits[decimalCount - 1]);
            size_ += 2 + kMValueBits[decimalCount - 1];
        }
    }
}

}  // namespace camel
