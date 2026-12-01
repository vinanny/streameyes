#include "pps.h"

#include <stdexcept>

Pps parse_pps(const std::vector<uint8_t>& rbsp, const Sps& sps) {
    BitReader br(rbsp);
    Pps pps;
    pps.pps_id = static_cast<int>(br.ue());
    pps.sps_id = static_cast<int>(br.ue());
    if (pps.pps_id > 255 || pps.sps_id > 31) {
        throw std::runtime_error("码流提前结束");
    }
    pps.cabac = br.u(1) != 0;
    pps.bottom_field_pic_order_in_frame_present = br.u(1) != 0;
    const uint32_t slice_groups = br.ue();
    if (slice_groups != 0) {
        throw std::runtime_error("暂不支持片组");
    }
    pps.num_ref_idx_l0_default = static_cast<int>(br.ue()) + 1;
    pps.num_ref_idx_l1_default = static_cast<int>(br.ue()) + 1;
    pps.weighted_pred = br.u(1) != 0;
    pps.weighted_bipred_idc = static_cast<int>(br.u(2));
    pps.pic_init_qp_minus26 = br.se();
    br.se();  // pic_init_qs_minus26
    br.se();  // chroma_qp_index_offset
    pps.deblocking_filter_control_present = br.u(1) != 0;
    br.u(1);  // constrained_intra_pred_flag
    pps.redundant_pic_cnt_present = br.u(1) != 0;

    if (high_profile(sps.profile_idc)) {
        pps.transform_8x8_mode = br.u(1) != 0;
        if (br.u(1)) {
            const int extra = (sps.chroma_format_idc != 3 ? 2 : 6) * (pps.transform_8x8_mode ? 1 : 0);
            const int count = 6 + extra;
            for (int i = 0; i < count; ++i) {
                if (br.u(1)) {
                    skip_scaling_list(br, i < 6 ? 16 : 64);
                }
            }
        }
        br.se();  // second_chroma_qp_index_offset
    }
    return pps;
}
