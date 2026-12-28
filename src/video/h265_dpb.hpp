// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// Picture order count, reference picture set and reference lists (H.265 8.1.3, 8.3.1, 8.3.2, 8.3.4).
// Output order is not decided here.
#include "h265_parse.hpp"
#include <memory>
#include <vector>

namespace fdtp::video::h265 {

struct Reference {
    std::uint64_t id = 0; // the picture's own number; 0 is never used
    std::int32_t poc = 0;
    bool long_term = false;
    bool missing = false; // not there; id and hold are those of the nearest picture instead, if there is any
    std::shared_ptr<const void> hold; // keeps the picture's buffer
};

struct CurrentPicture {
    std::int32_t poc = 0;
    bool starts_sequence = false; // everything before it is shown first
    // What the picture itself may refer to: PocStCurrBefore, PocStCurrAfter, PocLtCurr, in this order.
    std::vector<Reference> references;
    int before = 0, after = 0, long_term = 0;
};

class Dpb {
public:
    void reset(); // the next picture is the first one
    void end_of_sequence() { fresh_ = true; }
    // RASL pictures refer to pictures before the CRA or BLA picture they follow. When decoding
    // began there, they cannot be decoded; they are then left out without telling the Dpb.
    bool undecodable(const SliceHeader &h) const { return is_rasl(h.nal_type) && broken_link_; }
    CurrentPicture begin(const Sps &sps, const SliceHeader &h);
    void finish(const CurrentPicture &cur, std::uint64_t id, std::shared_ptr<const void> hold);
    // Pictures that this or a later picture may refer to.
    const std::vector<Reference> &references() const { return refs_; }
private:
    std::vector<Reference> refs_;
    bool fresh_ = true, broken_link_ = true;
    std::int32_t prev_poc_ = 0; // prevTid0Pic
};

// Indices into cur.references for lists 0 and 1.
void reference_lists(const SliceHeader &h, const CurrentPicture &cur, std::array<std::uint8_t, 16> (&lists)[2]);

} // namespace fdtp::video::h265
