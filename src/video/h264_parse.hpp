// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// H.264 parameter sets and slice headers, for 8-bit 4:2:0 progressive streams.
// NAL units are given without start code or length, from the header byte on.
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace fdtp::video {

enum class Parse { ok, invalid, unsupported };

// Lists 0-5 are 4x4 (Y, Cb, Cr intra, then inter), 6 and 7 are 8x8 luma (intra, inter);
// all in the order of the stream (zigzag).
struct ScalingLists {
    std::array<std::array<std::uint8_t, 16>, 6> m4{};
    std::array<std::array<std::uint8_t, 64>, 2> m8{};
};
struct ScalingSyntax {
    enum Kind : std::uint8_t { absent, standard, explicit_list };
    bool present = false;
    std::array<Kind, 8> kind{};
    ScalingLists lists;
};

struct Sps {
    int id = 0, profile_idc = 0, constraint_flags = 0, level_idc = 0; // constraint_set0 is bit 0
    int log2_max_frame_num = 4, poc_type = 0, log2_max_poc_lsb = 4;
    bool delta_pic_order_always_zero = false, gaps_allowed = false, direct_8x8_inference = false;
    std::int32_t offset_for_non_ref_pic = 0, offset_for_top_to_bottom_field = 0;
    std::vector<std::int32_t> offset_for_ref_frame;
    int num_ref_frames = 0;
    int width = 0, height = 0; // coded size, multiples of 16
    int crop_x = 0, crop_y = 0, crop_width = 0, crop_height = 0;
    ScalingSyntax scaling;
    // VUI. 2 = unspecified; -1 = not in the stream.
    int colour_primaries = 2, transfer_characteristics = 2, matrix_coefficients = 2;
    bool colour_present = false, full_range = false;
    int num_reorder_frames = -1, max_dec_frame_buffering = -1;

    int dpb_frames() const; // pictures the stream may keep (level limit, or the VUI's own)
};

struct Pps {
    int id = 0, sps_id = 0;
    bool cabac = false, pic_order_present = false, weighted_pred = false;
    int weighted_bipred_idc = 0, num_ref_idx[2]{1, 1};
    int pic_init_qp_minus26 = 0, pic_init_qs_minus26 = 0;
    int chroma_qp_index_offset = 0, second_chroma_qp_index_offset = 0;
    bool deblocking_control_present = false, constrained_intra_pred = false;
    bool redundant_pic_cnt_present = false, transform_8x8 = false;
    ScalingSyntax scaling;
};

struct ParameterSets {
    std::map<int, Sps> sps;
    std::map<int, Pps> pps;
};

struct Mmco { int op = 0; std::uint32_t a = 0, b = 0; }; // operands in the order of the syntax

struct SliceHeader {
    int nal_ref_idc = 0;
    bool idr = false;
    std::uint32_t first_mb = 0;
    int type = 0; // 0 P, 1 B, 2 I
    int pps_id = 0, sps_id = 0;
    int frame_num = 0, idr_pic_id = 0;
    int poc_lsb = 0;
    std::int32_t delta_poc_bottom = 0, delta_poc[2]{0, 0};
    int poc_bits = 0; // size of the picture order count syntax, without emulation bytes
    int redundant_pic_cnt = 0;
    int num_ref_idx[2]{0, 0};
    bool long_term_reference = false; // IDR only
    bool adaptive_marking = false;
    std::vector<Mmco> mmco;
    int marking_bits = 0; // size of dec_ref_pic_marking()
};

Parse parse_sps(const std::uint8_t *nal, std::size_t size, Sps &out);
Parse parse_pps(const std::uint8_t *nal, std::size_t size, Pps &out);
Parse parse_slice_header(const std::uint8_t *nal, std::size_t size, const ParameterSets &sets, SliceHeader &out);
// recovery_frame_cnt of a recovery point SEI in this NAL unit; -1 if there is none.
int recovery_frames(const std::uint8_t *nal, std::size_t size);
// The lists in force for a picture, after the fall-back rules. False: flat 16.
bool scaling_lists(const Sps &sps, const Pps &pps, ScalingLists &out);

} // namespace fdtp::video
