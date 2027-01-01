// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "h264_dpb.hpp"

#include <algorithm>

namespace fdtp::video {
namespace {
// Sums of stream values wrap instead of overflowing; a sane stream never gets there.
std::int32_t wrap(std::uint64_t v) { return std::int32_t(std::uint32_t(v)); }
std::uint64_t wide(std::int32_t v) { return std::uint64_t(std::int64_t(v)); }
int picture_number(const Reference &r, int frame_num, int max_frame_num)
{
    return r.frame_num > frame_num ? r.frame_num - max_frame_num : r.frame_num;
}
} // namespace

void Dpb::reset() { *this = Dpb(); }

// Sliding window: leaves at most room references.
void Dpb::slide(int room, int frame_num, int max_frame_num)
{
    while (int(refs_.size()) > room) {
        auto oldest = refs_.end();
        for (auto it = refs_.begin(); it != refs_.end(); ++it)
            if (!it->long_term && (oldest == refs_.end() || picture_number(*it, frame_num, max_frame_num) <
                                                                picture_number(*oldest, frame_num, max_frame_num)))
                oldest = it;
        refs_.erase(oldest == refs_.end() ? refs_.begin() : oldest); // only long ones left: a broken stream
    }
}

void Dpb::drop_long(int idx)
{
    refs_.erase(std::remove_if(refs_.begin(), refs_.end(),
        [&](const Reference &r) { return r.long_term && r.long_term_idx == idx; }), refs_.end());
}

CurrentPicture Dpb::begin(const Sps &sps, const SliceHeader &h, std::uint64_t &next_id)
{
    CurrentPicture cur;
    const int max_frame_num = 1 << sps.log2_max_frame_num;
    if (h.idr) {
        refs_.clear();
        prev_ref_frame_num_ = prev_frame_num_ = 0;
        prev_frame_num_offset_ = 0;
        prev_poc_msb_ = prev_poc_lsb_ = 0;
        cur.starts_sequence = true;
    } else if (!primed_) {
        prev_ref_frame_num_ = prev_frame_num_ = h.frame_num; // started in the middle: no gap
    }
    primed_ = true;

    if (h.frame_num != prev_ref_frame_num_ && h.frame_num != (prev_ref_frame_num_ + 1) % max_frame_num) {
        // Temporal layers left out on purpose, or pictures lost. Only the last ones can survive the window.
        const int room = std::max(1, sps.num_ref_frames);
        int n = (h.frame_num - prev_ref_frame_num_ - 1 + max_frame_num) % max_frame_num;
        n = std::min(n, room);
        for (; n > 0; --n) {
            Reference r;
            r.frame_num = (h.frame_num - n + max_frame_num) % max_frame_num;
            r.id = next_id++;
            r.missing = true;
            slide(room - 1, r.frame_num, max_frame_num);
            refs_.push_back(std::move(r));
        }
        prev_ref_frame_num_ = (h.frame_num - 1 + max_frame_num) % max_frame_num;
    }

    if (sps.poc_type == 0) {
        const int max_lsb = 1 << sps.log2_max_poc_lsb;
        std::uint64_t msb = wide(prev_poc_msb_);
        if (h.poc_lsb < prev_poc_lsb_ && prev_poc_lsb_ - h.poc_lsb >= max_lsb / 2) msb += std::uint64_t(max_lsb);
        else if (h.poc_lsb > prev_poc_lsb_ && h.poc_lsb - prev_poc_lsb_ > max_lsb / 2) msb -= std::uint64_t(max_lsb);
        cur.top = wrap(msb + std::uint64_t(h.poc_lsb));
        cur.bottom = wrap(wide(cur.top) + wide(h.delta_poc_bottom));
        if (h.nal_ref_idc) { prev_poc_msb_ = wrap(msb); prev_poc_lsb_ = h.poc_lsb; }
    } else {
        std::uint64_t offset = h.idr ? 0 : prev_frame_num_offset_;
        if (!h.idr && prev_frame_num_ > h.frame_num) offset += std::uint64_t(max_frame_num);
        const std::uint64_t number = offset + std::uint64_t(h.frame_num);
        if (sps.poc_type == 2) {
            cur.top = cur.bottom = h.idr ? 0 : wrap(2 * number - (h.nal_ref_idc ? 0 : 1));
        } else {
            const auto &steps = sps.offset_for_ref_frame;
            std::uint64_t n = steps.empty() ? 0 : number, expected = 0;
            if (!h.nal_ref_idc && n > 0) --n;
            if (n > 0) {
                std::uint64_t cycle = 0;
                for (const auto s : steps) cycle += wide(s);
                expected = (n - 1) / steps.size() * cycle;
                for (std::size_t i = 0; i <= (n - 1) % steps.size(); ++i) expected += wide(steps[i]);
            }
            if (!h.nal_ref_idc) expected += wide(sps.offset_for_non_ref_pic);
            cur.top = wrap(expected + wide(h.delta_poc[0]));
            cur.bottom = wrap(wide(cur.top) + wide(sps.offset_for_top_to_bottom_field) + wide(h.delta_poc[1]));
        }
        prev_frame_num_offset_ = offset;
    }
    prev_frame_num_ = h.frame_num;
    return cur;
}

bool Dpb::finish(const Sps &sps, const SliceHeader &h, CurrentPicture &cur, std::uint64_t id,
                 std::shared_ptr<const void> hold)
{
    if (!h.nal_ref_idc) return false;
    const int max_frame_num = 1 << sps.log2_max_frame_num;
    const int room = std::max(1, sps.num_ref_frames);
    Reference self;
    self.id = id;
    self.frame_num = h.frame_num;
    self.hold = std::move(hold);
    bool reset_all = false;
    if (h.idr) {
        self.long_term = h.long_term_reference;
    } else if (h.adaptive_marking) {
        const auto short_at = [&](std::uint32_t difference) {
            const std::int64_t number = std::int64_t(h.frame_num) - (std::int64_t(difference) + 1);
            return std::find_if(refs_.begin(), refs_.end(), [&](const Reference &r) {
                return !r.long_term && picture_number(r, h.frame_num, max_frame_num) == number;
            });
        };
        for (const Mmco &m : h.mmco) {
            const int idx = int(std::min<std::uint32_t>(m.op == 3 ? m.b : m.a, 1u << 20));
            switch (m.op) {
            case 1:
                if (const auto it = short_at(m.a); it != refs_.end()) refs_.erase(it);
                break;
            case 2:
                drop_long(idx);
                break;
            case 3:
                if (const auto it = short_at(m.a); it != refs_.end()) {
                    it->long_term = true;
                    it->long_term_idx = -1; // so that drop_long leaves it alone
                    drop_long(idx);
                    for (auto &r : refs_) if (r.long_term && r.long_term_idx < 0) r.long_term_idx = idx;
                }
                break;
            case 4:
                refs_.erase(std::remove_if(refs_.begin(), refs_.end(),
                    [&](const Reference &r) { return r.long_term && r.long_term_idx >= idx; }), refs_.end());
                break;
            case 5:
                refs_.clear();
                reset_all = true;
                break;
            case 6:
                drop_long(idx);
                self.long_term = true;
                self.long_term_idx = idx;
                break;
            default: break;
            }
        }
    }
    // The sliding window proper, and a guard for streams whose commands leave too many.
    slide(room - 1, h.frame_num, max_frame_num);

    prev_ref_frame_num_ = h.frame_num;
    if (reset_all) {
        const std::int32_t base = std::min(cur.top, cur.bottom);
        cur.top = wrap(wide(cur.top) - wide(base));
        cur.bottom = wrap(wide(cur.bottom) - wide(base));
        self.frame_num = 0;
        prev_ref_frame_num_ = prev_frame_num_ = 0;
        prev_frame_num_offset_ = 0;
        prev_poc_msb_ = 0;
        prev_poc_lsb_ = cur.top;
    }
    self.top = cur.top;
    self.bottom = cur.bottom;
    refs_.push_back(std::move(self));
    return reset_all;
}

} // namespace fdtp::video
