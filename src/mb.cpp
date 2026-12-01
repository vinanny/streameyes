#include "mb.h"

#include "bit_reader.h"
#include "json_out.h"
#include "slice.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

namespace {

#include "cavlc_tab.inc"

const int kBlkX[16] = {0, 1, 0, 1, 2, 3, 2, 3, 0, 1, 0, 1, 2, 3, 2, 3};
const int kBlkY[16] = {0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 3, 3, 2, 2, 3, 3};

const char* kMode4[] = {"垂直", "水平", "直流", "左下", "右下", "垂直偏右", "水平偏下", "垂直偏左", "水平偏上"};
const char* kMode16[] = {"垂直", "水平", "直流", "平面"};
const char* kChromaMode[] = {"直流", "水平", "垂直", "平面"};

const int kCbpInter[48] = {
    0, 16, 1, 2, 4, 8, 32, 3, 5, 10, 12, 15, 47, 7, 11, 13,
    14, 6, 9, 31, 35, 37, 42, 44, 33, 34, 36, 40, 39, 43, 45, 46,
    17, 18, 20, 24, 19, 21, 26, 28, 23, 27, 29, 30, 22, 25, 38, 41
};
const int kCbpIntra[48] = {
    47, 31, 15, 0, 23, 27, 29, 30, 7, 11, 13, 14, 39, 43, 45, 46,
    16, 3, 5, 10, 12, 19, 21, 26, 28, 35, 37, 42, 44, 1, 2, 4,
    8, 17, 18, 20, 24, 6, 9, 22, 25, 32, 33, 34, 36, 40, 38, 41
};

const int kTzLen[15][16] = {
    {1, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 9},
    {3, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 6, 6, 6, 6},
    {4, 3, 3, 3, 4, 4, 3, 3, 4, 5, 5, 6, 5, 6},
    {5, 3, 4, 4, 3, 3, 3, 4, 3, 4, 5, 5, 5},
    {4, 4, 4, 3, 3, 3, 3, 3, 4, 5, 4, 5},
    {6, 5, 3, 3, 3, 3, 3, 3, 4, 3, 6},
    {6, 5, 3, 3, 3, 2, 3, 4, 3, 6},
    {6, 4, 5, 3, 2, 2, 3, 3, 6},
    {6, 6, 4, 2, 2, 3, 2, 5},
    {5, 5, 3, 2, 2, 2, 4},
    {4, 4, 3, 3, 1, 3},
    {4, 4, 2, 1, 3},
    {3, 3, 1, 2},
    {2, 2, 1},
    {1, 1}
};
const int kTzCode[15][16] = {
    {1, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 1},
    {7, 6, 5, 4, 3, 5, 4, 3, 2, 3, 2, 3, 2, 1, 0},
    {5, 7, 6, 5, 4, 3, 4, 3, 2, 3, 2, 1, 1, 0},
    {3, 7, 5, 4, 6, 5, 4, 3, 3, 2, 2, 1, 0},
    {5, 4, 3, 7, 6, 5, 4, 3, 2, 1, 1, 0},
    {1, 1, 7, 6, 5, 4, 3, 2, 1, 1, 0},
    {1, 1, 5, 4, 3, 3, 2, 1, 1, 0},
    {1, 1, 1, 3, 3, 2, 2, 1, 0},
    {1, 0, 1, 3, 2, 1, 1, 1},
    {1, 0, 1, 3, 2, 1, 1},
    {0, 1, 1, 2, 1, 3},
    {0, 1, 1, 1, 1},
    {0, 1, 1, 1},
    {0, 1, 1},
    {0, 1}
};

struct RefMv {
    int list = 0;
    int index = 0;
    int mvx = 0;
    int mvy = 0;
};

struct Part {
    int x = 0;
    int y = 0;
    int w = 16;
    int h = 16;
    std::vector<RefMv> refs;
};

struct Block {
    int x = 0;
    int y = 0;
    int slice = 0;
    std::string pred;
    bool coded = false;
    std::string transform = "4×4";
    std::string intra;
    std::vector<Part> parts;
    bool present = false;
};

struct Cell {
    bool ready = false;
    int slice = -1;
    bool intra = false;
    int mode = 2;
    int ref0 = -1;
    int mvx0 = 0;
    int mvy0 = 0;
    int ref1 = -1;
    int mvx1 = 0;
    int mvy1 = 0;
    int poc0 = 0;
    int poc1 = 0;
    int nnz = 0;
};

struct ColCell {
    bool intra = true;
    int ref0 = -1;
    int mvx0 = 0;
    int mvy0 = 0;
    int ref1 = -1;
    int mvx1 = 0;
    int mvy1 = 0;
    int poc0 = 0;
    int poc1 = 0;
};

struct StoredRef {
    int poc = 0;
    int frame_num = 0;
    int index = 0;
    int mb_w = 0;
    int mb_h = 0;
    std::vector<ColCell> cells;
};

int clip3(int lo, int hi, int value) {
    if (value < lo) {
        return lo;
    }
    if (value > hi) {
        return hi;
    }
    return value;
}

int median3(int a, int b, int c) {
    return a + b + c - std::min(a, std::min(b, c)) - std::max(a, std::max(b, c));
}

int frame_wrap(int frame_num, int current, int max_fn) {
    if (frame_num > current) {
        return frame_num - max_fn;
    }
    return frame_num;
}

const Tok* match_tok(BitReader& br, const Tok* table, int count) {
    for (int i = 0; i < count; ++i) {
        if (br.bits_left() < table[i].len) {
            continue;
        }
        if (br.peek(table[i].len) == table[i].code) {
            br.u(table[i].len);
            return &table[i];
        }
    }
    return nullptr;
}

void read_levels(BitReader& br, int total, int trail) {
    for (int i = 0; i < trail; ++i) {
        br.u(1);
    }
    int suffix = (total > 10 && trail < 3) ? 1 : 0;
    for (int i = trail; i < total; ++i) {
        int prefix = 0;
        while (br.u(1) == 0) {
            if (++prefix > 20) {
                throw std::runtime_error("码流提前结束");
            }
        }
        int suffix_size = suffix;
        if (prefix == 14 && suffix == 0) {
            suffix_size = 4;
        } else if (prefix >= 15) {
            suffix_size = prefix - 3;
        }
        int level_code = std::min(15, prefix) << suffix;
        if (suffix > 0 || prefix >= 14) {
            if (suffix_size > 0) {
                level_code += static_cast<int>(br.u(suffix_size));
            }
        }
        if (prefix >= 15 && suffix == 0) {
            level_code += 15;
        }
        if (prefix >= 16) {
            level_code += (1 << (prefix - 3)) - 4096;
        }
        if (i == trail && trail < 3) {
            level_code += 2;
        }
        const int level = (level_code & 1) ? ((-level_code - 1) >> 1) : ((level_code + 2) >> 1);
        const int mag = level < 0 ? -level : level;
        if (suffix == 0) {
            suffix = 1;
        }
        if (mag > (3 << (suffix - 1)) && suffix < 6) {
            ++suffix;
        }
    }
}

int read_run_before(BitReader& br, int zeros) {
    const char* row[15] = {};
    int count = 0;
    if (zeros <= 0) {
        return 0;
    }
    if (zeros == 1) {
        const char* codes[] = {"1", "0"};
        count = 2;
        for (int i = 0; i < count; ++i) {
            row[i] = codes[i];
        }
    } else if (zeros == 2) {
        const char* codes[] = {"1", "01", "00"};
        count = 3;
        for (int i = 0; i < count; ++i) {
            row[i] = codes[i];
        }
    } else if (zeros == 3) {
        const char* codes[] = {"11", "10", "01", "00"};
        count = 4;
        for (int i = 0; i < count; ++i) {
            row[i] = codes[i];
        }
    } else if (zeros == 4) {
        const char* codes[] = {"11", "10", "01", "001", "000"};
        count = 5;
        for (int i = 0; i < count; ++i) {
            row[i] = codes[i];
        }
    } else if (zeros == 5) {
        const char* codes[] = {"11", "10", "011", "010", "001", "000"};
        count = 6;
        for (int i = 0; i < count; ++i) {
            row[i] = codes[i];
        }
    } else if (zeros == 6) {
        const char* codes[] = {"11", "000", "001", "011", "010", "101", "100"};
        count = 7;
        for (int i = 0; i < count; ++i) {
            row[i] = codes[i];
        }
    } else {
        const char* codes[] = {"111", "110", "101", "100", "011", "010", "001", "0001", "00001",
                               "000001", "0000001", "00000001", "000000001", "0000000001", "00000000001"};
        count = 15;
        for (int i = 0; i < count; ++i) {
            row[i] = codes[i];
        }
    }
    for (int i = 0; i < count; ++i) {
        const int len = static_cast<int>(std::strlen(row[i]));
        if (br.bits_left() < static_cast<size_t>(len)) {
            continue;
        }
        uint32_t code = 0;
        for (int bit = 0; bit < len; ++bit) {
            code = (code << 1) | (row[i][bit] == '1' ? 1u : 0u);
        }
        if (br.peek(len) == code) {
            br.u(len);
            return i;
        }
    }
    throw std::runtime_error("码流提前结束");
}

int read_total_zeros(BitReader& br, int total, int max_coeff) {
    if (total >= max_coeff) {
        return 0;
    }
    if (max_coeff == 4) {
        const char* rows[3][4] = {
            {"1", "01", "001", "000"},
            {"1", "01", "00", nullptr},
            {"1", "0", nullptr, nullptr}
        };
        const int n = max_coeff - total + 1;
        const char** row = rows[total - 1];
        for (int i = 0; i < n; ++i) {
            const int len = static_cast<int>(std::strlen(row[i]));
            if (br.bits_left() < static_cast<size_t>(len)) {
                continue;
            }
            uint32_t code = 0;
            for (int bit = 0; bit < len; ++bit) {
                code = (code << 1) | (row[i][bit] == '1' ? 1u : 0u);
            }
            if (br.peek(len) == code) {
                br.u(len);
                return i;
            }
        }
        throw std::runtime_error("码流提前结束");
    }
    const int row = total - 1;
    const int n = max_coeff - total + 1;
    for (int i = 0; i < n; ++i) {
        const int len = kTzLen[row][i];
        if (br.bits_left() < static_cast<size_t>(len)) {
            continue;
        }
        if (static_cast<int>(br.peek(len)) == kTzCode[row][i]) {
            br.u(len);
            return i;
        }
    }
    throw std::runtime_error("码流提前结束");
}

int read_residual_block(BitReader& br, int nc, int max_coeff) {
    int total = 0;
    int trail = 0;
    if (nc >= 8) {
        // nC≥8 是 6 比特定长。000011 才是全零；000000 起是 TotalCoeff 从 1 开始。
        const uint32_t code = br.u(6);
        if (code == 3u) {
            total = 0;
            trail = 0;
        } else {
            trail = static_cast<int>(code & 3u);
            total = static_cast<int>(code >> 2) + 1;
        }
    } else {
        const Tok* tok = nullptr;
        if (nc < 0) {
            tok = match_tok(br, tok_dc, 14);
        } else if (nc < 2) {
            tok = match_tok(br, tok_01, static_cast<int>(sizeof(tok_01) / sizeof(tok_01[0])));
        } else if (nc < 4) {
            tok = match_tok(br, tok_23, static_cast<int>(sizeof(tok_23) / sizeof(tok_23[0])));
        } else {
            tok = match_tok(br, tok_47, static_cast<int>(sizeof(tok_47) / sizeof(tok_47[0])));
        }
        if (tok == nullptr) {
            throw std::runtime_error("码流提前结束");
        }
        total = tok->total;
        trail = tok->trail;
    }
    if (total > max_coeff || trail > total) {
        throw std::runtime_error("码流提前结束");
    }
    if (total > 0) {
        read_levels(br, total, trail);
    }
    if (total > 0 && total < max_coeff) {
        int zeros = read_total_zeros(br, total, max_coeff);
        for (int i = 0; i < total - 1; ++i) {
            if (zeros <= 0) {
                break;
            }
            const int run = read_run_before(br, zeros);
            if (run > zeros) {
                throw std::runtime_error("码流提前结束");
            }
            zeros -= run;
        }
    }
    return total;
}

int read_te(BitReader& br, int num_ref) {
    if (num_ref <= 1) {
        return 0;
    }
    if (num_ref == 2) {
        return static_cast<int>(1 - br.u(1));
    }
    const int value = static_cast<int>(br.ue());
    if (value >= num_ref) {
        throw std::runtime_error("码流提前结束");
    }
    return value;
}

struct FramePass {
    const Sps* sps = nullptr;
    const Pps* pps = nullptr;
    int slice_kind = 0;
    int mb_w = 0;
    int mb_h = 0;
    int slice_id = 0;
    std::vector<Cell> cells;
    std::vector<int> dc_nnz;
    std::vector<int> mb_slice;
    std::vector<char> mb_i16;
    std::vector<std::array<int, 4>> cnnz[2];
    std::vector<Block> blocks;
    std::vector<StoredRef>* dpb = nullptr;
    const MbPicture* picture = nullptr;

