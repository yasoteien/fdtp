// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// The V4L2 stateless HEVC controls of one picture. Internal to Device.
#include "vpu_device.hpp"
#include <linux/videodev2.h>

namespace fdtp::video::h265 {

struct Controls {
    explicit Controls(const Job &job);
    Controls(const Controls &) = delete;
    Controls &operator=(const Controls &) = delete;
    v4l2_ctrl_hevc_sps sps{};
    v4l2_ctrl_hevc_pps pps{};
    v4l2_ctrl_hevc_scaling_matrix matrix{};
    v4l2_ctrl_hevc_decode_params params{};
    std::vector<v4l2_ctrl_hevc_slice_params> slices; // none for dependent slice segments
    std::vector<v4l2_ext_control> list; // points to the above
};

} // namespace fdtp::video::h265
