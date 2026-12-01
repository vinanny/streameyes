#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

struct NalUnit {
    size_t offset = 0;  // 起始码第一个字节在文件中的位置
    int type = 0;
    int nal_ref_idc = 0;
    std::vector<uint8_t> rbsp;  // 已去掉 NAL 头和防竞争字节
};

std::vector<NalUnit> split_annexb(const std::vector<uint8_t>& buf);
