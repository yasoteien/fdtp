// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
// A video file and its pictures: the file mapped into memory, read ahead by one thread, decoded by
// another into a short queue. The player (player.cpp) takes the pictures out at their times.
#include "vpu_decoder.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fdtp::video {

class File {
public:
    File() = default;
    ~File();
    File(const File &) = delete;
    File &operator=(const File &) = delete;
    int open(const char *path); // a VIDEO_ code (video_exit.h)
    const std::uint8_t *data() const { return data_; }
    std::size_t size() const { return size_; }
    int fd() const { return fd_; }
private:
    int fd_ = -1;
    const std::uint8_t *data_ = nullptr;
    std::size_t size_ = 0;
};

// Judges the file: the demuxer, and what the decoder would say about it. A VIDEO_ code; the size of the pictures.
int examine(const File &file, Mp4Video &video, int &width, int &height, std::string &why);
int exit_code(Status status, const std::string &why);

struct Item {
    Picture picture;
    std::uint64_t seek = 0; // the number of the seek() it answers; 0: from the beginning
};

class Source {
public:
    // turn: called on the decoding thread with every picture; may replace it by another. False: leave it out.
    using Turn = std::function<bool(Picture &)>;
    ~Source();
    int start(const File &file, const Mp4Video &video, int held, Turn turn, std::function<void()> notify, std::string &why);
    void stop();
    void seek(double seconds); // the queue is empty from now on, until pictures from there arrive
    // The rest under the lock of pictures().
    struct View {
        std::unique_lock<std::mutex> lock;
        std::deque<Item> &queue;
        bool ended, failed;
        std::uint64_t seek;
    };
    View pictures();
    void taken();              // there is room in the queue again
    std::string error() const; // after failed
    std::uint64_t decoded() const { return decoded_; }
    int buffers() const { return buffers_; }
private:
    void decode();
    void read_ahead();
    void filled();
    const File *file_ = nullptr;
    std::vector<Mp4Sample> samples_;
    VpuDecoder decoder_;
    Turn turn_;
    std::function<void()> notify_;
    int ahead_ = 3, buffers_ = 0;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Item> queue_;
    bool filled_ = false;
    bool quit_ = false, ended_ = false, failed_ = false, seeking_ = false;
    double seek_to_ = 0;
    std::uint64_t seek_ = 0;
    std::string error_;
    std::atomic<std::uint64_t> decoded_{0};
    std::atomic<double> position_{0};
    std::thread decoding_, reading_;
};

} // namespace fdtp::video
