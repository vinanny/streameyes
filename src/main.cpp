#include "annexb.h"
#include "json_out.h"
#include "mb.h"
#include "mp4.h"
#include "poc.h"
#include "pps.h"
#include "slice.h"
#include "sps.h"
#include "syntax.h"

#include <cctype>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace {

struct Frame {
    int index = 0;
    char type = 'I';
    bool idr = false;
    size_t bytes = 0;
    size_t offset = 0;
    int poc = 0;
    int qp = 0;
    int slice_count = 0;
    bool cabac = false;
};

bool is_vcl(int type) {
    return type >= 1 && type <= 5;
}

std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("无法打开文件");
    }
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::string emit_index(const Sps& summary, const std::vector<Frame>& frames,
                       const std::vector<SyntaxNode>& nodes, size_t base, bool use_track_rate,
                       double track_rate) {
    int count_i = 0;
    int count_p = 0;
    int count_b = 0;
    int64_t byte_sum = 0;
    bool have_qp = false;
    int qp_min = 0;
    int qp_max = 0;
    for (const Frame& frame : frames) {
        if (frame.type == 'I') {
            ++count_i;
        } else if (frame.type == 'B') {
            ++count_b;
        } else {
            ++count_p;
        }
        byte_sum += static_cast<int64_t>(frame.bytes);
        if (!have_qp || frame.qp < qp_min) {
            qp_min = frame.qp;
        }
        if (!have_qp || frame.qp > qp_max) {
            qp_max = frame.qp;
        }
        have_qp = true;
    }

    const bool have_rate = summary.has_frame_rate || use_track_rate;
    const double rate = summary.has_frame_rate ? summary.frame_rate : track_rate;

    JsonOut json;
    json.begin_object();
    json.key("profile");
    json.str(summary.profile);
    json.key("level");
    json.str(summary.level);
    json.key("chroma");
    json.str(chroma_name(summary.chroma_format_idc));
    json.key("width");
    json.num(summary.width);
    json.key("height");
    json.num(summary.height);
    json.key("frameRate");
    if (have_rate) {
        json.real(rate);
    } else {
        json.null();
    }
    json.key("frameCount");
    json.num(static_cast<int64_t>(frames.size()));
    json.key("countI");
    json.num(count_i);
    json.key("countP");
    json.num(count_p);
    json.key("countB");
    json.num(count_b);
    json.key("averageFrameBytes");
    json.num(frames.empty() ? 0 : byte_sum / static_cast<int64_t>(frames.size()));
    json.key("qpMin");
    if (have_qp) {
        json.num(qp_min);
    } else {
        json.null();
    }
    json.key("qpMax");
    if (have_qp) {
        json.num(qp_max);
    } else {
        json.null();
    }
    json.key("frames");
    json.begin_array();
    for (const Frame& frame : frames) {
        json.begin_object();
        json.key("index");
        json.num(frame.index);
        json.key("type");
        json.str(std::string(1, frame.type));
        json.key("idr");
        json.boolean(frame.idr);
        json.key("bytes");
        json.num(static_cast<int64_t>(frame.bytes));
        json.key("offset");
        json.num(static_cast<int64_t>(frame.offset + base));
        json.key("poc");
        json.num(frame.poc);
        json.key("qp");
        json.num(frame.qp);
        json.key("sliceCount");
        json.num(frame.slice_count);
        json.key("cabac");
        json.boolean(frame.cabac);
        json.end_object();
    }
    json.end_array();
    write_nodes(json, nodes, base);
    json.end_object();
    return json.text();
}

const Sps* sps_for(const std::map<int, Sps>& sps_by_id, const Pps& pps) {
    const auto it = sps_by_id.find(pps.sps_id);
    if (it == sps_by_id.end()) {
        return nullptr;
    }
    return &it->second;
}

