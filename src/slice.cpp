#include "slice.h"

#include <stdexcept>

namespace {

void skip_ref_pic_list_modification(BitReader& br, int slice_type) {
    const int kind = slice_type % 5;
    if (kind != 2 && kind != 4) {
        if (br.u(1)) {
            int idc = 0;
            do {
                idc = static_cast<int>(br.ue());
                if (idc == 0 || idc == 1 || idc == 2) {
                    br.ue();
                } else if (idc != 3) {
                    throw std::runtime_error("码流提前结束");
                }
            } while (idc != 3);
        }
    }
    if (kind == 1) {
        if (br.u(1)) {
            int idc = 0;
            do {
                idc = static_cast<int>(br.ue());
                if (idc == 0 || idc == 1 || idc == 2) {
                    br.ue();
                } else if (idc != 3) {
                    throw std::runtime_error("码流提前结束");
                }
            } while (idc != 3);
        }
    }
}

void skip_one_weight(BitReader& br, int chroma) {
    if (br.u(1)) {
        br.se();
        br.se();
    }
    if (chroma != 0 && br.u(1)) {
        for (int c = 0; c < 2; ++c) {
            br.se();
            br.se();
        }
    }
}

void skip_pred_weight_table(BitReader& br, const Sps& sps, int slice_type, int ref_l0, int ref_l1) {
    br.ue();
    if (sps.chroma_format_idc != 0) {
        br.ue();
    }
    for (int i = 0; i < ref_l0; ++i) {
        skip_one_weight(br, sps.chroma_format_idc);
    }
    if (slice_type % 5 == 1) {
        for (int i = 0; i < ref_l1; ++i) {
            skip_one_weight(br, sps.chroma_format_idc);
        }
    }
}

void skip_dec_ref_pic_marking(BitReader& br, bool idr) {
    if (idr) {
        br.u(1);
        br.u(1);
        return;
    }
    if (br.u(1) == 0) {
        return;
    }
    int op = 0;
    do {
        op = static_cast<int>(br.ue());
        if (op == 1 || op == 3) {
            br.ue();
        }
        if (op == 2) {
            br.ue();
        }
        if (op == 3 || op == 6) {
            br.ue();
        }
        if (op == 4) {
            br.ue();
        }
        if (op > 6) {
            throw std::runtime_error("码流提前结束");
        }
    } while (op != 0);
}

char frame_type_of(int slice_type) {
    switch (slice_type % 5) {
        case 2:
        case 4:
            return 'I';
        case 1:
            return 'B';
        default:
            return 'P';
    }
}

}  // namespace

SliceHeader parse_slice_header(const std::vector<uint8_t>& rbsp,
                               int nal_type,
                               int nal_ref_idc,
                               const Sps& sps,
                               const Pps& pps) {
    BitReader br(rbsp);
    return parse_slice_header(br, nal_type, nal_ref_idc, sps, pps);
}

SliceHeader parse_slice_header(BitReader& br,
                               int nal_type,
                               int nal_ref_idc,
                               const Sps& sps,
                               const Pps& pps) {
    SliceHeader slice;
    slice.idr = nal_type == 5;
    slice.nal_ref_idc = nal_ref_idc;
    slice.cabac = pps.cabac;
    slice.first_mb = static_cast<int>(br.ue());
    slice.slice_type = static_cast<int>(br.ue());
    if (slice.slice_type > 9) {
        throw std::runtime_error("码流提前结束");
    }
    slice.frame_type = frame_type_of(slice.slice_type);

    const uint32_t pps_id = br.ue();
    if (static_cast<int>(pps_id) != pps.pps_id) {
        throw std::runtime_error("找不到对应的 PPS");
    }

    const int frame_bits = sps.log2_max_frame_num_minus4 + 4;
    slice.frame_num = static_cast<int>(br.u(frame_bits));
    if (slice.idr) {
        br.ue();  // idr_pic_id
    }
    if (sps.poc_type == 0) {
        const int poc_bits = sps.log2_max_pic_order_cnt_lsb_minus4 + 4;
        slice.poc_lsb = static_cast<int>(br.u(poc_bits));
        if (pps.bottom_field_pic_order_in_frame_present) {
            slice.has_delta_bottom = true;
            slice.delta_bottom = br.se();
        }
    } else if (sps.poc_type == 1 && !sps.delta_pic_order_always_zero) {
        slice.has_delta_poc = true;
        slice.delta_poc0 = br.se();
        if (pps.bottom_field_pic_order_in_frame_present) {
            slice.delta_poc1 = br.se();
        }
    }
    if (pps.redundant_pic_cnt_present) {
        br.ue();
    }

    const int kind = slice.slice_type % 5;
    if (kind == 1) {
        slice.direct_spatial = br.u(1) != 0;
    }

    int ref_l0 = pps.num_ref_idx_l0_default;
    int ref_l1 = pps.num_ref_idx_l1_default;
    if (kind == 0 || kind == 1 || kind == 3) {
        if (br.u(1)) {
            ref_l0 = static_cast<int>(br.ue()) + 1;
            if (kind == 1) {
                ref_l1 = static_cast<int>(br.ue()) + 1;
            }
        }
    }

    skip_ref_pic_list_modification(br, slice.slice_type);

    const bool weighted = (pps.weighted_pred && (kind == 0 || kind == 3)) ||
                          (pps.weighted_bipred_idc == 1 && kind == 1);
    slice.ref_l0 = ref_l0;
    slice.ref_l1 = ref_l1;
    if (weighted) {
        skip_pred_weight_table(br, sps, slice.slice_type, ref_l0, ref_l1);
    }
    if (nal_ref_idc != 0) {
        skip_dec_ref_pic_marking(br, slice.idr);
    }
    if (pps.cabac && kind != 2 && kind != 4) {
        br.ue();  // cabac_init_idc
    }

    const int qp_bd = 6 * (sps.bit_depth_luma - 8);
    const int qp = 26 + pps.pic_init_qp_minus26 + br.se();
    if (qp < -qp_bd || qp > 51 + qp_bd) {
        throw std::runtime_error("码流提前结束");
    }
    slice.qp = qp;
    if (pps.deblocking_filter_control_present) {
        const uint32_t idc = br.ue();
        if (idc != 1) {
            br.se();
            br.se();
        }
    }
    return slice;
}
