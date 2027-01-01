// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "h265_dpb.hpp"

#include <algorithm>
#include <cstdlib>

namespace fdtp::video::h265 {

void Dpb::reset()
{
    refs_.clear();
    fresh_ = broken_link_ = true;
    prev_poc_ = 0;
}

CurrentPicture Dpb::begin(const Sps &sps, const SliceHeader &h)
{
    CurrentPicture cur;
    const bool irap = is_irap(h.nal_type);
    if (irap) broken_link_ = fresh_ || is_idr(h.nal_type) || is_bla(h.nal_type); // NoRaslOutputFlag
    cur.starts_sequence = irap ? broken_link_ : fresh_;
    fresh_ = false;

    // Counts wrap in a broken stream only; unsigned keeps that defined.
    const std::uint32_t wrap = 1u << sps.log2_max_poc_lsb, lsb = std::uint32_t(h.poc_lsb);
    std::uint32_t msb = 0;
    if (!cur.starts_sequence) {
        const std::uint32_t prev = std::uint32_t(prev_poc_), prev_lsb = prev & (wrap - 1);
        msb = prev - prev_lsb;
        if (lsb < prev_lsb && prev_lsb - lsb >= wrap / 2) msb += wrap;
        else if (lsb > prev_lsb && lsb - prev_lsb > wrap / 2) msb -= wrap;
    }
    const std::uint32_t poc = msb + lsb;
    cur.poc = std::int32_t(poc);
    if (!h.temporal_id && !is_rasl(h.nal_type) && !is_radl(h.nal_type) && !is_sub_layer_non_reference(h.nal_type)) prev_poc_ = cur.poc;

    if (irap && broken_link_) refs_.clear();
    std::vector<Reference> kept;
    const auto nearest = [&](std::int32_t want) {
        Reference r;
        std::int64_t best = 0;
        for (const auto &x : refs_) {
            const std::int64_t d = std::llabs(std::int64_t(x.poc) - want);
            if (x.hold && (!r.id || d < best)) { r = x; best = d; }
        }
        return r;
    };
    // Takes the picture out of the set of candidates into the kept ones.
    const auto pick = [&](std::int32_t want, std::uint32_t mask, bool long_term, bool used, std::vector<Reference> &out) {
        const auto same = [&](const Reference &r) {
            return ((std::uint32_t(r.poc) ^ std::uint32_t(want)) & mask) == 0 && (long_term || !r.long_term);
        };
        const auto taken = [&](const Reference &r) {
            return std::any_of(kept.begin(), kept.end(), [&](const Reference &k) { return k.id == r.id; });
        };
        const auto at = std::find_if(refs_.begin(), refs_.end(), [&](const Reference &r) { return r.hold && same(r) && !taken(r); });
        Reference r;
        if (at != refs_.end()) {
            r = *at;
            r.long_term = long_term;
            kept.push_back(r);
        } else {
            if (!used) return;
            r = nearest(want);
            r.poc = want;
            r.long_term = long_term;
            r.missing = true;
        }
        if (used) out.push_back(std::move(r));
    };
    std::vector<Reference> before, after, distant;
    if (!is_idr(h.nal_type)) {
        for (const auto &l : h.long_term) {
            std::uint32_t want = std::uint32_t(l.lsb);
            if (l.has_msb) want += poc - l.msb_cycle * wrap - (poc & (wrap - 1));
            pick(std::int32_t(want), l.has_msb ? ~0u : wrap - 1, true, l.used, distant);
        }
        for (int i = 0; i < h.set.count(); ++i)
            pick(std::int32_t(poc + std::uint32_t(h.set.delta_poc[std::size_t(i)])), ~0u, false, h.set.used[std::size_t(i)],
                 i < h.set.negative ? before : after);
    }
    refs_ = std::move(kept);
    // More than the stream announced: the buffers were counted by that, so the rest has to go.
    const auto room = std::size_t(sps.max_dec_pic_buffering - 1);
    if (refs_.size() > room) refs_.resize(room);
    cur.before = int(before.size());
    cur.after = int(after.size());
    cur.long_term = int(distant.size());
    for (auto *group : {&before, &after, &distant})
        for (auto &r : *group) cur.references.push_back(std::move(r));
    return cur;
}

void Dpb::finish(const CurrentPicture &cur, std::uint64_t id, std::shared_ptr<const void> hold)
{
    Reference r;
    r.id = id;
    r.poc = cur.poc;
    r.hold = std::move(hold);
    if (r.hold) refs_.push_back(std::move(r));
}

void reference_lists(const SliceHeader &h, const CurrentPicture &cur, std::array<std::uint8_t, 16> (&lists)[2])
{
    const int total = int(cur.references.size());
    for (int l = 0; l < 2; ++l) {
        lists[l].fill(0);
        if (!total) continue;
        for (int i = 0; i < h.num_ref_idx[l]; ++i) {
            int e = h.list_modified[l] ? h.list_entry[l][std::size_t(i)] : i;
            e %= total;
            // List 1 begins with the pictures after the current one.
            if (l && e < cur.after) e += cur.before;
            else if (l && e < cur.after + cur.before) e -= cur.after;
            lists[l][std::size_t(i)] = std::uint8_t(e);
        }
    }
}

} // namespace fdtp::video::h265
