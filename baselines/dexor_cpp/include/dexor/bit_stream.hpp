// Bit-level writer/reader (MSB first), equivalent to utils.StreamWriter / StreamReader
// of the Java project but fully in memory.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace dexor {

class BitWriter {
public:
    void reserve(size_t bytes) { buf_.reserve(bytes); }

    void write(bool b) {
        ++bits_;
        put(b ? 1u : 0u, 1);
    }

    // Writes the low `size` bits of `value`, MSB first (size in 0..64).
    void write(uint64_t value, int size) {
        if (size <= 0) return;
        bits_ += static_cast<uint64_t>(size);
        if (size < 64) value &= (uint64_t(1) << size) - 1;
        if (size > 32) {
            put(value >> 32, size - 32);
            put(value & 0xFFFFFFFFu, 32);
        } else {
            put(value, size);
        }
    }
    void write(int64_t value, int size) { write(static_cast<uint64_t>(value), size); }
    void write(int value, int size) { write(static_cast<uint64_t>(static_cast<int64_t>(value)), size); }

    // Returns bits written since the previous call (Java: track_bits()).
    int track_bits() {
        int b = static_cast<int>(bits_ - tracked_);
        tracked_ = bits_;
        return b;
    }

    // Pads the last byte with zeros (Java: clear()). Safe to call once at the end.
    void flush() {
        if (accBits_ > 0) {
            buf_.push_back(static_cast<uint8_t>((acc_ << (8 - accBits_)) & 0xFF));
            acc_ = 0;
            accBits_ = 0;
        }
    }

    const std::vector<uint8_t>& bytes() const { return buf_; }
    uint64_t bit_count() const { return bits_; }

private:
    void put(uint64_t v, int n) {  // n <= 32
        acc_ = (acc_ << n) | v;
        accBits_ += n;
        while (accBits_ >= 8) {
            buf_.push_back(static_cast<uint8_t>((acc_ >> (accBits_ - 8)) & 0xFF));
            accBits_ -= 8;
        }
        acc_ &= (uint64_t(1) << accBits_) - 1;
    }

    std::vector<uint8_t> buf_;
    uint64_t acc_ = 0;
    int accBits_ = 0;
    uint64_t bits_ = 0;
    uint64_t tracked_ = 0;
};

class BitReader {
public:
    BitReader(const uint8_t* data, size_t size) : data_(data), size_(size) {}
    explicit BitReader(const std::vector<uint8_t>& v) : data_(v.data()), size_(v.size()) {}

    // Reads `n` bits (0..64) as an unsigned value. Reads past the end yield zeros.
    uint64_t readLong(int n) {
        uint64_t r = 0;
        while (n > 0) {
            size_t byte = pos_ >> 3;
            int avail = 8 - static_cast<int>(pos_ & 7);
            int take = n < avail ? n : avail;
            uint32_t b = byte < size_ ? data_[byte] : 0u;
            r = (r << take) | ((b >> (avail - take)) & ((1u << take) - 1u));
            pos_ += static_cast<size_t>(take);
            n -= take;
        }
        return r;
    }
    int readInt(int n) { return static_cast<int>(readLong(n)); }
    bool readBoolean() { return readLong(1) != 0; }

private:
    const uint8_t* data_;
    size_t size_;
    size_t pos_ = 0;
};

}  // namespace dexor