    Cell& cell_at(int x4, int y4) { return cells[static_cast<size_t>(y4 * mb_w * 4 + x4)]; }

    struct Nei {
        bool ok = false;
        int ref = -1;
        int mvx = 0;
        int mvy = 0;
        bool intra = false;
        int mode = 2;
    };

    Nei nei_mv(int x4, int y4, int list, int slice) {
        Nei n;
        if (x4 < 0 || y4 < 0 || x4 >= mb_w * 4 || y4 >= mb_h * 4) {
            return n;
        }
        const Cell& cell = cell_at(x4, y4);
        if (!cell.ready || cell.slice != slice) {
            return n;
        }
        n.ok = true;
        n.intra = cell.intra;
        n.mode = cell.mode;
        if (cell.intra) {
            return n;
        }
        if (list == 0) {
            n.ref = cell.ref0;
            n.mvx = cell.mvx0;
            n.mvy = cell.mvy0;
        } else {
            n.ref = cell.ref1;
            n.mvx = cell.mvx1;
            n.mvy = cell.mvy1;
        }
        return n;
    }

    void predict_mv(int px, int py, int pw, int ph, int part, int list, int ref, int slice, int& mvx, int& mvy) {
        const int x4 = px / 4;
        const int y4 = py / 4;
        Nei a = nei_mv(x4 - 1, y4, list, slice);
        Nei b = nei_mv(x4, y4 - 1, list, slice);
        Nei c = nei_mv(x4 + pw / 4, y4 - 1, list, slice);
        const Nei d = nei_mv(x4 - 1, y4 - 1, list, slice);
        if (!c.ok) {
            c = d;
        }
        if (pw == 16 && ph == 8 && part == 0 && b.ok && b.ref == ref) {
            mvx = b.mvx;
            mvy = b.mvy;
            return;
        }
        if (pw == 16 && ph == 8 && part == 1 && a.ok && a.ref == ref) {
            mvx = a.mvx;
            mvy = a.mvy;
            return;
        }
        if (pw == 8 && ph == 16 && part == 0 && a.ok && a.ref == ref) {
            mvx = a.mvx;
            mvy = a.mvy;
            return;
        }
        if (pw == 8 && ph == 16 && part == 1 && c.ok && c.ref == ref) {
            mvx = c.mvx;
            mvy = c.mvy;
            return;
        }
        int found = 0;
        Nei hit;
        auto consider = [&](const Nei& n) {
            if (n.ref == ref) {
                ++found;
                hit = n;
            }
        };
        consider(a);
        consider(b);
        consider(c);
        if (found == 1) {
            mvx = hit.mvx;
            mvy = hit.mvy;
            return;
        }
        const int ax = a.ok ? a.mvx : 0;
        const int ay = a.ok ? a.mvy : 0;
        const int bx = b.ok ? b.mvx : 0;
        const int by = b.ok ? b.mvy : 0;
        const int cx = c.ok ? c.mvx : 0;
        const int cy = c.ok ? c.mvy : 0;
        mvx = median3(ax, bx, cx);
        mvy = median3(ay, by, cy);
    }

