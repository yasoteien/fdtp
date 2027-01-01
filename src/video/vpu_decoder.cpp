// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "vpu_decoder.hpp"
#include "vpu_codec.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <exception>
#include <limits>
#include <mutex>
#include <queue>

namespace fdtp::video {
namespace {
constexpr int kInputs = 2; // one job in the VPU, one waiting
constexpr std::size_t kShelfInput = 768 << 10; // on a shelf the input must do for the next stream too
constexpr int kShelfDevices = 2; // two streams overlap at a transition

// A decoded (or still decoding) picture that has not been given out yet.
struct Frame {
    std::uint64_t order = 0;  // display order
    double pts = 0;
    bool wanted = true;       // false: decoded only as a reference
    bool done = false, corrupt = false;
    std::shared_ptr<const int> buffer;
    std::shared_ptr<BufferPool> pool;
    Layout layout;
    int crop_x = 0, crop_y = 0, crop_width = 0, crop_height = 0;
    int colour[3]{2, 2, 2};
    bool full_range = false;
};
struct Running {
    std::shared_ptr<Frame> frame;
    // The VPU looks references up by number when the job starts, so none of their buffers
    // may be queued again before this job is over.
    std::vector<std::shared_ptr<const void>> references;
};
} // namespace

struct Shelf::Impl {
    struct Entry { VideoCodec codec; Device device; };
    std::mutex mutex;
    std::vector<Entry> idle;
    int out = 0; // with decoders
};
Shelf::Shelf() : impl(std::make_unique<Impl>()) {}
Shelf::~Shelf() = default;

struct VpuDecoder::Impl {
    Options options;
    Mp4Video video;
    std::unique_ptr<Codec> codec;
    Device device;
    Status status = Status::failed;
    std::string error = "not open";
    int skipped = 0;

    // Display order from the file's times. Files that give decode times only, with pictures
    // that may be reordered, go by picture order count instead (by_poc).
    std::vector<std::uint32_t> rank;       // sample -> place in display order
    std::vector<std::uint32_t> by_rank;    // the other way round
    std::vector<std::uint32_t> first_rank; // [i]: the smallest rank among samples i and later
    bool by_poc = false;
    int poc_delay = 0;
    bool full_range = false; // as the first picture says
    int width = 0, height = 0, transfer = 2; // likewise
    std::uint64_t sequence = 0;
    std::priority_queue<double, std::vector<double>, std::greater<double>> times; // by_poc: not given out yet

    Shape active;
    bool configured = false, device_open = false;
    int internal_limit = 0; // buffers the decoder itself may fill; the rest is for the caller
    int buffer_count = 0;

    std::uint64_t next_id = 1;
    std::uint32_t position = 0;     // next sample
    std::uint32_t started_at = 0;   // the sync sample decoding began with
    bool started_closed = true;
    double target = 0;              // pictures before this are not given out
    std::uint64_t target_order = 0;
    std::vector<std::shared_ptr<Frame>> waiting; // for their turn on screen
    std::deque<Running> running;

    std::uint32_t count() const { return std::uint32_t(video.samples.size()); }

    void sort_samples()
    {
        const std::uint32_t n = count();
        by_rank.resize(n);
        for (std::uint32_t i = 0; i < n; ++i) by_rank[i] = i;
        std::stable_sort(by_rank.begin(), by_rank.end(),
            [&](std::uint32_t a, std::uint32_t b) { return video.samples[a].pts < video.samples[b].pts; });
        rank.resize(n);
        for (std::uint32_t i = 0; i < n; ++i) rank[by_rank[i]] = i;
        first_rank.assign(std::size_t(n) + 1, std::numeric_limits<std::uint32_t>::max());
        for (std::uint32_t i = n; i-- > 0;) first_rank[i] = std::min(first_rank[i + 1], rank[i]);
    }
    // The most pictures that wait for an earlier one still to be decoded.
    int reorder_depth() const
    {
        std::priority_queue<std::uint32_t, std::vector<std::uint32_t>, std::greater<std::uint32_t>> held;
        std::size_t most = 0;
        for (std::uint32_t i = 0; i < count(); ++i) {
            held.push(rank[i]);
            while (!held.empty() && held.top() < first_rank[i + 1]) held.pop();
            most = std::max(most, held.size());
        }
        return int(std::min<std::size_t>(most, 16));
    }

