// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "vpu_device.hpp"

#include <chrono>
#include <sys/mman.h>
#include <unistd.h>

namespace fdtp::video {

void BufferPool::drop(Buffer &b)
{
    if (b.map) munmap(b.map, size);
    if (b.fd >= 0) ::close(b.fd);
    b = {};
}

BufferPool::~BufferPool()
{
    for (auto &b : buffers) drop(b);
}

void BufferPool::retire()
{
    std::lock_guard<std::mutex> lock(mutex_);
    retired_ = true;
    used_.resize(buffers.size());
    for (std::size_t i = 0; i < buffers.size(); ++i) if (!used_[i]) drop(buffers[i]);
}

std::shared_ptr<const int> BufferPool::take(int timeout_ms)
{
    struct Lease {
        std::shared_ptr<BufferPool> pool;
        int index = -1;
        ~Lease()
        {
            if (index < 0) return;
            {
                std::lock_guard<std::mutex> lock(pool->mutex_);
                pool->used_[std::size_t(index)] = false;
                if (pool->retired_) pool->drop(pool->buffers[std::size_t(index)]);
            }
            pool->freed_.notify_all();
        }
    };
    // Made before the mutex is taken: its end takes the mutex too.
    const auto lease = std::make_shared<Lease>();
    lease->pool = shared_from_this();
    std::unique_lock<std::mutex> lock(mutex_);
    if (retired_) return {};
    used_.resize(buffers.size());
    std::size_t i = 0;
    const auto found = [&] {
        for (i = 0; i < used_.size() && used_[i]; ++i) {}
        return i < used_.size();
    };
    if (!found() && (timeout_ms <= 0 || !freed_.wait_for(lock, std::chrono::milliseconds(timeout_ms), found))) return {};
    used_[i] = true;
    lease->index = int(i);
    return std::shared_ptr<const int>(lease, &lease->index);
}

} // namespace fdtp::video
