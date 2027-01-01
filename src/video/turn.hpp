// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// Turns and shrinks an NV12 picture by the CPU, for videos with a rotation mark: the display controller
// scales but does not turn. The source is uncached memory, slow to read (some 50 MB/s for one core, but
// each core gets as much): whole rows, and only as many as are needed, are copied out first, by several
// threads at a time.
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace fdtp::video {

struct TurnSource {
    const std::uint8_t *y, *cbcr; // the first pixel to show
    std::size_t stride;           // of both
    int width, height;            // even
};
struct TurnTarget {
    std::uint8_t *y, *cbcr;
    std::size_t stride_y, stride_cbcr;
    int width, height;            // even, as seen (after the turn)
};

class Turner {
public:
    explicit Turner(int helpers = 3); // threads beside the caller's
    ~Turner();
    Turner(const Turner &) = delete;
    Turner &operator=(const Turner &) = delete;
    void turn(const TurnSource &from, const TurnTarget &to, int degrees); // 90, 180, 270 clockwise
private:
    struct Rows { std::vector<std::uint8_t> bytes; std::vector<std::uint16_t> sums; };
    void work(std::unique_lock<std::mutex> &lock, Rows &rows);
    void lines(const TurnSource &from, const TurnTarget &to, int degrees, bool chroma, int first, int end, Rows &rows);
    static constexpr int kParts = 16; // of each plane

    std::vector<std::uint8_t> out_[2]; // the turned planes, in cached memory
    std::mutex mutex_;
    std::condition_variable wake_, done_;
    TurnSource from_{};
    TurnTarget to_{};
    int degrees_ = 0, next_ = kParts * 2, left_ = 0; // no work yet
    bool quit_ = false;
    Rows own_;
    std::vector<std::thread> helpers_;
};

} // namespace fdtp::video