std::string index_stream(const std::vector<uint8_t>& buf, size_t base) {
    const std::vector<NalUnit> nals = split_annexb(buf);
    std::map<int, Sps> sps_by_id;
    std::map<int, Pps> pps_by_id;
    const Sps* summary_sps = nullptr;

    std::vector<Frame> frames;
    std::vector<SyntaxNode> nodes;
    std::vector<int> waiting;
    PocState poc_state;
    bool frame_open = false;
    bool prefix_pending = false;
    size_t prefix_at = 0;
    Frame current;

    auto finish = [&](size_t end) {
        if (!frame_open) {
            return;
        }
        current.bytes = end - current.offset;
        current.index = static_cast<int>(frames.size());
        frames.push_back(current);
        frame_open = false;
    };
    auto claim = [&](int frame_index) {
        for (int id : waiting) {
            nodes[id].frame = frame_index;
        }
        waiting.clear();
    };
    auto push_node = [&](SyntaxNode node, bool wait) {
        nodes.push_back(std::move(node));
        if (wait) {
            waiting.push_back(static_cast<int>(nodes.size() - 1));
        }
    };

    for (size_t i = 0; i < nals.size(); ++i) {
        const NalUnit& nal = nals[i];
        const size_t nal_end = (i + 1 < nals.size()) ? nals[i + 1].offset : buf.size();
        if (nal.type == 7) {
            Sps sps = parse_sps(nal.rbsp);
            SyntaxNode node;
            node.name = "SPS";
            node.offset = nal.offset;
            node.bytes = nal_end - nal.offset;
            node.fields = sps_fields(sps);
            sps_by_id[sps.sps_id] = std::move(sps);
            push_node(std::move(node), true);
            if (!prefix_pending) {
                prefix_at = nal.offset;
                prefix_pending = true;
            }
            continue;
        }
        if (nal.type == 8) {
            if (sps_by_id.empty()) {
                throw std::runtime_error("找不到对应的 SPS");
            }
            // PPS 头里的 sps_id 要等解析后才知道，先用已有 SPS 试到对上的那个。
            Pps parsed;
            bool matched = false;
            std::string failure;
            for (const auto& item : sps_by_id) {
                try {
                    parsed = parse_pps(nal.rbsp, item.second);
                } catch (const std::runtime_error& ex) {
                    failure = ex.what();
                    if (failure == "暂不支持片组") {
                        throw;
                    }
                    continue;
                }
                if (parsed.sps_id == item.first) {
                    matched = true;
                    break;
                }
            }
            if (!matched) {
                if (!failure.empty()) {
                    throw std::runtime_error(failure);
                }
                throw std::runtime_error("找不到对应的 SPS");
            }
            pps_by_id[parsed.pps_id] = parsed;
            SyntaxNode node;
            node.name = "PPS";
            node.offset = nal.offset;
            node.bytes = nal_end - nal.offset;
            node.fields = pps_fields(parsed);
            push_node(std::move(node), true);
            if (!prefix_pending) {
                prefix_at = nal.offset;
                prefix_pending = true;
            }
            continue;
        }
        if (!is_vcl(nal.type)) {
            SyntaxNode node;
            node.name = nal_title(nal.type);
            node.offset = nal.offset;
            node.bytes = nal_end - nal.offset;
            push_node(std::move(node), true);
            if (!prefix_pending) {
                prefix_at = nal.offset;
                prefix_pending = true;
            }
            continue;
        }
        if (pps_by_id.empty()) {
            throw std::runtime_error("找不到对应的 PPS");
        }

        const Pps* pps = nullptr;
        const Sps* sps = nullptr;
        SliceHeader header;
        bool got_header = false;
        for (const auto& item : pps_by_id) {
            const Sps* candidate = sps_for(sps_by_id, item.second);
            if (candidate == nullptr) {
                continue;
            }
            try {
                header = parse_slice_header(nal.rbsp, nal.type, nal.nal_ref_idc, *candidate, item.second);
            } catch (const std::runtime_error& ex) {
                if (std::string(ex.what()) == "找不到对应的 PPS") {
                    continue;
                }
                throw;
            }
            pps = &item.second;
            sps = candidate;
            got_header = true;
            break;
        }
        if (!got_header || pps == nullptr || sps == nullptr) {
            throw std::runtime_error("找不到对应的 PPS");
        }
        if (summary_sps == nullptr) {
            summary_sps = sps;
        }

        const bool new_picture = header.first_mb == 0 || !frame_open;
        if (new_picture) {
            const size_t start = prefix_pending ? prefix_at : nal.offset;
            finish(start);
            current = Frame();
            current.offset = start;
            current.type = header.frame_type;
            current.idr = header.idr;
            current.qp = header.qp;
            current.cabac = header.cabac;
            current.poc = picture_order_count(poc_state, *sps, header);
            current.slice_count = 1;
            frame_open = true;
            prefix_pending = false;
        } else {
            current.slice_count += 1;
            prefix_pending = false;
        }
        const int frame_index = static_cast<int>(frames.size());
        claim(frame_index);
        SyntaxNode node;
        node.name = slice_title(header);
        node.offset = nal.offset;
        node.bytes = nal_end - nal.offset;
        node.frame = frame_index;
        node.fields = slice_fields(header, current.poc);
        nodes.push_back(std::move(node));
    }
    if (frame_open) {
        claim(static_cast<int>(frames.size()));
    }
    finish(buf.size());

    if (summary_sps == nullptr) {
        if (!sps_by_id.empty()) {
            summary_sps = &sps_by_id.begin()->second;
        } else {
            throw std::runtime_error("找不到对应的 SPS");
        }
    }
    return emit_index(*summary_sps, frames, nodes, base, false, 0);
}

