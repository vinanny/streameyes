#include "annexb.h"

#include <stdexcept>

std::vector<uint8_t> nal_to_rbsp(const uint8_t* nal, size_t size) {
    std::vector<uint8_t> rbsp;
    rbsp.reserve(size);
    int zeros = 0;
    for (size_t i = 1; i < size; ++i) {
        if (zeros >= 2 && nal[i] == 0x03) {
            zeros = 0;
            continue;
        }
        rbsp.push_back(nal[i]);
        zeros = (nal[i] == 0) ? zeros + 1 : 0;
    }
    return rbsp;
}

namespace {

// 先认 4 字节起始码，避免把 00 00 00 01 看成从第二个 0 开始的 3 字节起始码。
size_t find_start_code(const std::vector<uint8_t>& buf, size_t from, int& sc_size) {
    for (size_t i = from; i + 2 < buf.size(); ++i) {
        if (i + 3 < buf.size() && buf[i] == 0 && buf[i + 1] == 0 && buf[i + 2] == 0 &&
            buf[i + 3] == 1) {
            sc_size = 4;
            return i;
        }
        if (buf[i] == 0 && buf[i + 1] == 0 && buf[i + 2] == 1) {
            sc_size = 3;
            return i;
        }
    }
    sc_size = 0;
    return buf.size();
}

}  // namespace

std::vector<NalUnit> split_annexb(const std::vector<uint8_t>& buf) {
    int sc = 0;
    size_t pos = find_start_code(buf, 0, sc);
    if (pos == buf.size()) {
        throw std::runtime_error("没有找到 Annex B 起始码");
    }

    std::vector<NalUnit> nals;
    while (pos < buf.size()) {
        const size_t nal_begin = pos + static_cast<size_t>(sc);
        int next_sc = 0;
        const size_t next = find_start_code(buf, nal_begin, next_sc);
        if (nal_begin >= buf.size()) {
            break;
        }

        size_t nal_end = (next == buf.size()) ? buf.size() : next;
        // 下一个起始码前面的 0 属于起始码前缀，不是上一个 NAL 的载荷。
        if (next != buf.size()) {
            while (nal_end > nal_begin && buf[nal_end - 1] == 0) {
                --nal_end;
            }
        }
        const size_t nal_size = nal_end - nal_begin;
        if (nal_size > 0) {
            NalUnit nal;
            nal.offset = pos;
            nal.type = buf[nal_begin] & 0x1F;
            nal.nal_ref_idc = (buf[nal_begin] >> 5) & 0x3;
            nal.rbsp = nal_to_rbsp(&buf[nal_begin], nal_size);
            nals.push_back(std::move(nal));
        }

        if (next == buf.size()) {
            break;
        }
        pos = next;
        sc = next_sc;
    }
    return nals;
}
