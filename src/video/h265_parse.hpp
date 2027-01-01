// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// H.265 parameter sets and slice segment headers, for 8-bit 4:2:0 streams (Main profile).
// NAL units are given without start code or length, from the two header bytes on.
#include "h264_parse.hpp" // Parse
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace fdtp::video::h265 {

inline int nal_type(const std::uint8_t *nal) { return nal[0] >> 1 & 63; }
inline int layer_id(const std::uint8_t *nal, std::size_t size) { return size < 2 ? -1 : (nal[0] & 1) << 5 | nal[1] >> 3; }
inline bool is_slice(int type) { return type <= 9 || (type >= 16 && type <= 21); }
inline bool is_irap(int type) { return type >= 16 && type <= 23; }
inline bool is_idr(int type) { return type == 19 || type == 20; }
inline bool is_bla(int type) { return type >= 16 && type <= 18; }
inline bool is_rasl(int type) { return type == 8 || type == 9; }
inline bool is_radl(int type) { return type == 6 || type == 7; }
// Not used for reference by later pictures of the same temporal sub-layer.
inline bool is_sub_layer_non_reference(int type) { return type <= 14 && type % 2 == 0; }

// ScalingFactor in the order of the stream (up-right diagonal). 32x32 has matrixId 0 and 1 (3 in later editions).
struct ScalingLists {
    std::array<std::array<std::uint8_t, 16>, 6> m4{};
    std::array<std::array<std::uint8_t, 64>, 6> m8{}, m16{};
    std::array<std::array<std::uint8_t, 64>, 2> m32{};
    std::array<std::uint8_t, 6> dc16{};
    std::array<std::uint8_t, 2> dc32{};
};
ScalingLists default_scaling_lists();

struct RefPicSet { // short-term; negative ones first, each group by rising distance
    int negative = 0, positive = 0;
    std::array<std::int32_t, 16> delta_poc{};
    std::array<bool, 16> used{};
    int count() const { return negative + positive; }
};

struct Vps { int id = 0, layers = 1, sub_layers = 1; };

struct Sps {
    int id = 0, vps_id = 0, sub_layers = 1;
    int width = 0, height = 0; // multiples of the smallest coding block
    int crop_x = 0, crop_y = 0, crop_width = 0, crop_height = 0;
    int log2_max_poc_lsb = 4;
    int max_dec_pic_buffering = 1, num_reorder = 0, max_latency_increase_plus1 = 0; // of the highest sub-layer
    int log2_min_cb = 3, log2_diff_cb = 0, log2_min_tb = 2, log2_diff_tb = 0;
    int depth_inter = 0, depth_intra = 0;
    bool scaling_enabled = false;
    ScalingLists scaling;
    bool amp = false, sao = false, pcm = false, pcm_loop_filter_disabled = false;
    int pcm_bits_luma = 8, pcm_bits_chroma = 8, log2_min_pcm = 3, log2_diff_pcm = 0;
    std::vector<RefPicSet> sets;
    bool long_term_present = false;
    std::vector<int> long_term_lsb;
    std::vector<bool> long_term_used;
    bool temporal_mvp = false, strong_intra_smoothing = false;
    // VUI. 2 = unspecified.
    int colour_primaries = 2, transfer_characteristics = 2, matrix_coefficients = 2;
    bool colour_present = false, full_range = false;

    int log2_ctb() const { return log2_min_cb + log2_diff_cb; }
    int width_ctbs() const { return (width + (1 << log2_ctb()) - 1) >> log2_ctb(); }
    int height_ctbs() const { return (height + (1 << log2_ctb()) - 1) >> log2_ctb(); }
};

struct Pps {
    int id = 0, sps_id = 0;
    bool dependent_slices = false, output_flag_present = false, sign_data_hiding = false, cabac_init_present = false;
    int extra_slice_header_bits = 0, num_ref_idx[2]{1, 1}, init_qp_minus26 = 0;
    bool constrained_intra_pred = false, transform_skip = false, cu_qp_delta = false;
    int cu_qp_delta_depth = 0, cb_qp_offset = 0, cr_qp_offset = 0;
    bool slice_chroma_qp_offsets = false, weighted_pred = false, weighted_bipred = false, transquant_bypass = false;
    bool tiles = false, wavefront = false, uniform_spacing = true, loop_filter_across_tiles = true;
    int columns = 1, rows = 1;
    std::array<int, 20> column_width{}; // as written, without the last one; tile_sizes() completes them
    std::array<int, 22> row_height{};
    bool loop_filter_across_slices = false, deblocking_control = false, deblocking_override = false, deblocking_disabled = false;
    int beta_offset_div2 = 0, tc_offset_div2 = 0;
    bool scaling_present = false;
    ScalingLists scaling;
    bool lists_modification = false, slice_header_extension = false;
    int log2_parallel_merge = 2;
};

struct ParameterSets {
    std::map<int, Vps> vps;
    std::map<int, Sps> sps;
    std::map<int, Pps> pps;
};

struct LongTermRef { int lsb = 0; bool used = false, has_msb = false; std::uint32_t msb_cycle = 0; };
struct Weight { int luma = 0, luma_offset = 0, chroma[2]{0, 0}, chroma_offset[2]{0, 0}; }; // luma, chroma: delta to 1.0

struct SliceHeader {
    int nal_type = 0, temporal_id = 0;
    bool first_in_picture = false, dependent = false;
    std::uint32_t address = 0; // in coding tree blocks
    int pps_id = 0, sps_id = 0;
    // From here to the entry points, a dependent slice segment repeats the slice it continues.
    int type = 2; // 0 B, 1 P, 2 I
    bool output = true;
    int poc_lsb = 0;
    RefPicSet set;
    std::vector<LongTermRef> long_term;
    int set_bits = 0;       // size of st_ref_pic_set() here, without emulation bytes; 0 when the SPS has it
    int long_term_bits = 0; // size of the long-term syntax
    int set_ref_deltas = 0; // NumDeltaPocs[RefRpsIdx]
    bool temporal_mvp = false, sao_luma = false, sao_chroma = false;
    int num_ref_idx[2]{0, 0};
    bool list_modified[2]{false, false};
    std::array<int, 16> list_entry[2]{};
    bool mvd_l1_zero = false, cabac_init = false, collocated_from_l0 = true;
    int collocated_ref_idx = 0;
    int luma_log2_denom = 0, chroma_log2_denom = 0;
    std::array<Weight, 16> weight[2]{};
    int max_merge_candidates = 5;
    int qp_delta = 0, cb_qp_offset = 0, cr_qp_offset = 0;
    bool deblocking_disabled = false, loop_filter_across = false;
    int beta_offset_div2 = 0, tc_offset_div2 = 0;
    std::uint32_t entry_points = 0;
    bool extended = false;       // a header extension that is not empty
    std::size_t data_offset = 0; // of the slice data in the NAL unit

    int references_now() const; // NumPicTotalCurr
};

Parse parse_vps(const std::uint8_t *nal, std::size_t size, Vps &out);
Parse parse_sps(const std::uint8_t *nal, std::size_t size, Sps &out);
Parse parse_pps(const std::uint8_t *nal, std::size_t size, Pps &out);
// previous: the slice segment before this one in the picture, for dependent ones; null if there is none.
Parse parse_slice_header(const std::uint8_t *nal, std::size_t size, const ParameterSets &sets, const SliceHeader *previous,
                         SliceHeader &out);
// Column widths and row heights in coding tree blocks. False: they do not fit the picture.
bool tile_sizes(const Sps &sps, const Pps &pps, std::array<int, 20> &columns, std::array<int, 22> &rows);
// The lists in force; flat 16 when scaling is off.
ScalingLists scaling_lists(const Sps &sps, const Pps &pps);

} // namespace fdtp::video::h265
