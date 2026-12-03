#pragma once
#include <bit>
#include <cmath>
#include <cstdint>
#include <vector>

namespace gibbon {

class ZetaOutputBitStream {
public:
    static constexpr int ZETA_MAX_PRECOMPUTED = 131072;
    static constexpr int ZETA_THRESHOLD = 1048576;

    ZetaOutputBitStream() = default;

    /// Pads the last byte with zeros. Bytes are then available via bytes().
    void flush() { align(); }

    int align() {
        if (free_ != 8) return writeInCurrent(0, free_);
        return 0;
    }

    int writeBit(bool bit) { return writeInCurrent(bit ? 1u : 0u, 1); }

    int writeInt(uint32_t x, int len) {
        if (len <= free_) return writeInCurrent(x, len);

        int i = len - free_;
        const int queue = i & 7;

        if (free_ != 0) writeInCurrent(x >> i, free_);

        if (queue != 0) {
            i -= queue;
            writeInCurrent(x, queue);
            x >>= queue;
        }

        if (i == 32) write(x >> 24);
        if (i > 23) write(x >> 16);
        if (i > 15) write(x >> 8);
        if (i > 7) write(x);

        return len;
    }

    int writeUnary(int x) {
        if (x < free_) return writeInCurrent(1, x + 1);

        const int shift = free_;
        x -= shift;

        write(current_);
        free_ = 8;
        current_ = 0;

        int i = x >> 3;
        while (i-- != 0) write(0);

        writeInCurrent(1, (x & 7) + 1);

        return x + shift + 1;
    }

    int writeZeta(uint32_t x, int k) {
        if (x < static_cast<uint32_t>(ZETA_MAX_PRECOMPUTED)) {
            const uint32_t z = tables().zeta[k][x];
            return writeInt(z, static_cast<int>(z >> 26));
        }
        const int msb = 31 - std::countl_zero(++x);
        const int h = msb / k;
        const int l = writeUnary(h);
        const uint32_t left = 1u << (h * k);
        return l + (x - left < left ? writeInt(x - left, h * k + k - 1)
                                    : writeInt(x, h * k + k));
    }

    static int zetaKLength(int n, int k) { return tables().zetaKLength[k][n]; }

    const std::vector<uint8_t>& bytes() const { return buffer_; }
    std::vector<uint8_t> takeBytes() { return std::move(buffer_); }

private:
    uint32_t current_ = 0;
    int free_ = 8;
    std::vector<uint8_t> buffer_;

    void write(uint32_t b) { buffer_.push_back(static_cast<uint8_t>(b)); }

    int writeInCurrent(uint32_t b, int len) {
        free_ -= len;
        current_ |= (b & ((1u << len) - 1u)) << free_;
        if (free_ == 0) {
            write(current_);
            free_ = 8;
            current_ = 0;
        }
        return len;
    }

    static uint32_t getZeta(int k, uint32_t n) {
        const uint32_t val = n + 1;
        const int msb = 31 - std::countl_zero(val);
        const int h = msb / k;

        const uint32_t unaryBits = 1;
        const int unaryLen = h + 1;
        const uint32_t left = 1u << (h * k);

        uint32_t payload;
        int payloadLen;
        if (val - left < left) {
            payload = val - left;
            payloadLen = h * k + k - 1;
        } else {
            payload = val;
            payloadLen = h * k + k;
        }
        const uint32_t encodedBits = (unaryBits << payloadLen) | payload;
        const uint32_t totalLen = static_cast<uint32_t>(unaryLen + payloadLen);
        return (totalLen << 26) | (encodedBits & 0x03FFFFFFu);
    }

    struct Tables {
        std::vector<uint32_t> zeta[6];
        std::vector<int> zetaKLength[6];
        Tables() {
            for (int k = 2; k <= 5; k++) {
                zeta[k].resize(ZETA_MAX_PRECOMPUTED);
                for (int x = 0; x < ZETA_MAX_PRECOMPUTED; x++)
                    zeta[k][x] = getZeta(k, static_cast<uint32_t>(x));
                zetaKLength[k].resize(ZETA_THRESHOLD + 1);
                for (int n = 0; n <= ZETA_THRESHOLD; n++) {
                    int l = static_cast<int>(
                        std::ceil((std::log(n + 1.0) / std::log(2.0)) / k));
                    zetaKLength[k][n] = (l - 1) * (k + 1) + 1;
                }
            }
        }
    };

    static const Tables& tables() {
        static const Tables t;  // thread-safe lazy init
        return t;
    }
};

}  // namespace gibbon
