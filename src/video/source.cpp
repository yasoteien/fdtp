// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "source.hpp"
#include "../video_exit.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <limits>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace fdtp::video {

File::~File()
{
    if (data_) munmap(const_cast<std::uint8_t *>(data_), size_);
    if (fd_ >= 0) ::close(fd_);
}

int File::open(const char *path)
{
    fd_ = ::open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK); // never waits for a FIFO
    struct stat st;
    if (fd_ < 0 || fstat(fd_, &st) || !S_ISREG(st.st_mode)) return VIDEO_UNREADABLE;
    if (st.st_size <= 0) return VIDEO_BROKEN;
    if (std::uint64_t(st.st_size) > std::uint64_t(std::numeric_limits<std::ptrdiff_t>::max())) return VIDEO_LARGE;
    size_ = std::size_t(st.st_size);
    void *p = mmap(nullptr, size_, PROT_READ, MAP_SHARED, fd_, 0);
    if (p == MAP_FAILED) return errno == ENOMEM || errno == EOVERFLOW ? VIDEO_LARGE : VIDEO_UNREADABLE;
    data_ = static_cast<const std::uint8_t *>(p);
    return VIDEO_OK;
}

int exit_code(Status status, const std::string &why)
{
    if (status == Status::unsupported) return VIDEO_FORMAT;
    if (why.find("hardware decoder") != std::string::npos || why.find("/dev/video") == 0 || why.find("no media device") == 0 ||
        why.find("no request support") == 0) return VIDEO_NO_DECODER;
    if (why.find("not enough memory") == 0 || why.find("REQBUFS") == 0) return VIDEO_MEMORY;
    return VIDEO_STOPPED;
}

int examine(const File &file, Mp4Video &video, int &width, int &height, std::string &why)
{
    if (!open_mp4(file.data(), file.size(), video, &why)) {
        if (why == "no video track") return VIDEO_NO_PICTURE;
        if (why == "fragmented MP4") return VIDEO_FRAGMENTED;
        if (why == "the video is neither H.264 nor H.265" || why == "more than one sample description") return VIDEO_FORMAT;
        return VIDEO_BROKEN;
    }
    VpuDecoder decoder;
    Options o;
    o.check_only = true;
    if (decoder.open(video, o)) {
        width = decoder.width();
        height = decoder.height();
        // PQ and HLG: light meant for another kind of screen, which would look washed out.
        if (decoder.transfer() == 16 || decoder.transfer() == 18) { why = "HDR"; return VIDEO_FORMAT; }
        return VIDEO_OK;
    }
    why = decoder.error();
    return exit_code(decoder.status(), why);
}

Source::~Source() { stop(); }

int Source::start(const File &file, const Mp4Video &video, int held, Turn turn, std::function<void()> notify, std::string &why)
{
    file_ = &file;
    samples_ = video.samples;
    turn_ = std::move(turn);
    notify_ = std::move(notify);
    // The memory is limited (64 or 96 MB contiguous for everybody): fewer pictures rather than none.
    int code = VIDEO_MEMORY;
    for (; held >= 3; --held) {
        Options o;
        o.held = held;
        o.whole = true;
        o.map = bool(turn_);
        if (decoder_.open(video, o)) { code = VIDEO_OK; break; }
        why = decoder_.error();
        code = exit_code(decoder_.status(), why);
        if (code != VIDEO_MEMORY) return code;
    }
    if (code != VIDEO_OK) return code;
    ahead_ = held - 2; // one on the screen, one on its way there
    buffers_ = decoder_.buffers();
    reading_ = std::thread([this] {
        try { read_ahead(); } catch (const std::exception &) {} // the video goes on without
        filled();
    });
    decoding_ = std::thread([this] {
        try { decode(); }
        catch (const std::exception &e) {
            { std::lock_guard<std::mutex> lock(mutex_); failed_ = true; error_ = e.what(); }
            notify_();
        }
    });
    return VIDEO_OK;
}

void Source::stop()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        quit_ = true;
        queue_.clear();
    }
    wake_.notify_all();
    if (decoding_.joinable()) decoding_.join();
    if (reading_.joinable()) reading_.join();
}

void Source::seek(double seconds)
{
    std::deque<Item> old; // let go after the lock
    {
        std::lock_guard<std::mutex> lock(mutex_);
        seek_to_ = seconds;
        seeking_ = true;
        ++seek_;
        ended_ = false;
        old.swap(queue_);
    }
    position_ = seconds;
    wake_.notify_all();
}