    void paint(int px, int py, int pw, int ph, int slice, bool intra, int mode, int ref0, int mvx0, int mvy0,
               int ref1, int mvx1, int mvy1, int poc0 = 0, int poc1 = 0) {
        for (int y = py; y < py + ph; y += 4) {
            for (int x = px; x < px + pw; x += 4) {
                Cell& cell = cell_at(x / 4, y / 4);
                cell.ready = true;
                cell.slice = slice;
                cell.intra = intra;
                cell.mode = mode;
                cell.ref0 = ref0;
                cell.mvx0 = mvx0;
                cell.mvy0 = mvy0;
                cell.ref1 = ref1;
                cell.mvx1 = mvx1;
                cell.mvy1 = mvy1;
                cell.poc0 = poc0;
                cell.poc1 = poc1;
            }
        }
    }

    int ref_poc(int list, int index) {
        if (index < 0) {
            return 0;
        }
        const std::vector<const StoredRef*> refs = list_of(list);
        if (index >= static_cast<int>(refs.size())) {
            return 0;
        }
        return refs[static_cast<size_t>(index)]->poc;
    }

    int pred_intra(int x4, int y4, int slice) {
        const Nei a = nei_mv(x4 - 1, y4, 0, slice);
        const Nei b = nei_mv(x4, y4 - 1, 0, slice);
        const bool a_ok = a.ok && (!pps->constrained_intra || a.intra);
        const bool b_ok = b.ok && (!pps->constrained_intra || b.intra);
        if (!a_ok || !b_ok) {
            return 2;
        }
        return std::min(a.mode, b.mode);
    }

    int nc_pair(bool a_ok, int na, bool b_ok, int nb) const {
        if (a_ok && b_ok) {
            return (na + nb + 1) >> 1;
        }
        if (a_ok) {
            return na;
        }
        if (b_ok) {
            return nb;
        }
        return 0;
    }

    int luma_nc(int x4, int y4, int slice) {
        const bool a_ok = x4 > 0 && cell_at(x4 - 1, y4).ready && cell_at(x4 - 1, y4).slice == slice;
        const bool b_ok = y4 > 0 && cell_at(x4, y4 - 1).ready && cell_at(x4, y4 - 1).slice == slice;
        const int na = a_ok ? cell_at(x4 - 1, y4).nnz : 0;
        const int nb = b_ok ? cell_at(x4, y4 - 1).nnz : 0;
        return nc_pair(a_ok, na, b_ok, nb);
    }

    void add_part(Block& block, int x, int y, int w, int h, const std::vector<RefMv>& refs) {
        Part part;
        part.x = x;
        part.y = y;
        part.w = w;
        part.h = h;
        part.refs = refs;
        block.parts.push_back(part);
    }

    std::vector<const StoredRef*> list_of(int list) const {
        const int max_fn = 1 << (sps->log2_max_frame_num_minus4 + 4);
        if (slice_kind != 1) {
            std::vector<const StoredRef*> ordered;
            for (const StoredRef& ref : *dpb) {
                ordered.push_back(&ref);
            }
            const int current = picture->frame_num;
            std::sort(ordered.begin(), ordered.end(), [&](const StoredRef* a, const StoredRef* b) {
                return frame_wrap(a->frame_num, current, max_fn) > frame_wrap(b->frame_num, current, max_fn);
            });
            return ordered;
        }
        std::vector<const StoredRef*> past;
        std::vector<const StoredRef*> future;
        for (const StoredRef& ref : *dpb) {
            if (ref.poc < picture->poc) {
                past.push_back(&ref);
            } else {
                future.push_back(&ref);
            }
        }
        std::sort(past.begin(), past.end(), [](const StoredRef* a, const StoredRef* b) { return a->poc > b->poc; });
        std::sort(future.begin(), future.end(), [](const StoredRef* a, const StoredRef* b) { return a->poc < b->poc; });
        std::vector<const StoredRef*> out;
        if (list == 0) {
            out.insert(out.end(), past.begin(), past.end());
            out.insert(out.end(), future.begin(), future.end());
        } else {
            out.insert(out.end(), future.begin(), future.end());
            out.insert(out.end(), past.begin(), past.end());
        }
        return out;
    }

    const ColCell* coloc(const StoredRef* ref, int x4, int y4) const {
        if (ref == nullptr || x4 < 0 || y4 < 0 || x4 >= ref->mb_w * 4 || y4 >= ref->mb_h * 4) {
            return nullptr;
        }
        return &ref->cells[static_cast<size_t>(y4 * ref->mb_w * 4 + x4)];
    }

    int scale_mv(int mv, int poc_ref, int poc_col, int poc_col_ref) const {
        const int td = clip3(-128, 127, poc_col_ref - poc_col);
        const int tb = clip3(-128, 127, poc_ref - picture->poc);
        if (td == 0) {
            return clip3(-32768, 32767, mv);
        }
        const int tx = (16384 + (std::abs(td) / 2)) / td;
        const int dist = clip3(-1024, 1023, (tb * tx + 32) >> 6);
        return clip3(-32768, 32767, (dist * mv + 128) >> 8);
    }

