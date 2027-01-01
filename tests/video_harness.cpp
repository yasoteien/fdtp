// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
// The video player's reading side without a VPU (tests/check_video.py, under ASan and UBSan, and TSan):
//   video-harness FILE...        for each file one line: exit code (video_exit.h), size, pictures, "why"
// The files are opened, demuxed, "decoded" by a stand-in for vpu_device.cpp that reads every byte it is
// given and builds the driver's controls, taken out of the queue, sought in, and turned.
#include "video/h265_controls.hpp"
#include "video/source.hpp"
#include "video/turn.hpp"
#include "video_exit.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>

[[noreturn]] static void die(int line)
{
    std::fprintf(stderr, "video-harness: line %d\n", line);
    std::abort();
}

namespace fdtp::video {
struct Device::Impl {
    Layout layout;
    std::shared_ptr<BufferPool> pool;
    std::deque<int> queue;
    std::size_t input = 0;
    std::uint32_t sum = 0;
    bool take(const std::vector<Piece> &pieces, int buffer, std::string &why)
    {
        std::size_t used = 0;
        for (const Piece &p : pieces) {
            used += p.size + 3;
            if (used > input) { why = "picture too large"; return false; }
            for (std::size_t i = 0; i < p.size; ++i) sum += p.data[i];
        }
        if (buffer < 0 || std::size_t(buffer) >= pool->buffers.size()) die(__LINE__);
        std::memset((*pool)[buffer].map, int(sum & 255), pool->size); // as the VPU writes it
        queue.push_back(buffer);
        return true;
    }
};
Device::Device() : impl_(std::make_unique<Impl>()) {}
Device::~Device() { if (impl_ && impl_->pool) impl_->pool->retire(); }
Device::Device(Device &&) noexcept = default;
Device &Device::operator=(Device &&o) noexcept
{
    if (impl_ && impl_->pool) impl_->pool->retire();
    impl_ = std::move(o.impl_);
    return *this;
}
void Device::close() { impl_ = std::make_unique<Impl>(); }
const Layout &Device::layout() const { return impl_->layout; }
const std::shared_ptr<BufferPool> &Device::pool() const { return impl_->pool; }
bool Device::open(VideoCodec, std::string &) { return true; }
bool Device::accepts(int, int, std::string &) { return true; }
bool Device::fits(int, int, std::size_t, int, int, bool) const { return false; }
bool Device::configure(int width, int height, std::size_t max_bitstream, int, int need, int want, bool, std::string &why)
{
    if (need > 32 || width <= 0 || height <= 0 || width > 1920 || height > 1920) { why = "size not supported by the VPU"; return false; }
    if (impl_->pool) impl_->pool->retire();
    impl_->queue.clear();
    const int stride = (width + 63) & ~63, rows = (height + 15) & ~15;
    impl_->layout = {stride, rows, stride, std::size_t(stride) * std::size_t(rows), std::size_t(stride) * std::size_t(rows) * 3 / 2};
    impl_->input = max_bitstream;
    static std::atomic<std::uint32_t> serial{0};
    auto pool = std::make_shared<BufferPool>();
    pool->size = impl_->layout.size;
    pool->serial = ++serial;
    for (int i = 0; i < want; ++i) {
        const int fd = memfd_create("picture", MFD_CLOEXEC);
        if (fd < 0 || ftruncate(fd, off_t(pool->size))) die(__LINE__);
        void *p = mmap(nullptr, pool->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p == MAP_FAILED) die(__LINE__);
        pool->buffers.push_back({fd, p});
    }
    impl_->pool = std::move(pool);
    return true;
}
bool Device::submit(const Job &job, std::string &why)
{
    ScalingLists lists;
    scaling_lists(*job.sps, *job.pps, lists);
    for (const Reference &r : *job.references) if (r.id == job.id) die(__LINE__);
    return impl_->take(*job.pieces, job.buffer, why);
}
bool Device::submit(const h265::Job &job, std::string &why)
{
    h265::Controls c(job);
    return impl_->take(*job.pieces, job.buffer, why);
}
bool Device::wait(int &buffer, bool &corrupt, int, std::string &why)
{
    if (impl_->queue.empty()) { why = "the VPU did not answer"; return false; }
    buffer = impl_->queue.front();
    impl_->queue.pop_front();
    corrupt = false;
    return true;
}
} // namespace fdtp::video

using namespace fdtp::video;

static int play(const char *path)
{
    File file;
    Mp4Video video;
    std::string why;
    int width = 0, height = 0, code = file.open(path), pictures = 0, seeks = 0;
    if (!code) code = examine(file, video, width, height, why);
    double last = -1;
    bool order = true;
    if (!code) {
        std::mutex mutex;
        std::condition_variable woken;
        std::uint64_t events = 0, seen = 0;
        Turner turner;
        std::vector<std::uint8_t> target(1024 * 600 * 2);
        Source source;
        code = source.start(file, video, 5, [&](Picture &p) {
            // Turned as the player does it, into a buffer of the display's size.
            if (!p.cpu || p.crop_width < 2 || p.crop_height < 2) die(__LINE__);
            const TurnSource from{p.cpu + std::size_t(p.crop_y) * std::size_t(p.stride) + p.crop_x,
                                  p.cpu + p.cbcr_offset + std::size_t(p.crop_y / 2) * std::size_t(p.stride) + p.crop_x,
                                  std::size_t(p.stride), p.crop_width, p.crop_height};
            static const int sizes[3][2] = {{336, 600}, {1024, 576}, {2, 600}};
            const int k = int(std::fmod(p.pts * 100, 3));
            const TurnTarget to{target.data(), target.data() + 1024 * 600, 1024, 1024, sizes[k][0], sizes[k][1]};
            turner.turn(from, to, k == 0 ? 90 : k == 1 ? 180 : 270);
            return true;
        }, [&] { { std::lock_guard<std::mutex> lock(mutex); ++events; } woken.notify_all(); }, why);
        std::uint64_t seek = 0;
        const double targets[] = {video.duration / 2, 0, video.duration, 1e9, -5, video.duration / 3};
        while (!code && pictures < 200) {
            Item item;
            bool got = false, over = false;
            {
                auto v = source.pictures();
                while (!v.queue.empty() && v.queue.front().seek != seek) v.queue.pop_front();
                if (!v.queue.empty()) { item = std::move(v.queue.front()); v.queue.pop_front(); got = true; }
                else if (v.failed) code = VIDEO_STOPPED;
                over = v.ended;
            }
            source.taken();
            if (code) { why = source.error(); break; }
            if (got) {
                ++pictures;
                if (item.picture.pts < last) order = false;
                last = item.picture.pts;
            }
            if ((got && pictures % 9 == 8) || (!got && over)) {
                if (seeks == 6) break;
                source.seek(targets[seeks++]);
                { auto v = source.pictures(); seek = v.seek; }
                last = -1;
                continue;
            }
            if (!got) {
                std::unique_lock<std::mutex> lock(mutex);
                woken.wait_for(lock, std::chrono::milliseconds(200), [&] { return events != seen; });
                seen = events;
            }
        }
        source.stop();
    }
    std::printf("%d %dx%d pictures=%d seeks=%d%s turn=%d sound=%d %s\n", code, width, height, pictures, seeks, order ? "" : " OUT-OF-ORDER",
                video.rotation, video.has_sound, why.c_str());
    std::fflush(stdout);
    return code;
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i) {
        alarm(60); // a file that takes for ever fails the test
        play(argv[i]);
    }
    return 0;
}
