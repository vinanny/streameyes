#pragma once

#include "pps.h"
#include "sps.h"

#include <map>
#include <string>
#include <vector>

struct MbSlice {
    std::vector<uint8_t> rbsp;
    int nal_type = 0;
    int nal_ref_idc = 0;
};

// 从当前 IDR 到目标帧。宏块解析只用这些片，JSON 只含目标帧。
struct MbPicture {
    int index = 0;
    int poc = 0;
    int frame_num = 0;
    bool idr = false;
    bool reference = false;
    std::vector<MbSlice> slices;
};

std::string macroblocks_of(const std::map<int, Sps>& sps_by_id,
                           const std::map<int, Pps>& pps_by_id,
                           const std::vector<MbPicture>& gop,
                           int target);
