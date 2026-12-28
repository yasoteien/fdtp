// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// The one H.264 or H.265 track of an MP4/MOV held in memory. No I/O, no exceptions for bad input:
// every read is bounds-checked, and whatever does not add up makes open_mp4 return false.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fdtp::video {

struct Mp4Sample {
    std::size_t offset = 0;  // from the start of the file; offset + size is always inside it
    std::uint32_t size = 0;
    double pts = 0;          // seconds; the first picture shown is 0
    bool sync = false;
    bool shown = true;       // false: outside the edit list, decode only
};

enum class VideoCodec { h264, h265 };

struct Mp4Video {
    VideoCodec codec = VideoCodec::h264;
    const std::uint8_t *data = nullptr; // the caller's bytes; they must outlive this
    std::size_t size = 0;
    int nal_length_size = 4;
    std::vector<std::vector<std::uint8_t>> vps, sps, pps; // whole NAL units, header included; vps: H.265 only
    std::vector<Mp4Sample> samples;     // decode order
    double duration = 0;                // seconds, end of the last picture shown
    bool has_ctts = false;              // false: the file gives decode times only
    // 'colr' box, for streams whose VUI says nothing. 2 = unspecified.
    int colour_primaries = 2, transfer_characteristics = 2, matrix_coefficients = 2;
    bool full_range = false;
    int rotation = 0;                   // degrees clockwise to turn the pictures by: 0, 90, 180, 270 ('tkhd')
    bool has_sound = false;             // the file has a sound track too
};

// Fragmented (moof), encrypted and multi-description tracks are refused.
// A file cut short keeps the samples that are still complete.
bool open_mp4(const std::uint8_t *data, std::size_t size, Mp4Video &out, std::string *why = nullptr);

} // namespace fdtp::video
