#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "GibbonCompressor.hpp"
#include "ZetaInputBitStream.hpp"

namespace gibbon {

class GibbonDecompressor {
public:
    static constexpr int NAN_INT = 0x7fc00000;
    static constexpr int MAX_ENCODED = 16384;

    /// `data` must outlive the decompressor.
    GibbonDecompressor(const uint8_t* data, size_t size, double epsilon)
        : twoEpsilon_(2 * epsilon), in_(data, size) {}

    explicit GibbonDecompressor(const std::vector<uint8_t>& data, double epsilon)
        : GibbonDecompressor(data.data(), data.size(), epsilon) {}

    /// Fast path: returns the next value with no end-of-stream check. Use when the number of
    /// values is known.
    float nextValue() {
        advance();
        return floatStoredVal_;
    }

    /// Returns the next value, or std::nullopt at end of stream.
    std::optional<float> readValue() {
        advance();
        if (endOfStream_) return std::nullopt;
        return floatStoredVal_;
    }

    static int decodeZigZag(int encoded) {
        return static_cast<int>((static_cast<uint32_t>(encoded) >> 1) ^
                                (0u - (static_cast<uint32_t>(encoded) & 1u)));
    }

private:
    void advance() {
        if (first_) {
            first_ = false;
            k_ = static_cast<int>(in_.readInt(2)) + 2;
            f_ = static_cast<int>(in_.readInt(2));
            storedVal_ = static_cast<int32_t>(in_.readInt(32));
            floatStoredVal_ = std::bit_cast<float>(storedVal_);
            if (storedVal_ == NAN_INT) endOfStream_ = true;
        } else {
            if (runSize_ > 0) {
                runSize_--;
                return;
            }
            if (in_.readBit() == 0) {  // case 0
                switch (f_) {
                    case 1: nextValueQt(); break;
                    case 2: nextValueExistingLead(); break;
                    case 3: nextValueNewLead(); break;
                    default: break;
                }
            } else {  // case 10
                if (in_.readBit() == 0) {
                    if (f_ == 0) nextValueQt();
                } else {  // case 110
                    if (in_.readBit() == 0) {
                        if (f_ == 2) nextValueQt();
                        else nextValueExistingLead();
                    } else {  // case 111
                        if (f_ == 3) nextValueQt();
                        else nextValueNewLead();
                    }
                }
            }
        }
    }

    int storedTrailingZeros_ = 0;
    int totalStoredZeros_ = 0;
    int32_t storedVal_ = 0;
    float floatStoredVal_ = 0;
    int k_ = 2;
    int f_ = 0;
    bool first_ = true;
    bool endOfStream_ = false;
    double twoEpsilon_;
    int runSize_ = 0;
    ZetaInputBitStream in_;

    void nextValueQt() {
        const int zzq = in_.readZeta(k_);
        if (zzq == 0) {
            runSize_ = in_.readZeta(GibbonCompressor::ZETA_K);
            runSize_--;
            return;
        }
        const int q = decodeZigZag(zzq);
        const float recover = static_cast<float>(std::bit_cast<float>(storedVal_) + twoEpsilon_ * q);
        floatStoredVal_ = recover;
        storedVal_ = std::bit_cast<int32_t>(recover);
    }

    void applyXor(uint32_t value) {
        value = shl(value, storedTrailingZeros_);
        const int32_t v = storedVal_ ^ static_cast<int32_t>(value);
        if (v == NAN_INT) {
            endOfStream_ = true;
        } else {
            storedVal_ = v;
            floatStoredVal_ = std::bit_cast<float>(storedVal_);
        }
    }

    void nextValueExistingLead() { applyXor(in_.readInt(32 - totalStoredZeros_)); }

    void nextValueNewLead() {
        const int storedLeadingZeros = static_cast<int>(in_.readInt(4));
        int significantBits = static_cast<int>(in_.readInt(5));
        if (significantBits == 0) significantBits = 32;
        storedTrailingZeros_ = 32 - significantBits - storedLeadingZeros;
        totalStoredZeros_ = storedLeadingZeros + storedTrailingZeros_;
        applyXor(in_.readInt(32 - totalStoredZeros_));
    }
};

}  // namespace gibbon
