// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "h265_controls.hpp"

#include <algorithm>

namespace fdtp::video::h265 {
namespace {
// Up-right diagonal order to rows (6.5.3).
template <class Out, std::size_t N> void raster(const std::array<std::uint8_t, N> &diagonal, int side, Out &out)
{
    int x = 0, y = 0;
    for (std::size_t i = 0; i < N;) {
        for (; y >= 0; --y, ++x)
            if (x < side && y < side) out[y * side + x] = diagonal[i++];
        y = x;
        x = 0;
    }
}
template <class T> v4l2_ext_control control(std::uint32_t id, T *data, std::size_t count = 1)
{
    v4l2_ext_control c{};
    c.id = id;
    c.size = std::uint32_t(sizeof(T) * count);
    c.ptr = data;
    return c;
}
} // namespace

Controls::Controls(const Job &job)
{
    const Sps &s = *job.sps;
    sps.video_parameter_set_id = std::uint8_t(s.vps_id);
    sps.seq_parameter_set_id = std::uint8_t(s.id);
    sps.pic_width_in_luma_samples = std::uint16_t(s.width);
    sps.pic_height_in_luma_samples = std::uint16_t(s.height);
    sps.log2_max_pic_order_cnt_lsb_minus4 = std::uint8_t(s.log2_max_poc_lsb - 4);
    sps.sps_max_dec_pic_buffering_minus1 = std::uint8_t(s.max_dec_pic_buffering - 1);
    sps.sps_max_num_reorder_pics = std::uint8_t(s.num_reorder);
    sps.sps_max_latency_increase_plus1 = std::uint8_t(s.max_latency_increase_plus1);
    sps.log2_min_luma_coding_block_size_minus3 = std::uint8_t(s.log2_min_cb - 3);
    sps.log2_diff_max_min_luma_coding_block_size = std::uint8_t(s.log2_diff_cb);
    sps.log2_min_luma_transform_block_size_minus2 = std::uint8_t(s.log2_min_tb - 2);
    sps.log2_diff_max_min_luma_transform_block_size = std::uint8_t(s.log2_diff_tb);
    sps.max_transform_hierarchy_depth_inter = std::uint8_t(s.depth_inter);
    sps.max_transform_hierarchy_depth_intra = std::uint8_t(s.depth_intra);
    sps.pcm_sample_bit_depth_luma_minus1 = std::uint8_t(s.pcm_bits_luma - 1);
    sps.pcm_sample_bit_depth_chroma_minus1 = std::uint8_t(s.pcm_bits_chroma - 1);
    sps.log2_min_pcm_luma_coding_block_size_minus3 = std::uint8_t(s.log2_min_pcm - 3);
    sps.log2_diff_max_min_pcm_luma_coding_block_size = std::uint8_t(s.log2_diff_pcm);
    sps.num_short_term_ref_pic_sets = std::uint8_t(s.sets.size());
    sps.num_long_term_ref_pics_sps = std::uint8_t(s.long_term_lsb.size());
    sps.chroma_format_idc = 1;
    sps.sps_max_sub_layers_minus1 = std::uint8_t(s.sub_layers - 1);
    if (s.scaling_enabled) sps.flags |= V4L2_HEVC_SPS_FLAG_SCALING_LIST_ENABLED;
    if (s.amp) sps.flags |= V4L2_HEVC_SPS_FLAG_AMP_ENABLED;
    if (s.sao) sps.flags |= V4L2_HEVC_SPS_FLAG_SAMPLE_ADAPTIVE_OFFSET;
    if (s.pcm) sps.flags |= V4L2_HEVC_SPS_FLAG_PCM_ENABLED;
    if (s.pcm_loop_filter_disabled) sps.flags |= V4L2_HEVC_SPS_FLAG_PCM_LOOP_FILTER_DISABLED;
    if (s.long_term_present) sps.flags |= V4L2_HEVC_SPS_FLAG_LONG_TERM_REF_PICS_PRESENT;
    if (s.temporal_mvp) sps.flags |= V4L2_HEVC_SPS_FLAG_SPS_TEMPORAL_MVP_ENABLED;
    if (s.strong_intra_smoothing) sps.flags |= V4L2_HEVC_SPS_FLAG_STRONG_INTRA_SMOOTHING_ENABLED;

    const Pps &p = *job.pps;
    pps.pic_parameter_set_id = std::uint8_t(p.id);
    pps.num_extra_slice_header_bits = std::uint8_t(p.extra_slice_header_bits);
    pps.num_ref_idx_l0_default_active_minus1 = std::uint8_t(p.num_ref_idx[0] - 1);
    pps.num_ref_idx_l1_default_active_minus1 = std::uint8_t(p.num_ref_idx[1] - 1);
    pps.init_qp_minus26 = std::int8_t(p.init_qp_minus26);
    pps.diff_cu_qp_delta_depth = std::uint8_t(p.cu_qp_delta_depth);
    pps.pps_cb_qp_offset = std::int8_t(p.cb_qp_offset);
    pps.pps_cr_qp_offset = std::int8_t(p.cr_qp_offset);
    pps.num_tile_columns_minus1 = std::uint8_t(p.columns - 1);
    pps.num_tile_rows_minus1 = std::uint8_t(p.rows - 1);
    std::array<int, 20> columns;
    std::array<int, 22> rows;
    if (p.tiles && tile_sizes(s, p, columns, rows)) { // the driver wants the sizes of uniform tiles too
        for (int i = 0; i < p.columns; ++i) pps.column_width_minus1[i] = std::uint8_t(columns[std::size_t(i)] - 1);
        for (int i = 0; i < p.rows; ++i) pps.row_height_minus1[i] = std::uint8_t(rows[std::size_t(i)] - 1);
    }
    pps.pps_beta_offset_div2 = std::int8_t(p.beta_offset_div2);
    pps.pps_tc_offset_div2 = std::int8_t(p.tc_offset_div2);
    pps.log2_parallel_merge_level_minus2 = std::uint8_t(p.log2_parallel_merge - 2);
    if (p.dependent_slices) pps.flags |= V4L2_HEVC_PPS_FLAG_DEPENDENT_SLICE_SEGMENT_ENABLED;
    if (p.output_flag_present) pps.flags |= V4L2_HEVC_PPS_FLAG_OUTPUT_FLAG_PRESENT;
    if (p.sign_data_hiding) pps.flags |= V4L2_HEVC_PPS_FLAG_SIGN_DATA_HIDING_ENABLED;
    if (p.cabac_init_present) pps.flags |= V4L2_HEVC_PPS_FLAG_CABAC_INIT_PRESENT;
    if (p.constrained_intra_pred) pps.flags |= V4L2_HEVC_PPS_FLAG_CONSTRAINED_INTRA_PRED;
    if (p.transform_skip) pps.flags |= V4L2_HEVC_PPS_FLAG_TRANSFORM_SKIP_ENABLED;
    if (p.cu_qp_delta) pps.flags |= V4L2_HEVC_PPS_FLAG_CU_QP_DELTA_ENABLED;
    if (p.slice_chroma_qp_offsets) pps.flags |= V4L2_HEVC_PPS_FLAG_PPS_SLICE_CHROMA_QP_OFFSETS_PRESENT;
    if (p.weighted_pred) pps.flags |= V4L2_HEVC_PPS_FLAG_WEIGHTED_PRED;
    if (p.weighted_bipred) pps.flags |= V4L2_HEVC_PPS_FLAG_WEIGHTED_BIPRED;
    if (p.transquant_bypass) pps.flags |= V4L2_HEVC_PPS_FLAG_TRANSQUANT_BYPASS_ENABLED;
    if (p.tiles) pps.flags |= V4L2_HEVC_PPS_FLAG_TILES_ENABLED;
    if (p.wavefront) pps.flags |= V4L2_HEVC_PPS_FLAG_ENTROPY_CODING_SYNC_ENABLED;
    if (p.loop_filter_across_tiles) pps.flags |= V4L2_HEVC_PPS_FLAG_LOOP_FILTER_ACROSS_TILES_ENABLED;
    if (p.loop_filter_across_slices) pps.flags |= V4L2_HEVC_PPS_FLAG_PPS_LOOP_FILTER_ACROSS_SLICES_ENABLED;
    if (p.deblocking_override) pps.flags |= V4L2_HEVC_PPS_FLAG_DEBLOCKING_FILTER_OVERRIDE_ENABLED;
    if (p.deblocking_disabled) pps.flags |= V4L2_HEVC_PPS_FLAG_PPS_DISABLE_DEBLOCKING_FILTER;
    if (p.lists_modification) pps.flags |= V4L2_HEVC_PPS_FLAG_LISTS_MODIFICATION_PRESENT;
    if (p.slice_header_extension) pps.flags |= V4L2_HEVC_PPS_FLAG_SLICE_SEGMENT_HEADER_EXTENSION_PRESENT;
    if (p.deblocking_control) pps.flags |= V4L2_HEVC_PPS_FLAG_DEBLOCKING_FILTER_CONTROL_PRESENT;
    if (p.uniform_spacing) pps.flags |= V4L2_HEVC_PPS_FLAG_UNIFORM_SPACING;

    const ScalingLists lists = scaling_lists(s, p);
    for (std::size_t i = 0; i < 6; ++i) {
        raster(lists.m4[i], 4, matrix.scaling_list_4x4[i]);
        raster(lists.m8[i], 8, matrix.scaling_list_8x8[i]);
        raster(lists.m16[i], 8, matrix.scaling_list_16x16[i]);
        matrix.scaling_list_dc_coef_16x16[i] = lists.dc16[i];
    }
    for (std::size_t i = 0; i < 2; ++i) {
        raster(lists.m32[i], 8, matrix.scaling_list_32x32[i]);
        matrix.scaling_list_dc_coef_32x32[i] = lists.dc32[i];
    }

    const CurrentPicture &picture = *job.picture;
    const SliceHeader &first = (*job.slices)[0];
    params.pic_order_cnt_val = picture.poc;
    params.short_term_ref_pic_set_size = std::uint16_t(first.set_bits);
    params.long_term_ref_pic_set_size = std::uint16_t(first.long_term_bits);
    params.num_active_dpb_entries = std::uint8_t(picture.references.size());
    params.num_poc_st_curr_before = std::uint8_t(picture.before);
    params.num_poc_st_curr_after = std::uint8_t(picture.after);
    params.num_poc_lt_curr = std::uint8_t(picture.long_term);
    for (int i = 0; i < picture.before; ++i) params.poc_st_curr_before[i] = std::uint8_t(i);
    for (int i = 0; i < picture.after; ++i) params.poc_st_curr_after[i] = std::uint8_t(picture.before + i);
    for (int i = 0; i < picture.long_term; ++i) params.poc_lt_curr[i] = std::uint8_t(picture.before + picture.after + i);
    params.num_delta_pocs_of_ref_rps_idx = std::uint8_t(first.set_ref_deltas);
    for (std::size_t i = 0; i < picture.references.size(); ++i) {
        const Reference &r = picture.references[i];
        params.dpb[i].timestamp = r.id * 1000; // microseconds in the buffers, nanoseconds here
        params.dpb[i].flags = r.long_term ? V4L2_HEVC_DPB_ENTRY_LONG_TERM_REFERENCE : 0;
        params.dpb[i].pic_order_cnt_val = r.poc;
    }
    if (is_irap(first.nal_type)) params.flags |= V4L2_HEVC_DECODE_PARAM_FLAG_IRAP_PIC;
    if (is_idr(first.nal_type)) params.flags |= V4L2_HEVC_DECODE_PARAM_FLAG_IDR_PIC;

    for (std::size_t n = 0; n < job.slices->size(); ++n) {
        const SliceHeader &h = (*job.slices)[n];
        // The VPU counts slices, not segments: with entries for dependent segments, rkvdec would hand
        // it the reference lists of the wrong slice.
        if (h.dependent) continue;
        slices.emplace_back();
        v4l2_ctrl_hevc_slice_params &o = slices.back();
        o.bit_size = std::uint32_t((*job.pieces)[n].size * 8);
        o.data_byte_offset = std::uint32_t(h.data_offset);
        o.num_entry_point_offsets = h.entry_points;
        o.nal_unit_type = std::uint8_t(h.nal_type);
        o.nuh_temporal_id_plus1 = std::uint8_t(h.temporal_id + 1);
        o.slice_type = std::uint8_t(h.type);
        o.slice_pic_order_cnt = picture.poc;
        o.num_ref_idx_l0_active_minus1 = std::uint8_t(h.num_ref_idx[0] ? h.num_ref_idx[0] - 1 : 0);
        o.num_ref_idx_l1_active_minus1 = std::uint8_t(h.num_ref_idx[1] ? h.num_ref_idx[1] - 1 : 0);
        o.collocated_ref_idx = std::uint8_t(h.collocated_ref_idx);
        o.five_minus_max_num_merge_cand = std::uint8_t(5 - h.max_merge_candidates);
        o.slice_qp_delta = std::int8_t(h.qp_delta);
        o.slice_cb_qp_offset = std::int8_t(h.cb_qp_offset);
        o.slice_cr_qp_offset = std::int8_t(h.cr_qp_offset);
        o.slice_beta_offset_div2 = std::int8_t(h.beta_offset_div2);
        o.slice_tc_offset_div2 = std::int8_t(h.tc_offset_div2);
        o.slice_segment_addr = h.address;
        std::array<std::uint8_t, 16> ref[2];
        reference_lists(h, picture, ref);
        std::copy(ref[0].begin(), ref[0].end(), o.ref_idx_l0);
        std::copy(ref[1].begin(), ref[1].end(), o.ref_idx_l1);
        o.short_term_ref_pic_set_size = std::uint16_t(h.set_bits);
        o.long_term_ref_pic_set_size = std::uint16_t(h.long_term_bits);
        auto &w = o.pred_weight_table;
        w.luma_log2_weight_denom = std::uint8_t(h.luma_log2_denom);
        w.delta_chroma_log2_weight_denom = std::int8_t(h.chroma_log2_denom - h.luma_log2_denom);
        for (std::size_t i = 0; i < 16; ++i) {
            const Weight &a = h.weight[0][i], &b = h.weight[1][i];
            w.delta_luma_weight_l0[i] = std::int8_t(a.luma); w.luma_offset_l0[i] = std::int8_t(a.luma_offset);
            w.delta_luma_weight_l1[i] = std::int8_t(b.luma); w.luma_offset_l1[i] = std::int8_t(b.luma_offset);
            for (int c = 0; c < 2; ++c) {
                w.delta_chroma_weight_l0[i][c] = std::int8_t(a.chroma[c]); w.chroma_offset_l0[i][c] = std::int8_t(a.chroma_offset[c]);
                w.delta_chroma_weight_l1[i][c] = std::int8_t(b.chroma[c]); w.chroma_offset_l1[i][c] = std::int8_t(b.chroma_offset[c]);
            }
        }
        if (h.sao_luma) o.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_SLICE_SAO_LUMA;
        if (h.sao_chroma) o.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_SLICE_SAO_CHROMA;
        if (h.temporal_mvp) o.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_SLICE_TEMPORAL_MVP_ENABLED;
        if (h.mvd_l1_zero) o.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_MVD_L1_ZERO;
        if (h.cabac_init) o.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_CABAC_INIT;
        if (h.collocated_from_l0) o.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_COLLOCATED_FROM_L0;
        if (h.deblocking_disabled) o.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_SLICE_DEBLOCKING_FILTER_DISABLED;
        if (h.loop_filter_across) o.flags |= V4L2_HEVC_SLICE_PARAMS_FLAG_SLICE_LOOP_FILTER_ACROSS_SLICES_ENABLED;
    }

    list = {control(V4L2_CID_STATELESS_HEVC_SPS, &sps), control(V4L2_CID_STATELESS_HEVC_PPS, &pps),
            control(V4L2_CID_STATELESS_HEVC_SCALING_MATRIX, &matrix), control(V4L2_CID_STATELESS_HEVC_DECODE_PARAMS, &params),
            control(V4L2_CID_STATELESS_HEVC_SLICE_PARAMS, slices.data(), slices.size())};
}

} // namespace fdtp::video::h265