    void direct_mv(int x4, int y4, int slice, int& ref0, int& mvx0, int& mvy0, int& ref1, int& mvx1, int& mvy1) {
        ref0 = 0;
        ref1 = 0;
        mvx0 = mvy0 = mvx1 = mvy1 = 0;
        const auto l0 = list_of(0);
        const auto l1 = list_of(1);
        const Nei a0 = nei_mv(x4 - 1, y4, 0, slice);
        const Nei b0 = nei_mv(x4, y4 - 1, 0, slice);
        const Nei a1 = nei_mv(x4 - 1, y4, 1, slice);
        const Nei b1 = nei_mv(x4, y4 - 1, 1, slice);
        auto min_pos = [](int a, int b) {
            if (a >= 0 && b >= 0) {
                return std::min(a, b);
            }
            if (a >= 0) {
                return a;
            }
            if (b >= 0) {
                return b;
            }
            return 0;
        };
        ref0 = min_pos(a0.ok ? a0.ref : -1, b0.ok ? b0.ref : -1);
        ref1 = min_pos(a1.ok ? a1.ref : -1, b1.ok ? b1.ref : -1);
        if (l0.empty()) {
            ref0 = -1;
        } else if (ref0 >= static_cast<int>(l0.size())) {
            ref0 = 0;
        }
        if (l1.empty()) {
            ref1 = -1;
        } else if (ref1 >= static_cast<int>(l1.size())) {
            ref1 = 0;
        }
        const StoredRef* col_pic = l1.empty() ? nullptr : l1[0];
        int cx = x4;
        int cy = y4;
        if (sps->direct_8x8_inference) {
            cx = (x4 & ~1) + 1;
            cy = (y4 & ~1) + 1;
        }
        const ColCell* col = coloc(col_pic, cx, cy);
        if (col == nullptr || col->intra) {
            return;
        }
        const bool use0 = col->ref0 >= 0;
        const int col_ref = use0 ? col->ref0 : col->ref1;
        const int col_mvx = use0 ? col->mvx0 : col->mvx1;
        const int col_mvy = use0 ? col->mvy0 : col->mvy1;
        const int col_poc = use0 ? col->poc0 : col->poc1;
        const bool col_zero = col_ref == 0 && std::abs(col_mvx) <= 1 && std::abs(col_mvy) <= 1;
        if (col_zero || col->intra) {
            mvx0 = mvy0 = mvx1 = mvy1 = 0;
            return;
        }
        if (ref0 >= 0 && ref0 < static_cast<int>(l0.size())) {
            mvx0 = scale_mv(col_mvx, l0[static_cast<size_t>(ref0)]->poc, col_pic->poc, col_poc);
            mvy0 = scale_mv(col_mvy, l0[static_cast<size_t>(ref0)]->poc, col_pic->poc, col_poc);
        }
        if (ref1 >= 0 && ref1 < static_cast<int>(l1.size())) {
            mvx1 = scale_mv(col_mvx, l1[static_cast<size_t>(ref1)]->poc, col_pic->poc, col_poc);
            mvy1 = scale_mv(col_mvy, l1[static_cast<size_t>(ref1)]->poc, col_pic->poc, col_poc);
        }
    }

    void put_inter(Block& block, int ox, int oy, int w, int h, int part, int pred, bool has0, int ref0, int mvd0x,
                   int mvd0y, bool has1, int ref1, int mvd1x, int mvd1y, int slice, int mbx, int mby) {
        const int px = mbx * 16 + ox;
        const int py = mby * 16 + oy;
        int mvx0 = 0;
        int mvy0 = 0;
        int mvx1 = 0;
        int mvy1 = 0;
        int r0 = has0 ? ref0 : -1;
        int r1 = has1 ? ref1 : -1;
        if (pred == 3) {
            const int sub = (w < 8 || h < 8 || !sps->direct_8x8_inference) ? 4 : 8;
            for (int y = 0; y < h; y += sub) {
                for (int x = 0; x < w; x += sub) {
                    direct_mv((px + x) / 4, (py + y) / 4, slice, r0, mvx0, mvy0, r1, mvx1, mvy1);
                    paint(px + x, py + y, sub, sub, slice, false, 2, r0, mvx0, mvy0, r1, mvx1, mvy1, ref_poc(0, r0),
                          ref_poc(1, r1));
                    std::vector<RefMv> refs;
                    if (r0 >= 0) {
                        refs.push_back({0, r0, mvx0, mvy0});
                    }
                    if (r1 >= 0) {
                        refs.push_back({1, r1, mvx1, mvy1});
                    }
                    add_part(block, ox + x, oy + y, sub, sub, refs);
                }
            }
            return;
        }
        if (has0) {
            predict_mv(px, py, w, h, part, 0, ref0, slice, mvx0, mvy0);
            mvx0 += mvd0x;
            mvy0 += mvd0y;
        }
        if (has1) {
            predict_mv(px, py, w, h, part, 1, ref1, slice, mvx1, mvy1);
            mvx1 += mvd1x;
            mvy1 += mvd1y;
        }
        paint(px, py, w, h, slice, false, 2, r0, mvx0, mvy0, r1, mvx1, mvy1, ref_poc(0, r0), ref_poc(1, r1));
        std::vector<RefMv> refs;
        if (has0) {
            refs.push_back({0, ref0, mvx0, mvy0});
        }
        if (has1) {
            refs.push_back({1, ref1, mvx1, mvy1});
        }
        add_part(block, ox, oy, w, h, refs);
    }

    void decode_skip(int addr, const SliceHeader& header) {
        const int mbx = addr % mb_w;
        const int mby = addr / mb_w;
        Block& block = blocks[static_cast<size_t>(addr)];
        block.present = true;
        block.x = mbx;
        block.y = mby;
        block.slice = slice_id;
        block.pred = "跳过";
        block.coded = false;
        block.transform = "4×4";
        mb_slice[static_cast<size_t>(addr)] = slice_id;
        const int kind = header.slice_type % 5;
        if (kind == 0) {
            const int px = mbx * 16;
            const int py = mby * 16;
            const Nei a = nei_mv(mbx * 4 - 1, mby * 4, 0, slice_id);
            const Nei b = nei_mv(mbx * 4, mby * 4 - 1, 0, slice_id);
            int mvx = 0;
            int mvy = 0;
            const bool zero = !a.ok || !b.ok || (a.ref == 0 && a.mvx == 0 && a.mvy == 0) ||
                              (b.ref == 0 && b.mvx == 0 && b.mvy == 0);
            if (!zero) {
                predict_mv(px, py, 16, 16, 0, 0, 0, slice_id, mvx, mvy);
            }
            paint(px, py, 16, 16, slice_id, false, 2, 0, mvx, mvy, -1, 0, 0, ref_poc(0, 0), 0);
            add_part(block, 0, 0, 16, 16, {{0, 0, mvx, mvy}});
            return;
        }
        put_inter(block, 0, 0, 16, 16, 0, 3, false, 0, 0, 0, false, 0, 0, 0, slice_id, mbx, mby);
    }