Pps add_pps(std::map<int, Pps>& pps_by_id, const std::map<int, Sps>& sps_by_id, const std::vector<uint8_t>& nal) {
    if (sps_by_id.empty() || nal.empty()) {
        throw std::runtime_error("找不到对应的 SPS");
    }
    Pps parsed;
    bool matched = false;
    std::string failure;
    const std::vector<uint8_t> rbsp = nal_to_rbsp(nal.data(), nal.size());
    for (const auto& item : sps_by_id) {
        try {
            parsed = parse_pps(rbsp, item.second);
        } catch (const std::runtime_error& ex) {
            failure = ex.what();
            if (failure == "暂不支持片组") {
                throw;
            }
            continue;
        }
        if (parsed.sps_id == item.first) {
            matched = true;
            break;
        }
    }
    if (!matched) {
        if (!failure.empty()) {
            throw std::runtime_error(failure);
        }
        throw std::runtime_error("找不到对应的 SPS");
    }
    pps_by_id[parsed.pps_id] = parsed;
    return parsed;
}

SliceHeader open_slice(const std::map<int, Sps>& sps_by_id, const std::map<int, Pps>& pps_by_id,
                       const uint8_t* nal, size_t nal_size, const Sps*& sps) {
    if (nal_size == 0 || pps_by_id.empty()) {
        throw std::runtime_error("找不到对应的 PPS");
    }
    const int nal_type = nal[0] & 0x1F;
    const int nal_ref = (nal[0] >> 5) & 0x3;
    const std::vector<uint8_t> rbsp = nal_to_rbsp(nal, nal_size);
    for (const auto& item : pps_by_id) {
        const Sps* candidate = sps_for(sps_by_id, item.second);
        if (candidate == nullptr) {
            continue;
        }
        try {
            SliceHeader header = parse_slice_header(rbsp, nal_type, nal_ref, *candidate, item.second);
            sps = candidate;
            return header;
        } catch (const std::runtime_error& ex) {
            if (std::string(ex.what()) == "找不到对应的 PPS") {
                continue;
            }
            throw;
        }
    }
    throw std::runtime_error("找不到对应的 PPS");
}

