// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// Which pictures are references, and the picture order count (H.264 8.2.1, 8.2.4.1, 8.2.5),
// for frames only. Output order is not decided here.
#include "h264_parse.hpp"
#include <memory>
#include <vector>

namespace fdtp::video {

struct Reference {
    std::uint64_t id = 0;       // the picture's own number; 0 is never used
    int frame_num = 0;
    std::int32_t top = 0, bottom = 0;
    bool long_term = false;
    int long_term_idx = 0;
    bool missing = false;       // stands in for a frame_num that was never sent
    std::shared_ptr<const void> hold; // keeps the picture's buffer
};

struct CurrentPicture {
    std::int32_t top = 0, bottom = 0;
    bool starts_sequence = false; // IDR: everything before it is shown first
};

class Dpb {
public:
    void reset();
    // Before decoding: fills frame_num gaps (taking numbers from next_id) and computes the
    // picture order count. references() is then what the picture may refer to.
    CurrentPicture begin(const Sps &sps, const SliceHeader &h, std::uint64_t &next_id);
    const std::vector<Reference> &references() const { return refs_; }
    // After decoding was submitted: reference marking. True when the picture carried
    // memory_management_control_operation 5; it then counts as a new sequence and
    // cur has the counts it keeps from here on.
    bool finish(const Sps &sps, const SliceHeader &h, CurrentPicture &cur, std::uint64_t id,
                std::shared_ptr<const void> hold);
private:
    void slide(int room, int frame_num, int max_frame_num);
    void drop_long(int idx);
    std::vector<Reference> refs_;
    bool primed_ = false;
    int prev_ref_frame_num_ = 0, prev_frame_num_ = 0;
    std::uint64_t prev_frame_num_offset_ = 0;
    std::int32_t prev_poc_msb_ = 0, prev_poc_lsb_ = 0;
};

} // namespace fdtp::video
