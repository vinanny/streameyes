#pragma once

#include "bit_reader.h"

#include <string>
#include <vector>

struct Sps {
    int sps_id = 0;
    int profile_idc = 0;
    int constraint_flags = 0;
    int level_idc = 0;
    std::string profile;
    std::string level;
    int chroma_format_idc = 1;
    int bit_depth_luma = 8;
    int bit_depth_chroma = 8;
    int log2_max_frame_num_minus4 = 0;
    int poc_type = 0;
    int log2_max_pic_order_cnt_lsb_minus4 = 0;
    bool delta_pic_order_always_zero = false;
    int offset_for_non_ref_pic = 0;
    int offset_for_top_to_bottom = 0;
    std::vector<int> offset_for_ref_frame;
    int max_num_ref_frames = 0;
    bool frame_mbs_only = true;
    bool direct_8x8_inference = false;
    int width = 0;
    int height = 0;
    int mb_width = 0;
    int mb_height = 0;
    bool has_frame_rate = false;
    double frame_rate = 0;
    bool video_full_range = false;
};

inline bool high_profile(int profile) {
    switch (profile) {
        case 100:
        case 110:
        case 122:
        case 244:
        case 44:
        case 83:
        case 86:
        case 118:
        case 128:
        case 138:
        case 139:
        case 134:
        case 135:
            return true;
        default:
            return false;
    }
}

inline void skip_scaling_list(BitReader& br, int size) {
    int last = 8;
    int next = 8;
    for (int i = 0; i < size; ++i) {
        if (next != 0) {
            const int delta = br.se();
            next = (last + delta + 256) % 256;
        }
        last = (next == 0) ? last : next;
    }
}

Sps parse_sps(const std::vector<uint8_t>& rbsp);
std::string chroma_name(int chroma_format_idc);
