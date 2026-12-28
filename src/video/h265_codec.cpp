// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "vpu_codec.hpp"

namespace fdtp::video {
namespace {
constexpr int kVps = 32, kSps = 33, kPps = 34, kEndOfSequence = 36, kEndOfBitstream = 37;
constexpr std::size_t kMaxSlices = 600; // what the driver takes for one picture

class H265 final : public Codec {
public:
    using Codec::Codec;

    Shape first() override
    {
        sets_ = file_sets();
        const h265::Sps *sps = nullptr; // the first slice names its sets
        each_base_nal(0, [&](Piece nal, int type) {
            if (type >= kVps && type <= kPps) take_set(nal, type, sets_);
            h265::SliceHeader h;
            if (!sps && h265::is_slice(type) && h265::parse_slice_header(nal.data, nal.size, sets_, nullptr, h) == Parse::ok)
                sps = &sets_.sps.at(h.sps_id);
        });
        if (!sps && !sets_.sps.empty()) sps = &sets_.sps.begin()->second;
        if (!sps) throw Failure{Status::unsupported, "no SPS"};
        return shape(*sps);
    }
    void restart() override
    {
        dpb_.reset();
        sets_ = file_sets();
        begun_ = true;
    }
    // The pictures before an IRAP picture that cannot be decoded from it on are marked as such.
    bool closed_start(std::uint32_t) const override { return true; }
    bool heals(std::uint32_t from, std::uint32_t, bool by_poc) const override
    {
        int first = -1;
        each_base_nal(from, [&](Piece, int type) { if (first < 0 && h265::is_slice(type)) first = type; });
        // Without display times the skipped pictures would shift the others.
        return by_poc ? h265::is_idr(first) : h265::is_irap(first);
    }
    bool hidden(std::uint32_t index) const override
    {
        // The sets in force there: those of the file, and what came since the sync sample.
        // What was walked over is kept, since the next question is about a sample close by.
        if (index < walked_.from || index >= walked_.from + walked_.hidden.size()) {
            std::uint32_t i = std::uint32_t(walked_.from + walked_.hidden.size());
            if (walked_.hidden.empty() || index < i) {
                i = index;
                while (i > 0 && !video_.samples[i].sync) --i;
                walked_ = {};
                walked_.from = i;
                walked_.sets = file_sets();
            }
            for (; i <= index; ++i) {
                if (video_.samples[i].sync && !walked_.hidden.empty()) { walked_ = {}; walked_.from = i; walked_.sets = file_sets(); }
                int output = -1; // of the first slice
                each_base_nal(i, [&](Piece nal, int type) {
                    if (type >= kVps && type <= kPps) take_set(nal, type, walked_.sets);
                    h265::SliceHeader h;
                    if (output < 0 && h265::is_slice(type) &&
                        h265::parse_slice_header(nal.data, nal.size, walked_.sets, nullptr, h) == Parse::ok) output = h.output;
                });
                walked_.hidden.push_back(output == 0);
            }
        }
        return walked_.hidden[index - walked_.from];
    }

    bool read(std::uint32_t index, Access &out) override
    {
        // An end of sequence counts even if nothing else in its sample was used.
        if (index != index_ && !begun_ && (ends_before_ || ends_after_)) dpb_.end_of_sequence();
        index_ = index;
        begun_ = false;
        pieces_.clear();
        slices_.clear();
        ends_before_ = ends_after_ = false;
        each_base_nal(index, [&](Piece nal, int type) {
            if (type >= kVps && type <= kPps && pieces_.empty()) take_set(nal, type, sets_);
            if (type == kEndOfSequence || type == kEndOfBitstream) (pieces_.empty() ? ends_before_ : ends_after_) = true;
            if (!h265::is_slice(type)) return;
            h265::SliceHeader h;
            const h265::SliceHeader *previous = slices_.empty() ? nullptr : &slices_.back();
            // A slice that makes no sense is left out; the VPU then reports the hole.
            if (h265::parse_slice_header(nal.data, nal.size, sets_, previous, h) != Parse::ok) return;
            if (h.first_in_picture != slices_.empty()) return; // a second picture in one sample, or the first slice is lost
            if (previous && (h.pps_id != previous->pps_id || h.nal_type != previous->nal_type || h.poc_lsb != previous->poc_lsb)) return;
            // Tiles come one after another, so that addresses may fall between slices.
            if (previous && (h.address == previous->address || (h.address < previous->address && !sets_.pps.at(h.pps_id).tiles))) return;
            // Seen on the RK3128: without tiles or wavefronts it trips over these. No encoder is known to write them.
            const auto &pps = sets_.pps.at(h.pps_id);
            if (h.extended && !pps.tiles && !pps.wavefront) throw Failure{Status::unsupported, "slice header extensions are not supported"};
            if (slices_.size() == kMaxSlices) throw Failure{Status::unsupported, "too many slices in a picture"};
            slices_.push_back(std::move(h));
            pieces_.push_back(nal);
        });
        if (pieces_.empty()) return false;
        const h265::SliceHeader &h = slices_[0];
        std::array<int, 20> columns;
        std::array<int, 22> rows;
        if (!h265::tile_sizes(sps(), pps(), columns, rows)) return false;
        out = {};
        for (const auto &p : pieces_) out.bytes += p.size + 3;
        out.shape = shape(sps());
        out.entry = h265::is_irap(h.nal_type);
        // A sub-layer non-reference picture still serves the sub-layers above its own.
        out.reference = !h265::is_sub_layer_non_reference(h.nal_type) || h.temporal_id + 1 < sps().sub_layers;
        out.output = h.output;
        out.undecodable = !ends_before_ && dpb_.undecodable(h);
        return true;
    }