    bool counted = false; // among those the shelf has given out
    void count_out(int n)
    {
        if (!options.shelf || counted == (n > 0)) return;
        std::lock_guard<std::mutex> lock(options.shelf->impl->mutex);
        options.shelf->impl->out += n;
        counted = n > 0;
    }
    // The device goes back to the shelf, if it is in order.
    void put_back() noexcept
    {
        if (!options.shelf || !configured || (status != Status::ok && status != Status::end && status != Status::busy)) return;
        try {
            while (!running.empty()) wait_one();
            waiting.clear();
            codec.reset();
            device.next_id = next_id;
            configured = false;
            std::vector<Shelf::Impl::Entry> too_many; // closed after the lock
            Shelf::Impl &shelf = *options.shelf->impl;
            std::lock_guard<std::mutex> lock(shelf.mutex);
            auto &to = int(shelf.idle.size()) < kShelfDevices ? shelf.idle : too_many;
            to.push_back({video.codec, std::move(device)});
        } catch (...) {}
    }
    ~Impl()
    {
        put_back();
        count_out(-1);
    }

    void configure(const Shape &shape)
    {
        std::size_t largest = 0;
        for (const auto &s : video.samples) largest = std::max<std::size_t>(largest, s.size);
        // Never more than raw pictures take; a longer sample is not worth the memory.
        const std::size_t raw = std::size_t(shape.width) * std::size_t(shape.height) * 2 + 65536;
        std::size_t input = std::min(largest * 2 + 4096, raw); // 1-byte lengths become 3-byte start codes
        if (options.shelf) input = std::max(input, std::min(kShelfInput, raw));
        int frames = shape.dpb;
        if (!by_poc) frames = std::min(frames, std::max(1, shape.references + reorder_depth()));
        internal_limit = frames + kInputs;
        const int held = std::clamp(options.held, 1, 16);
        const int need = internal_limit + (options.whole ? held : 1), want = internal_limit + held;
        std::string why;
        const bool first = !device_open;
        configured = false;
        bool found = false;
        std::vector<Shelf::Impl::Entry> unfit; // closed after the lock, before memory is asked for
        if (first && options.shelf) {
            Shelf::Impl &shelf = *options.shelf->impl;
            std::lock_guard<std::mutex> lock(shelf.mutex);
            for (auto &e : shelf.idle) {
                if (!found && e.codec == video.codec && e.device.fits(shape.width, shape.height, input, kInputs, need, options.map)) {
                    device = std::move(e.device);
                    found = true;
                } else unfit.push_back(std::move(e));
            }
            shelf.idle.clear();
            if (found) shelf.idle.swap(unfit);
        }
        unfit.clear();
        if (found) next_id = device.next_id;
        else {
            if (first && !device.open(video.codec, why)) throw Failure{Status::failed, why};
            if (!device.configure(shape.width, shape.height, input, kInputs, need, want, options.map, why)) throw Failure{Status::failed, why};
        }
        device_open = true;
        count_out(1);
        if (first && options.shelf && options.spare) {
            Shelf::Impl &shelf = *options.shelf->impl;
            const auto enough = [&] { return shelf.out + int(shelf.idle.size()) >= kShelfDevices; };
            bool make;
            { std::lock_guard<std::mutex> lock(shelf.mutex); make = !enough(); }
            Shelf::Impl::Entry e{video.codec, {}};
            if (make && e.device.open(video.codec, why) &&
                e.device.configure(shape.width, shape.height, input, kInputs, need, want, options.map, why)) {
                std::lock_guard<std::mutex> lock(shelf.mutex);
                if (!enough()) shelf.idle.push_back(std::move(e));
            }
        }
        buffer_count = int(device.pool()->buffers.size());
        active = shape;
        configured = true;
    }
    static bool same_buffers(const Shape &a, const Shape &b)
    {
        return a.width == b.width && a.height == b.height && a.references == b.references && a.dpb == b.dpb;
    }

