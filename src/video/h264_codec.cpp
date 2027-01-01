// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "vpu_codec.hpp"

#include <algorithm>

namespace fdtp::video {
namespace {
class H264 final : public Codec {
public:
    using Codec::Codec;

    Shape first() override
    {
        file_sets();
        // The first slice names its sets.
        const Sps *sps = nullptr;
        each_nal(0, [&](Piece nal) {
            const int type = nal.data[0] & 31;
            if (type == 7 || type == 8) take_set(nal);
            SliceHeader h;
            if (!sps && (type == 1 || type == 5) && parse_slice_header(nal.data, nal.size, sets_, h) == Parse::ok)
                sps = &sets_.sps.at(h.sps_id);
        });
        if (!sps && !sets_.sps.empty()) sps = &sets_.sps.begin()->second;
        if (!sps) throw Failure{Status::unsupported, "no SPS"};
        return shape(*sps);
    }
    void restart() override
    {
        dpb_.reset();
        file_sets();
    }
    bool closed_start(std::uint32_t index) const override
    {
        bool idr = false;
        each_nal(index, [&](Piece n) { idr = idr || (n.data[0] & 31) == 5; });
        return idr;
    }
    // With intra refresh the picture only heals over the next few reference frames.
    bool heals(std::uint32_t from, std::uint32_t want, bool by_poc) const override
    {
        int needed = 0;
        bool idr = false;
        each_nal(from, [&](Piece n) {
            idr = idr || (n.data[0] & 31) == 5;
            needed = std::max(needed, recovery_frames(n.data, n.size));
        });
        if (idr || needed <= 0) return idr || !by_poc;
        for (std::uint32_t i = from + 1; i <= want && needed > 0; ++i) {
            bool reference = false;
            each_nal(i, [&](Piece n) { reference = reference || ((n.data[0] & 31) == 1 && (n.data[0] & 0x60)); });
            needed -= reference;
        }
        return needed <= 0 && !by_poc;
    }

    bool read(std::uint32_t index, Access &out) override
    {
        pieces_.clear();
        first_ = {};
        has_p_ = has_b_ = false;
        bool broken = false;
        std::uint32_t last_mb = 0;
        each_nal(index, [&](Piece nal) {
            const int type = nal.data[0] & 31;
            if ((type == 7 || type == 8) && pieces_.empty()) take_set(nal);
            if (type >= 2 && type <= 4) throw Failure{Status::unsupported, "data partitioning is not supported"};
            if (type != 1 && type != 5) return;
            SliceHeader h;
            const Parse r = parse_slice_header(nal.data, nal.size, sets_, h);
            refuse(r, "SP/SI slices are not supported");
            if (r != Parse::ok) { broken = true; return; }
            if (h.redundant_pic_cnt) return;
            if (pieces_.empty()) {
                first_ = h;
            } else {
                if (h.frame_num != first_.frame_num || h.idr != first_.idr || h.poc_lsb != first_.poc_lsb ||
                    !h.nal_ref_idc != !first_.nal_ref_idc) return; // a second picture in one sample
                // The VPU takes one PPS per picture, and the slices in order.
                if (h.pps_id != first_.pps_id) throw Failure{Status::unsupported, "slices with different PPS"};
                if (h.first_mb < last_mb) throw Failure{Status::unsupported, "slices out of order"};
            }
            last_mb = h.first_mb;
            has_p_ = has_p_ || h.type == 0;
            has_b_ = has_b_ || h.type == 1;
            pieces_.push_back(nal);
        });
        if (pieces_.empty() || (broken && first_.first_mb)) return false;
        out = {};
        for (const auto &p : pieces_) out.bytes += p.size + 3;
        out.shape = shape(sets_.sps.at(first_.sps_id));
        out.entry = first_.idr;
        out.reference = first_.nal_ref_idc != 0;
        return true;
    }

    Place begin(std::uint64_t &next_id) override
    {
        picture_ = dpb_.begin(sps(), first_, next_id);
        return {std::min(picture_.top, picture_.bottom), picture_.starts_sequence};
    }
    bool submit(Device &device, std::uint64_t id, int buffer, std::vector<std::shared_ptr<const void>> &used,
                std::string &why) override
    {
        kept(used);
        Job job;
        job.id = id;
        job.buffer = buffer;
        job.sps = &sps();
        job.pps = &sets_.pps.at(first_.pps_id);
        job.slice = &first_;
        job.has_p = has_p_;
        job.has_b = has_b_;
        job.picture = picture_;
        job.references = &dpb_.references();
        job.pieces = &pieces_;
        return device.submit(job, why);
    }
    bool finish(std::uint64_t id, std::shared_ptr<const void> hold, Place &place) override
    {
        const bool restarted = dpb_.finish(sps(), first_, picture_, id, std::move(hold));
        place.poc = std::min(picture_.top, picture_.bottom);
        return restarted;
    }
    void kept(std::vector<std::shared_ptr<const void>> &out) const override
    {
        for (const auto &r : dpb_.references()) if (r.hold) out.push_back(r.hold);
    }

private:
    const Sps &sps() const { return sets_.sps.at(first_.sps_id); }
    static Shape shape(const Sps &s)
    {
        Shape out;
        out.width = s.width; out.height = s.height;
        out.crop_x = s.crop_x; out.crop_y = s.crop_y;
        out.crop_width = s.crop_width; out.crop_height = s.crop_height;
        out.references = s.num_ref_frames;
        out.dpb = s.dpb_frames();
        out.reorders = s.poc_type != 2 && s.profile_idc != 66 && s.num_reorder_frames != 0;
        out.delay = s.num_reorder_frames >= 0 ? s.num_reorder_frames : s.dpb_frames();
        out.colour_present = s.colour_present;
        out.full_range = s.full_range;
        out.colour[0] = s.colour_primaries; out.colour[1] = s.transfer_characteristics; out.colour[2] = s.matrix_coefficients;
        return out;
    }
    void take_set(Piece nal)
    {
        if ((nal.data[0] & 31) == 7) {
            Sps s;
            const Parse r = parse_sps(nal.data, nal.size, s);
            refuse(r, "only 8-bit 4:2:0 progressive H.264 up to 1920x1088 (Baseline, Main, High)");
            if (r == Parse::ok) sets_.sps[s.id] = std::move(s);
        } else {
            Pps p;
            const Parse r = parse_pps(nal.data, nal.size, p);
            refuse(r, "slice groups are not supported");
            if (r == Parse::ok) sets_.pps[p.id] = p;
        }
    }
    void file_sets()
    {
        sets_ = {};
        for (const auto &s : video_.sps) take_set({s.data(), s.size()});
        for (const auto &p : video_.pps) take_set({p.data(), p.size()});
    }

    ParameterSets sets_;
    Dpb dpb_;
    std::vector<Piece> pieces_;
    SliceHeader first_;
    bool has_p_ = false, has_b_ = false;
    CurrentPicture picture_;
};
} // namespace

std::unique_ptr<Codec> make_h264(const Mp4Video &video) { return std::make_unique<H264>(video); }

} // namespace fdtp::video
