#include "sps.h"

#include <stdexcept>

namespace {

std::string profile_name(int profile, int constraint) {
    switch (profile) {
        case 66:
            return (constraint & 0x40) ? "Constrained Baseline" : "Baseline";
        case 77:
            return "Main";
        case 88:
            return "Extended";
        case 100:
            return ((constraint & 0x08) && (constraint & 0x04)) ? "Constrained High" : "High";
        case 110:
            return "High 10";
        case 122:
            return "High 4:2:2";
        case 244:
            return "High 4:4:4";
        case 44:
            return "CAVLC 4:4:4";
        default:
            return "Profile " + std::to_string(profile);
    }
}

std::string level_name(int level_idc, int constraint) {
    // level_idc 9，或 Baseline 且 constraint_set3 时的 11，都表示 Level 1b。
    if (level_idc == 9 || (level_idc == 11 && (constraint & 0x10))) {
        return "1b";
    }
    return std::to_string(level_idc / 10) + "." + std::to_string(level_idc % 10);
}

uint32_t limited_ue(BitReader& br, uint32_t max_value) {
    const uint32_t value = br.ue();
    if (value > max_value) {
        throw std::runtime_error("码流提前结束");
    }
    return value;
}

void parse_hrd(BitReader& br) {
    const uint32_t cpb_cnt = limited_ue(br, 31);
    br.u(4);
    br.u(4);
    for (uint32_t i = 0; i <= cpb_cnt; ++i) {
        br.ue();
        br.ue();
        br.u(1);
    }
    br.u(5);
    br.u(5);
    br.u(5);
    br.u(5);
}

void parse_vui(BitReader& br, Sps& sps) {
    if (br.u(1)) {
        const uint32_t aspect = br.u(8);
        if (aspect == 255) {
            br.u(16);
            br.u(16);
        }
    }
    if (br.u(1)) {
        br.u(1);
    }
    if (br.u(1)) {
        br.u(3);
        sps.video_full_range = br.u(1) != 0;
        if (br.u(1)) {
            br.u(8);
            br.u(8);
            br.u(8);
        }
    }
    if (br.u(1)) {
        br.ue();
        br.ue();
    }
    if (br.u(1)) {
        const uint32_t units = br.u(32);
        const uint32_t scale = br.u(32);
        br.u(1);
        if (units != 0) {
            sps.has_frame_rate = true;
            sps.frame_rate = static_cast<double>(scale) / (2.0 * static_cast<double>(units));
        }
    }
    const bool nal_hrd = br.u(1) != 0;
    if (nal_hrd) {
        parse_hrd(br);
    }
    const bool vcl_hrd = br.u(1) != 0;
    if (vcl_hrd) {
        parse_hrd(br);
    }
    if (nal_hrd || vcl_hrd) {
        br.u(1);
    }
    if (br.u(1)) {
        br.u(1);
        br.ue();
        br.ue();
        br.ue();
        br.ue();
        br.ue();
        br.ue();
    }
}

}  // namespace

std::string chroma_name(int chroma_format_idc) {
    switch (chroma_format_idc) {
        case 0:
            return "4:0:0";
        case 1:
            return "4:2:0";
        case 2:
            return "4:2:2";
        case 3:
            return "4:4:4";
        default:
            return "unknown";
    }
}

Sps parse_sps(const std::vector<uint8_t>& rbsp) {
    BitReader br(rbsp);
    Sps sps;
    sps.profile_idc = static_cast<int>(br.u(8));
    sps.constraint_flags = static_cast<int>(br.u(8));
    sps.level_idc = static_cast<int>(br.u(8));
    sps.profile = profile_name(sps.profile_idc, sps.constraint_flags);
    sps.level = level_name(sps.level_idc, sps.constraint_flags);
    sps.sps_id = static_cast<int>(limited_ue(br, 31));

    int chroma = 1;
    bool separate_colour_plane = false;
    if (high_profile(sps.profile_idc)) {
        chroma = static_cast<int>(limited_ue(br, 3));
        if (chroma == 3) {
            separate_colour_plane = br.u(1) != 0;
        }
        const uint32_t luma_minus8 = limited_ue(br, 6);
        const uint32_t chroma_minus8 = limited_ue(br, 6);
        sps.bit_depth_luma = 8 + static_cast<int>(luma_minus8);
        sps.bit_depth_chroma = 8 + static_cast<int>(chroma_minus8);
        br.u(1);
        if (br.u(1)) {
            const int count = (chroma != 3) ? 8 : 12;
            for (int i = 0; i < count; ++i) {
                if (br.u(1)) {
                    skip_scaling_list(br, i < 6 ? 16 : 64);
                }
            }
        }
    }
    sps.chroma_format_idc = chroma;

    sps.log2_max_frame_num_minus4 = static_cast<int>(limited_ue(br, 12));
    sps.poc_type = static_cast<int>(limited_ue(br, 2));
    if (sps.poc_type == 0) {
        sps.log2_max_pic_order_cnt_lsb_minus4 = static_cast<int>(limited_ue(br, 12));
    } else if (sps.poc_type == 1) {
        sps.delta_pic_order_always_zero = br.u(1) != 0;
        sps.offset_for_non_ref_pic = br.se();
        sps.offset_for_top_to_bottom = br.se();
        const uint32_t cycle = limited_ue(br, 255);
        sps.offset_for_ref_frame.reserve(cycle);
        for (uint32_t i = 0; i < cycle; ++i) {
            sps.offset_for_ref_frame.push_back(br.se());
        }
    }

    sps.max_num_ref_frames = static_cast<int>(limited_ue(br, 16));
    br.u(1);  // gaps_in_frame_num_value_allowed_flag

    const uint32_t width_mbs = limited_ue(br, 4095) + 1;
    const uint32_t height_units = limited_ue(br, 4095) + 1;
    sps.mb_width = static_cast<int>(width_mbs);
    sps.mb_height = static_cast<int>(height_units);
    sps.frame_mbs_only = br.u(1) != 0;
    if (!sps.frame_mbs_only) {
        throw std::runtime_error("暂不支持场编码");
    }
    sps.direct_8x8_inference = br.u(1) != 0;

    int crop_l = 0;
    int crop_r = 0;
    int crop_t = 0;
    int crop_b = 0;
    if (br.u(1)) {
        crop_l = static_cast<int>(br.ue());
        crop_r = static_cast<int>(br.ue());
        crop_t = static_cast<int>(br.ue());
        crop_b = static_cast<int>(br.ue());
    }

    int chroma_array = separate_colour_plane ? 0 : chroma;
    int sub_w = 1;
    int sub_h = 1;
    if (chroma_array == 1) {
        sub_w = 2;
        sub_h = 2;
    } else if (chroma_array == 2) {
        sub_w = 2;
        sub_h = 1;
    }
    const int width = static_cast<int>(width_mbs * 16) - (crop_l + crop_r) * sub_w;
    const int height = static_cast<int>(height_units * 16) - (crop_t + crop_b) * sub_h;
    if (width <= 0 || height <= 0) {
        throw std::runtime_error("码流提前结束");
    }
    sps.width = width;
    sps.height = height;

    if (br.u(1)) {
        parse_vui(br, sps);
    }
    return sps;
}
