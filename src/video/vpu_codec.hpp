// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// What VpuDecoder has to know about a codec. Internal to VpuDecoder.
#include "mp4_demux.hpp"
#include "vpu_decoder.hpp"
#include "vpu_device.hpp"

namespace fdtp::video {

struct Failure { Status status; std::string text; };

// The part of an SPS that is the same for all codecs.
struct Shape {
    int width = 0, height = 0;
    int crop_x = 0, crop_y = 0, crop_width = 0, crop_height = 0;
    int references = 0;    // pictures kept for reference, at most
    int dpb = 1;           // pictures the stream may keep, waiting ones included
    bool reorders = false; // display order may differ from decoding order
    int delay = 0;         // if so: pictures that can wait for an earlier one
    bool colour_present = false, full_range = false;
    int colour[3]{2, 2, 2};
};

// Reads samples in decoding order and keeps the references. Throws Failure.
class Codec {
public:
    explicit Codec(const Mp4Video &video) : video_(video) {}
    virtual ~Codec() = default;
    Codec(const Codec &) = delete;
    Codec &operator=(const Codec &) = delete;

    virtual Shape first() = 0;   // judged by the first sample
    virtual void restart() = 0;  // forget all pictures and take the file's parameter sets again
    // Can everything shown after this sample be decoded from it on? (Before it: see undecodable.)
    virtual bool closed_start(std::uint32_t index) const = 0;
    // Can decoding begin at this sync sample and be right by the time want is reached?
    virtual bool heals(std::uint32_t from, std::uint32_t want, bool by_poc) const = 0;
    virtual bool hidden(std::uint32_t) const { return false; } // the stream says not to show it

    struct Access {
        Shape shape;
        std::size_t bytes = 0;    // of the input for the VPU
        bool entry = false;       // a new sequence, and maybe a new shape, can begin here
        bool reference = false;   // later pictures may need it
        bool output = true;       // to be shown
        bool undecodable = false; // refers to pictures before the start; leave it out
    };
    // Reads a sample; it can be read again. False: nothing in it that could be decoded.
    virtual bool read(std::uint32_t index, Access &out) = 0;

    struct Place { std::int32_t poc = 0; bool starts_sequence = false; };
    // The rest is for the sample read last, in this order; submit() only if it is to be decoded.
    virtual Place begin(std::uint64_t &next_id) = 0;
    // used: gets the buffers the VPU will read.
    virtual bool submit(Device &device, std::uint64_t id, int buffer, std::vector<std::shared_ptr<const void>> &used,
                        std::string &why) = 0;
    // True: the picture counts as a new sequence from here on, with the count in place.
    virtual bool finish(std::uint64_t id, std::shared_ptr<const void> hold, Place &place) = 0;
    virtual void kept(std::vector<std::shared_ptr<const void>> &out) const = 0; // buffers of the references

protected:
    template <class F> void each_nal(std::uint32_t index, F f) const
    {
        const Mp4Sample &s = video_.samples[index];
        const std::uint8_t *p = video_.data + s.offset;
        std::size_t left = s.size;
        const auto head = std::size_t(video_.nal_length_size);
        while (left > head) {
            std::size_t n = 0;
            for (std::size_t i = 0; i < head; ++i) n = n << 8 | p[i];
            p += head;
            left -= head;
            if (n > left) n = left; // cut short: the VPU gets what is there
            if (n) f(Piece{p, n});
            p += n;
            left -= n;
        }
    }
    static void refuse(Parse r, const char *what)
    {
        if (r == Parse::unsupported) throw Failure{Status::unsupported, what};
    }
    const Mp4Video &video_;
};

std::unique_ptr<Codec> make_h264(const Mp4Video &video);
std::unique_ptr<Codec> make_h265(const Mp4Video &video);

} // namespace fdtp::video
