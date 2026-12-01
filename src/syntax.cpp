#include "syntax.h"

#include <cstdint>

namespace {

std::string yes_no(bool value) {
    return value ? "是" : "否";
}

void add_num(std::vector<std::pair<std::string, std::string>>& fields, const char* name, int64_t value) {
    fields.emplace_back(name, std::to_string(value));
}

}  // namespace

std::string nal_title(int type) {
    switch (type) {
        case 1: return "非 IDR 片";
        case 2: return "片分区 A";
        case 3: return "片分区 B";
        case 4: return "片分区 C";
        case 5: return "IDR 片";
        case 6: return "SEI";
        case 7: return "SPS";
        case 8: return "PPS";
        case 9: return "AUD";
        case 10: return "序列结束";
        case 11: return "码流结束";
        case 12: return "填充";
        default: return "NAL " + std::to_string(type);
    }
}

std::string slice_title(const SliceHeader& header) {
    if (header.idr) {
        return "IDR 片";
    }
    if (header.frame_type == 'B') {
        return "B 片";
    }
    if (header.frame_type == 'I') {
        return "I 片";
    }
    return "P 片";
}

std::vector<std::pair<std::string, std::string>> sps_fields(const Sps& sps) {
    std::vector<std::pair<std::string, std::string>> fields;
    add_num(fields, "序号", sps.sps_id);
    fields.emplace_back("档次", sps.profile);
    add_num(fields, "profile_idc", sps.profile_idc);
    add_num(fields, "约束", sps.constraint_flags);
    fields.emplace_back("等级", sps.level);
    fields.emplace_back("色度", chroma_name(sps.chroma_format_idc));
    add_num(fields, "亮度位深", sps.bit_depth_luma);
    add_num(fields, "色度位深", sps.bit_depth_chroma);
    add_num(fields, "最大帧号位数", sps.log2_max_frame_num_minus4 + 4);
    add_num(fields, "POC 类型", sps.poc_type);
    add_num(fields, "POC LSB 位数", sps.log2_max_pic_order_cnt_lsb_minus4 + 4);
    fields.emplace_back("POC 增量为零", yes_no(sps.delta_pic_order_always_zero));
    add_num(fields, "非参考 POC 偏移", sps.offset_for_non_ref_pic);
    add_num(fields, "场 POC 偏移", sps.offset_for_top_to_bottom);
    if (!sps.offset_for_ref_frame.empty()) {
        std::string joined;
        for (size_t i = 0; i < sps.offset_for_ref_frame.size(); ++i) {
            if (i != 0) {
                joined += ", ";
            }
            joined += std::to_string(sps.offset_for_ref_frame[i]);
        }
        fields.emplace_back("参考帧 POC 偏移", joined);
    }
    add_num(fields, "参考帧数", sps.max_num_ref_frames);
    fields.emplace_back("只有帧", yes_no(sps.frame_mbs_only));
    add_num(fields, "宽", sps.width);
    add_num(fields, "高", sps.height);
    fields.emplace_back("全范围", yes_no(sps.video_full_range));
    if (sps.has_frame_rate) {
        fields.emplace_back("帧率", std::to_string(sps.frame_rate));
    }
    return fields;
}

std::vector<std::pair<std::string, std::string>> pps_fields(const Pps& pps) {
    std::vector<std::pair<std::string, std::string>> fields;
    add_num(fields, "序号", pps.pps_id);
    add_num(fields, "SPS 序号", pps.sps_id);
    fields.emplace_back("熵编码", pps.cabac ? "CABAC" : "CAVLC");
    add_num(fields, "初始 QP 偏移", pps.pic_init_qp_minus26);
    add_num(fields, "默认参考索引 L0", pps.num_ref_idx_l0_default);
    add_num(fields, "默认参考索引 L1", pps.num_ref_idx_l1_default);
    fields.emplace_back("加权预测", yes_no(pps.weighted_pred));
    add_num(fields, "双向加权", pps.weighted_bipred_idc);
    fields.emplace_back("底场 POC", yes_no(pps.bottom_field_pic_order_in_frame_present));
    fields.emplace_back("去块控制", yes_no(pps.deblocking_filter_control_present));
    fields.emplace_back("冗余片计数", yes_no(pps.redundant_pic_cnt_present));
    fields.emplace_back("8×8 变换", yes_no(pps.transform_8x8_mode));
    return fields;
}

std::vector<std::pair<std::string, std::string>> slice_fields(const SliceHeader& header, int poc) {
    std::vector<std::pair<std::string, std::string>> fields;
    add_num(fields, "第一个宏块", header.first_mb);
    fields.emplace_back("片类型", std::string(1, header.frame_type));
    add_num(fields, "slice_type", header.slice_type);
    add_num(fields, "frame_num", header.frame_num);
    add_num(fields, "POC LSB", header.poc_lsb);
    if (header.has_delta_bottom) {
        add_num(fields, "底场 POC 差", header.delta_bottom);
    }
    if (header.has_delta_poc) {
        add_num(fields, "POC 差 0", header.delta_poc0);
        add_num(fields, "POC 差 1", header.delta_poc1);
    }
    add_num(fields, "POC", poc);
    add_num(fields, "QP", header.qp);
    add_num(fields, "nal_ref_idc", header.nal_ref_idc);
    fields.emplace_back("熵编码", header.cabac ? "CABAC" : "CAVLC");
    fields.emplace_back("IDR", yes_no(header.idr));
    return fields;
}

void write_nodes(JsonOut& json, const std::vector<SyntaxNode>& nodes, size_t base) {
    json.key("nodes");
    json.begin_array();
    for (const SyntaxNode& node : nodes) {
        json.begin_object();
        json.key("name");
        json.str(node.name);
        json.key("offset");
        json.num(static_cast<int64_t>(node.offset + base));
        json.key("bytes");
        json.num(static_cast<int64_t>(node.bytes));
        json.key("frame");
        if (node.frame < 0) {
            json.null();
        } else {
            json.num(node.frame);
        }
        json.key("children");
        json.begin_array();
        for (const auto& field : node.fields) {
            json.begin_object();
            json.key("name");
            json.str(field.first);
            json.key("value");
            json.str(field.second);
            json.end_object();
        }
        json.end_array();
        json.end_object();
    }
    json.end_array();
}