    void read_intra_modes(BitReader& br, Block& block, bool eight, int slice, int mbx, int mby) {
        std::string text;
        if (!eight) {
            for (int i = 0; i < 16; ++i) {
                const int x4 = mbx * 4 + kBlkX[i];
                const int y4 = mby * 4 + kBlkY[i];
                const int pred = pred_intra(x4, y4, slice);
                int mode = pred;
                if (br.u(1) == 0) {
                    const int rem = static_cast<int>(br.u(3));
                    mode = rem < pred ? rem : rem + 1;
                }
                paint(x4 * 4, y4 * 4, 4, 4, slice, true, mode, -1, 0, 0, -1, 0, 0);
                if (!text.empty()) {
                    text += "、";
                }
                text += kMode4[mode];
                add_part(block, kBlkX[i] * 4, kBlkY[i] * 4, 4, 4, {});
            }
        } else {
            for (int i = 0; i < 4; ++i) {
                const int ox = (i & 1) * 2;
                const int oy = (i >> 1) * 2;
                const int pred = pred_intra(mbx * 4 + ox, mby * 4 + oy, slice);
                int mode = pred;
                if (br.u(1) == 0) {
                    const int rem = static_cast<int>(br.u(3));
                    mode = rem < pred ? rem : rem + 1;
                }
                paint((mbx * 4 + ox) * 4, (mby * 4 + oy) * 4, 8, 8, slice, true, mode, -1, 0, 0, -1, 0, 0);
                if (!text.empty()) {
                    text += "、";
                }
                text += kMode4[mode];
                add_part(block, ox * 4, oy * 4, 8, 8, {});
            }
        }
        const int chroma = static_cast<int>(br.ue());
        if (chroma < 0 || chroma > 3) {
            throw std::runtime_error("码流提前结束");
        }
        text += "；色度";
        text += kChromaMode[chroma];
        block.intra = text;
    }

    void residual(BitReader& br, int addr, bool intra16, bool t8, int cbp_luma, int cbp_chroma) {
        const int mbx = addr % mb_w;
        const int mby = addr / mb_w;
        const int slice = slice_id;
        if (intra16) {
            const bool a_ok = mbx > 0 && mb_slice[static_cast<size_t>(addr - 1)] == slice;
            const bool b_ok = mby > 0 && mb_slice[static_cast<size_t>(addr - mb_w)] == slice;
            const int na = a_ok ? dc_nnz[static_cast<size_t>(addr - 1)] : 0;
            const int nb = b_ok ? dc_nnz[static_cast<size_t>(addr - mb_w)] : 0;
            dc_nnz[static_cast<size_t>(addr)] = read_residual_block(br, nc_pair(a_ok, na, b_ok, nb), 16);
        }
        for (int i = 0; i < 16; ++i) {
            const int i8 = i / 4;
            const int x4 = mbx * 4 + kBlkX[i];
            const int y4 = mby * 4 + kBlkY[i];
            if ((cbp_luma & (1 << i8)) == 0) {
                cell_at(x4, y4).nnz = 0;
                continue;
            }
            const int max_coeff = intra16 ? 15 : 16;
            (void)t8;
            cell_at(x4, y4).nnz = read_residual_block(br, luma_nc(x4, y4, slice), max_coeff);
        }
        if (cbp_chroma == 0) {
            return;
        }
        for (int comp = 0; comp < 2; ++comp) {
            read_residual_block(br, -1, 4);
        }
        if (cbp_chroma < 2) {
            return;
        }
        for (int comp = 0; comp < 2; ++comp) {
            for (int i = 0; i < 4; ++i) {
                const int cx = i & 1;
                const int cy = i >> 1;
                int na = 0;
                int nb = 0;
                bool a_ok = false;
                bool b_ok = false;
                if (cx == 0) {
                    if (mbx > 0 && mb_slice[static_cast<size_t>(addr - 1)] == slice) {
                        a_ok = true;
                        na = cnnz[comp][static_cast<size_t>(addr - 1)][static_cast<size_t>(i + 1)];
                    }
                } else {
                    a_ok = true;
                    na = cnnz[comp][static_cast<size_t>(addr)][static_cast<size_t>(i - 1)];
                }
                if (cy == 0) {
                    if (mby > 0 && mb_slice[static_cast<size_t>(addr - mb_w)] == slice) {
                        b_ok = true;
                        nb = cnnz[comp][static_cast<size_t>(addr - mb_w)][static_cast<size_t>(i + 2)];
                    }
                } else {
                    b_ok = true;
                    nb = cnnz[comp][static_cast<size_t>(addr)][static_cast<size_t>(i - 2)];
                }
                cnnz[comp][static_cast<size_t>(addr)][static_cast<size_t>(i)] =
                    read_residual_block(br, nc_pair(a_ok, na, b_ok, nb), 15);
            }
        }
    }

