#pragma once
// Port of IntEncoder / UIntEncoder / FloatEncoder / VariableByteEncoder.
// Fixed-width values are big-endian (java.nio.ByteBuffer default), so the binary layout
// matches the Java implementation.
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace xkitsios {
namespace detail {

class ByteWriter {
public:
    void writeInt(int32_t v) { putBE(static_cast<uint32_t>(v)); }

    void writeUInt(int64_t v) {
        if (v < 0 || v > 0xFFFFFFFFLL)
            throw std::out_of_range("Can't save number " + std::to_string(v) + " as unsigned int");
        putBE(static_cast<uint32_t>(v));
    }

    void writeFloat(float f) {
        uint32_t bits;
        std::memcpy(&bits, &f, sizeof bits);
        putBE(bits);
    }

    // Variable-byte code (Lemire's JavaFastPFOR): 7 bits per byte, the last byte has bit 7 set.
    void writeVarByte(int32_t number) {
        uint32_t val = static_cast<uint32_t>(number);
        while (val >= 128) {
            buf_.push_back(static_cast<uint8_t>(val & 0x7F));
            val >>= 7;
        }
        buf_.push_back(static_cast<uint8_t>(val | 0x80));
    }

    std::vector<uint8_t>& bytes() { return buf_; }

private:
    void putBE(uint32_t v) {
        buf_.push_back(static_cast<uint8_t>(v >> 24));
        buf_.push_back(static_cast<uint8_t>(v >> 16));
        buf_.push_back(static_cast<uint8_t>(v >> 8));
        buf_.push_back(static_cast<uint8_t>(v));
    }
    std::vector<uint8_t> buf_;
};

class ByteReader {
public:
    ByteReader(const uint8_t* data, size_t size) : p_(data), n_(size) {}
    explicit ByteReader(const std::vector<uint8_t>& v) : ByteReader(v.data(), v.size()) {}

    int32_t readInt() { return static_cast<int32_t>(getBE()); }
    int64_t readUInt() { return static_cast<int64_t>(getBE()); }

    float readFloat() {
        uint32_t bits = getBE();
        float f;
        std::memcpy(&f, &bits, sizeof f);
        return f;
    }

    int32_t readVarByte() {
        uint32_t number = 0;
        for (int i = 0; i < 5; i++) {
            uint8_t in = next();
            number |= static_cast<uint32_t>(in & 0x7F) << (7 * i);
            if (in & 0x80) break;
        }
        return static_cast<int32_t>(number);
    }

private:
    uint8_t next() {
        if (pos_ >= n_) throw std::runtime_error("corrupt input: unexpected end of data");
        return p_[pos_++];
    }
    uint32_t getBE() {
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) v = (v << 8) | next();
        return v;
    }
    const uint8_t* p_;
    size_t n_;
    size_t pos_ = 0;
};

}  // namespace detail
}  // namespace xkitsios