    void wait_one()
    {
        int buffer = -1;
        bool corrupt = false;
        std::string why;
        if (!device.wait(buffer, corrupt, options.timeout_ms, why)) throw Failure{Status::failed, why};
        if (running.empty() || *running.front().frame->buffer != buffer) throw Failure{Status::failed, "pictures out of step"};
        running.front().frame->done = true;
        running.front().frame->corrupt = corrupt;
        running.pop_front();
    }
    int buffers_inside() const
    {
        std::vector<const void *> seen;
        const auto add = [&](const std::shared_ptr<const void> &p) { if (p) seen.push_back(p.get()); };
        std::vector<std::shared_ptr<const void>> kept;
        codec->kept(kept);
        for (const auto &p : kept) add(p);
        for (const auto &f : waiting) if (f->pool == device.pool()) add(f->buffer);
        for (const auto &r : running) { add(r.frame->buffer); for (const auto &h : r.references) add(h); }
        std::sort(seen.begin(), seen.end());
        return int(std::unique(seen.begin(), seen.end()) - seen.begin());
    }

    enum class Step { done, give_out, busy };
    // Decodes one sample. give_out: a waiting picture has to leave first.
    // On give_out and busy nothing has changed, except that running jobs may have ended.
    Step step(bool may_wait)
    {
        const std::uint32_t index = position;
        const Mp4Sample &sample = video.samples[index];
        Codec::Access access;
        if (!codec->read(index, access)) {
            if (sample.size) ++skipped;
            ++position;
            return Step::done;
        }

        const Shape &shape = access.shape;
        if (!configured || !same_buffers(active, shape)) {
            if (configured && !access.entry && index != started_at) { ++skipped; ++position; return Step::done; }
            while (!running.empty()) wait_one();
            configure(shape); // pictures still waiting keep the old buffers
        } else {
            active = shape;
        }
        if (access.bytes > std::size_t(shape.width) * std::size_t(shape.height) * 2) { ++skipped; ++position; return Step::done; }
        if (access.undecodable) { ++position; return Step::done; }

        // Pictures before the open GOP we started with cannot be decoded; neither need
        // pictures be that are neither shown nor referred to.
        const bool leading = !started_closed && !by_poc && index != started_at && rank[index] < rank[started_at];
        const bool wanted = sample.shown && access.output && !leading && (by_poc || rank[index] >= target_order);
        const bool decode = !leading && (wanted || access.reference || by_poc);

        std::shared_ptr<const int> buffer;
        if (decode) {
            while (int(running.size()) >= kInputs) wait_one();
            buffer = device.pool()->take(0);
            while (!buffer && !running.empty()) { wait_one(); buffer = device.pool()->take(0); }
            if (!buffer) {
                if (!waiting.empty() && buffers_inside() >= internal_limit) return Step::give_out;
                if (may_wait) buffer = device.pool()->take(options.timeout_ms);
                if (!buffer) return Step::busy;
            }
        }

        const std::uint64_t id = next_id++;
        Codec::Place place = codec->begin(next_id);
        if (place.starts_sequence) ++sequence;
        std::shared_ptr<Frame> frame;
        if (decode) {
            frame = std::make_shared<Frame>();
            frame->buffer = buffer;
            frame->pool = device.pool();
            frame->layout = device.layout();
            frame->crop_x = shape.crop_x; frame->crop_y = shape.crop_y;
            frame->crop_width = shape.crop_width; frame->crop_height = shape.crop_height;
            if (shape.colour_present) {
                std::copy(std::begin(shape.colour), std::end(shape.colour), frame->colour);
                frame->full_range = shape.full_range;
            } else {
                frame->colour[0] = video.colour_primaries; frame->colour[1] = video.transfer_characteristics;
                frame->colour[2] = video.matrix_coefficients; frame->full_range = video.full_range;
            }
            Running run;
            run.frame = frame;
            std::string why;
            if (!codec->submit(device, id, *buffer, run.references, why)) throw Failure{Status::failed, why};
            running.push_back(std::move(run));
        }
        // A picture left out still takes its place among the references.
        if (codec->finish(id, buffer, place)) ++sequence;

        if (frame) {
            frame->pts = sample.pts;
            frame->wanted = wanted;
            if (by_poc) {
                const int bias = std::numeric_limits<std::int32_t>::min();
                const auto poc = std::uint32_t(std::int64_t(place.poc) - bias);
                frame->order = sequence << 32 | poc;
                times.push(sample.pts);
            } else {
                frame->order = rank[index];
            }
            if (by_poc || wanted) waiting.push_back(std::move(frame));
        }
        ++position;
        return Step::done;
    }

