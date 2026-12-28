// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "h264_parse.hpp"

#include <algorithm>

namespace fdtp::video {
namespace {
// Bits of an RBSP. Reading past the end gives 0 and sets bad.
struct Bits {
    const std::uint8_t *p;
    std::size_t bits, at = 0;
    bool bad = false;
    Bits(const std::uint8_t *data, std::size_t size) : p(data), bits(size * 8) {}
    std::uint32_t u(int n)
    {
        std::uint32_t v = 0;
        for (; n > 0; --n) {
            v <<= 1;
            if (at < bits) v |= p[at >> 3] >> (7 - (at & 7)) & 1;
            else bad = true;
            ++at;
        }
        return v;
    }
    bool flag() { return u(1) != 0; }
    std::uint32_t ue()
    {
        int zeros = 0;
        while (!bad && !u(1))
            if (++zeros > 31) { bad = true; return 0; }
        return bad ? 0 : (std::uint32_t(1) << zeros) - 1 + u(zeros);
    }
    std::int32_t se()
    {
        const std::uint32_t k = ue(); // at most 2^32 - 2
        return k & 1 ? std::int32_t(k / 2 + 1) : -std::int32_t(k / 2);
    }
};

// Drops the emulation prevention bytes; writes at most max bytes.
std::size_t unescape(const std::uint8_t *in, std::size_t size, std::uint8_t *out, std::size_t max)
{
    std::size_t n = 0;
    int zeros = 0;
    for (std::size_t i = 0; i < size && n < max; ++i) {
        if (zeros >= 2 && in[i] == 3) { zeros = 0; continue; }
        zeros = in[i] ? 0 : zeros + 1;
        out[n++] = in[i];
    }
    return n;
}

constexpr std::array<std::uint8_t, 16> kIntra4{6, 13, 13, 20, 20, 20, 28, 28, 28, 28, 32, 32, 32, 37, 37, 42};
constexpr std::array<std::uint8_t, 16> kInter4{10, 14, 14, 20, 20, 20, 24, 24, 24, 24, 27, 27, 27, 30, 30, 34};
constexpr std::array<std::uint8_t, 64> kIntra8{
    6, 10, 10, 13, 11, 13, 16, 16, 16, 16, 18, 18, 18, 18, 18, 23, 23, 23, 23, 23, 23, 25,
    25, 25, 25, 25, 25, 25, 27, 27, 27, 27, 27, 27, 27, 27, 29, 29, 29, 29, 29, 29, 29, 31,
    31, 31, 31, 31, 31, 33, 33, 33, 33, 33, 36, 36, 36, 36, 38, 38, 38, 40, 40, 42};
constexpr std::array<std::uint8_t, 64> kInter8{
    9, 13, 13, 15, 13, 15, 17, 17, 17, 17, 19, 19, 19, 19, 19, 21, 21, 21, 21, 21, 21, 22,
    22, 22, 22, 22, 22, 22, 24, 24, 24, 24, 24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 27,
    27, 27, 27, 27, 27, 28, 28, 28, 28, 28, 30, 30, 30, 30, 32, 32, 32, 33, 33, 35};

void read_scaling(Bits &b, ScalingSyntax &s, int lists)
{
    s.present = true;
    for (int i = 0; i < lists && !b.bad; ++i) {
        if (!b.flag()) continue;
        const int size = i < 6 ? 16 : 64;
        std::uint8_t *out = i < 6 ? s.lists.m4[std::size_t(i)].data() : s.lists.m8[std::size_t(i - 6)].data();
        int last = 8, next = 8;
        s.kind[std::size_t(i)] = ScalingSyntax::explicit_list;
        for (int j = 0; j < size; ++j) {
            if (next) {
                next = int((std::uint32_t(last) + std::uint32_t(b.se())) & 255);
                if (!j && !next) { s.kind[std::size_t(i)] = ScalingSyntax::standard; break; }
            }
            out[j] = std::uint8_t(next ? next : last);
            last = out[j];
        }
    }
}

void hrd(Bits &b)
{
    const std::uint32_t count = b.ue();
    if (count > 31) { b.bad = true; return; }
    b.u(8);
    for (std::uint32_t i = 0; i <= count; ++i) { b.ue(); b.ue(); b.u(1); }
    b.u(20);
}

void read_vui(Bits &b, Sps &s)
{
    if (b.flag() && b.u(8) == 255) b.u(32); // aspect ratio
    if (b.flag()) b.u(1);                   // overscan
    if (b.flag()) {
        b.u(3);
        const bool full = b.flag();
        int colour[3]{2, 2, 2};
        const bool described = b.flag();
        if (described) for (int &c : colour) c = int(b.u(8));
        if (b.bad) return;
        s.full_range = full;
        s.colour_present = true;
        s.colour_primaries = colour[0]; s.transfer_characteristics = colour[1]; s.matrix_coefficients = colour[2];
    }
    if (b.flag()) { b.ue(); b.ue(); }            // chroma location
    if (b.flag()) { b.u(32); b.u(32); b.u(1); }  // timing
    const bool nal = b.flag();
    if (nal) hrd(b);
    const bool vcl = b.flag();
    if (vcl) hrd(b);
    if (nal || vcl) b.u(1);
    b.u(1);
    if (!b.flag()) return;
    b.u(1);
    for (int i = 0; i < 4; ++i) b.ue();
    const std::uint32_t reorder = b.ue(), buffering = b.ue();
    if (b.bad || buffering > 16 || reorder > buffering) return;
    s.num_reorder_frames = int(reorder);
    s.max_dec_frame_buffering = int(buffering);
}

void fall_back(const ScalingSyntax &s, const ScalingLists &base, ScalingLists &out)
{
    for (std::size_t i = 0; i < 6; ++i) {
        if (s.kind[i] == ScalingSyntax::explicit_list) out.m4[i] = s.lists.m4[i];
        else if (s.kind[i] == ScalingSyntax::standard) out.m4[i] = i < 3 ? kIntra4 : kInter4;
        else out.m4[i] = i % 3 ? out.m4[i - 1] : base.m4[i];
    }
    for (std::size_t i = 0; i < 2; ++i) {
        const auto kind = s.kind[i + 6];
        if (kind == ScalingSyntax::explicit_list) out.m8[i] = s.lists.m8[i];
        else if (kind == ScalingSyntax::standard) out.m8[i] = i ? kInter8 : kIntra8;
        else out.m8[i] = base.m8[i];
    }
}
} // namespace

int Sps::dpb_frames() const
{
    // MaxDpbMbs, table A-1.
    int limit = 184320;
    switch (level_idc) {
    case 9: case 10: limit = 396; break;
    case 11: limit = (constraint_flags & 8) && profile_idc != 100 ? 396 : 900; break;
    case 12: case 13: case 20: limit = 2376; break;
    case 21: limit = 4752; break;
    case 22: case 30: limit = 8100; break;
    case 31: limit = 18000; break;
    case 32: limit = 20480; break;
    case 40: case 41: limit = 32768; break;
    case 42: limit = 34816; break;
    case 50: limit = 110400; break;
    default: break;
    }
    int frames = std::min(16, limit / std::max(1, (width / 16) * (height / 16)));
    if (max_dec_frame_buffering >= 0) frames = max_dec_frame_buffering;
    return std::max({1, frames, num_ref_frames});
}

Parse parse_sps(const std::uint8_t *nal, std::size_t size, Sps &out)
{
    if (size < 5 || (nal[0] & 31) != 7) return Parse::invalid;
    std::vector<std::uint8_t> rbsp(size - 1);
    rbsp.resize(unescape(nal + 1, size - 1, rbsp.data(), rbsp.size()));
    Bits b(rbsp.data(), rbsp.size());
    Sps s;
    s.profile_idc = int(b.u(8));
    const std::uint32_t constraints = b.u(8);
    for (int i = 0; i < 6; ++i) if (constraints & (0x80u >> i)) s.constraint_flags |= 1 << i;
    s.level_idc = int(b.u(8));
    const std::uint32_t id = b.ue();
    if (b.bad || id > 31) return Parse::invalid;
    s.id = int(id);
    if (s.profile_idc != 66 && s.profile_idc != 77 && s.profile_idc != 100) return Parse::unsupported;
    if (s.profile_idc == 100) {
        if (b.ue() != 1) return b.bad ? Parse::invalid : Parse::unsupported; // 4:2:0
        const std::uint32_t luma = b.ue(), chroma = b.ue();
        if (luma || chroma || b.flag()) return b.bad ? Parse::invalid : Parse::unsupported;
        if (b.flag()) read_scaling(b, s.scaling, 8);
    }
    const std::uint32_t frame_num = b.ue(), poc_type = b.ue();
    if (b.bad || frame_num > 12 || poc_type > 2) return Parse::invalid;
    s.log2_max_frame_num = int(frame_num) + 4;
    s.poc_type = int(poc_type);
    if (poc_type == 0) {
        const std::uint32_t lsb = b.ue();
        if (b.bad || lsb > 12) return Parse::invalid;
        s.log2_max_poc_lsb = int(lsb) + 4;
    } else if (poc_type == 1) {
        s.delta_pic_order_always_zero = b.flag();
        s.offset_for_non_ref_pic = b.se();
        s.offset_for_top_to_bottom_field = b.se();
        const std::uint32_t n = b.ue();
        if (b.bad || n > 255) return Parse::invalid;
        s.offset_for_ref_frame.resize(n);
        for (auto &o : s.offset_for_ref_frame) o = b.se();
    }
    const std::uint32_t refs = b.ue();
    s.gaps_allowed = b.flag();
    const std::uint32_t w = b.ue(), h = b.ue();
    const bool frame_mbs_only = b.flag();
    if (b.bad || refs > 16) return Parse::invalid;
    if (!frame_mbs_only) return Parse::unsupported; // interlaced
    if (w >= 120 || h >= 68) return Parse::unsupported;
    s.num_ref_frames = int(refs);
    s.width = int(w + 1) * 16;
    s.height = int(h + 1) * 16;
    s.direct_8x8_inference = b.flag();
    std::uint32_t crop[4]{}; // left, right, top, bottom, in units of 2 pixels
    if (b.flag()) for (auto &c : crop) c = b.ue();
    if (b.bad) return Parse::invalid;
    if (std::uint64_t(crop[0]) + crop[1] >= std::uint32_t(s.width / 2) ||
        std::uint64_t(crop[2]) + crop[3] >= std::uint32_t(s.height / 2)) return Parse::invalid;
    s.crop_x = int(crop[0]) * 2;
    s.crop_y = int(crop[2]) * 2;
    s.crop_width = s.width - s.crop_x - int(crop[1]) * 2;
    s.crop_height = s.height - s.crop_y - int(crop[3]) * 2;
    if (b.flag() && !b.bad) read_vui(b, s); // a broken VUI is not worth refusing the video
    out = std::move(s);
    return Parse::ok;
}

Parse parse_pps(const std::uint8_t *nal, std::size_t size, Pps &out)
{
    if (size < 2 || (nal[0] & 31) != 8) return Parse::invalid;
    std::vector<std::uint8_t> rbsp(size - 1);
    rbsp.resize(unescape(nal + 1, size - 1, rbsp.data(), rbsp.size()));
    while (!rbsp.empty() && !rbsp.back()) rbsp.pop_back();
    if (rbsp.empty()) return Parse::invalid;
    std::size_t end = rbsp.size() * 8 - 1; // place of the stop bit
    while (!(rbsp.back() >> (7 - (end & 7)) & 1)) --end;
    Bits b(rbsp.data(), rbsp.size());
    Pps p;
    const std::uint32_t id = b.ue(), sps_id = b.ue();
    if (b.bad || id > 255 || sps_id > 31) return Parse::invalid;
    p.id = int(id);
    p.sps_id = int(sps_id);
    p.cabac = b.flag();
    p.pic_order_present = b.flag();
    if (b.ue()) return b.bad ? Parse::invalid : Parse::unsupported; // slice groups
    for (int &n : p.num_ref_idx) {
        const std::uint32_t v = b.ue();
        if (v > 31) return Parse::invalid;
        n = int(v) + 1;
    }
    p.weighted_pred = b.flag();
    p.weighted_bipred_idc = int(b.u(2));
    p.pic_init_qp_minus26 = b.se();
    p.pic_init_qs_minus26 = b.se();
    p.chroma_qp_index_offset = p.second_chroma_qp_index_offset = b.se();
    p.deblocking_control_present = b.flag();
    p.constrained_intra_pred = b.flag();
    p.redundant_pic_cnt_present = b.flag();
    const auto outside = [](int v, int low, int high) { return v < low || v > high; };
    if (b.bad || p.weighted_bipred_idc > 2 || outside(p.pic_init_qp_minus26, -26, 25) ||
        outside(p.pic_init_qs_minus26, -26, 25) || outside(p.chroma_qp_index_offset, -12, 12)) return Parse::invalid;
    if (b.at < end) {
        p.transform_8x8 = b.flag();
        if (b.flag()) read_scaling(b, p.scaling, p.transform_8x8 ? 8 : 6);
        p.second_chroma_qp_index_offset = b.se();
        if (b.bad || outside(p.second_chroma_qp_index_offset, -12, 12)) return Parse::invalid;
    }
    out = p;
    return Parse::ok;
}

Parse parse_slice_header(const std::uint8_t *nal, std::size_t size, const ParameterSets &sets, SliceHeader &out)
{
    if (size < 2) return Parse::invalid;
    const int nal_type = nal[0] & 31;
    if (nal_type != 1 && nal_type != 5) return Parse::invalid;
    // Longer than any header a frame with 16 references can have.
    std::uint8_t rbsp[1536];
    Bits b(rbsp, unescape(nal + 1, size - 1, rbsp, sizeof rbsp));
    SliceHeader h;
    h.nal_ref_idc = nal[0] >> 5 & 3;
    h.idr = nal_type == 5;
    if (h.idr && !h.nal_ref_idc) return Parse::invalid;
    h.first_mb = b.ue();
    const std::uint32_t type = b.ue(), pps_id = b.ue();
    if (b.bad || type > 9 || pps_id > 255) return Parse::invalid;
    h.type = int(type % 5);
    if (h.type > 2) return Parse::unsupported; // SP, SI
    const auto pps_at = sets.pps.find(int(pps_id));
    if (pps_at == sets.pps.end()) return Parse::invalid;
    const Pps &pps = pps_at->second;
    const auto sps_at = sets.sps.find(pps.sps_id);
    if (sps_at == sets.sps.end()) return Parse::invalid;
    const Sps &sps = sps_at->second;
    if (h.first_mb >= std::uint32_t((sps.width / 16) * (sps.height / 16))) return Parse::invalid;
    if (h.idr && h.type != 2) return Parse::invalid;
    h.pps_id = pps.id;
    h.sps_id = sps.id;
    h.frame_num = int(b.u(sps.log2_max_frame_num));
    if (h.idr) {
        const std::uint32_t idr_id = b.ue();
        if (idr_id > 65535 || h.frame_num) return Parse::invalid;
        h.idr_pic_id = int(idr_id);
    }
    const std::size_t poc_at = b.at;
    if (sps.poc_type == 0) {
        h.poc_lsb = int(b.u(sps.log2_max_poc_lsb));
        if (pps.pic_order_present) h.delta_poc_bottom = b.se();
    } else if (sps.poc_type == 1 && !sps.delta_pic_order_always_zero) {
        h.delta_poc[0] = b.se();
        if (pps.pic_order_present) h.delta_poc[1] = b.se();
    }
    h.poc_bits = int(b.at - poc_at);
    if (pps.redundant_pic_cnt_present) {
        const std::uint32_t n = b.ue();
        if (n > 127) return Parse::invalid;
        h.redundant_pic_cnt = int(n);
    }
    if (h.type == 1) b.u(1); // direct_spatial_mv_pred_flag
    if (h.type != 2) {
        h.num_ref_idx[0] = pps.num_ref_idx[0];
        if (h.type == 1) h.num_ref_idx[1] = pps.num_ref_idx[1];
        if (b.flag())
            for (int l = 0; l <= h.type; ++l) {
                const std::uint32_t n = b.ue();
                if (n > 31) return Parse::invalid;
                h.num_ref_idx[l] = int(n) + 1;
            }
        for (int l = 0; l <= h.type; ++l) {
            if (h.num_ref_idx[l] > 16) return Parse::invalid; // frames only
            if (!b.flag()) continue;
            for (int i = 0;; ++i) { // ref_pic_list_modification: the VPU applies it
                const std::uint32_t op = b.ue();
                if (op == 3) break;
                if (b.bad || op > 3 || i >= h.num_ref_idx[l]) return Parse::invalid;
                b.ue();
            }
        }
    }
    if ((pps.weighted_pred && h.type == 0) || (pps.weighted_bipred_idc == 1 && h.type == 1)) {
        const std::uint32_t luma = b.ue(), chroma = b.ue(); // pred_weight_table: likewise
        if (luma > 7 || chroma > 7) return Parse::invalid;
        for (int l = 0; l <= h.type; ++l)
            for (int i = 0; i < h.num_ref_idx[l]; ++i) {
                if (b.flag()) { b.se(); b.se(); }
                if (b.flag()) for (int k = 0; k < 4; ++k) b.se();
            }
    }
    if (h.nal_ref_idc) {
        const std::size_t from = b.at;
        if (h.idr) {
            b.u(1); // no_output_of_prior_pics_flag: everything is shown anyway
            h.long_term_reference = b.flag();
        } else if ((h.adaptive_marking = b.flag())) {
            for (;;) {
                Mmco m;
                m.op = int(std::min<std::uint32_t>(b.ue(), 7));
                if (!m.op) break;
                if (b.bad || m.op > 6 || h.mmco.size() >= 66) return Parse::invalid;
                if (m.op != 5) m.a = b.ue();
                if (m.op == 3) m.b = b.ue();
                h.mmco.push_back(m);
            }
        }
        h.marking_bits = int(b.at - from);
    }
    if (b.bad) return Parse::invalid;
    out = std::move(h);
    return Parse::ok;
}

int recovery_frames(const std::uint8_t *nal, std::size_t size)
{
    if (size < 2 || (nal[0] & 31) != 6) return -1;
    std::uint8_t rbsp[1536]; // messages after a long one are not looked at
    const std::size_t n = unescape(nal + 1, size - 1, rbsp, sizeof rbsp);
    for (std::size_t at = 0; at + 2 < n;) {
        std::size_t field[2]{}; // type, length
        for (auto &f : field) {
            while (at < n && rbsp[at] == 255) { f += 255; ++at; }
            if (at < n) f += rbsp[at++];
        }
        if (field[1] > n - at) return -1;
        if (field[0] == 6) {
            Bits b(rbsp + at, field[1]);
            const std::uint32_t count = b.ue();
            return b.bad || count > 65535 ? -1 : int(count);
        }
        at += field[1];
    }
    return -1;
}

bool scaling_lists(const Sps &sps, const Pps &pps, ScalingLists &out)
{
    if (!sps.scaling.present && !pps.scaling.present) {
        for (auto &l : out.m4) l.fill(16);
        for (auto &l : out.m8) l.fill(16);
        return false;
    }
    ScalingLists standard, base;
    for (std::size_t i = 0; i < 6; ++i) standard.m4[i] = i < 3 ? kIntra4 : kInter4;
    standard.m8 = {kIntra8, kInter8};
    if (sps.scaling.present) fall_back(sps.scaling, standard, base);
    else base = standard;
    if (pps.scaling.present) fall_back(pps.scaling, base, out);
    else out = base;
    return true;
}

} // namespace fdtp::video
