#pragma once

#include "slice.h"

struct PocState {
    int prev_msb = 0;
    int prev_lsb = 0;
    int prev_frame_num = 0;
    int prev_frame_num_offset = 0;
};

int picture_order_count(PocState& state, const Sps& sps, const SliceHeader& slice);
