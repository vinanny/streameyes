#pragma once

#include "sps.h"

#include <vector>

struct Pps {
    int pps_id = 0;
    int sps_id = 0;
    bool cabac = false;
    bool bottom_field_pic_order_in_frame_present = false;
    int num_ref_idx_l0_default = 1;
    int num_ref_idx_l1_default = 1;
    bool weighted_pred = false;
    int weighted_bipred_idc = 0;
    int pic_init_qp_minus26 = 0;
    bool deblocking_filter_control_present = false;
    bool redundant_pic_cnt_present = false;
    bool constrained_intra = false;
    bool transform_8x8_mode = false;
};

Pps parse_pps(const std::vector<uint8_t>& rbsp, const Sps& sps);