    std::vector<std::shared_ptr<Frame>>::iterator earliest()
    {
        return std::min_element(waiting.begin(), waiting.end(),
            [](const auto &a, const auto &b) { return a->order < b->order; });
    }
    bool ready() // may the earliest waiting picture go out?
    {
        if (waiting.empty()) return false;
        if (position >= count()) return true;
        const std::uint64_t order = (*earliest())->order;
        if (!by_poc) return order < first_rank[position];
        return int(waiting.size()) > poc_delay || order >> 32 < sequence;
    }
    // Takes the earliest waiting picture; nothing when it is not one the caller wants.
    std::optional<Picture> give_out()
    {
        const auto at = earliest();
        const std::shared_ptr<Frame> f = *at;
        while (!f->done) wait_one();
        waiting.erase(at);
        if (by_poc) {
            f->pts = times.top();
            times.pop();
            if (f->pts < target) return {};
        }
        if (!f->wanted) return {};
        Picture p;
        const auto &buffer = (*f->pool)[*f->buffer];
        p.fd = buffer.fd;
        p.buffer_id = std::uint64_t(f->pool->serial) << 32 | std::uint32_t(*f->buffer);
        p.width = f->layout.width; p.height = f->layout.height;
        p.stride = f->layout.stride;
        p.cbcr_offset = f->layout.cbcr_offset;
        p.crop_x = f->crop_x; p.crop_y = f->crop_y;
        p.crop_width = f->crop_width; p.crop_height = f->crop_height;
        p.pts = f->pts;
        p.colour_primaries = f->colour[0]; p.transfer_characteristics = f->colour[1]; p.matrix_coefficients = f->colour[2];
        p.full_range = f->full_range;
        p.corrupt = f->corrupt;
        p.cpu = static_cast<const std::uint8_t *>(buffer.map);
        p.hold = f->buffer;
        return p;
    }

    void begin_at(std::uint32_t sample)
    {
        while (!running.empty()) wait_one();
        waiting.clear();
        times = {};
        codec->restart();
        position = started_at = sample;
        started_closed = codec->closed_start(sample);
    }

    void open(Mp4Video v, const Options &o)
    {
        put_back();
        count_out(-1);
        device = Device();
        device_open = false;
        next_id = 1;
        configured = false;
        running.clear();
        waiting.clear();
        codec.reset();
        skipped = 0;
        sequence = 0;
        target = 0;
        target_order = 0;
        options = o;
        video = std::move(v);
        if (!count()) throw Failure{Status::unsupported, "no samples"};
        sort_samples();
        codec = video.codec == VideoCodec::h265 ? make_h265(video) : make_h264(video);
        const Shape shape = codec->first(); // the stream is judged before the device is touched
        by_poc = !video.has_ctts && shape.reorders;
        poc_delay = shape.delay;
        full_range = shape.colour_present ? shape.full_range : video.full_range;
        width = shape.crop_width;
        height = shape.crop_height;
        transfer = shape.colour_present ? shape.colour[1] : video.transfer_characteristics;
        std::string why;
        if (options.check_only) {
            if (!device.open(video.codec, why)) throw Failure{Status::failed, why};
            if (!device.accepts(shape.width, shape.height, why)) throw Failure{Status::unsupported, why};
            device.close();
            return;
        }
        configure(shape);
        begin_at(0);
    }