Source::View Source::pictures()
{
    std::unique_lock<std::mutex> lock(mutex_);
    return {std::move(lock), queue_, ended_, failed_, seek_};
}
void Source::taken() { wake_.notify_all(); }
std::string Source::error() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return error_;
}

// The first seconds are in memory (or cannot be).
void Source::filled()
{
    { std::lock_guard<std::mutex> lock(mutex_); filled_ = true; }
    wake_.notify_all();
}

void Source::decode()
{
    std::uint64_t answering = 0;
    {   // While somebody writes to the card a read can take seconds: not started with nothing in hand.
        std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait_for(lock, std::chrono::seconds(5), [&] { return quit_ || filled_; });
    }
    for (;;) {
        double to = 0;
        bool seek = false;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [&] { return quit_ || (!failed_ && (seeking_ || (!ended_ && int(queue_.size()) < ahead_))); });
            if (quit_) return;
            if (seeking_) { seek = true; to = seek_to_; answering = seek_; seeking_ = false; }
        }
        bool failed = seek && !decoder_.seek(to);
        std::optional<Picture> picture;
        if (!failed) picture = decoder_.next();
        const Status status = decoder_.status();
        failed = failed || status == Status::failed || status == Status::unsupported;
        if (picture) {
            ++decoded_;
            position_ = picture->pts;
            if (turn_ && !turn_(*picture)) continue;
        }
        {
            std::unique_lock<std::mutex> lock(mutex_);
            if (failed) { failed_ = true; error_ = decoder_.error(); }
            else if (seeking_ || quit_) continue; // not from there any more
            else if (picture) queue_.push_back({std::move(*picture), answering});
            else if (status == Status::end) ended_ = true;
            else {
                // Every spare picture is still on its way to the screen.
                wake_.wait_for(lock, std::chrono::milliseconds(5));
                continue;
            }
        }
        notify_();
    }
}

// The card can stop for most of a second: what the decoder needs in the next seconds is brought into
// the page cache beforehand. Reading, unlike touching the mapping, cannot end the program (SIGBUS).
void Source::read_ahead()
{
    constexpr double kSeconds = 12, kRefill = 9; // again when less than kRefill are there
    constexpr double kFirst = 4;                // the video starts when these are there
    constexpr std::size_t kMost = 24u << 20;
    std::vector<char> scratch(256u << 10);
    std::size_t next = 0;    // sample
    double last = 0;
    bool first = true;
    for (;;) {
        const double at = position_;
        if (at < last || at > last + kSeconds) { // a jump: from the sample there on
            next = 0;
            while (next < samples_.size() && samples_[next].pts < at) ++next;
            while (next > 0 && !samples_[next < samples_.size() ? next : next - 1].sync) --next;
        }
        last = at;
        std::size_t bytes = 0;
        bool again = false;
        const bool refill = next < samples_.size() && samples_[next].pts < at + kRefill;
        if (refill) {
            // All of it asked for at once: while somebody writes to the card, each request waits its turn.
            std::size_t from = samples_[next].offset, to = from;
            for (std::size_t i = next; i < samples_.size() && samples_[i].pts < at + kSeconds; ++i) {
                const std::size_t begin = samples_[i].offset, end = begin + samples_[i].size;
                if (end > from + kMost || begin < from) break;
                to = std::max(to, end);
            }
            if (to > from) posix_fadvise(file_->fd(), off_t(from), off_t(to - from), POSIX_FADV_WILLNEED);
        }
        while (refill && next < samples_.size() && samples_[next].pts < at + kSeconds && bytes < kMost && !again) {
            std::size_t from = samples_[next].offset, left = samples_[next].size;
            bytes += left;
            while (left) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    if (quit_) return;
                }
                const ssize_t n = pread(file_->fd(), scratch.data(), std::min(left, scratch.size()), off_t(from));
                if (n <= 0) break;
                from += std::size_t(n);
                left -= std::size_t(n);
            }
            ++next;
            if (first && next < samples_.size() && samples_[next].pts >= kFirst) { first = false; filled(); }
            again = position_ < last || position_ > last + kSeconds;
        }
        if (first) { first = false; filled(); }
        std::unique_lock<std::mutex> lock(mutex_);
        if (wake_.wait_for(lock, std::chrono::milliseconds(again ? 0 : 100), [&] { return quit_; })) return;
    }
}

} // namespace fdtp::video