std::string index_mp4(const std::vector<uint8_t>& buf) {
    AvcTrack track;
    if (!read_avc_track(buf, track)) {
        throw std::runtime_error("无法解析 MP4");
    }
    std::map<int, Sps> sps_by_id;
    std::map<int, Pps> pps_by_id;
    std::vector<SyntaxNode> nodes;
    std::vector<int> waiting;
    auto claim = [&](int frame_index) {
        for (int id : waiting) {
            nodes[id].frame = frame_index;
        }
        waiting.clear();
    };
    auto push_node = [&](SyntaxNode node, bool wait) {
        nodes.push_back(std::move(node));
        if (wait) {
            waiting.push_back(static_cast<int>(nodes.size() - 1));
        }
    };
    for (const ParameterSet& set : track.sps) {
        if (set.nal.empty()) {
            throw std::runtime_error("无法解析 MP4");
        }
        Sps sps = parse_sps(nal_to_rbsp(set.nal.data(), set.nal.size()));
        SyntaxNode node;
        node.name = "SPS";
        node.offset = static_cast<size_t>(set.offset);
        node.bytes = set.bytes;
        node.fields = sps_fields(sps);
        sps_by_id[sps.sps_id] = std::move(sps);
        push_node(std::move(node), false);
    }
    for (const ParameterSet& set : track.pps) {
        const Pps pps = add_pps(pps_by_id, sps_by_id, set.nal);
        SyntaxNode node;
        node.name = "PPS";
        node.offset = static_cast<size_t>(set.offset);
        node.bytes = set.bytes;
        node.fields = pps_fields(pps);
        push_node(std::move(node), false);
    }
    if (sps_by_id.empty()) {
        throw std::runtime_error("找不到对应的 SPS");
    }

    std::vector<Frame> frames;
    PocState poc_state;
    const Sps* summary_sps = &sps_by_id.begin()->second;
    const int length_size = track.nal_length_size;

    for (const AvcTrack::Sample& sample : track.samples) {
        if (sample.offset > buf.size() || sample.size > buf.size() - sample.offset) {
            throw std::runtime_error("码流提前结束");
        }
        const uint8_t* data = buf.data() + static_cast<size_t>(sample.offset);
        size_t cursor = 0;
        bool open = false;
        size_t picture_at = static_cast<size_t>(sample.offset);
        int slice_count = 0;
        SliceHeader header;
        const Sps* picture_sps = nullptr;
        int picture_poc = 0;

        auto close_picture = [&](size_t end) {
            if (!open) {
                return;
            }
            Frame frame;
            frame.index = static_cast<int>(frames.size());
            frame.offset = picture_at;
            frame.bytes = end - picture_at;
            frame.type = header.frame_type;
            frame.idr = header.idr;
            frame.qp = header.qp;
            frame.cabac = header.cabac;
            frame.poc = picture_poc;
            frame.slice_count = slice_count;
            frames.push_back(frame);
            if (summary_sps == nullptr) {
                summary_sps = picture_sps;
            }
            open = false;
        };

        while (cursor + static_cast<size_t>(length_size) <= sample.size) {
            uint32_t nal_size = 0;
            const size_t length_at = static_cast<size_t>(sample.offset) + cursor;
            for (int i = 0; i < length_size; ++i) {
                nal_size = (nal_size << 8) | data[cursor++];
            }
            if (nal_size == 0 || cursor + nal_size > sample.size) {
                throw std::runtime_error("码流提前结束");
            }
            const uint8_t* nal = data + cursor;
            const int nal_type = nal[0] & 0x1F;
            const size_t nal_bytes = static_cast<size_t>(length_size) + nal_size;
            if (nal_type == 7) {
                Sps sps = parse_sps(nal_to_rbsp(nal, nal_size));
                SyntaxNode node;
                node.name = "SPS";
                node.offset = length_at;
                node.bytes = nal_bytes;
                node.fields = sps_fields(sps);
                sps_by_id[sps.sps_id] = std::move(sps);
                push_node(std::move(node), true);
            } else if (nal_type == 8) {
                const Pps pps = add_pps(pps_by_id, sps_by_id, std::vector<uint8_t>(nal, nal + nal_size));
                SyntaxNode node;
                node.name = "PPS";
                node.offset = length_at;
                node.bytes = nal_bytes;
                node.fields = pps_fields(pps);
                push_node(std::move(node), true);
            } else if (is_vcl(nal_type)) {
                const Sps* sps = nullptr;
                const SliceHeader parsed = open_slice(sps_by_id, pps_by_id, nal, nal_size, sps);
                if (parsed.first_mb == 0 || !open) {
                    // 样本里的第一幅从样本起点算，盖住前面的 AUD；后面的新画面从它自己的长度字段算起。
                    const bool another = open;
                    if (open) {
                        close_picture(length_at);
                    }
                    picture_at = another ? length_at : static_cast<size_t>(sample.offset);
                    header = parsed;
                    picture_sps = sps;
                    picture_poc = picture_order_count(poc_state, *picture_sps, header);
                    slice_count = 1;
                    open = true;
                } else {
                    ++slice_count;
                }
                const int frame_index = static_cast<int>(frames.size());
                claim(frame_index);
                SyntaxNode node;
                node.name = slice_title(parsed);
                node.offset = length_at;
                node.bytes = nal_bytes;
                node.frame = frame_index;
                node.fields = slice_fields(parsed, picture_poc);
                nodes.push_back(std::move(node));
            } else {
                SyntaxNode node;
                node.name = nal_title(nal_type);
                node.offset = length_at;
                node.bytes = nal_bytes;
                push_node(std::move(node), true);
            }
            cursor += nal_size;
        }
        if (open) {
            claim(static_cast<int>(frames.size()));
        }
        close_picture(static_cast<size_t>(sample.offset) + sample.size);
    }

    bool use_track_rate = false;
    double track_rate = 0;
    if (!summary_sps->has_frame_rate && track.timescale > 0 && !track.samples.empty() &&
        track.samples.front().duration > 0) {
        use_track_rate = true;
        track_rate = static_cast<double>(track.timescale) / static_cast<double>(track.samples.front().duration);
    }
    return emit_index(*summary_sps, frames, nodes, 0, use_track_rate, track_rate);
}