    void decode_mb(int addr, BitReader& br, const SliceHeader& header, const Sps& sps_ref, const Pps& pps) {
        const int kind = header.slice_type % 5;
        const int mbx = addr % mb_w;
        const int mby = addr / mb_w;
        Block& block = blocks[static_cast<size_t>(addr)];
        block.present = true;
        block.x = mbx;
        block.y = mby;
        block.slice = slice_id;
        mb_slice[static_cast<size_t>(addr)] = slice_id;
        int mb_type = static_cast<int>(br.ue());
        bool intra_nxn = false;
        bool intra16 = false;
        bool pcm = false;
        bool sub8 = false;
        bool direct16 = false;
        bool ref0_only = false;
        int i16_mode = 0;
        int cbp_luma = -1;
        int cbp_chroma = -1;
        int layout = 0;
        int pred0 = 0;
        int pred1 = 0;
        if (kind == 2) {
            if (mb_type == 0) {
                intra_nxn = true;
            } else if (mb_type == 25) {
                pcm = true;
            } else if (mb_type >= 1 && mb_type <= 24) {
                intra16 = true;
                const int v = mb_type - 1;
                i16_mode = v % 4;
                cbp_chroma = (v / 4) % 3;
                cbp_luma = (v / 12) ? 15 : 0;
            } else {
                throw std::runtime_error("码流提前结束");
            }
        } else if (kind == 0) {
            if (mb_type >= 5) {
                mb_type -= 5;
                if (mb_type == 0) {
                    intra_nxn = true;
                } else if (mb_type == 25) {
                    pcm = true;
                } else if (mb_type >= 1 && mb_type <= 24) {
                    intra16 = true;
                    const int v = mb_type - 1;
                    i16_mode = v % 4;
                    cbp_chroma = (v / 4) % 3;
                    cbp_luma = (v / 12) ? 15 : 0;
                } else {
                    throw std::runtime_error("码流提前结束");
                }
            } else if (mb_type == 0) {
                layout = 0;
                pred0 = 0;
            } else if (mb_type == 1) {
                layout = 1;
                pred0 = 0;
                pred1 = 0;
            } else if (mb_type == 2) {
                layout = 2;
                pred0 = 0;
                pred1 = 0;
            } else if (mb_type == 3 || mb_type == 4) {
                sub8 = true;
                ref0_only = mb_type == 4;
            } else {
                throw std::runtime_error("码流提前结束");
            }
        } else {
            if (mb_type >= 23) {
                mb_type -= 23;
                if (mb_type == 0) {
                    intra_nxn = true;
                } else if (mb_type == 25) {
                    pcm = true;
                } else if (mb_type >= 1 && mb_type <= 24) {
                    intra16 = true;
                    const int v = mb_type - 1;
                    i16_mode = v % 4;
                    cbp_chroma = (v / 4) % 3;
                    cbp_luma = (v / 12) ? 15 : 0;
                } else {
                    throw std::runtime_error("码流提前结束");
                }
            } else if (mb_type == 22) {
                sub8 = true;
            } else if (mb_type == 0) {
                direct16 = true;
                pred0 = 3;
            } else {
                static const int lay[22] = {0, 0, 0, 0, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2};
                static const int p0[22] = {3, 0, 1, 2, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 2, 2, 2, 2};
                static const int p1[22] = {3, 0, 1, 2, 0, 0, 1, 1, 1, 1, 0, 0, 2, 2, 2, 2, 0, 0, 1, 1, 2, 2};
                layout = lay[mb_type];
                pred0 = p0[mb_type];
                pred1 = p1[mb_type];
            }
        }

        if (pcm) {
            br.byte_align();
            for (int i = 0; i < 256 + 128; ++i) {
                br.u(8);
            }
            block.pred = "PCM";
            block.coded = true;
            block.transform = "无";
            paint(mbx * 16, mby * 16, 16, 16, slice_id, true, 2, -1, 0, 0, -1, 0, 0);
            for (int y = 0; y < 4; ++y) {
                for (int x = 0; x < 4; ++x) {
                    cell_at(mbx * 4 + x, mby * 4 + y).nnz = 16;
                }
            }
            dc_nnz[static_cast<size_t>(addr)] = 16;
            for (int comp = 0; comp < 2; ++comp) {
                cnnz[comp][static_cast<size_t>(addr)].fill(16);
            }
            add_part(block, 0, 0, 16, 16, {});
            return;
        }

        bool eight = false;
        bool small = false;
        if (intra_nxn || intra16) {
            block.pred = "帧内";
            if (intra_nxn && pps.transform_8x8_mode) {
                eight = br.u(1) != 0;
            }
            if (intra16) {
                paint(mbx * 16, mby * 16, 16, 16, slice_id, true, i16_mode, -1, 0, 0, -1, 0, 0);
                const int chroma = static_cast<int>(br.ue());
                if (chroma < 0 || chroma > 3) {
                    throw std::runtime_error("码流提前结束");
                }
                block.intra = std::string(kMode16[i16_mode]) + "；色度" + kChromaMode[chroma];
                add_part(block, 0, 0, 16, 16, {});
                mb_i16[static_cast<size_t>(addr)] = 1;
            } else {
                read_intra_modes(br, block, eight, slice_id, mbx, mby);
            }
        } else if (sub8) {
            block.pred = "帧间";
            int sub[4];
            for (int i = 0; i < 4; ++i) {
                sub[i] = static_cast<int>(br.ue());
                const int max_sub = kind == 0 ? 3 : 12;
                if (sub[i] < 0 || sub[i] > max_sub) {
                    throw std::runtime_error("码流提前结束");
                }
            }
            int ref0[4] = {};
            int ref1[4] = {};
            for (int i = 0; i < 4; ++i) {
                const int sp = kind == 0 ? 0 : (sub[i] == 0 ? 3 : (sub[i] >= 10 ? (sub[i] - 10) : (sub[i] >= 4 ? ((sub[i] - 4) / 2) : (sub[i] - 1) % 3)));
                const bool direct = kind == 1 && sub[i] == 0;
                const bool use0 = !direct && (kind == 0 || sp == 0 || sp == 2);
                const bool use1 = kind == 1 && !direct && (sp == 1 || sp == 2);
                if (use0 && !ref0_only && header.ref_l0 > 1) {
                    ref0[i] = read_te(br, header.ref_l0);
                }
                if (use1 && header.ref_l1 > 1) {
                    ref1[i] = read_te(br, header.ref_l1);
                }
            }
            struct Mv { int x; int y; };
            Mv mvd0[4][4] = {};
            Mv mvd1[4][4] = {};
            for (int i = 0; i < 4; ++i) {
                const int sp = kind == 0 ? 0 : (sub[i] == 0 ? 3 : (sub[i] >= 10 ? (sub[i] - 10) : (sub[i] >= 4 ? ((sub[i] - 4) / 2) : (sub[i] - 1) % 3)));
                const bool direct = kind == 1 && sub[i] == 0;
                const bool use0 = !direct && (kind == 0 || sp == 0 || sp == 2);
                const bool use1 = kind == 1 && !direct && (sp == 1 || sp == 2);
                int parts = 1;
                if (kind == 0) {
                    parts = sub[i] == 0 ? 1 : (sub[i] == 3 ? 4 : 2);
                } else if (!direct) {
                    parts = (sub[i] == 1 || sub[i] == 2 || sub[i] == 3) ? 1 : (sub[i] >= 10 ? 4 : 2);
                }
                for (int p = 0; p < parts; ++p) {
                    if (use0) {
                        mvd0[i][p].x = br.se();
                        mvd0[i][p].y = br.se();
                    }
                    if (use1) {
                        mvd1[i][p].x = br.se();
                        mvd1[i][p].y = br.se();
                    }
                }
                if (kind == 0 && sub[i] != 0) {
                    small = true;
                }
                if (kind == 1 && (direct ? !sps_ref.direct_8x8_inference : sub[i] >= 4)) {
                    small = true;
                }
            }
            for (int i = 0; i < 4; ++i) {
                const int ox = (i & 1) * 8;
                const int oy = (i >> 1) * 8;
                if (kind == 0) {
                    const int sw = sub[i] == 2 || sub[i] == 3 ? 4 : 8;
                    const int sh = sub[i] == 1 || sub[i] == 3 ? 4 : 8;
                    const int nx = 8 / sw;
                    const int ny = 8 / sh;
                    int p = 0;
                    for (int yy = 0; yy < ny; ++yy) {
                        for (int xx = 0; xx < nx; ++xx) {
                            put_inter(block, ox + xx * sw, oy + yy * sh, sw, sh, 0, 0, true, ref0[i], mvd0[i][p].x,
                                      mvd0[i][p].y, false, 0, 0, 0, slice_id, mbx, mby);
                            ++p;
                        }
                    }
                } else if (sub[i] == 0) {
                    put_inter(block, ox, oy, 8, 8, 0, 3, false, 0, 0, 0, false, 0, 0, 0, slice_id, mbx, mby);
                } else {
                    const int sp = sub[i] >= 10 ? (sub[i] - 10) : (sub[i] >= 4 ? ((sub[i] - 4) / 2) : (sub[i] - 1) % 3);
                    const int shape = sub[i] >= 10 ? 3 : (sub[i] >= 4 ? (sub[i] % 2 == 0 ? 1 : 2) : 0);
                    const bool use0 = sp == 0 || sp == 2;
                    const bool use1 = sp == 1 || sp == 2;
                    if (shape == 0) {
                        put_inter(block, ox, oy, 8, 8, 0, sp, use0, ref0[i], mvd0[i][0].x, mvd0[i][0].y, use1, ref1[i],
                                  mvd1[i][0].x, mvd1[i][0].y, slice_id, mbx, mby);
                    } else if (shape == 1) {
                        put_inter(block, ox, oy, 8, 4, 0, sp, use0, ref0[i], mvd0[i][0].x, mvd0[i][0].y, use1, ref1[i],
                                  mvd1[i][0].x, mvd1[i][0].y, slice_id, mbx, mby);
                        put_inter(block, ox, oy + 4, 8, 4, 1, sp, use0, ref0[i], mvd0[i][1].x, mvd0[i][1].y, use1,
                                  ref1[i], mvd1[i][1].x, mvd1[i][1].y, slice_id, mbx, mby);
                    } else if (shape == 2) {
                        put_inter(block, ox, oy, 4, 8, 0, sp, use0, ref0[i], mvd0[i][0].x, mvd0[i][0].y, use1, ref1[i],
                                  mvd1[i][0].x, mvd1[i][0].y, slice_id, mbx, mby);
                        put_inter(block, ox + 4, oy, 4, 8, 1, sp, use0, ref0[i], mvd0[i][1].x, mvd0[i][1].y, use1,
                                  ref1[i], mvd1[i][1].x, mvd1[i][1].y, slice_id, mbx, mby);
                    } else {
                        for (int p = 0; p < 4; ++p) {
                            put_inter(block, ox + (p & 1) * 4, oy + (p >> 1) * 4, 4, 4, p, sp, use0, ref0[i],
                                      mvd0[i][p].x, mvd0[i][p].y, use1, ref1[i], mvd1[i][p].x, mvd1[i][p].y, slice_id,
                                      mbx, mby);
                        }
                    }
                }
            }
        } else {
            block.pred = "帧间";
            const int npart = layout == 0 ? 1 : 2;
            int refs0[2] = {};
            int refs1[2] = {};
            int mvd0x[2] = {};
            int mvd0y[2] = {};
            int mvd1x[2] = {};
            int mvd1y[2] = {};
            for (int i = 0; i < npart; ++i) {
                const int pred = i == 0 ? pred0 : pred1;
                if (pred == 3) {
                    continue;
                }
                const bool use0 = pred == 0 || pred == 2;
                const bool use1 = pred == 1 || pred == 2;
                if (use0 && header.ref_l0 > 1) {
                    refs0[i] = read_te(br, header.ref_l0);
                }
                if (use1 && header.ref_l1 > 1) {
                    refs1[i] = read_te(br, header.ref_l1);
                }
            }
            for (int i = 0; i < npart; ++i) {
                const int pred = i == 0 ? pred0 : pred1;
                if (pred == 3) {
                    continue;
                }
                const bool use0 = pred == 0 || pred == 2;
                const bool use1 = pred == 1 || pred == 2;
                if (use0) {
                    mvd0x[i] = br.se();
                    mvd0y[i] = br.se();
                }
                if (use1) {
                    mvd1x[i] = br.se();
                    mvd1y[i] = br.se();
                }
            }
            for (int i = 0; i < npart; ++i) {
                const int pred = i == 0 ? pred0 : pred1;
                int x = 0;
                int y = 0;
                int w = 16;
                int h = 16;
                if (layout == 1) {
                    y = i * 8;
                    h = 8;
                } else if (layout == 2) {
                    x = i * 8;
                    w = 8;
                }
                const bool use0 = pred == 0 || pred == 2;
                const bool use1 = pred == 1 || pred == 2;
                put_inter(block, x, y, w, h, i, pred, use0, refs0[i], mvd0x[i], mvd0y[i], use1, refs1[i], mvd1x[i],
                          mvd1y[i], slice_id, mbx, mby);
            }
        }

        bool t8 = eight;
        if (!intra16) {
            const uint32_t code = br.ue();
            if (code > 47) {
                throw std::runtime_error("码流提前结束");
            }
            const int cbp = (intra_nxn ? kCbpIntra : kCbpInter)[code];
            cbp_luma = cbp & 15;
            cbp_chroma = cbp >> 4;
            const bool allow8 = pps.transform_8x8_mode && !intra_nxn && !small && !(direct16 && !sps_ref.direct_8x8_inference);
            if (cbp_luma > 0 && allow8) {
                t8 = br.u(1) != 0;
            }
        }
        block.coded = cbp_luma > 0 || cbp_chroma > 0;
        block.transform = t8 ? "8×8" : "4×4";
        if (cbp_luma > 0 || cbp_chroma > 0 || intra16) {
            br.se();
            residual(br, addr, intra16, t8, cbp_luma, cbp_chroma);
        }
    }

