#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "Utils.hpp"
#include "ZetaOutputBitStream.hpp"

namespace gibbon {

class GibbonCompressor {
public:
    static constexpr int ZETA_K = 2;
    static constexpr int RUNSIZE = 11;
    long totalXorTime_{0};
    int totalXors_{0};

    std::array<int, 4> cases{0, 0, 0, 0};

    GibbonCompressor(double epsilon, int k, int f)
        : epsilon_(epsilon),
          twoEpsilon_(2 * epsilon),
          invTwoEpsilon_(1 / (2 * epsilon)),
          k_(k),
          f_(f) {
        for (int power = 30; power > -30; power--) {
            if (std::pow(2.0, power) < epsilon) {
                positionOfError_ = power + 23;
                break;
            }
        }
        for (int i = 0; i < 32; i++) {
            spacePowers_[i] = (i >= 31) ? std::numeric_limits<int32_t>::max() - 1
                                        : static_cast<int32_t>((1u << i) - 1u);
        }
        zqqs_.reserve(1000);
    }

    void addValue(float value) {
        if (first_) {
            out_.writeInt(static_cast<uint32_t>(k_ - 2), 2);
            out_.writeInt(static_cast<uint32_t>(f_), 2);
            first_ = false;
            storedVal_ = floatToIntBits(value);
            floatStoredVal_ = value;
            out_.writeInt(static_cast<uint32_t>(storedVal_), 32);
        } else {
            compressValue(value);
        }
    }

    /// Flushes pending state and returns the compressed bytes.
    std::vector<uint8_t> close() {
        flushRun();
        runSize_ = 0;
        addValue(std::numeric_limits<float>::quiet_NaN());
        out_.writeBit(false);
        out_.flush();
        return out_.bytes();
    }

    int getK() {
        const double median = findMedian(zqqs_);
        if (median < 16) return 2;
        if (median < 64) return 3;
        if (median < 512) return 4;
        return 5;
    }

    int getBestMode() const {
        int maxIndex = 0;
        for (int i = 1; i < static_cast<int>(cases.size()); i++)
            if (cases[i] > cases[maxIndex]) maxIndex = i;
        return maxIndex;
    }

    static int encodeZigZag(int value) {
        return static_cast<int>((static_cast<uint32_t>(value) << 1) ^ static_cast<uint32_t>(value >> 31));
    }

    static double findMedian(std::vector<int>& numbers) {
        if (numbers.empty()) return 0;
        std::sort(numbers.begin(), numbers.end());
        const size_t size = numbers.size();
        const size_t middle = size / 2;
        if (size % 2 != 0) return numbers[middle];
        return (static_cast<double>(numbers[middle - 1]) + numbers[middle]) / 2.0;
    }

private:
    int storedLeadingZeros_ = std::numeric_limits<int>::max();
    int storedTrailingZeros_ = 0;
    int totalStoredZeros_ = 0;
    int32_t storedVal_ = 0;
    float floatStoredVal_ = 0;
    bool first_ = true;
    int runSize_ = 0;
    std::vector<int> zqqs_;
    ZetaOutputBitStream out_;
    int positionOfError_ = 0;
    double epsilon_;
    double twoEpsilon_;
    double invTwoEpsilon_;
    int k_;
    int f_;
    std::array<int32_t, 32> spacePowers_{};

    void flushRun() {
        if (runSize_ > RUNSIZE) {
            cases[0] += 1;
            writeQuantizedValue(f_);
            out_.writeZeta(0, k_);
            out_.writeZeta(static_cast<uint32_t>(runSize_), ZETA_K);
        } else {
            cases[0] += runSize_;
            for (int i = 0; i < runSize_; i++) writeSameValue(f_);
        }
    }

    void compressValue(float value) {
        // if value is within error of the previous value, reuse the previous value
        if (std::fabs(static_cast<double>(value - floatStoredVal_)) < epsilon_) {
            runSize_++;
            return;
        }
        flushRun();
        runSize_ = 0;
        compressValueQtOrXor(value);
    }

