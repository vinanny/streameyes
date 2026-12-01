#include "poc.h"

namespace {

int frame_num_offset_of(const PocState& state, const Sps& sps, const SliceHeader& slice) {
    if (slice.idr) {
        return 0;
    }
    const int max_frame_num = 1 << (sps.log2_max_frame_num_minus4 + 4);
    if (state.prev_frame_num > slice.frame_num) {
        return state.prev_frame_num_offset + max_frame_num;
    }
    return state.prev_frame_num_offset;
}

int poc_type0(PocState& state, const Sps& sps, const SliceHeader& slice) {
    const int max_lsb = 1 << (sps.log2_max_pic_order_cnt_lsb_minus4 + 4);
    int msb = 0;
    if (!slice.idr) {
        if (slice.poc_lsb < state.prev_lsb &&
            (state.prev_lsb - slice.poc_lsb) >= max_lsb / 2) {
            msb = state.prev_msb + max_lsb;
        } else if (slice.poc_lsb > state.prev_lsb &&
                   (slice.poc_lsb - state.prev_lsb) > max_lsb / 2) {
            msb = state.prev_msb - max_lsb;
        } else {
            msb = state.prev_msb;
        }
    }
    const int top = msb + slice.poc_lsb;
    int poc = top;
    if (slice.has_delta_bottom) {
        const int bottom = top + slice.delta_bottom;
        poc = top < bottom ? top : bottom;
    }
    if (slice.nal_ref_idc != 0) {
        state.prev_msb = msb;
        state.prev_lsb = slice.poc_lsb;
    }
    return poc;
}

int poc_type1(const Sps& sps, const SliceHeader& slice, int frame_num_offset) {
    const int cycle = static_cast<int>(sps.offset_for_ref_frame.size());
    int expected = 0;
    if (cycle != 0) {
        int abs_frame_num = frame_num_offset + slice.frame_num;
        if (slice.nal_ref_idc == 0 && abs_frame_num > 0) {
            --abs_frame_num;
        }
        if (abs_frame_num > 0) {
            int expected_delta = 0;
            for (int offset : sps.offset_for_ref_frame) {
                expected_delta += offset;
            }
            const int cycle_cnt = (abs_frame_num - 1) / cycle;
            const int frame_in_cycle = (abs_frame_num - 1) % cycle;
            expected = cycle_cnt * expected_delta;
            for (int i = 0; i <= frame_in_cycle; ++i) {
                expected += sps.offset_for_ref_frame[static_cast<size_t>(i)];
            }
        }
    }
    if (slice.nal_ref_idc == 0) {
        expected += sps.offset_for_non_ref_pic;
    }
    const int top = expected + (slice.has_delta_poc ? slice.delta_poc0 : 0);
    const int bottom = top + sps.offset_for_top_to_bottom + (slice.has_delta_poc ? slice.delta_poc1 : 0);
    return top < bottom ? top : bottom;
}

int poc_type2(const SliceHeader& slice, int frame_num_offset) {
    if (slice.idr) {
        return 0;
    }
    const int abs_frame_num = frame_num_offset + slice.frame_num;
    if (slice.nal_ref_idc == 0) {
        return 2 * abs_frame_num - 1;
    }
    return 2 * abs_frame_num;
}

}  // namespace

int picture_order_count(PocState& state, const Sps& sps, const SliceHeader& slice) {
    const int frame_num_offset = frame_num_offset_of(state, sps, slice);
    int poc = 0;
    if (sps.poc_type == 0) {
        poc = poc_type0(state, sps, slice);
    } else if (sps.poc_type == 1) {
        poc = poc_type1(sps, slice, frame_num_offset);
    } else {
        poc = poc_type2(slice, frame_num_offset);
    }
    state.prev_frame_num = slice.frame_num;
    state.prev_frame_num_offset = frame_num_offset;
    return poc;
}