    void parse_slice(BitReader& br, const SliceHeader& header, const Sps& sps_ref, const Pps& pps) {
        const int kind = header.slice_type % 5;
        slice_kind = kind;
        if (kind == 3 || kind == 4) {
            throw std::runtime_error("暂不支持 SP 片");
        }
        int addr = header.first_mb;
        const int total = mb_w * mb_h;
        bool more = true;
        while (more) {
            if (kind != 2) {
                const int skip = static_cast<int>(br.ue());
                for (int i = 0; i < skip; ++i) {
                    if (addr < 0 || addr >= total) {
                        throw std::runtime_error("码流提前结束");
                    }
                    decode_skip(addr, header);
                    ++addr;
                }
                if (skip > 0) {
                    more = br.more_rbsp_data();
                }
            }
            if (!more) {
                break;
            }
            if (addr < 0 || addr >= total) {
                throw std::runtime_error("码流提前结束");
            }
            decode_mb(addr, br, header, sps_ref, pps);
            ++addr;
            more = br.more_rbsp_data();
        }
    }
};

bool open_header(const std::map<int, Sps>& sps_by_id, const std::map<int, Pps>& pps_by_id, const MbSlice& slice,
                 SliceHeader& header, const Sps*& sps, const Pps*& pps) {
    for (const auto& item : pps_by_id) {
        const auto sit = sps_by_id.find(item.second.sps_id);
        if (sit == sps_by_id.end()) {
            continue;
        }
        try {
            BitReader br(slice.rbsp);
            header = parse_slice_header(br, slice.nal_type, slice.nal_ref_idc, sit->second, item.second);
        } catch (const std::runtime_error& ex) {
            if (std::string(ex.what()) == "找不到对应的 PPS") {
                continue;
            }
            throw;
        }
        sps = &sit->second;
        pps = &item.second;
        return true;
    }
    return false;
}

std::string emit_blocks(int width, int height, bool cabac, const std::vector<Block>& blocks) {
    JsonOut json;
    json.begin_object();
    json.key("width");
    json.num(width);
    json.key("height");
    json.num(height);
    json.key("cabac");
    json.boolean(cabac);
    json.key("blocks");
    json.begin_array();
    if (!cabac) {
        for (const Block& block : blocks) {
            if (!block.present) {
                continue;
            }
            json.begin_object();
            json.key("x");
            json.num(block.x);
            json.key("y");
            json.num(block.y);
            json.key("slice");
            json.num(block.slice);
            json.key("pred");
            json.str(block.pred);
            json.key("coded");
            json.boolean(block.coded);
            json.key("transform");
            json.str(block.transform);
            json.key("intra");
            if (block.intra.empty()) {
                json.null();
            } else {
                json.str(block.intra);
            }
            json.key("parts");
            json.begin_array();
            for (const Part& part : block.parts) {
                json.begin_object();
                json.key("x");
                json.num(part.x);
                json.key("y");
                json.num(part.y);
                json.key("w");
                json.num(part.w);
                json.key("h");
                json.num(part.h);
                json.key("refs");
                json.begin_array();
                for (const RefMv& ref : part.refs) {
                    json.begin_object();
                    json.key("list");
                    json.num(ref.list);
                    json.key("index");
                    json.num(ref.index);
                    json.key("mvx");
                    json.num(ref.mvx);
                    json.key("mvy");
                    json.num(ref.mvy);
                    json.end_object();
                }
                json.end_array();
                json.end_object();
            }
            json.end_array();
            json.end_object();
        }
    }
    json.end_array();
    json.end_object();
    return json.text();
}

void store_ref(std::vector<StoredRef>& dpb, const FramePass& pass, const MbPicture& picture) {
    StoredRef ref;
    ref.poc = picture.poc;
    ref.frame_num = picture.frame_num;
    ref.index = picture.index;
    ref.mb_w = pass.mb_w;
    ref.mb_h = pass.mb_h;
    ref.cells.resize(pass.cells.size());
    for (size_t i = 0; i < pass.cells.size(); ++i) {
        const Cell& cell = pass.cells[i];
        ColCell& col = ref.cells[i];
        col.intra = !cell.ready || cell.intra;
        if (!col.intra) {
            col.ref0 = cell.ref0;
            col.mvx0 = cell.mvx0;
            col.mvy0 = cell.mvy0;
            col.poc0 = cell.poc0;
            col.ref1 = cell.ref1;
            col.mvx1 = cell.mvx1;
            col.mvy1 = cell.mvy1;
            col.poc1 = cell.poc1;
        }
    }
    dpb.push_back(std::move(ref));
    const int limit = pass.sps->max_num_ref_frames;
    const int max_fn = 1 << (pass.sps->log2_max_frame_num_minus4 + 4);
    while (limit >= 0 && static_cast<int>(dpb.size()) > limit) {
        size_t oldest = 0;
        int oldest_wrap = frame_wrap(dpb[0].frame_num, picture.frame_num, max_fn);
        for (size_t i = 1; i < dpb.size(); ++i) {
            const int wrap = frame_wrap(dpb[i].frame_num, picture.frame_num, max_fn);
            if (wrap < oldest_wrap) {
                oldest = i;
                oldest_wrap = wrap;
            }
        }
        dpb.erase(dpb.begin() + static_cast<std::ptrdiff_t>(oldest));
    }
}

}  // namespace

