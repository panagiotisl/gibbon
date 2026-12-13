// Port of algorithms.DeXOR.encoder.DoubleDeXOREncoder (Native / Skippable / Buffered).
#pragma once
#include <cmath>
#include <cstdint>
#include <vector>

#include "bit_stream.hpp"
#include "dexor_config.hpp"
#include "dexor_tools.hpp"

namespace dexor {

class Encoder {
public:
    explicit Encoder(Config cfg = Config()) : cfg_(cfg) {
        if (cfg_.buffer_bits > 0) {
            buffer_.assign(size_t(1) << cfg_.buffer_bits, 0.0);
            method_ = Buffered;
        } else if (cfg_.skip_available >= 0) {
            method_ = Skippable;
        }
    }

    void reserve(size_t bytes) { out_.reserve(bytes); }

    // Encodes one value; returns the number of bits written for it.
    int encode(double value) {
        if (method_ == Skippable && skip_) {
            exceptionHandle(value);
            return out_.track_bits();
        }
        bool ok = false;
        if (std::isfinite(value)) {
            try {
                ok = (method_ == Buffered) ? decimalXorBuffered(value) : decimalXor(value);
            } catch (const tools::PowerOutOfRange&) {
                ok = false;  // value outside the supported decimal range -> exception path
            }
        }
        if (!ok) {
            out_.write(true);  // "11" = exception
            out_.write(true);
            if (method_ == Skippable) {
                ++exception_times_;
                if (exception_times_ >= cfg_.skip_available) skip_ = true;
            }
            exceptionHandle(value);
        }
        return out_.track_bits();
    }

    // Pads the last byte; call once after the last value.
    void flush() { out_.flush(); }

    const std::vector<uint8_t>& bytes() const { return out_.bytes(); }
    uint64_t bit_count() const { return out_.bit_count(); }

private:
    enum Method { Native, Skippable, Buffered };

    void exceptionHandle(double value) {
        uint64_t lv = tools::doubleToBits(value);
        int64_t exp = static_cast<int64_t>(tools::segment(lv, 2, 12));
        int64_t delta = exp - previous_exp_;
        int bias = tools::getP2(EL_ - 1) - 1;
        if (delta >= -bias && delta <= bias) {
            out_.write(delta + bias, EL_);
            out_.write((lv >> 63) != 0);
            out_.write(lv, 52);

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
            out_.write(static_cast<int64_t>(tools::getP2(EL_) - 1), EL_);
            out_.write(lv, 64);
            contract_step_ = 0;
            if (EL_ < 10) EL_++;
        }
        previous_exp_ = exp;
    }

    // Guard (not in the Java code): q must fit the 5-bit field (q + 20 in 0..31) and beta must fit
    // decimalBits(delta) bits, otherwise the decoder would reconstruct a wrong value. Such values
    // simply take the exception path instead.
    static bool representable(int q, int delta, int64_t beta) {
        if (q < -20 || q > 11) return false;
        int bits = tools::decimalBits(delta);
        return (static_cast<uint64_t>(beta) >> bits) == 0;
    }

    // Writes the control bits + payload. Returns false (nothing written) on exception.
    bool decimalXor(double value) {
        int q = tools::getEnd(value, previous_q_);

        int delta = 0;
        double alpha = 0;
        while (delta < 16) {
            double pow = tools::getP10(q + delta);
            int64_t a = tools::truncate(value / pow);
            int64_t b = tools::truncate(previous_value_ / pow);
            if (a == b) {
                alpha = static_cast<double>(a) * pow;
                break;
            }
            delta++;
        }
        double pow = tools::getP10(q);
        double residual = value - alpha;
        int64_t beta = tools::javaRound(residual / pow);

        if (delta >= 16 || tools::comp(alpha + static_cast<double>(beta) * pow, value, pow) != 0)
            return false;

        beta = beta < 0 ? static_cast<int64_t>(0 - static_cast<uint64_t>(beta)) : beta;
        if (!representable(q, delta, beta)) return false;
        bool flag = (q == previous_q_);
        if (flag && delta == previous_delta_) {
            out_.write(true);  // "10": same q and delta
            out_.write(false);
        } else {
            out_.write(false);  // "0x"
            out_.write(flag);
            if (!flag) {  // "00"
                out_.write(q + 20, 5);
                previous_q_ = q;
            }
            out_.write(delta, 4);
            previous_delta_ = delta;
        }

        if (tools::comp(alpha, 0) == 0) out_.write(value > 0);  // sign

        out_.write(beta, tools::decimalBits(delta));
        previous_value_ = value;
        if (method_ == Skippable) exception_times_ = 0;
        return true;
    }

    bool decimalXorBuffered(double value) {
        int q = tools::getEnd(value, previous_q_);

        int delta = 0;
        double alpha = 0;
        int id = 0;

        while (delta < 16) {
            double pow = tools::getP10(q + delta);
            int64_t a = tools::truncate(value / pow);
            int64_t b = tools::truncate(buffer_[0] / pow);
            if (a == b) {
                alpha = static_cast<double>(a) * pow;
                break;
            }
            delta++;
        }

        double pow = tools::getP10(q + delta - 1);
        int64_t a = tools::truncate(value / pow);

        for (int i = 1; delta > 0 && i < static_cast<int>(buffer_.size()); i++) {
            int64_t b = tools::truncate(buffer_[i] / pow);
            while (delta > 0 && a == b) {
                alpha = static_cast<double>(a) * pow;
                id = i;
                delta--;
                pow = tools::getP10(q + delta - 1);
                a = tools::truncate(value / pow);
                b = tools::truncate(buffer_[i] / pow);
            }
        }

        double q_pow = tools::getP10(q);
        double residual = value - alpha;
        int64_t beta = tools::javaRound(residual / q_pow);

        if (delta >= 16 ||
            tools::comp(alpha + static_cast<double>(beta) * q_pow, value, q_pow) != 0)
            return false;

        beta = beta < 0 ? static_cast<int64_t>(0 - static_cast<uint64_t>(beta)) : beta;
        if (!representable(q, delta, beta)) return false;
        bool flag = (q == previous_q_);
        if (flag && delta == previous_delta_) {
            out_.write(true);
            out_.write(false);
            out_.write(id, cfg_.buffer_bits);
        } else {
            out_.write(false);
            out_.write(flag);
            out_.write(id, cfg_.buffer_bits);
            if (!flag) {
                out_.write(q + 20, 5);
                previous_q_ = q;
            }
            out_.write(delta, 4);
            previous_delta_ = delta;
        }

        if (tools::comp(alpha, 0) == 0) out_.write(value > 0);

        out_.write(beta, tools::decimalBits(delta));
        buffer_[total_++] = value;
        total_ %= buffer_.size();
        return true;
    }

    Config cfg_;
    Method method_ = Native;
    BitWriter out_;

    double previous_value_ = 0;
    int previous_q_ = 0;
    int previous_delta_ = 0;
    int64_t previous_exp_ = 1023;
    int EL_ = 1;
    int contract_step_ = 0;
    bool skip_ = false;
    int exception_times_ = 0;
    std::vector<double> buffer_;
    size_t total_ = 0;
};

}  // namespace dexor
