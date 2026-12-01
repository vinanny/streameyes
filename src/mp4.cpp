#include "mp4.h"

#include <stdexcept>
#include <string>
#include <tuple>

namespace {

constexpr uint32_t fourcc(char a, char b, char c, char d) {
    return (uint32_t(uint8_t(a)) << 24) | (uint32_t(uint8_t(b)) << 16) |
           (uint32_t(uint8_t(c)) << 8) | uint32_t(uint8_t(d));
}

struct Cursor {
    const uint8_t* data = nullptr;
    size_t size = 0;
    size_t pos = 0;
    size_t origin = 0;

    size_t remaining() const { return size - pos; }

    void need(size_t n) const {
        if (remaining() < n) {
            throw std::runtime_error("无法解析 MP4");
        }
    }

    uint8_t u8() {
        need(1);
        return data[pos++];
    }

    uint16_t u16() {
        need(2);
        const uint16_t value = (uint16_t(data[pos]) << 8) | data[pos + 1];
        pos += 2;
        return value;
    }

    uint32_t u32() {
        need(4);
        const uint32_t value = (uint32_t(data[pos]) << 24) | (uint32_t(data[pos + 1]) << 16) |
                               (uint32_t(data[pos + 2]) << 8) | data[pos + 3];
        pos += 4;
        return value;
    }

    uint64_t u64() {
        need(8);
        uint64_t value = 0;
        for (int i = 0; i < 8; ++i) {
            value = (value << 8) | data[pos++];
        }
        return value;
    }

    void skip(size_t n) {
        need(n);
        pos += n;
    }

    std::vector<uint8_t> bytes(size_t n) {
        need(n);
        std::vector<uint8_t> out(data + pos, data + pos + n);
        pos += n;
        return out;
    }

