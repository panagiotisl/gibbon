// Minimal MSB-first bit streams, bit-compatible with the Java
// gr.aueb.delorean.chimp.OutputBitStream / InputBitStream pair for the calls
// Camel uses (writeBit / writeInt / writeLong, readBit / readInt / readLong).
#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <vector>

namespace camel {

class BitOutputStream {
public:
    // Writes the low `len` bits (0..64) of `x`, most significant bit first.
    void writeBits(std::uint64_t x, int len) {
        while (len > 0) {
            const int take = len < free_ ? len : free_;
            const std::uint32_t chunk =
                static_cast<std::uint32_t>(x >> (len - take)) & ((1u << take) - 1u);
            current_ |= chunk << (free_ - take);
            free_ -= take;
            len -= take;
            writtenBits_ += static_cast<std::size_t>(take);
            if (free_ == 0) {
                buffer_.push_back(static_cast<std::uint8_t>(current_));
                current_ = 0;
                free_ = 8;
            }
        }
    }

    void writeBit(bool bit) { writeBits(bit ? 1u : 0u, 1); }

    // Pads the last byte with zeros so the stream is byte aligned.
    void flush() {
        if (free_ != 8) writeBits(0, free_);
    }

    std::size_t writtenBits() const { return writtenBits_; }
    const std::vector<std::uint8_t>& buffer() const { return buffer_; }

private:
    std::vector<std::uint8_t> buffer_;
    std::uint32_t current_ = 0;
    int free_ = 8;
    std::size_t writtenBits_ = 0;
};

class BitInputStream {
public:
    BitInputStream(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}

    // Reads `len` bits (0..64), most significant bit first.
    std::uint64_t readBits(int len) {
        std::uint64_t x = 0;
        while (len > 0) {
            const std::size_t byteIdx = bitPos_ >> 3;
            if (byteIdx >= size_) throw std::out_of_range("BitInputStream: read past end of data");
            const int avail = 8 - static_cast<int>(bitPos_ & 7);
            const int take = len < avail ? len : avail;
            const std::uint32_t chunk =
                (static_cast<std::uint32_t>(data_[byteIdx]) >> (avail - take)) & ((1u << take) - 1u);
            x = (x << take) | chunk;
            bitPos_ += static_cast<std::size_t>(take);
            len -= take;
        }
        return x;
    }

    int readBit() { return static_cast<int>(readBits(1)); }
    int readInt(int len) { return static_cast<int>(readBits(len)); }
    std::uint64_t readLong(int len) { return readBits(len); }

private:
    const std::uint8_t* data_;
    std::size_t size_;
    std::size_t bitPos_ = 0;
};

}  // namespace camel