void take_picture(std::vector<MbPicture>& gop, MbPicture& current, bool& open, bool& found, int target) {
    if (!open) {
        return;
    }
    const int index = current.index;
    if (current.idr) {
        gop.clear();
    }
    gop.push_back(std::move(current));
    open = false;
    if (index == target) {
        found = true;
    }
}

void remember_pps(std::map<int, Pps>& pps_by_id, const std::map<int, Sps>& sps_by_id, const std::vector<uint8_t>& rbsp) {
    if (sps_by_id.empty()) {
        throw std::runtime_error("找不到对应的 SPS");
    }
    Pps parsed;
    bool matched = false;
    std::string failure;
    for (const auto& item : sps_by_id) {
        try {
            parsed = parse_pps(rbsp, item.second);
        } catch (const std::runtime_error& ex) {
            failure = ex.what();
            if (failure == "暂不支持片组") {
                throw;
            }
            continue;
        }
        if (parsed.sps_id == item.first) {
            matched = true;
            break;
        }
    }
    if (!matched) {
        if (!failure.empty()) {
            throw std::runtime_error(failure);
        }
        throw std::runtime_error("找不到对应的 SPS");
    }
    pps_by_id[parsed.pps_id] = parsed;
}

std::vector<MbPicture> gather_annex(const std::vector<uint8_t>& buf, int target, std::map<int, Sps>& sps_by_id,
                                    std::map<int, Pps>& pps_by_id) {
    const std::vector<NalUnit> nals = split_annexb(buf);
    std::vector<MbPicture> gop;
    PocState poc_state;
    MbPicture current;
    bool open = false;
    bool found = false;
    int next_index = 0;
    for (const NalUnit& nal : nals) {
        if (found) {
            break;
        }
        if (nal.type == 7) {
            Sps sps = parse_sps(nal.rbsp);
            sps_by_id[sps.sps_id] = std::move(sps);
            continue;
        }
        if (nal.type == 8) {
            remember_pps(pps_by_id, sps_by_id, nal.rbsp);
            continue;
        }
        if (!is_vcl(nal.type)) {
            continue;
        }
        const Sps* sps = nullptr;
        const SliceHeader header = [&]() {
            if (pps_by_id.empty()) {
                throw std::runtime_error("找不到对应的 PPS");
            }
            for (const auto& item : pps_by_id) {
                const Sps* candidate = sps_for(sps_by_id, item.second);
                if (candidate == nullptr) {
                    continue;
                }
                try {
                    SliceHeader parsed = parse_slice_header(nal.rbsp, nal.type, nal.nal_ref_idc, *candidate, item.second);
                    sps = candidate;
                    return parsed;
                } catch (const std::runtime_error& ex) {
                    if (std::string(ex.what()) == "找不到对应的 PPS") {
                        continue;
                    }
                    throw;
                }
            }
            throw std::runtime_error("找不到对应的 PPS");
        }();
        const bool fresh = header.first_mb == 0 || !open;
        if (fresh) {
            take_picture(gop, current, open, found, target);
            if (found) {
                break;
            }
            current = MbPicture();
            current.index = next_index++;
            current.poc = picture_order_count(poc_state, *sps, header);
            current.frame_num = header.frame_num;
            current.idr = header.idr;
            current.reference = nal.nal_ref_idc != 0;
            open = true;
        }
        MbSlice slice;
        slice.rbsp = nal.rbsp;
        slice.nal_type = nal.type;
        slice.nal_ref_idc = nal.nal_ref_idc;
        current.slices.push_back(std::move(slice));
    }
    if (!found) {
        take_picture(gop, current, open, found, target);
    }
    if (!found) {
        throw std::runtime_error("没有这一帧");
    }
    return gop;
}

