// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// The V4L2 stateless decoders (hantro for H.264, rkvdec for H.265) and their buffers. Internal to VpuDecoder;
// the host tests link a stand-in for vpu_device.cpp.
#include "h264_dpb.hpp"
#include "h265_dpb.hpp"
#include "mp4_demux.hpp"
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace fdtp::video {

struct Layout {
    int width = 0, height = 0, stride = 0; // NV12, one plane
    std::size_t cbcr_offset = 0, size = 0;
};

// The decoded-picture buffers. They live as long as somebody holds one, even after the
// device is closed.
class BufferPool : public std::enable_shared_from_this<BufferPool> {
public:
    struct Buffer { int fd = -1; void *map = nullptr; };
    ~BufferPool();
    // A free buffer, given back when the last copy of the pointer goes (on any thread).
    // Null when none became free within timeout_ms.
    std::shared_ptr<const int> take(int timeout_ms);
    // No more pictures: free buffers go now, the others when they come back.
    void retire();
    const Buffer &operator[](int i) const { return buffers[std::size_t(i)]; }
    std::vector<Buffer> buffers; // filled by the device before first use
    std::size_t size = 0;
    std::uint32_t serial = 0;    // differs between pools of one process
private:
    std::mutex mutex_;
    std::condition_variable freed_;
    std::vector<bool> used_;
    bool retired_ = false;
    void drop(Buffer &b);
};

struct Piece { const std::uint8_t *data; std::size_t size; }; // a NAL unit

struct Job {
    std::uint64_t id = 0;   // the picture's number, by which later pictures refer to it
    int buffer = 0;
    const Sps *sps = nullptr;
    const Pps *pps = nullptr;
    const SliceHeader *slice = nullptr; // the first one
    bool has_p = false, has_b = false;
    CurrentPicture picture;
    const std::vector<Reference> *references = nullptr;
    const std::vector<Piece> *pieces = nullptr;
};

namespace h265 {
struct Job {
    std::uint64_t id = 0;
    int buffer = 0;
    const Sps *sps = nullptr;
    const Pps *pps = nullptr;
    const CurrentPicture *picture = nullptr;
    const std::vector<SliceHeader> *slices = nullptr; // one for each piece
    const std::vector<Piece> *pieces = nullptr;
};
} // namespace h265

class Device {
public:
    Device();
    ~Device();
    Device(Device &&) noexcept;
    Device &operator=(Device &&) noexcept;
    bool open(VideoCodec codec, std::string &why);
    bool accepts(int width, int height, std::string &why); // the size; allocates nothing
    // Sets the size and allocates; buffers may come back smaller than want, never below need.
    bool configure(int width, int height, std::size_t max_bitstream, int inputs, int need, int want, bool map,
                   std::string &why);
    // Configured already, idle, and good for this: it can go on with another stream.
    bool fits(int width, int height, std::size_t max_bitstream, int inputs, int need, bool map) const;
    std::uint64_t next_id = 1; // for the next stream's pictures; numbers are never used twice on a device
    const Layout &layout() const;
    const std::shared_ptr<BufferPool> &pool() const;
    bool submit(const Job &job, std::string &why); // at most "inputs" jobs at a time
    bool submit(const h265::Job &job, std::string &why);
    // The oldest job's end. False: timeout or device error; the device is then unusable.
    bool wait(int &buffer, bool &corrupt, int timeout_ms, std::string &why);
    void close();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fdtp::video
