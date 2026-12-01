#pragma once

#include "pps.h"

#include <vector>

struct SliceHeader {
    int first_mb = 0;
    int slice_type = 0;
    char frame_type = 'P';
    int frame_num = 0;
    int poc_lsb = 0;
    bool has_delta_bottom = false;
    int delta_bottom = 0;
    bool has_delta_poc = false;
    int delta_poc0 = 0;
    int delta_poc1 = 0;
    int qp = 26;
    bool cabac = false;
    bool idr = false;
    int nal_ref_idc = 0;
    int ref_l0 = 1;
    int ref_l1 = 1;
    bool direct_spatial = true;
};

SliceHeader parse_slice_header(BitReader& br,
                               int nal_type,
                               int nal_ref_idc,
                               const Sps& sps,
                               const Pps& pps);

SliceHeader parse_slice_header(const std::vector<uint8_t>& rbsp,
                               int nal_type,
                               int nal_ref_idc,
                               const Sps& sps,
                               const Pps& pps);