    Place begin(std::uint64_t &) override
    {
        begun_ = true;
        if (ends_before_) dpb_.end_of_sequence();
        picture_ = dpb_.begin(sps(), slices_[0]);
        return {picture_.poc, picture_.starts_sequence};
    }
    bool submit(Device &device, std::uint64_t id, int buffer, std::vector<std::shared_ptr<const void>> &used,
                std::string &why) override
    {
        for (const auto &r : picture_.references) if (r.hold) used.push_back(r.hold);
        h265::Job job;
        job.id = id;
        job.buffer = buffer;
        job.sps = &sps();
        job.pps = &pps();
        job.picture = &picture_;
        job.slices = &slices_;
        job.pieces = &pieces_;
        return device.submit(job, why);
    }
    bool finish(std::uint64_t id, std::shared_ptr<const void> hold, Place &) override
    {
        dpb_.finish(picture_, id, std::move(hold));
        if (ends_after_) dpb_.end_of_sequence();
        return false;
    }
    void kept(std::vector<std::shared_ptr<const void>> &out) const override
    {
        for (const auto &r : dpb_.references()) out.push_back(r.hold);
    }

private:
    const h265::Sps &sps() const { return sets_.sps.at(slices_[0].sps_id); }
    const h265::Pps &pps() const { return sets_.pps.at(slices_[0].pps_id); }
    // f(nal, type) for the NAL units of the base layer.
    template <class F> void each_base_nal(std::uint32_t index, F f) const
    {
        each_nal(index, [&](Piece nal) { if (h265::layer_id(nal.data, nal.size) == 0) f(nal, h265::nal_type(nal.data)); });
    }
    static Shape shape(const h265::Sps &s)
    {
        Shape out;
        out.width = s.width; out.height = s.height;
        out.crop_x = s.crop_x; out.crop_y = s.crop_y;
        out.crop_width = s.crop_width; out.crop_height = s.crop_height;
        out.references = s.max_dec_pic_buffering - 1;
        out.dpb = s.max_dec_pic_buffering;
        out.reorders = s.num_reorder != 0;
        out.delay = s.num_reorder;
        out.colour_present = s.colour_present;
        out.full_range = s.full_range;
        out.colour[0] = s.colour_primaries; out.colour[1] = s.transfer_characteristics; out.colour[2] = s.matrix_coefficients;
        return out;
    }
    static void take_set(Piece nal, int type, h265::ParameterSets &sets)
    {
        if (type == kVps) {
            h265::Vps v;
            if (h265::parse_vps(nal.data, nal.size, v) == Parse::ok) sets.vps[v.id] = v;
        } else if (type == kSps) {
            h265::Sps s;
            const Parse r = h265::parse_sps(nal.data, nal.size, s);
            refuse(r, "only 8-bit 4:2:0 H.265 up to 1920x1088 (Main)");
            if (r == Parse::ok) sets.sps[s.id] = std::move(s);
        } else {
            h265::Pps p;
            const Parse r = h265::parse_pps(nal.data, nal.size, p);
            refuse(r, "H.265 range or screen content extensions are not supported");
            if (r == Parse::ok) sets.pps[p.id] = std::move(p);
        }
    }
    h265::ParameterSets file_sets() const
    {
        h265::ParameterSets sets;
        for (const auto *group : {&video_.vps, &video_.sps, &video_.pps})
            for (const auto &s : *group)
                if (h265::layer_id(s.data(), s.size()) == 0) take_set({s.data(), s.size()}, h265::nal_type(s.data()), sets);
        return sets;
    }

    h265::ParameterSets sets_;
    h265::Dpb dpb_;
    std::vector<Piece> pieces_;
    std::vector<h265::SliceHeader> slices_;
    bool ends_before_ = false, ends_after_ = false; // the sequence, at this sample
    std::uint32_t index_ = 0; // the sample read last
    bool begun_ = true;       // begin() was called for it
    struct Walked { std::uint32_t from = 0; std::vector<bool> hidden; h265::ParameterSets sets; };
    mutable Walked walked_; // hidden(): samples from "from" on
    h265::CurrentPicture picture_;
};
} // namespace

std::unique_ptr<Codec> make_h265(const Mp4Video &video) { return std::make_unique<H265>(video); }

} // namespace fdtp::video