    // 切出一块并前进。子游标只覆盖这块。
    Cursor take(size_t n) {
        need(n);
        Cursor child;
        child.data = data + pos;
        child.size = n;
        child.origin = origin + pos;
        pos += n;
        return child;
    }
};

struct Box {
    uint32_t type = 0;
    uint64_t size = 0;
    uint32_t header = 0;
};

Box read_box(Cursor& in) {
    const size_t start = in.pos;
    const uint32_t raw_size = in.u32();
    Box box;
    box.type = in.u32();
    uint64_t size = raw_size;
    box.header = 8;
    if (raw_size == 1) {
        size = in.u64();
        box.header = 16;
    }
    if (box.type == fourcc('u', 'u', 'i', 'd')) {
        in.skip(16);
        box.header += 16;
    }
    if (size == 0) {
        size = in.size - start;
    }
    if (size < box.header || size > static_cast<uint64_t>(in.size - start)) {
        throw std::runtime_error("无法解析 MP4");
    }
    box.size = size;
    // 调用方从盒头之后继续读，所以把游标退回到载荷起点，由外层 take 载荷。
    in.pos = start + box.header;
    return box;
}

struct TrackBuild {
    bool is_avc = false;
    int nal_length_size = 0;
    std::vector<ParameterSet> sps;
    std::vector<ParameterSet> pps;
    std::vector<std::pair<uint32_t, uint32_t>> stts;
    std::vector<std::tuple<uint32_t, uint32_t, uint32_t>> stsc;
    std::vector<uint32_t> sizes;
    std::vector<uint64_t> chunks;
    uint32_t timescale = 0;
};

void parse_avcc(Cursor in, TrackBuild& track) {
    if (in.remaining() < 7) {
        throw std::runtime_error("无法解析 MP4");
    }
    in.u8();
    in.u8();
    in.u8();
    in.u8();
    track.nal_length_size = static_cast<int>(in.u8() & 0x03) + 1;
    const int sps_count = in.u8() & 0x1F;
    track.sps.clear();
    for (int i = 0; i < sps_count; ++i) {
        const size_t at = in.origin + in.pos;
        const uint16_t length = in.u16();
        ParameterSet set;
        set.nal = in.bytes(length);
        set.offset = at;
        set.bytes = static_cast<uint32_t>(2 + length);
        track.sps.push_back(std::move(set));
    }
    if (in.remaining() < 1) {
        throw std::runtime_error("无法解析 MP4");
    }
    const int pps_count = in.u8();
    track.pps.clear();
    for (int i = 0; i < pps_count; ++i) {
        const size_t at = in.origin + in.pos;
        const uint16_t length = in.u16();
        ParameterSet set;
        set.nal = in.bytes(length);
        set.offset = at;
        set.bytes = static_cast<uint32_t>(2 + length);
        track.pps.push_back(std::move(set));
    }
    if (track.nal_length_size < 1 || track.nal_length_size > 4 || track.sps.empty() ||
        track.pps.empty()) {
        throw std::runtime_error("无法解析 MP4");
    }
    track.is_avc = true;
}

void parse_sample_children(Cursor in, TrackBuild& track) {
    while (in.remaining() >= 8) {
        const size_t start = in.pos;
        const Box box = read_box(in);
        Cursor payload = in.take(static_cast<size_t>(box.size - box.header));
        if (box.type == fourcc('a', 'v', 'c', 'C')) {
            parse_avcc(payload, track);
        }
        if (in.pos != start + box.size) {
            in.pos = start + static_cast<size_t>(box.size);
        }
    }
}

void parse_stsd(Cursor in, TrackBuild& track) {
    if (in.remaining() < 8) {
        return;
    }
    in.skip(4);
    const uint32_t count = in.u32();
    for (uint32_t i = 0; i < count && in.remaining() >= 8; ++i) {
        const size_t start = in.pos;
        const Box box = read_box(in);
        Cursor entry = in.take(static_cast<size_t>(box.size - box.header));
        const bool avc = box.type == fourcc('a', 'v', 'c', '1') || box.type == fourcc('a', 'v', 'c', '3');
        if (avc && entry.remaining() >= 78) {
            entry.skip(78);
            parse_sample_children(entry, track);
        }
        if (in.pos != start + box.size) {
            in.pos = start + static_cast<size_t>(box.size);
        }
    }
}

void parse_stbl(Cursor in, TrackBuild& track) {
    while (in.remaining() >= 8) {
        const size_t start = in.pos;
        const Box box = read_box(in);
        Cursor payload = in.take(static_cast<size_t>(box.size - box.header));
        if (box.type == fourcc('s', 't', 's', 'd')) {
            parse_stsd(payload, track);
        } else if (box.type == fourcc('s', 't', 't', 's')) {
            if (payload.remaining() >= 8) {
                payload.skip(4);
                const uint32_t count = payload.u32();
                for (uint32_t i = 0; i < count && payload.remaining() >= 8; ++i) {
                    const uint32_t samples = payload.u32();
                    const uint32_t delta = payload.u32();
                    track.stts.emplace_back(samples, delta);
                }
            }
        } else if (box.type == fourcc('s', 't', 's', 'c')) {
            if (payload.remaining() >= 8) {
                payload.skip(4);
                const uint32_t count = payload.u32();
                for (uint32_t i = 0; i < count && payload.remaining() >= 12; ++i) {
                    const uint32_t first = payload.u32();
                    const uint32_t per = payload.u32();
                    const uint32_t desc = payload.u32();
                    track.stsc.emplace_back(first, per, desc);
                }
            }
        } else if (box.type == fourcc('s', 't', 's', 'z')) {
            if (payload.remaining() >= 12) {
                payload.skip(4);
                const uint32_t constant = payload.u32();
                const uint32_t count = payload.u32();
                if (constant != 0) {
                    track.sizes.assign(count, constant);
                } else {
                    track.sizes.clear();
                    track.sizes.reserve(count);
                    for (uint32_t i = 0; i < count && payload.remaining() >= 4; ++i) {
                        track.sizes.push_back(payload.u32());
                    }
                }
            }
        } else if (box.type == fourcc('s', 't', 'c', 'o') || box.type == fourcc('c', 'o', '6', '4')) {
            if (payload.remaining() >= 8) {
                payload.skip(4);
                const uint32_t count = payload.u32();
                const bool wide = box.type == fourcc('c', 'o', '6', '4');
                track.chunks.clear();
                for (uint32_t i = 0; i < count; ++i) {
                    if (wide) {
                        if (payload.remaining() < 8) {
                            break;
                        }
                        track.chunks.push_back(payload.u64());
                    } else {
                        if (payload.remaining() < 4) {
                            break;
                        }
                        track.chunks.push_back(payload.u32());
                    }
                }
            }
        }
        if (in.pos != start + box.size) {
            in.pos = start + static_cast<size_t>(box.size);
        }
    }
}

void parse_mdhd(Cursor in, TrackBuild& track) {
    if (in.remaining() < 4) {
        return;
    }
    const int version = in.u8();
    in.skip(3);
    if (version == 1) {
        if (in.remaining() < 28) {
            return;
        }
        in.skip(16);
        track.timescale = in.u32();
        in.skip(8);
    } else {
        if (in.remaining() < 16) {
            return;
        }
        in.skip(8);
        track.timescale = in.u32();
        in.skip(4);
    }
}

void walk_trak(Cursor in, TrackBuild& track) {
    while (in.remaining() >= 8) {
        const size_t start = in.pos;
        const Box box = read_box(in);
        Cursor payload = in.take(static_cast<size_t>(box.size - box.header));
        if (box.type == fourcc('m', 'd', 'i', 'a')) {
            walk_trak(payload, track);
        } else if (box.type == fourcc('m', 'i', 'n', 'f')) {
            walk_trak(payload, track);
        } else if (box.type == fourcc('s', 't', 'b', 'l')) {
            parse_stbl(payload, track);
        } else if (box.type == fourcc('m', 'd', 'h', 'd')) {
            parse_mdhd(payload, track);
        }
        if (in.pos != start + box.size) {
            in.pos = start + static_cast<size_t>(box.size);
        }
    }
}

void fill_samples(const TrackBuild& build, AvcTrack& track) {
    track.nal_length_size = build.nal_length_size;
    track.sps = build.sps;
    track.pps = build.pps;
    track.timescale = build.timescale;
    track.found = true;
    if (build.chunks.empty() || build.sizes.empty() || build.stsc.empty()) {
        return;
    }
    struct Plan {
        uint32_t samples = 0;
    };
    std::vector<Plan> plans(build.chunks.size());
    for (size_t i = 0; i < build.stsc.size(); ++i) {
        const uint32_t first = std::get<0>(build.stsc[i]);
        const uint32_t per = std::get<1>(build.stsc[i]);
        const uint32_t last = (i + 1 < build.stsc.size())
                                  ? std::get<0>(build.stsc[i + 1])
                                  : static_cast<uint32_t>(build.chunks.size() + 1);
        if (first == 0) {
            continue;
        }
        for (uint32_t chunk = first; chunk < last && chunk <= build.chunks.size(); ++chunk) {
            plans[chunk - 1].samples = per;
        }
    }
    size_t index = 0;
    for (size_t chunk = 0; chunk < build.chunks.size() && index < build.sizes.size(); ++chunk) {
        uint64_t cursor = build.chunks[chunk];
        for (uint32_t n = 0; n < plans[chunk].samples && index < build.sizes.size(); ++n) {
            AvcTrack::Sample sample;
            sample.offset = cursor;
            sample.size = build.sizes[index];
            track.samples.push_back(sample);
            cursor += sample.size;
            ++index;
        }
    }
    size_t sample_index = 0;
    for (const auto& row : build.stts) {
        for (uint32_t n = 0; n < row.first && sample_index < track.samples.size(); ++n) {
            track.samples[sample_index].duration = row.second;
            ++sample_index;
        }
    }
}

bool looks_like_mp4(const std::vector<uint8_t>& file) {
    if (file.size() < 8) {
        return false;
    }
    if (file[0] == 0 && file[1] == 0 && (file[2] == 1 || (file.size() > 3 && file[2] == 0 && file[3] == 1))) {
        return false;
    }
    const uint32_t type = (uint32_t(file[4]) << 24) | (uint32_t(file[5]) << 16) | (uint32_t(file[6]) << 8) |
                          file[7];
    return type == fourcc('f', 't', 'y', 'p') || type == fourcc('m', 'o', 'o', 'v') ||
           type == fourcc('s', 't', 'y', 'p') || type == fourcc('m', 'd', 'a', 't') ||
           type == fourcc('f', 'r', 'e', 'e') || type == fourcc('w', 'i', 'd', 'e');
}

}  // namespace