std::string macroblocks_of(const std::map<int, Sps>& sps_by_id, const std::map<int, Pps>& pps_by_id,
                           const std::vector<MbPicture>& gop, int target) {
    const MbPicture* wanted = nullptr;
    for (const MbPicture& picture : gop) {
        if (picture.index == target) {
            wanted = &picture;
            break;
        }
    }
    if (wanted == nullptr || wanted->slices.empty()) {
        throw std::runtime_error("没有这一帧");
    }
    SliceHeader header;
    const Sps* sps = nullptr;
    const Pps* pps = nullptr;
    if (!open_header(sps_by_id, pps_by_id, wanted->slices.front(), header, sps, pps)) {
        throw std::runtime_error("找不到对应的 PPS");
    }
    if (sps->bit_depth_luma != 8 || sps->bit_depth_chroma != 8 || sps->chroma_format_idc != 1) {
        throw std::runtime_error("暂不支持这种采样或位深");
    }
    if (header.cabac) {
        return emit_blocks(sps->width, sps->height, true, {});
    }
    const int mb_w = sps->mb_width > 0 ? sps->mb_width : (sps->width + 15) / 16;
    const int mb_h = sps->mb_height > 0 ? sps->mb_height : (sps->height + 15) / 16;
    std::vector<StoredRef> dpb;
    std::vector<Block> target_blocks;
    for (const MbPicture& picture : gop) {
        if (picture.slices.empty()) {
            continue;
        }
        SliceHeader first;
        const Sps* pic_sps = nullptr;
        const Pps* pic_pps = nullptr;
        if (!open_header(sps_by_id, pps_by_id, picture.slices.front(), first, pic_sps, pic_pps)) {
            throw std::runtime_error("找不到对应的 PPS");
        }
        if (picture.idr) {
            dpb.clear();
        }
        if (first.cabac) {
            if (picture.reference) {
                StoredRef blank;
                blank.poc = picture.poc;
                blank.frame_num = picture.frame_num;
                blank.index = picture.index;
                blank.mb_w = mb_w;
                blank.mb_h = mb_h;
                blank.cells.assign(static_cast<size_t>(mb_w * mb_h * 16), ColCell{});
                dpb.push_back(std::move(blank));
            }
            if (picture.index == target) {
                return emit_blocks(sps->width, sps->height, true, {});
            }
            continue;
        }
        FramePass pass;
        pass.sps = pic_sps;
        pass.mb_w = mb_w;
        pass.mb_h = mb_h;
        pass.cells.assign(static_cast<size_t>(mb_w * mb_h * 16), Cell{});
        pass.dc_nnz.assign(static_cast<size_t>(mb_w * mb_h), 0);
        pass.mb_slice.assign(static_cast<size_t>(mb_w * mb_h), -1);
        pass.mb_i16.assign(static_cast<size_t>(mb_w * mb_h), 0);
        pass.cnnz[0].assign(static_cast<size_t>(mb_w * mb_h), std::array<int, 4>{});
        pass.cnnz[1].assign(static_cast<size_t>(mb_w * mb_h), std::array<int, 4>{});
        pass.blocks.assign(static_cast<size_t>(mb_w * mb_h), Block{});
        pass.dpb = &dpb;
        pass.picture = &picture;
        // 空域直接模式要用目标帧自己的参考列表，P 帧则按帧号排序。
        if (first.frame_type == 'P') {
            // list_of falls back to frame_num order when both POC sides are empty.
        }
        int slice_id = 0;
        for (const MbSlice& slice : picture.slices) {
            BitReader br(slice.rbsp);
            SliceHeader sh;
            const Sps* ss = nullptr;
            const Pps* pp = nullptr;
            if (!open_header(sps_by_id, pps_by_id, slice, sh, ss, pp)) {
                throw std::runtime_error("找不到对应的 PPS");
            }
            BitReader body(slice.rbsp);
            sh = parse_slice_header(body, slice.nal_type, slice.nal_ref_idc, *ss, *pp);
            pass.slice_id = slice_id++;
            pass.sps = ss;
            pass.pps = pp;
            pass.parse_slice(body, sh, *ss, *pp);
        }
        if (picture.reference) {
            store_ref(dpb, pass, picture);
        }
        if (picture.index == target) {
            target_blocks = std::move(pass.blocks);
            break;
        }
    }
    return emit_blocks(sps->width, sps->height, false, target_blocks);
}
