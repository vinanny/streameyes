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

// nal 的第一个字节是 NAL 头。去掉头和防竞争字节。
std::vector<uint8_t> nal_to_rbsp(const uint8_t* nal, size_t size);