    void compressValueQtOrXor(float floatValue) {
        const int q = roundToInt(static_cast<double>(floatValue - floatStoredVal_) * invTwoEpsilon_);
        const int zzq = encodeZigZag(q);
        const float recoverValue = static_cast<float>(floatStoredVal_ + twoEpsilon_ * q);

        // const auto start = std::chrono::steady_clock::now();
        int32_t value = std::bit_cast<int32_t>(floatValue);
        const int exponent = static_cast<int>((std::bit_cast<uint32_t>(floatValue) >> 23) & 0xFF) - 127;
        const int space = std::min(23, positionOfError_ - exponent);

        if (space > 0) {
            value = (value >> space) << space;  // arithmetic shift, as in Java
            value = value | (storedVal_ & spacePowers_[space]);
        }
        const uint32_t xr = static_cast<uint32_t>(storedVal_ ^ value);

        int leadingZeros = std::countl_zero(xr);
        const int trailingZeros = std::countr_zero(xr);
        // totalXorTime_ += (std::chrono::steady_clock::now() - start).count();
        // totalXors_ += 1;
        if (leadingZeros >= 16) leadingZeros = 15;
        const int totalZeros = leadingZeros + trailingZeros;

        const bool withinError = !(std::fabs(static_cast<double>(recoverValue - floatValue)) >= epsilon_);

        if ((leadingZeros >= storedLeadingZeros_ && trailingZeros >= storedTrailingZeros_) &&
            totalZeros < totalStoredZeros_ + 9) {
            const int significantBits = 32 - totalStoredZeros_;
            if (zzq >= 0 && zzq < ZetaOutputBitStream::ZETA_THRESHOLD &&
                ZetaOutputBitStream::zetaKLength(zzq, k_) + 2 < significantBits && withinError) {
                cases[1] += 1;
                writeQuantizedValue(f_);
                out_.writeZeta(static_cast<uint32_t>(zzq), k_);
                floatStoredVal_ = recoverValue;
                storedVal_ = floatToIntBits(floatStoredVal_);
                zqqs_.push_back(zzq);
                return;
            }
            cases[2] += 1;
            writeExistingLead(f_);
            const uint32_t temp = shr(xr, storedTrailingZeros_);
            out_.writeInt(temp, significantBits);
        } else {
            const int significantBits = 32 - totalZeros;
            if (zzq >= 0 && zzq < ZetaOutputBitStream::ZETA_THRESHOLD &&
                ZetaOutputBitStream::zetaKLength(zzq, k_) + 2 < 9 + significantBits && withinError) {
                cases[1] += 1;
                writeQuantizedValue(f_);
                out_.writeZeta(static_cast<uint32_t>(zzq), k_);
                floatStoredVal_ = recoverValue;
                storedVal_ = floatToIntBits(floatStoredVal_);
                zqqs_.push_back(zzq);
                return;
            }
            cases[3] += 1;
            writeNewLead(f_);
            out_.writeInt(static_cast<uint32_t>(leadingZeros), 4);
            out_.writeInt(significantBits == 32 ? 0u : static_cast<uint32_t>(significantBits), 5);
            const uint32_t temp = shr(xr, trailingZeros);
            out_.writeInt(temp, significantBits);
            storedLeadingZeros_ = leadingZeros;
            storedTrailingZeros_ = trailingZeros;
            totalStoredZeros_ = storedLeadingZeros_ + storedTrailingZeros_;
        }
        storedVal_ = value;
        floatStoredVal_ = std::bit_cast<float>(storedVal_);
    }

    void writeSameValue(int f) {
        if (f == 0) writeCase0();
        else writeCase10();
    }

    void writeQuantizedValue(int f) {
        switch (f) {
            case 0: writeCase10(); break;
            case 1: writeCase0(); break;
            case 2: writeCase110(); break;
            case 3: writeCase111(); break;
        }
    }

    void writeExistingLead(int f) {
        if (f == 2) writeCase0();
        else writeCase110();
    }

    void writeNewLead(int f) {
        if (f == 3) writeCase0();
        else writeCase111();
    }

    void writeCase0() { out_.writeBit(false); }
    void writeCase10() { out_.writeInt(2, 2); }
    void writeCase110() { out_.writeInt(6, 3); }
    void writeCase111() { out_.writeInt(7, 3); }
};

}  // namespace gibbon