std::vector<MbPicture> gather_mp4(const std::vector<uint8_t>& buf, int target, std::map<int, Sps>& sps_by_id,
                                  std::map<int, Pps>& pps_by_id) {
    AvcTrack track;
    if (!read_avc_track(buf, track)) {
        throw std::runtime_error("无法解析 MP4");
    }
    for (const ParameterSet& set : track.sps) {
        Sps sps = parse_sps(nal_to_rbsp(set.nal.data(), set.nal.size()));
        sps_by_id[sps.sps_id] = std::move(sps);
    }
    for (const ParameterSet& set : track.pps) {
        add_pps(pps_by_id, sps_by_id, set.nal);
    }
    std::vector<MbPicture> gop;
    PocState poc_state;
    MbPicture current;
    bool open = false;
    bool found = false;
    int next_index = 0;
    const int length_size = track.nal_length_size;
    for (const AvcTrack::Sample& sample : track.samples) {
        if (found) {
            break;
        }
        if (sample.offset > buf.size() || sample.size > buf.size() - sample.offset) {
            throw std::runtime_error("码流提前结束");
        }
        const uint8_t* data = buf.data() + static_cast<size_t>(sample.offset);
        size_t cursor = 0;
        while (cursor + static_cast<size_t>(length_size) <= sample.size) {
            uint32_t nal_size = 0;
            for (int i = 0; i < length_size; ++i) {
                nal_size = (nal_size << 8) | data[cursor++];
            }
            if (nal_size == 0 || cursor + nal_size > sample.size) {
                throw std::runtime_error("码流提前结束");
            }
            const uint8_t* nal = data + cursor;
            const int nal_type = nal[0] & 0x1F;
            if (nal_type == 7) {
                Sps sps = parse_sps(nal_to_rbsp(nal, nal_size));
                sps_by_id[sps.sps_id] = std::move(sps);
            } else if (nal_type == 8) {
                add_pps(pps_by_id, sps_by_id, std::vector<uint8_t>(nal, nal + nal_size));
            } else if (is_vcl(nal_type)) {
                const Sps* sps = nullptr;
                const SliceHeader header = open_slice(sps_by_id, pps_by_id, nal, nal_size, sps);
                const bool fresh = header.first_mb == 0 || !open;
                if (fresh) {
                    take_picture(gop, current, open, found, target);
                    if (found) {
                        break;
                    }
                    current = MbPicture();
                    current.index = next_index++;
                    current.poc = picture_order_count(poc_state, *sps, header);
                    current.frame_num = header.frame_num;
                    current.idr = header.idr;
                    current.reference = ((nal[0] >> 5) & 0x3) != 0;
                    open = true;
                }
                MbSlice slice;
                slice.rbsp = nal_to_rbsp(nal, nal_size);
                slice.nal_type = nal_type;
                slice.nal_ref_idc = (nal[0] >> 5) & 0x3;
                current.slices.push_back(std::move(slice));
            }
            cursor += nal_size;
        }
    }
    if (!found) {
        take_picture(gop, current, open, found, target);
    }
    if (!found) {
        throw std::runtime_error("没有这一帧");
    }
    return gop;
}

