// Port of algorithms.DeXOR.decoder.DoubleDeXORDecoder (Native / Skippable / Buffered).
#pragma once
#include <cstdint>
#include <vector>

#include "bit_stream.hpp"
#include "dexor_config.hpp"
#include "dexor_tools.hpp"

namespace dexor {

class Decoder {
public:
    Decoder(const uint8_t* data, size_t size, Config cfg = Config())
        : in_(data, size), cfg_(cfg) {
        if (cfg_.buffer_bits > 0) {
            buffer_.assign(size_t(1) << cfg_.buffer_bits, 0.0);
            method_ = Buffered;
        } else if (cfg_.skip_available >= 0) {
            method_ = Skippable;
        }
    }
    Decoder(const std::vector<uint8_t>& v, Config cfg = Config())
        : Decoder(v.data(), v.size(), cfg) {}

    // The stream carries no length: the caller must know how many values to decode.
    // Never throws: if the stream is out of sync with the encoder (which the published DeXOR can
    // cause, because the encoder predicts from the original value and the decoder from the decoded
    // one) the value is returned as 0.0 and error_count() is incremented.
    double decode() {
        try {
            switch (method_) {
                case Buffered: return decodeBuffered();
                case Skippable: return decodeSkippable();
                default: return decodeNative();
            }
        } catch (const tools::PowerOutOfRange&) {
            ++errors_;
            return 0.0;
        }
    }

    size_t error_count() const { return errors_; }

private:
    enum Method { Native, Skippable, Buffered };

    double exceptionDecode() {
        int bias = tools::getP2(EL_ - 1) - 1;
        int64_t delta = static_cast<int64_t>(in_.readInt(EL_)) - bias;
        uint64_t lv;
        if (delta >= -bias && delta <= bias) {
            previous_exp_ += delta;
            lv = in_.readLong(1);
            lv = (lv << 11) | static_cast<uint64_t>(previous_exp_);
            uint64_t seg = in_.readLong(52);
            lv = (lv << 52) | seg;

            if (EL_ > 1) {
                int su_bias = tools::getP2(EL_ - 2) - 1;
                if (delta >= -su_bias && delta <= su_bias) {
                    contract_step_++;
                } else {
                    contract_step_ = 0;
                }
                if (contract_step_ == cfg_.rho) {
                    EL_--;
                    contract_step_ = 0;
                }
            }
        } else {
            lv = in_.readLong(64);
            previous_exp_ = static_cast<int64_t>(tools::segment(lv, 2, 12));
            // The encoder resets contract_step unconditionally here (the Java decoder only did
            // so when EL < 10, which could desynchronise the two sides at EL == 10).
            contract_step_ = 0;
            if (EL_ < 10) EL_++;
        }
        return tools::bitsToDouble(lv);
    }

    double readPayload() {
        int64_t sign = previous_alpha_ > 0 ? 1 : -1;
        if (tools::comp(previous_alpha_, 0) == 0) sign = in_.readBoolean() ? 1 : -1;
        int64_t beta_star = sign * static_cast<int64_t>(in_.readLong(tools::decimalBits(previous_delta_)));
        double beta = static_cast<double>(beta_star) * tools::getP10(previous_q_);
        previous_value_ = previous_alpha_ + beta;
        return previous_value_;
    }

    double decodeNative() {
        int con = in_.readInt(2);
        if (con == 3) return exceptionDecode();
        if (con == 0 || con == 1) {
            if (con == 0) previous_q_ = in_.readInt(5) - 20;
            previous_delta_ = in_.readInt(4);
            double pow = tools::getP10(previous_q_ + previous_delta_);
            previous_alpha_ = static_cast<double>(tools::truncate(previous_value_ / pow)) * pow;
        }
        return readPayload();
    }

    double decodeSkippable() {
        if (skip_) return exceptionDecode();
        int con = in_.readInt(2);
        if (con == 3) {
            exception_times_++;
            if (exception_times_ >= cfg_.skip_available) skip_ = true;
            return exceptionDecode();
        }
        exception_times_ = 0;
        if (con == 0 || con == 1) {
            if (con == 0) previous_q_ = in_.readInt(5) - 20;
            previous_delta_ = in_.readInt(4);
            double pow = tools::getP10(previous_q_ + previous_delta_);
            previous_alpha_ = static_cast<double>(tools::truncate(previous_value_ / pow)) * pow;
        }
        return readPayload();
    }

    double decodeBuffered() {
        int con = in_.readInt(2);
        if (con == 3) return exceptionDecode();

        int id = in_.readInt(cfg_.buffer_bits);
        previous_value_ = buffer_[static_cast<size_t>(id)];

        if (con == 0 || con == 1) {
            if (con == 0) previous_q_ = in_.readInt(5) - 20;
            previous_delta_ = in_.readInt(4);
        }
        double pow = tools::getP10(previous_q_ + previous_delta_);
        previous_alpha_ = static_cast<double>(tools::truncate(previous_value_ / pow)) * pow;

        double v = readPayload();
        buffer_[total_++] = v;
        total_ %= buffer_.size();
        return v;
    }

    BitReader in_;
    Config cfg_;
    Method method_ = Native;

    double previous_value_ = 0;
    int previous_q_ = 0;
    int previous_delta_ = 0;
    double previous_alpha_ = 0;
    int64_t previous_exp_ = 1023;
    int EL_ = 1;
    int contract_step_ = 0;
    bool skip_ = false;
    int exception_times_ = 0;
    std::vector<double> buffer_;
    size_t total_ = 0;
    size_t errors_ = 0;
};

}  // namespace dexor