    void seek(double seconds)
    {
        if (!configured) throw Failure{Status::failed, error};
        if (std::isnan(seconds)) seconds = 0;
        // The last picture shown at or before the time; the first one shown if there is none.
        std::uint32_t want = count();
        for (std::uint32_t r = 0; r < count(); ++r) {
            const auto &s = video.samples[by_rank[r]];
            if (!s.shown) continue;
            if (want != count() && (s.pts > seconds || seconds <= 0)) break;
            want = by_rank[r];
        }
        if (want == count()) want = by_rank[0];
        int steps = 64; // a file may hide them all
        for (std::uint32_t r = rank[want]; r > 0 && steps-- && codec->hidden(by_rank[r]);) // rare
            if (video.samples[by_rank[--r]].shown) want = by_rank[r];
        std::uint32_t from = want;
        // A stream that never heals would be read again and again: after some tries any sync sample will do.
        for (int tries = 64; from > 0; --from)
            if (video.samples[from].sync && rank[from] <= rank[want] && (tries-- <= 0 || codec->heals(from, want, by_poc))) break;
        target = video.samples[want].pts;
        const bool was_running = status == Status::ok || status == Status::busy;
        const std::uint64_t old_target = target_order;
        target_order = rank[want];
        // Ahead of us within the same stretch: just go on.
        if (!by_poc && was_running && from >= started_at && from < position && want >= position && target_order >= old_target) {
            waiting.erase(std::remove_if(waiting.begin(), waiting.end(),
                [&](const auto &f) { return f->order < target_order; }), waiting.end());
            return;
        }
        begin_at(from);
    }

    std::optional<Picture> next()
    {
        for (;;) {
            if (ready()) {
                // Keep the VPU fed while this one is waited for; never worth blocking for.
                while (int(running.size()) < kInputs && position < count())
                    if (step(false) != Step::done) break;
                if (auto p = give_out()) return p;
                continue;
            }
            if (position >= count()) { status = Status::end; return {}; }
            switch (step(true)) {
            case Step::done: break;
            case Step::give_out: if (auto p = give_out()) return p; break;
            case Step::busy: status = Status::busy; return {};
            }
        }
    }

    template <class F> bool guarded(F f)
    {
        try {
            f();
            return true;
        } catch (const Failure &e) {
            status = e.status;
            error = e.text;
        } catch (const std::exception &e) {
            status = Status::failed;
            error = e.what();
        }
        // Whatever was going on in the VPU is unknown now. Pictures given out stay valid.
        running.clear();
        waiting.clear();
        codec.reset();
        configured = false;
        try { device = Device(); } catch (...) {}
        device_open = false;
        count_out(-1);
        return false;
    }
};

VpuDecoder::VpuDecoder() : impl_(std::make_unique<Impl>()) {}
VpuDecoder::~VpuDecoder() = default;

bool VpuDecoder::open(Mp4Video video, const Options &options)
{
    return impl_->guarded([&] { impl_->open(std::move(video), options); impl_->status = Status::ok; impl_->error.clear(); });
}
bool VpuDecoder::seek(double seconds)
{
    if (!impl_->configured) return false;
    return impl_->guarded([&] { impl_->seek(seconds); impl_->status = Status::ok; });
}
std::optional<Picture> VpuDecoder::next()
{
    std::optional<Picture> out;
    if (!impl_->configured) return out;
    impl_->guarded([&] {
        impl_->status = Status::ok;
        out = impl_->next();
    });
    return out;
}
Status VpuDecoder::status() const { return impl_->status; }
const std::string &VpuDecoder::error() const { return impl_->error; }
double VpuDecoder::duration() const { return impl_->video.duration; }
int VpuDecoder::buffers() const { return impl_->configured ? impl_->buffer_count : 0; }
std::size_t VpuDecoder::buffer_size() const { return impl_->configured ? impl_->device.layout().size : 0; }
int VpuDecoder::width() const { return impl_->width; }
int VpuDecoder::height() const { return impl_->height; }
int VpuDecoder::transfer() const { return impl_->transfer; }
bool VpuDecoder::full_range() const { return impl_->full_range; }
int VpuDecoder::skipped() const { return impl_->skipped; }

} // namespace fdtp::video