bool named_mp4(const std::string& path) {
    std::string ext;
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos) {
        return false;
    }
    ext = path.substr(dot);
    for (char& ch : ext) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext == ".mp4" || ext == ".m4v";
}

// 源码里的中文是 UTF-8。控制台按当前代码页解释字节，直接写 UTF-8 会变成乱码。
// 接到控制台时用 WriteConsoleW；被重定向时再转成控制台当前代码页。
void write_line(FILE* fp, const std::string& utf8) {
#ifdef _WIN32
    HANDLE handle = GetStdHandle(fp == stdout ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    int wide_len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
                                       static_cast<int>(utf8.size()), nullptr, 0);
    if (wide_len <= 0) {
        std::fputs(utf8.c_str(), fp);
        std::fputc('\n', fp);
        std::fflush(fp);
        return;
    }
    std::wstring wide(static_cast<size_t>(wide_len), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()),
                        wide.data(), wide_len);
    DWORD mode = 0;
    if (handle != nullptr && handle != INVALID_HANDLE_VALUE && GetConsoleMode(handle, &mode)) {
        DWORD written = 0;
        WriteConsoleW(handle, wide.data(), static_cast<DWORD>(wide.size()), &written, nullptr);
        WriteConsoleW(handle, L"\r\n", 2, &written, nullptr);
        return;
    }
    // 页面服务会设置这个变量，让重定向后的中文固定为 UTF-8。
    UINT code_page = CP_UTF8;
    if (GetEnvironmentVariableA("STREAMEYE_UTF8", nullptr, 0) == 0) {
        code_page = GetConsoleOutputCP();
        if (code_page == 0) {
            code_page = GetACP();
        }
    }
    int bytes = WideCharToMultiByte(code_page, 0, wide.data(), wide_len, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) {
        std::fputs(utf8.c_str(), fp);
        std::fputc('\n', fp);
        std::fflush(fp);
        return;
    }
    std::string encoded(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(code_page, 0, wide.data(), wide_len, encoded.data(), bytes, nullptr, nullptr);
    std::fwrite(encoded.data(), 1, encoded.size(), fp);
    std::fputc('\n', fp);
    std::fflush(fp);
#else
    std::fputs(utf8.c_str(), fp);
    std::fputc('\n', fp);
    std::fflush(fp);
#endif
}

std::wstring wide_from_utf8(const std::string& utf8) {
    if (utf8.empty()) {
        return L"";
    }
    const int chars = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (chars <= 0) {
        throw std::runtime_error("无法打开文件");
    }
    std::wstring wide(static_cast<size_t>(chars), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), chars);
    return wide;
}

std::wstring slice_file() {
    wchar_t temp[MAX_PATH];
    const DWORD chars = GetTempPathW(MAX_PATH, temp);
    if (chars == 0 || chars >= MAX_PATH) {
        throw std::runtime_error("无法打开文件");
    }
    return std::wstring(temp, chars) + L"streameye-mb-slice.bin";
}

void write_bytes(const std::wstring& path, const std::vector<uint8_t>& buf) {
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, path.c_str(), L"wb") != 0 || fp == nullptr) {
        throw std::runtime_error("无法打开文件");
    }
    const size_t wrote = buf.empty() ? 0 : std::fwrite(buf.data(), 1, buf.size(), fp);
    std::fclose(fp);
    if (wrote != buf.size()) {
        throw std::runtime_error("无法打开文件");
    }
}

std::wstring quote_arg(const std::wstring& text) {
    return L"\"" + text + L"\"";
}

