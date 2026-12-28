// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "turn.hpp"

#include <algorithm>
#include <cstring>

namespace fdtp::video {

Turner::Turner(int helpers)
{
    for (int i = 0; i < helpers; ++i)
        helpers_.emplace_back([this] {
            Rows rows;
            std::unique_lock<std::mutex> lock(mutex_);
            while (!quit_) {
                if (next_ < kParts * 2) work(lock, rows);
                else wake_.wait(lock);
            }
        });
}

Turner::~Turner()
{
    { std::lock_guard<std::mutex> lock(mutex_); quit_ = true; }
    wake_.notify_all();
    for (auto &t : helpers_) t.join();
}

void Turner::turn(const TurnSource &from, const TurnTarget &to, int degrees)
{
    for (int c = 0; c < 2; ++c) out_[c].resize(std::size_t(to.width) * std::size_t(to.height) / (c ? 2 : 1));
    std::unique_lock<std::mutex> lock(mutex_);
    from_ = from;
    to_ = to;
    degrees_ = degrees;
    next_ = 0;
    left_ = kParts * 2;
    wake_.notify_all();
    while (next_ < kParts * 2) work(lock, own_);
    done_.wait(lock, [&] { return left_ == 0; });
    lock.unlock();
    // Writing to uncached memory is fast.
    const std::size_t row = std::size_t(to.width);
    for (int y = 0; y < to.height; ++y) std::memcpy(to.y + std::size_t(y) * to.stride_y, out_[0].data() + std::size_t(y) * row, row);
    for (int y = 0; y < to.height / 2; ++y) std::memcpy(to.cbcr + std::size_t(y) * to.stride_cbcr, out_[1].data() + std::size_t(y) * row, row);
}

// Takes the next part; called and left with the lock held.
void Turner::work(std::unique_lock<std::mutex> &lock, Rows &rows)
{
    const int part = next_++;
    const bool chroma = part >= kParts;
    const int all = (degrees_ == 180 ? to_.height : to_.width) / (chroma ? 2 : 1), k = part % kParts;
    lock.unlock();
    lines(from_, to_, degrees_, chroma, all * k / kParts, all * (k + 1) / kParts, rows);
    lock.lock();
    if (--left_ == 0) done_.notify_all();
}

// Lines first..end-1 of a plane. A line is a row of the source that becomes a row of the target, or a column
// of it for 90 and 270 degrees; where the picture shrinks to less than 2/5 it is the mean of two rows. Every
// pixel is the mean of two neighbours along the row.
void Turner::lines(const TurnSource &from, const TurnTarget &to, int degrees, bool chroma, int first, int end, Rows &rows)
{
    const int bytes = chroma ? 2 : 1;
    const std::uint8_t *const source = chroma ? from.cbcr : from.y;
    const int w = from.width / bytes, h = from.height / bytes, tw = to.width / bytes, th = to.height / bytes;
    const bool side = degrees != 180;
    const int all = side ? tw : th, along = side ? th : tw;
    const std::size_t row = std::size_t(w) * std::size_t(bytes);
    const bool two = h * 2 >= all * 5;
    rows.bytes.resize(row * 2);
    rows.sums.resize(row);
    const std::uint8_t *const a = rows.bytes.data(), *const b = two ? a + row : a;
    const std::ptrdiff_t pitch = std::ptrdiff_t(tw) * bytes;
    const std::uint32_t skip = std::uint32_t((std::uint64_t(w) << 16) / std::uint32_t(along)); // 16.16
    const std::size_t half = std::size_t(std::max<std::uint32_t>(1, skip >> 17));
    for (int i = first; i < end; ++i) {
        const int y0 = int(std::int64_t(i) * h / all), y1 = int(std::int64_t(i + 1) * h / all);
        std::memcpy(rows.bytes.data(), source + std::size_t(y0) * from.stride, row);
        if (two) std::memcpy(rows.bytes.data() + row, source + std::size_t(std::min(y0 + std::max(1, (y1 - y0) / 2), h - 1)) * from.stride, row);
        std::uint16_t *const sums = rows.sums.data();
        for (std::size_t k = 0; k < row; ++k) sums[k] = std::uint16_t(a[k] + b[k]);
        // Where line i goes, and the way along it.
        std::uint8_t *p = out_[chroma].data();
        std::ptrdiff_t step = 0;
        if (degrees == 90) { p += std::ptrdiff_t(tw - 1 - i) * bytes; step = pitch; }
        else if (degrees == 270) { p += std::ptrdiff_t(i) * bytes + std::ptrdiff_t(th - 1) * pitch; step = -pitch; }
        else { p += std::ptrdiff_t(th - 1 - i) * pitch + std::ptrdiff_t(tw - 1) * bytes; step = -bytes; }
        std::uint64_t at = 0;
        for (int k = 0; k < along; ++k, at += skip) {
            const std::size_t x = std::size_t(at >> 16), x2 = std::min(x + half, std::size_t(w) - 1);
            if (bytes == 1) *p = std::uint8_t((sums[x] + sums[x2] + 2) >> 2);
            else {
                p[0] = std::uint8_t((sums[x * 2] + sums[x2 * 2] + 2) >> 2);
                p[1] = std::uint8_t((sums[x * 2 + 1] + sums[x2 * 2 + 1] + 2) >> 2);
            }
            if (k + 1 < along) p += step;
        }
    }
}

} // namespace fdtp::video
