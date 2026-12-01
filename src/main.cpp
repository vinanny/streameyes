#include "annexb.h"
#include "json_out.h"
#include "mp4.h"
#include "poc.h"
#include "pps.h"
#include "slice.h"
#include "sps.h"

#include <cctype>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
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

std::string emit_index(const Sps& summary, const std::vector<Frame>& frames, bool use_track_rate, double track_rate) {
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
        json.num(static_cast<int64_t>(frame.offset));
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

std::string index_stream(const std::vector<uint8_t>& buf) {
    const std::vector<NalUnit> nals = split_annexb(buf);
    std::map<int, Sps> sps_by_id;
    std::map<int, Pps> pps_by_id;
    const Sps* summary_sps = nullptr;

    std::vector<Frame> frames;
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

    for (const NalUnit& nal : nals) {
        if (nal.type == 7) {
            Sps sps = parse_sps(nal.rbsp);
            sps_by_id[sps.sps_id] = std::move(sps);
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
            if (!prefix_pending) {
                prefix_at = nal.offset;
                prefix_pending = true;
            }
            continue;
        }
        if (!is_vcl(nal.type)) {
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

        if (header.first_mb == 0 || !frame_open) {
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
    }
    finish(buf.size());

    if (summary_sps == nullptr) {
        if (!sps_by_id.empty()) {
            summary_sps = &sps_by_id.begin()->second;
        } else {
            throw std::runtime_error("找不到对应的 SPS");
        }
    }
    return emit_index(*summary_sps, frames, false, 0);
}

void add_pps(std::map<int, Pps>& pps_by_id, const std::map<int, Sps>& sps_by_id, const std::vector<uint8_t>& nal) {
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
    for (const auto& nal : track.sps_nals) {
        if (nal.empty()) {
            throw std::runtime_error("无法解析 MP4");
        }
        Sps sps = parse_sps(nal_to_rbsp(nal.data(), nal.size()));
        sps_by_id[sps.sps_id] = std::move(sps);
    }
    for (const auto& nal : track.pps_nals) {
        add_pps(pps_by_id, sps_by_id, nal);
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
            frame.poc = picture_order_count(poc_state, *picture_sps, header);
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
            if (nal_type == 7) {
                Sps sps = parse_sps(nal_to_rbsp(nal, nal_size));
                sps_by_id[sps.sps_id] = std::move(sps);
            } else if (nal_type == 8) {
                add_pps(pps_by_id, sps_by_id, std::vector<uint8_t>(nal, nal + nal_size));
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
                    slice_count = 1;
                    open = true;
                } else {
                    ++slice_count;
                }
            }
            cursor += nal_size;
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
    return emit_index(*summary_sps, frames, use_track_rate, track_rate);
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

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3 || std::string(argv[1]) != "index") {
        write_line(stderr, "用法: streameye.exe index <文件>");
        return 1;
    }
    try {
        const std::vector<uint8_t> buf = read_file(argv[2]);
        const std::string path = argv[2];
        if (named_mp4(path)) {
            write_line(stdout, index_mp4(buf));
        } else {
            AvcTrack track;
            if (read_avc_track(buf, track)) {
                write_line(stdout, index_mp4(buf));
            } else {
                write_line(stdout, index_stream(buf));
            }
        }
        return 0;
    } catch (const std::exception& ex) {
        write_line(stderr, ex.what());
        return 1;
    }
}
