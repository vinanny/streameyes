#pragma once

#include <cstdint>
#include <stdexcept>
#include <vector>

// 按位读取 RBSP。越界或 exp-golomb 过长时抛出中文错误，不返回 0。
class BitReader {
public:
    explicit BitReader(const std::vector<uint8_t>& data) : data_(data) {}

    uint32_t u(int n) {
        if (n < 0 || n > 32) {
            throw std::runtime_error("码流提前结束");
        }
        uint32_t value = 0;
        for (int i = 0; i < n; ++i) {
            value = (value << 1) | next_bit();
        }
        return value;
    }

    uint32_t ue() {
        int zeros = 0;
        while (next_bit() == 0) {
            if (++zeros > 31) {
                throw std::runtime_error("exp-golomb 过长");
            }
        }
        if (zeros == 0) {
            return 0;
        }
        return ((1u << zeros) - 1u) + u(zeros);
    }

    int32_t se() {
        const uint32_t code = ue();
        if (code & 1u) {
            return static_cast<int32_t>((code + 1u) / 2u);
        }
        return -static_cast<int32_t>(code / 2u);
    }

    // 看后面的 n 位，不往前走。码流不够时抛中文错误。
    uint32_t peek(int n) const {
        if (n < 0 || n > 24) {
            throw std::runtime_error("码流提前结束");
        }
        uint32_t value = 0;
        size_t b = byte_;
        int bi = bit_;
        for (int i = 0; i < n; ++i) {
            if (b >= data_.size()) {
                throw std::runtime_error("码流提前结束");
            }
            value = (value << 1) | ((data_[b] >> (7 - bi)) & 1u);
            if (++bi == 8) {
                bi = 0;
                ++b;
            }
        }
        return value;
    }

    size_t bits_left() const {
        if (byte_ >= data_.size()) {
            return 0;
        }
        return (data_.size() - byte_) * 8 - static_cast<size_t>(bit_);
    }

    void byte_align() {
        if (bit_ != 0) {
            bit_ = 0;
            ++byte_;
        }
    }

    // 后面除了 rbsp 的停止位和填充 0，还有没有宏块数据。
    bool more_rbsp_data() const {
        if (byte_ >= data_.size()) {
            return false;
        }
        size_t b = byte_;
        int bi = bit_;
        auto next = [&]() -> int {
            if (b >= data_.size()) {
                return -1;
            }
            const int bit = (data_[b] >> (7 - bi)) & 1;
            if (++bi == 8) {
                bi = 0;
                ++b;
            }
            return bit;
        };
        const int first = next();
        if (first < 0) {
            return false;
        }
        if (first == 0) {
            return true;
        }
        int bit = 0;
        while ((bit = next()) >= 0) {
            if (bit != 0) {
                return true;
            }
        }
        return false;
    }

private:
    uint32_t next_bit() {
        if (byte_ >= data_.size()) {
            throw std::runtime_error("码流提前结束");
        }
        const uint32_t bit = (data_[byte_] >> (7 - bit_)) & 1u;
        if (++bit_ == 8) {
            bit_ = 0;
            ++byte_;
        }
        return bit;
    }

    const std::vector<uint8_t>& data_;
    size_t byte_ = 0;
    int bit_ = 0;
};