bool read_avc_track(const std::vector<uint8_t>& file, AvcTrack& track) {
    track = AvcTrack();
    if (!looks_like_mp4(file)) {
        return false;
    }
    Cursor root;
    root.data = file.data();
    root.size = file.size();
    TrackBuild chosen;
    bool have = false;
    while (root.remaining() >= 8) {
        const size_t start = root.pos;
        const Box box = read_box(root);
        Cursor payload = root.take(static_cast<size_t>(box.size - box.header));
        if (box.type == fourcc('m', 'o', 'o', 'f')) {
            track.saw_moof = true;
        } else if (box.type == fourcc('m', 'o', 'o', 'v')) {
            while (payload.remaining() >= 8) {
                const size_t trak_at = payload.pos;
                const Box child = read_box(payload);
                Cursor body = payload.take(static_cast<size_t>(child.size - child.header));
                if (child.type == fourcc('t', 'r', 'a', 'k') && !have) {
                    TrackBuild build;
                    walk_trak(body, build);
                    if (build.is_avc) {
                        chosen = std::move(build);
                        have = true;
                    }
                }
                if (payload.pos != trak_at + child.size) {
                    payload.pos = trak_at + static_cast<size_t>(child.size);
                }
            }
        }
        if (root.pos != start + box.size) {
            root.pos = start + static_cast<size_t>(box.size);
        }
    }
    if (!have) {
        if (track.saw_moof) {
            throw std::runtime_error("暂不支持分段 MP4");
        }
        throw std::runtime_error("这个 MP4 里没有 H.264 视频");
    }
    fill_samples(chosen, track);
    if (track.samples.empty()) {
        if (track.saw_moof) {
            throw std::runtime_error("暂不支持分段 MP4");
        }
    }
    track.found = true;
    return true;
}
