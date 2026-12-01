#pragma once

#include <cstdint>
#include <vector>

// 一条 H.264 视频轨。SPS/PPS 来自 avcC，样本在原文件中的位置单独记下。
struct ParameterSet {
    std::vector<uint8_t> nal;
    uint64_t offset = 0;
    uint32_t bytes = 0;
};

struct AvcTrack {
    int nal_length_size = 0;
    std::vector<ParameterSet> sps;
    std::vector<ParameterSet> pps;
    struct Sample {
        uint64_t offset = 0;
        uint32_t size = 0;
        uint32_t duration = 0;
    };
    std::vector<Sample> samples;
    uint32_t timescale = 0;
    bool saw_moof = false;
    bool found = false;
};

// 不是 MP4 时返回 false，调用方再按 Annex-B 处理。
// 是 MP4 但没有可用的 H.264 轨时抛出中文错误。
bool read_avc_track(const std::vector<uint8_t>& file, AvcTrack& track);