int run_mbexport(const std::wstring& media, int frame, const std::wstring& view) {
    wchar_t self[MAX_PATH];
    const DWORD chars = GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (chars == 0 || chars >= MAX_PATH) {
        write_line(stderr, "无法打开文件");
        return 1;
    }
    std::wstring tool(self, chars);
    const size_t slash = tool.find_last_of(L"\\/");
    tool = (slash == std::wstring::npos ? L"" : tool.substr(0, slash + 1)) + L"mbexport.exe";
    std::wstring command = quote_arg(tool) + L" " + quote_arg(media) + L" " + std::to_wstring(frame);
    if (!view.empty()) {
        command += L" " + view;
    }
    std::vector<wchar_t> line(command.begin(), command.end());
    line.push_back(L'\0');
    STARTUPINFOW startup;
    ZeroMemory(&startup, sizeof(startup));
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process;
    ZeroMemory(&process, sizeof(process));
    if (!CreateProcessW(tool.c_str(), line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process)) {
        write_line(stderr, "无法打开文件");
        return 1;
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return code == 0 ? 0 : 1;
}

}  // namespace

bool parse_size(const char* text, size_t& out) {
    if (text == nullptr || text[0] == '\0') {
        return false;
    }
    char* end = nullptr;
    const unsigned long long value = std::strtoull(text, &end, 10);
    if (end == text || *end != '\0') {
        return false;
    }
    out = static_cast<size_t>(value);
    return true;
}

int main(int argc, char** argv) {
    const std::string cmd = argc >= 2 ? argv[1] : "";
    const bool index = cmd == "index";
    const bool blocks = cmd == "macroblocks";
    const bool picture = cmd == "picture";
    const bool ranged = index ? argc == 5 : (picture ? argc == 7 : argc == 6);
    const bool plain = index ? argc == 3 : (picture ? argc == 5 : argc == 4);
    if ((!index && !blocks && !picture) || (!plain && !ranged)) {
        write_line(stderr, "用法: streameye.exe index <文件> [起点 长度]");
        return 1;
    }
    try {
        std::vector<uint8_t> buf = read_file(argv[2]);
        const std::string path = argv[2];
        size_t from = 0;
        if (ranged) {
            size_t count = 0;
            const char* from_text = picture ? argv[5] : (blocks ? argv[4] : argv[3]);
            const char* count_text = picture ? argv[6] : (blocks ? argv[5] : argv[4]);
            if (!parse_size(from_text, from) || !parse_size(count_text, count) || from > buf.size() ||
                count > buf.size() - from) {
                throw std::runtime_error("码流提前结束");
            }
            if (named_mp4(path) && (from != 0 || count != buf.size())) {
                throw std::runtime_error("MP4 请按帧范围分析");
            }
            buf = std::vector<uint8_t>(buf.begin() + static_cast<std::ptrdiff_t>(from),
                                       buf.begin() + static_cast<std::ptrdiff_t>(from + count));
        }
        if (index) {
            if (named_mp4(path)) {
                write_line(stdout, index_mp4(buf));
            } else {
                AvcTrack track;
                if (read_avc_track(buf, track)) {
                    write_line(stdout, index_mp4(buf));
                } else {
                    write_line(stdout, index_stream(buf, from));
                }
            }
            return 0;
        }
        int frame = 0;
        size_t frame_value = 0;
        if (!parse_size(argv[3], frame_value) || frame_value > 1000000000) {
            throw std::runtime_error("没有这一帧");
        }
        frame = static_cast<int>(frame_value);
        std::wstring view;
        if (picture) {
            const std::string name = argv[4];
            if (name != "decoded" && name != "predicted" && name != "unfiltered" && name != "residual") {
                throw std::runtime_error("没有这一帧");
            }
            view = wide_from_utf8(name);
        }
        // 宏块和画面都交给旁边的解码器导出。
        std::wstring media = wide_from_utf8(path);
        if (ranged) {
            media = slice_file();
            write_bytes(media, buf);
        }
        return run_mbexport(media, frame, view);
    } catch (const std::exception& ex) {
        write_line(stderr, ex.what());
        return 1;
    }
}
