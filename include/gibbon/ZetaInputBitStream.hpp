#pragma once
#include <bit>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace gibbon {

class ZetaInputBitStream {
public:
    /// Does not copy: the buffer must outlive the stream.
    ZetaInputBitStream(const uint8_t* data, size_t size) : buffer_(data), size_(size) {}

    int readBit() { return static_cast<int>(readFromCurrent(1)); }

    uint32_t readInt(int len) {
        if (fill_ < 16) refill();
        if (len <= fill_) return readFromCurrent(len);
        len -= fill_;
        uint32_t x = readFromCurrent(fill_);

        int i = len >> 3;
        while (i-- != 0) x = (x << 8) | read();

        len &= 7;
        return (x << len) | readFromCurrent(len);
    }

    int readUnary() {
        if (fill_ < 16) refill();
        int x = std::countl_zero(current_ << (32 - fill_));
        if (x < fill_) {  // also works when fill = 0
            fill_ -= x + 1;
            return x;
        }

        x = fill_;
        while ((current_ = read()) == 0) x += 8;
        fill_ = 31 - std::countl_zero(current_);
        x += 7 - fill_;
        return x;
    }

    int readZeta(int k) {
        const int h = readUnary();
        const int hk = h * k;
        const uint32_t left = 1u << hk;
        const uint32_t m = readInt(hk + k - 1);
        if (m < left) return static_cast<int>(m + left - 1);
        return static_cast<int>((m << 1) + static_cast<uint32_t>(readBit()) - 1);
    }

private:
    uint32_t current_ = 0;
    int fill_ = 0;
    const uint8_t* buffer_;
    size_t size_;
    size_t pos_ = 0;
    int overrun_ = 0;

    uint32_t read() {
        if (pos_ >= size_) {
            // Read-ahead (refill) may legitimately touch a few bytes past the end; treat as
            // zero padding, but fail if a decoder keeps reading (corrupt/truncated stream).
            if (++overrun_ > 8) throw std::out_of_range("ZetaInputBitStream: read past end of stream");
            return 0;
        }
        return buffer_[pos_++];
    }

    void refill() {
        if (pos_ < size_ && size_ - pos_ > 1) {
            current_ = (current_ << 16) | (static_cast<uint32_t>(buffer_[pos_]) << 8) | buffer_[pos_ + 1];
            pos_ += 2;
            fill_ += 16;
            return;
        }
        current_ = (current_ << 8) | read();
        fill_ += 8;
        current_ = (current_ << 8) | read();
        fill_ += 8;
    }

    uint32_t readFromCurrent(int len) {
        if (fill_ == 0) {
            current_ = read();
            fill_ = 8;
        }
        fill_ -= len;
        return (current_ >> fill_) & ((1u << len) - 1u);
    }
};

}  // namespace gibbon
