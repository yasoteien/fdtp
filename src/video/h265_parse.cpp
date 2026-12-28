// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "h265_parse.hpp"

#include <algorithm>

namespace fdtp::video::h265 {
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
    // Values outside the range count as a broken stream.
    int ue(std::uint32_t max)
    {
        const std::uint32_t v = ue();
        if (v > max) { bad = true; return 0; }
        return int(v);
    }
    int se(int low, int high)
    {
        const std::int32_t v = se();
        if (v < low || v > high) { bad = true; return 0; }
        return int(v);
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
// Where byte n of the unescaped data is in the original.
std::size_t escaped_offset(const std::uint8_t *in, std::size_t size, std::size_t n)
{
    int zeros = 0;
    std::size_t i = 0;
    for (; i < size; ++i) {
        if (zeros >= 2 && in[i] == 3) { zeros = 0; continue; }
        if (!n--) break;
        zeros = in[i] ? 0 : zeros + 1;
    }
    return i;
}
std::vector<std::uint8_t> payload(const std::uint8_t *nal, std::size_t size)
{
    std::vector<std::uint8_t> rbsp(size - 2);
    rbsp.resize(unescape(nal + 2, size - 2, rbsp.data(), rbsp.size()));
    return rbsp;
}
int bits_for(std::uint32_t count) // Ceil(Log2(count))
{
    int n = 0;
    while (n < 32 && (std::uint64_t(1) << n) < count) ++n;
    return n;
}

constexpr std::array<std::uint8_t, 64> kIntra8{
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 16, 17, 16, 17, 18, 17, 18, 18, 17, 18, 21,
    19, 20, 21, 20, 19, 21, 24, 22, 22, 24, 24, 22, 22, 24, 25, 25, 27, 30, 27, 25, 25, 29,
    31, 35, 35, 31, 29, 36, 41, 44, 41, 36, 47, 54, 54, 47, 65, 70, 65, 88, 88, 115};
constexpr std::array<std::uint8_t, 64> kInter8{
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 17, 17, 17, 17, 18, 18, 18, 18, 18, 18, 20,
    20, 20, 20, 20, 20, 20, 24, 24, 24, 24, 24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 28,
    28, 28, 28, 28, 28, 33, 33, 33, 33, 33, 41, 41, 41, 41, 54, 54, 54, 71, 71, 91};

void profile_tier_level(Bits &b, int sub_layers)
{
    b.at += 88;
    b.u(8); // general_level_idc
    bool profile[8]{}, level[8]{};
    for (int i = 0; i < sub_layers - 1; ++i) { profile[i] = b.flag(); level[i] = b.flag(); }
    if (sub_layers > 1) b.at += std::size_t(2 * (9 - sub_layers));
    for (int i = 0; i < sub_layers - 1; ++i) b.at += (profile[i] ? 88u : 0u) + (level[i] ? 8u : 0u);
}

ScalingLists read_scaling(Bits &b)
{
    ScalingLists s = default_scaling_lists();
    ScalingLists standard = s;
    for (int size = 0; size < 4 && !b.bad; ++size)
        for (int id = 0; id < (size == 3 ? 2 : 6) && !b.bad; ++id) {
            const auto i = std::size_t(id);
            std::uint8_t *dc = size == 2 ? &s.dc16[i] : size == 3 ? &s.dc32[i] : nullptr;
            const auto list = [&](ScalingLists &of, std::size_t n) {
                return size == 0 ? of.m4[n].data() : size == 1 ? of.m8[n].data() : size == 2 ? of.m16[n].data() : of.m32[n].data();
            };
            const int coefs = size ? 64 : 16;
            std::uint8_t *out = list(s, i);
            if (!b.flag()) {
                const int delta = b.ue(std::uint32_t(id));
                const auto from = std::size_t(id - delta);
                if (delta) {
                    std::copy_n(list(s, from), coefs, out);
                    if (dc) *dc = size == 2 ? s.dc16[from] : s.dc32[from];
                } else {
                    std::copy_n(list(standard, i), coefs, out);
                    if (dc) *dc = 16;
                }
                continue;
            }
            int next = 8;
            if (dc) { next = b.se(-7, 247) + 8; *dc = std::uint8_t(next); }
            for (int k = 0; k < coefs; ++k) {
                next = (next + b.se(-128, 127) + 256) & 255;
                if (!next) b.bad = true;
                out[k] = std::uint8_t(next);
            }
        }
    return s;
}

// sps_max_dec_pic_buffering_minus1 is 15 at most, and the VPU has 15 places.
constexpr int kMaxRefs = 15;

// st_ref_pic_set(index). index == sets.size() in a slice header.
RefPicSet read_set(Bits &b, const std::vector<RefPicSet> &sets, std::size_t index, bool in_slice, int *ref_deltas = nullptr)
{
    RefPicSet s;
    if (index && b.flag()) {
        std::size_t back = 1;
        if (in_slice) back = std::size_t(b.ue(std::uint32_t(index - 1))) + 1;
        const bool sign = b.flag();
        const int size = b.ue(32767u) + 1, delta = sign ? -size : size;
        if (b.bad) return s;
        const RefPicSet &r = sets[index - back];
        if (ref_deltas) *ref_deltas = r.count();
        bool used[17]{}, use[17]{};
        for (int j = 0; j <= r.count(); ++j) {
            used[j] = b.flag();
            use[j] = used[j] || b.flag();
        }
        const auto put = [&](int d, int j) {
            if (s.count() >= kMaxRefs) { b.bad = true; return; }
            s.delta_poc[std::size_t(s.count())] = d;
            s.used[std::size_t(s.count())] = used[j];
            ++(d < 0 ? s.negative : s.positive);
        };
        const auto of = [&](int j) { return int(r.delta_poc[std::size_t(j)]) + delta; };
        for (int j = r.count() - 1; j >= r.negative; --j) if (use[j] && of(j) < 0) put(of(j), j); // 7-61
        if (use[r.count()] && delta < 0) put(delta, r.count());
        for (int j = 0; j < r.negative; ++j) if (use[j] && of(j) < 0) put(of(j), j);
        for (int j = r.negative - 1; j >= 0; --j) if (use[j] && of(j) > 0) put(of(j), j); // 7-62
        if (use[r.count()] && delta > 0) put(delta, r.count());
        for (int j = r.negative; j < r.count(); ++j) if (use[j] && of(j) > 0) put(of(j), j);
        return s;
    }
    s.negative = b.ue(std::uint32_t(kMaxRefs));
    s.positive = b.ue(std::uint32_t(kMaxRefs - s.negative));
    if (b.bad) return {};
    for (int i = 0, poc = 0; i < s.count(); ++i) {
        if (i == s.negative) poc = 0;
        const int step = b.ue(32767u) + 1;
        poc += i < s.negative ? -step : step;
        s.delta_poc[std::size_t(i)] = poc;
        s.used[std::size_t(i)] = b.flag();
    }
    return s;
}

void skip_hrd(Bits &b, int sub_layers)
{
    const bool nal = b.flag(), vcl = b.flag();
    bool sub_pictures = false;
    if (nal || vcl) {
        sub_pictures = b.flag();
        if (sub_pictures) b.u(19);
        b.u(8);
        if (sub_pictures) b.u(4);
        b.u(15);
    }
    for (int i = 0; i < sub_layers && !b.bad; ++i) {
        const bool fixed = b.flag() || b.flag();
        bool low_delay = false;
        if (fixed) b.ue(); else low_delay = b.flag();
        const int count = low_delay ? 1 : b.ue(31u) + 1;
        for (int k = 0; k < count * (int(nal) + int(vcl)); ++k) {
            b.ue(); b.ue();
            if (sub_pictures) { b.ue(); b.ue(); }
            b.u(1);
        }
    }
}

void read_vui(Bits &b, Sps &s)
{
    if (b.flag() && b.u(8) == 255) b.u(32); // aspect ratio
    if (b.flag()) b.u(1);                   // overscan
    if (b.flag()) {
        b.u(3);
        const bool full = b.flag();
        int colour[3]{2, 2, 2};
        if (b.flag()) for (int &c : colour) c = int(b.u(8));
        if (b.bad) return;
        s.full_range = full;
        s.colour_present = true;
        s.colour_primaries = colour[0]; s.transfer_characteristics = colour[1]; s.matrix_coefficients = colour[2];
    }
    if (b.flag()) { b.ue(); b.ue(); }                // chroma location
    b.u(3);
    if (b.flag()) for (int i = 0; i < 4; ++i) b.ue(); // default display window
    if (b.flag()) {                                  // timing
        b.u(32); b.u(32);
        if (b.flag()) b.ue();
        if (b.flag()) skip_hrd(b, s.sub_layers);
    }
    if (b.flag()) { b.u(3); for (int i = 0; i < 5; ++i) b.ue(); }
}
} // namespace

ScalingLists default_scaling_lists()
{
    ScalingLists s;
    for (auto &l : s.m4) l.fill(16);
    for (std::size_t i = 0; i < 6; ++i) s.m8[i] = s.m16[i] = i < 3 ? kIntra8 : kInter8;
    s.m32 = {kIntra8, kInter8};
    s.dc16.fill(16);
    s.dc32.fill(16);
    return s;
}

int SliceHeader::references_now() const
{
    int n = 0;
    for (int i = 0; i < set.count(); ++i) n += set.used[std::size_t(i)];
    for (const auto &l : long_term) n += l.used;
    return n;
}

Parse parse_vps(const std::uint8_t *nal, std::size_t size, Vps &out)
{
    if (size < 4 || nal_type(nal) != 32) return Parse::invalid;
    const auto rbsp = payload(nal, size);
    Bits b(rbsp.data(), rbsp.size());
    Vps v;
    v.id = int(b.u(4));
    b.u(2);
    v.layers = int(b.u(6)) + 1;
    v.sub_layers = int(b.u(3)) + 1;
    if (b.bad || v.sub_layers > 7) return Parse::invalid;
    out = v;
    return Parse::ok;
}

Parse parse_sps(const std::uint8_t *nal, std::size_t size, Sps &out)
{
    if (size < 4 || nal_type(nal) != 33) return Parse::invalid;
    const auto rbsp = payload(nal, size);
    Bits b(rbsp.data(), rbsp.size());
    Sps s;
    s.vps_id = int(b.u(4));
    s.sub_layers = int(b.u(3)) + 1;
    b.u(1);
    if (s.sub_layers > 7) return Parse::invalid;
    profile_tier_level(b, s.sub_layers);
    s.id = b.ue(15u);
    const int chroma = b.ue(3u);
    if (b.bad) return Parse::invalid;
    if (chroma != 1) return Parse::unsupported;
    s.width = b.ue(16888u);
    s.height = b.ue(16888u);
    std::uint32_t crop[4]{}; // left, right, top, bottom, in units of 2 pixels
    if (b.flag()) for (auto &c : crop) c = b.ue();
    const int luma = b.ue(8u), chroma_bits = b.ue(8u);
    if (b.bad || !s.width || !s.height) return Parse::invalid;
    if (luma || chroma_bits) return Parse::unsupported;
    if (s.width > 1920 || s.height > 1920 || s.width * s.height > 1920 * 1088) return Parse::unsupported;
    if (std::uint64_t(crop[0]) + crop[1] >= std::uint32_t(s.width / 2) ||
        std::uint64_t(crop[2]) + crop[3] >= std::uint32_t(s.height / 2)) return Parse::invalid;
    s.crop_x = int(crop[0]) * 2;
    s.crop_y = int(crop[2]) * 2;
    s.crop_width = s.width - s.crop_x - int(crop[1]) * 2;
    s.crop_height = s.height - s.crop_y - int(crop[3]) * 2;
    s.log2_max_poc_lsb = b.ue(12u) + 4;
    for (int i = b.flag() ? 0 : s.sub_layers - 1; i < s.sub_layers; ++i) {
        s.max_dec_pic_buffering = b.ue(15u) + 1;
        s.num_reorder = b.ue(15u);
        s.max_latency_increase_plus1 = int(std::min<std::uint32_t>(b.ue(), 255));
    }
    if (s.num_reorder >= s.max_dec_pic_buffering) s.num_reorder = s.max_dec_pic_buffering - 1;
    s.log2_min_cb = b.ue(3u) + 3;
    s.log2_diff_cb = b.ue(3u);
    s.log2_min_tb = b.ue(3u) + 2;
    s.log2_diff_tb = b.ue(3u);
    s.depth_inter = b.ue(4u);
    s.depth_intra = b.ue(4u);
    if (b.bad || s.log2_ctb() < 4 || s.log2_ctb() > 6 || s.log2_min_tb >= s.log2_min_cb ||
        s.log2_min_tb + s.log2_diff_tb > std::min(s.log2_ctb(), 5) ||
        std::max(s.depth_inter, s.depth_intra) > s.log2_ctb() - s.log2_min_tb || s.width % (1 << s.log2_min_cb) ||
        s.height % (1 << s.log2_min_cb)) return Parse::invalid;
    s.scaling_enabled = b.flag();
    s.scaling = default_scaling_lists();
    if (s.scaling_enabled && b.flag()) s.scaling = read_scaling(b);
    s.amp = b.flag();
    s.sao = b.flag();
    s.pcm = b.flag();
    if (s.pcm) {
        s.pcm_bits_luma = int(b.u(4)) + 1;
        s.pcm_bits_chroma = int(b.u(4)) + 1;
        s.log2_min_pcm = b.ue(2u) + 3;
        s.log2_diff_pcm = b.ue(2u);
        s.pcm_loop_filter_disabled = b.flag();
        if (s.pcm_bits_luma > 8 || s.pcm_bits_chroma > 8 || s.log2_min_pcm < std::min(s.log2_min_cb, 5) ||
            s.log2_min_pcm + s.log2_diff_pcm > std::min(s.log2_ctb(), 5)) return Parse::invalid;
    }
    const int sets = b.ue(64u);
    for (int i = 0; i < sets && !b.bad; ++i) s.sets.push_back(read_set(b, s.sets, std::size_t(i), false));
    s.long_term_present = b.flag();
    if (s.long_term_present) {
        const int n = b.ue(32u);
        for (int i = 0; i < n; ++i) {
            s.long_term_lsb.push_back(int(b.u(s.log2_max_poc_lsb)));
            s.long_term_used.push_back(b.flag());
        }
    }
    s.temporal_mvp = b.flag();
    s.strong_intra_smoothing = b.flag();
    if (b.bad) return Parse::invalid;
    if (b.flag()) read_vui(b, s);
    // The tools count, not the profile: streams of the range extension profiles may use none of them.
    if (b.flag()) {
        const bool range = b.flag();
        b.u(1); // multilayer: does not concern the base layer
        const std::uint32_t others = b.u(2); // 3D, screen content
        b.u(4);
        if (!b.bad && (others || (range && b.u(9)))) return Parse::unsupported;
    }
    // A broken VUI is not worth refusing the video.
    out = std::move(s);
    return Parse::ok;
}

Parse parse_pps(const std::uint8_t *nal, std::size_t size, Pps &out)
{
    if (size < 4 || nal_type(nal) != 34) return Parse::invalid;
    const auto rbsp = payload(nal, size);
    Bits b(rbsp.data(), rbsp.size());
    Pps p;
    p.id = b.ue(63u);
    p.sps_id = b.ue(15u);
    p.dependent_slices = b.flag();
    p.output_flag_present = b.flag();
    p.extra_slice_header_bits = int(b.u(3));
    p.sign_data_hiding = b.flag();
    p.cabac_init_present = b.flag();
    for (int &n : p.num_ref_idx) n = b.ue(14u) + 1;
    p.init_qp_minus26 = b.se(-26, 25);
    p.constrained_intra_pred = b.flag();
    p.transform_skip = b.flag();
    p.cu_qp_delta = b.flag();
    if (p.cu_qp_delta) p.cu_qp_delta_depth = b.ue(3u);
    p.cb_qp_offset = b.se(-12, 12);
    p.cr_qp_offset = b.se(-12, 12);
    p.slice_chroma_qp_offsets = b.flag();
    p.weighted_pred = b.flag();
    p.weighted_bipred = b.flag();
    p.transquant_bypass = b.flag();
    p.tiles = b.flag();
    p.wavefront = b.flag();
    if (p.tiles) {
        p.columns = b.ue(19u) + 1;
        p.rows = b.ue(21u) + 1;
        p.uniform_spacing = b.flag();
        if (!p.uniform_spacing) {
            for (int i = 0; i + 1 < p.columns; ++i) p.column_width[std::size_t(i)] = b.ue(255u) + 1;
            for (int i = 0; i + 1 < p.rows; ++i) p.row_height[std::size_t(i)] = b.ue(255u) + 1;
        }
        p.loop_filter_across_tiles = b.flag();
    }
    p.loop_filter_across_slices = b.flag();
    p.deblocking_control = b.flag();
    if (p.deblocking_control) {
        p.deblocking_override = b.flag();
        p.deblocking_disabled = b.flag();
        if (!p.deblocking_disabled) { p.beta_offset_div2 = b.se(-6, 6); p.tc_offset_div2 = b.se(-6, 6); }
    }
    p.scaling_present = b.flag();
    if (p.scaling_present) p.scaling = read_scaling(b);
    p.lists_modification = b.flag();
    p.log2_parallel_merge = b.ue(4u) + 2;
    p.slice_header_extension = b.flag();
    if (b.bad) return Parse::invalid;
    if (b.flag()) {
        const bool range = b.flag();
        b.u(1);
        const std::uint32_t others = b.u(2);
        b.u(4);
        if (others) return Parse::unsupported;
        if (range && ((p.transform_skip && b.ue()) || b.u(2) || b.ue() || b.ue())) return Parse::unsupported;
    }
    out = std::move(p);
    return Parse::ok;
}

Parse parse_slice_header(const std::uint8_t *nal, std::size_t size, const ParameterSets &sets, const SliceHeader *previous,
                         SliceHeader &out)
{
    if (size < 3) return Parse::invalid;
    const int type = nal_type(nal);
    if (!is_slice(type) || !(nal[1] & 7)) return Parse::invalid;
    // Longer than any header without an extension: 440 entry points of 32 bits are the most of it.
    std::uint8_t rbsp[4096];
    Bits b(rbsp, unescape(nal + 2, size - 2, rbsp, sizeof rbsp));
    const bool first = b.flag();
    if (is_irap(type)) b.u(1); // no_output_of_prior_pics_flag: everything is shown anyway
    const int pps_id = b.ue(63u);
    if (b.bad) return Parse::invalid;
    const auto pps_at = sets.pps.find(pps_id);
    if (pps_at == sets.pps.end()) return Parse::invalid;
    const Pps &pps = pps_at->second;
    const auto sps_at = sets.sps.find(pps.sps_id);
    if (sps_at == sets.sps.end()) return Parse::invalid;
    const Sps &sps = sps_at->second;
    if (pps.cu_qp_delta_depth > sps.log2_diff_cb || pps.log2_parallel_merge > sps.log2_ctb()) return Parse::invalid;
    const auto ctbs = std::uint32_t(sps.width_ctbs() * sps.height_ctbs());
    bool dependent = false;
    std::uint32_t address = 0;
    if (!first) {
        dependent = pps.dependent_slices && b.flag();
        address = b.u(bits_for(ctbs));
        if (!address || address >= ctbs) return Parse::invalid;
    }
    SliceHeader h;
    if (dependent) {
        if (!previous || previous->pps_id != pps_id) return Parse::invalid;
        h = *previous;
    }
    h.nal_type = type;
    h.temporal_id = (nal[1] & 7) - 1;
    h.first_in_picture = first;
    h.dependent = dependent;
    h.address = address;
    h.pps_id = pps_id;
    h.sps_id = sps.id;
    if (!dependent) {
        b.u(pps.extra_slice_header_bits);
        h.type = b.ue(2u);
        if (pps.output_flag_present) h.output = b.flag();
        if (!is_idr(type)) {
            h.poc_lsb = int(b.u(sps.log2_max_poc_lsb));
            if (!b.flag()) {
                const std::size_t from = b.at;
                h.set = read_set(b, sps.sets, sps.sets.size(), true, &h.set_ref_deltas);
                h.set_bits = int(b.at - from);
            } else {
                const std::uint32_t i = b.u(bits_for(std::uint32_t(sps.sets.size())));
                if (i >= sps.sets.size()) return Parse::invalid;
                h.set = sps.sets[i];
            }
            if (sps.long_term_present) {
                const std::size_t from = b.at;
                const auto known = std::uint32_t(sps.long_term_lsb.size());
                const int from_sps = known ? b.ue(known) : 0;
                const int all = from_sps + b.ue(16u);
                if (b.bad || all + h.set.count() > kMaxRefs) return Parse::invalid;
                for (int i = 0; i < all; ++i) {
                    LongTermRef l;
                    if (i < from_sps) {
                        const std::uint32_t k = b.u(bits_for(known));
                        if (k >= known) return Parse::invalid;
                        l.lsb = sps.long_term_lsb[k];
                        l.used = sps.long_term_used[k];
                    } else {
                        l.lsb = int(b.u(sps.log2_max_poc_lsb));
                        l.used = b.flag();
                    }
                    l.has_msb = b.flag();
                    if (l.has_msb) l.msb_cycle = std::uint32_t(b.ue((1u << (32 - sps.log2_max_poc_lsb)) - 1));
                    if (i && i != from_sps) l.msb_cycle += h.long_term.back().msb_cycle; // 7-52
                    h.long_term.push_back(l);
                }
                h.long_term_bits = int(b.at - from);
            }
            // The VPU skips both by their sizes: 9 bits for the first, 10 for the sum.
            if (h.set_bits > 511 || h.set_bits + h.long_term_bits > 1023) return Parse::invalid;
            if (sps.temporal_mvp) h.temporal_mvp = b.flag();
        }
        if (is_irap(type) && h.type != 2) return Parse::invalid;
        if (sps.sao) { h.sao_luma = b.flag(); h.sao_chroma = b.flag(); }
        const int lists = 2 - h.type;
        if (lists) {
            for (int l = 0; l < lists; ++l) h.num_ref_idx[l] = pps.num_ref_idx[l];
            if (b.flag()) for (int l = 0; l < lists; ++l) h.num_ref_idx[l] = b.ue(14u) + 1;
            const int now = h.references_now();
            if (!now) return Parse::invalid;
            if (pps.lists_modification && now > 1)
                for (int l = 0; l < lists; ++l) {
                    h.list_modified[l] = b.flag();
                    if (!h.list_modified[l]) continue;
                    for (int i = 0; i < h.num_ref_idx[l]; ++i) {
                        const int e = int(b.u(bits_for(std::uint32_t(now))));
                        if (e >= now) return Parse::invalid;
                        h.list_entry[l][std::size_t(i)] = e;
                    }
                }
            if (h.type == 0) h.mvd_l1_zero = b.flag();
            if (pps.cabac_init_present) h.cabac_init = b.flag();
            if (h.temporal_mvp) {
                if (h.type == 0) h.collocated_from_l0 = b.flag();
                const int n = h.num_ref_idx[h.collocated_from_l0 ? 0 : 1];
                if (n > 1) h.collocated_ref_idx = b.ue(std::uint32_t(n - 1));
            }
            if ((pps.weighted_pred && h.type == 1) || (pps.weighted_bipred && h.type == 0)) {
                h.luma_log2_denom = b.ue(7u);
                h.chroma_log2_denom = h.luma_log2_denom + b.se(-7, 7);
                if (h.chroma_log2_denom < 0 || h.chroma_log2_denom > 7) return Parse::invalid;
                for (int l = 0; l < lists; ++l) {
                    bool luma[16]{}, chroma[16]{};
                    for (int i = 0; i < h.num_ref_idx[l]; ++i) luma[i] = b.flag();
                    for (int i = 0; i < h.num_ref_idx[l]; ++i) chroma[i] = b.flag();
                    for (int i = 0; i < h.num_ref_idx[l]; ++i) {
                        Weight &w = h.weight[l][std::size_t(i)];
                        if (luma[i]) { w.luma = b.se(-128, 127); w.luma_offset = b.se(-128, 127); }
                        if (chroma[i])
                            for (int c = 0; c < 2; ++c) {
                                w.chroma[c] = b.se(-128, 127);
                                const int delta = b.se(-512, 511);
                                const int weight = (1 << h.chroma_log2_denom) + w.chroma[c];
                                w.chroma_offset[c] = std::clamp(128 + delta - (128 * weight >> h.chroma_log2_denom), -128, 127); // 7-56
                            }
                    }
                }
            }
            h.max_merge_candidates = 5 - b.ue(4u);
        }
        h.qp_delta = b.se(-77, 77);
        const int qp = 26 + pps.init_qp_minus26 + h.qp_delta;
        if (qp < 0 || qp > 51) return Parse::invalid;
        if (pps.slice_chroma_qp_offsets) { h.cb_qp_offset = b.se(-12, 12); h.cr_qp_offset = b.se(-12, 12); }
        h.deblocking_disabled = pps.deblocking_disabled;
        h.beta_offset_div2 = pps.beta_offset_div2;
        h.tc_offset_div2 = pps.tc_offset_div2;
        if (pps.deblocking_override && b.flag()) {
            h.deblocking_disabled = b.flag();
            if (!h.deblocking_disabled) { h.beta_offset_div2 = b.se(-6, 6); h.tc_offset_div2 = b.se(-6, 6); }
        }
        h.loop_filter_across = pps.loop_filter_across_slices;
        if (pps.loop_filter_across_slices && (h.sao_luma || h.sao_chroma || !h.deblocking_disabled)) h.loop_filter_across = b.flag();
    }
    h.entry_points = 0;
    h.extended = false;
    if (pps.tiles || pps.wavefront) {
        h.entry_points = std::uint32_t(b.ue(439u));
        if (h.entry_points) {
            const int bits = b.ue(31u) + 1;
            for (std::uint32_t i = 0; i < h.entry_points && !b.bad; ++i) b.u(bits);
        }
    }
    if (pps.slice_header_extension) {
        const int n = b.ue(256u);
        h.extended = n > 0;
        for (int i = 0; i < n; ++i) b.u(8);
    }
    if (!b.flag() || b.bad) return Parse::invalid; // the alignment bit; a header misread before this rarely gets past it
    h.data_offset = 2 + escaped_offset(nal + 2, size - 2, (b.at + 7) / 8);
    out = std::move(h);
    return Parse::ok;
}

bool tile_sizes(const Sps &sps, const Pps &pps, std::array<int, 20> &columns, std::array<int, 22> &rows)
{
    const auto share = [&](int count, int total, const auto &written, auto &out) {
        out.fill(0);
        int left = total;
        for (int i = 0; i < count; ++i) {
            const auto k = std::size_t(i);
            if (pps.uniform_spacing) out[k] = (i + 1) * total / count - i * total / count;
            else out[k] = i + 1 < count ? written[k] : left;
            left -= out[k];
            if (out[k] < 1) return false;
        }
        return left == 0;
    };
    return share(pps.columns, sps.width_ctbs(), pps.column_width, columns) &&
           share(pps.rows, sps.height_ctbs(), pps.row_height, rows);
}

ScalingLists scaling_lists(const Sps &sps, const Pps &pps)
{
    if (sps.scaling_enabled) return pps.scaling_present ? pps.scaling : sps.scaling;
    ScalingLists s;
    for (auto &l : s.m4) l.fill(16);
    for (auto *m : {&s.m8, &s.m16}) for (auto &l : *m) l.fill(16);
    for (auto &l : s.m32) l.fill(16);
    s.dc16.fill(16);
    s.dc32.fill(16);
    return s;
}

} // namespace fdtp::video::h265
