// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// H.264 and H.265 in MP4, decoded by the RK3128's VPU and its HEVC block into dma-bufs, in display order.
// No FFmpeg, no GStreamer. Nothing here throws; failures are a status and a text.
#include "mp4_demux.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace fdtp::video {

// NV12 in one dma-buf. Copies share the buffer, and the decoder leaves it alone until the
// last copy is gone; that may happen on any thread, also after the decoder itself is gone.
// Do not write to it: later pictures may still be predicted from it.
struct Picture {
    int fd = -1;               // owned by the buffer; dup() to keep it longer
    std::uint64_t buffer_id = 0; // same buffer = same number, e.g. to reuse a DRM framebuffer
    int width = 0, height = 0; // size of the buffer's planes (multiples of 16)
    int stride = 0;            // of both planes
    std::size_t cbcr_offset = 0;
    int crop_x = 0, crop_y = 0, crop_width = 0, crop_height = 0; // the part to show; even numbers
    double pts = 0;            // seconds from the first picture
    int colour_primaries = 2, transfer_characteristics = 2, matrix_coefficients = 2; // ISO 23091-2, 2 = not said
    bool full_range = false;
    bool corrupt = false;      // the VPU reported an error in this picture
    const std::uint8_t *cpu = nullptr; // with Options::map; uncached, slow to read
    std::shared_ptr<const void> hold;
};

// Devices with their buffers, kept from one stream for the next, for streams of the same codec
// and size: getting contiguous memory can take long while the SD card is written to.
class Shelf {
public:
    Shelf();
    ~Shelf();
    Shelf(const Shelf &) = delete;
    Shelf &operator=(const Shelf &) = delete;
    struct Impl;
    const std::unique_ptr<Impl> impl; // for the decoder
};

struct Options {
    int held = 3;         // pictures the caller will keep at the same time
    bool whole = false;   // open() fails rather than work with fewer pictures than held
    int timeout_ms = 500; // for the VPU, and for the caller to give a picture back
    bool map = false;     // fill Picture::cpu
    std::shared_ptr<Shelf> shelf; // where the device comes from and goes to; null: none
    bool spare = false;   // with a shelf: get a second device ready there, for the next stream
    bool check_only = false; // open() only judges the stream and looks for the VPU; no buffers, no next()
};

enum class Status {
    ok,
    end,         // no more pictures; seek() starts again
    busy,        // the caller holds every spare picture; let one go and call again
    unsupported, // not a stream this decoder takes
    failed,      // no VPU, or it stopped working; only open() helps
};

// One thread at a time, except for Picture (above).
class VpuDecoder {
public:
    VpuDecoder();
    ~VpuDecoder();
    VpuDecoder(const VpuDecoder &) = delete;
    VpuDecoder &operator=(const VpuDecoder &) = delete;

    // video.data must stay valid until the next open() or the end of the decoder.
    bool open(Mp4Video video, const Options &options = {});
    // The next picture will be the last one at or before this time (the first one if none is).
    bool seek(double seconds);
    std::optional<Picture> next();

    Status status() const;             // of the last call
    const std::string &error() const;  // for unsupported and failed
    double duration() const;
    bool full_range() const;           // also after check_only
    int width() const, height() const; // of the pictures to show, as the file's first one says; also after check_only
    int transfer() const;              // transfer_characteristics, likewise
    int buffers() const;               // picture buffers allocated
    std::size_t buffer_size() const;   // bytes each
    int skipped() const;               // samples left out because they made no sense
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fdtp::video
