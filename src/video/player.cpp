// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
// fdtp-video: plays the picture of an H.264 or H.265 file (.mp4 .mov .m4v) on the Pomera's own screen
// (docs/hwaccel/FDTP.md 6). FDTP starts it after giving the display up and waits; its exit status says why
// there was nothing to see (video_exit.h). A program of its own: whatever a broken file does to it, FDTP
// and its documents are not touched.
//
//   fdtp-video [--lang ja|en] [--check] [--] FILE      --check: only says whether the file can be played
//
// The VPU decodes into dma-bufs, and the display controller shows them on plane 0, converting and scaling;
// no CPU or GPU touches a pixel, but for videos with a rotation mark (turn.hpp). The band is on plane 1.
//
// Environment, for the tests: FDTP_VIDEO_LOG=FILE (errors and the numbers of the run),
// FDTP_VIDEO_KEYS="SECONDS:KEY ..." (keys typed so long after the first picture; KEY as in key_named()).
#include "source.hpp"
#include "turn.hpp"
#include "../video_exit.h"
extern "C" {
#include "../canvas.h"
#include "../i18n.h"
#include "../novel_glyph.h"
#include "../vop.h"
#include "rmp_input.h"
}

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <linux/input-event-codes.h>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <poll.h>
#include <sys/eventfd.h>
#include <termios.h>
#include <unistd.h>

using namespace fdtp::video;

namespace {
constexpr int kHeld = 5; // one on the screen, one on its way, three waiting
constexpr int kBand = 24;

volatile std::sig_atomic_t quit_signal = 0;
void on_signal(int) { quit_signal = 1; }

double now()
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return double(t.tv_sec) + double(t.tv_nsec) / 1e9;
}

FILE *log_file = nullptr;
void __attribute__((format(printf, 1, 2))) note(const char *format, ...)
{
    if (!log_file) return;
    va_list ap;
    va_start(ap, format);
    std::vfprintf(log_file, format, ap);
    va_end(ap);
    std::fputc('\n', log_file);
    std::fflush(log_file);
}

// The terminal quiet while the video is there: keys come from the keyboard device.
class Terminal {
public:
    Terminal()
    {
        if (!isatty(0) || tcgetattr(0, &old_)) return;
        termios t = old_;
        t.c_lflag &= tcflag_t(~(ICANON | ECHO));
        t.c_cc[VMIN] = 0;
        t.c_cc[VTIME] = 0;
        changed_ = !tcsetattr(0, TCSANOW, &t);
    }
    ~Terminal()
    {
        if (!changed_) return;
        tcflush(0, TCIFLUSH);
        while (tcsetattr(0, TCSANOW, &old_) && errno == EINTR) {}
    }
private:
    termios old_{};
    bool changed_ = false;
};

struct Rect { int w = 0, h = 0; };

class Display {
public:
    vop *v = nullptr;
    vop_buf band[2]{}, turned[kHeld]{};
    int bands = 0, turns = 0, shown_band = -1;
    std::map<std::uint64_t, vop_buf> pictures; // the decoder's buffers, by Picture::buffer_id
    std::uint32_t serial = 0;

    int open()
    {
        if (vop_open(&v, -1) < 0) { v = nullptr; return VIDEO_DISPLAY; }
        for (; bands < 2; ++bands)
            if (vop_buf_new(v, vop_width(v), kBand, DRM_FORMAT_ABGR8888, &band[bands]) < 0) return VIDEO_MEMORY;
        return VIDEO_OK;
    }
    ~Display()
    {
        if (!v) return;
        vop_restore(v);
        for (auto &p : pictures) vop_buf_free(v, &p.second);
        for (int i = 0; i < turns; ++i) vop_buf_free(v, &turned[i]);
        for (int i = 0; i < bands; ++i) vop_buf_free(v, &band[i]);
        vop_close(v);
    }
    vop_buf *buffer_of(const Picture &p)
    {
        const auto at = pictures.find(p.buffer_id);
        if (at != pictures.end()) return &at->second;
        // A new size in the middle: the old buffers go as soon as they are off the screen.
        for (auto i = pictures.begin(); i != pictures.end();) {
            if (i->first >> 32 != p.buffer_id >> 32 && !vop_buf_busy(v, &i->second)) { vop_buf_free(v, &i->second); i = pictures.erase(i); }
            else ++i;
        }
        vop_buf b{};
        const std::uint32_t pitch[2] = {std::uint32_t(p.stride), std::uint32_t(p.stride)}, offset[2] = {0, std::uint32_t(p.cbcr_offset)};
        const int e = vop_buf_import(v, p.fd, p.width, p.height, DRM_FORMAT_NV12, pitch, offset, &b);
        if (e < 0) { note("import: %s", std::strerror(-e)); return nullptr; }
        return &pictures.emplace(p.buffer_id, b).first->second;
    }
};

// Pictures turned by the CPU into buffers of the display's own size (on the decoding thread).
struct Turning {
    Turner turner;
    int degrees = 0;
    Display *display = nullptr;
    Rect size;
    std::mutex mutex;
    std::condition_variable freed;
    bool used[kHeld]{}, quit = false;
    double seconds = 0;
    int count = 0, left_out = 0;
    std::atomic<double> media{-1}; // the time playing, -1 while there is none
    double last = -1;              // the last picture turned

    static bool run(const std::shared_ptr<Turning> &self, Picture &p)
    {
        // Too late already, and not the only one for long: not worth turning.
        if (p.pts < self->media - 0.05 && p.pts > self->last && p.pts < self->last + 0.1) { ++self->left_out; return false; }
        self->last = p.pts;
        int i = -1;
        {
            std::unique_lock<std::mutex> lock(self->mutex);
            self->freed.wait(lock, [&] {
                for (i = 0; i < self->display->turns && self->used[i]; ++i) {}
                return self->quit || i < self->display->turns;
            });
            if (self->quit) return false;
            self->used[i] = true;
        }
        const double t = now();
        const vop_buf &b = self->display->turned[i];
        const TurnSource from{p.cpu + std::size_t(p.crop_y) * std::size_t(p.stride) + p.crop_x,
                              p.cpu + p.cbcr_offset + std::size_t(p.crop_y / 2) * std::size_t(p.stride) + p.crop_x,
                              std::size_t(p.stride), p.crop_width, p.crop_height};
        const TurnTarget to{b.map + b.offset[0], b.map + b.offset[1], b.pitch[0], b.pitch[1], self->size.w, self->size.h};
        self->turner.turn(from, to, self->degrees);
        self->seconds += now() - t;
        ++self->count;
        p.buffer_id = std::uint64_t(i);
        p.fd = -1;
        p.crop_x = p.crop_y = 0;
        p.crop_width = self->size.w;
        p.crop_height = self->size.h;
        p.cpu = nullptr;
        p.hold = std::shared_ptr<const void>(&self->used[i], [self, i](const void *) {
            { std::lock_guard<std::mutex> lock(self->mutex); self->used[i] = false; }
            self->freed.notify_all();
        });
        return true;
    }
    void stop()
    {
        { std::lock_guard<std::mutex> lock(mutex); quit = true; }
        freed.notify_all();
    }
};

struct TestKey { double at; int code; bool shift; };
int key_named(const std::string &name)
{
    static const std::map<std::string, int> names{{"space", KEY_SPACE}, {"left", KEY_LEFT}, {"right", KEY_RIGHT}, {"up", KEY_UP},
        {"down", KEY_DOWN}, {"home", KEY_HOME}, {"dot", KEY_DOT}, {"i", KEY_I}, {"q", KEY_Q}, {"esc", KEY_ESC}};
    const auto at = names.find(name);
    return at == names.end() ? 0 : at->second;
}
std::vector<TestKey> test_keys()
{
    std::vector<TestKey> out;
    const char *p = std::getenv("FDTP_VIDEO_KEYS");
    while (p && *p) {
        while (*p == ' ') ++p;
        char *end;
        const double at = std::strtod(p, &end);
        if (*end != ':') break;
        const char *stop = end + 1 + std::strcspn(end + 1, " ");
        std::string name(static_cast<const char *>(end + 1), stop);
        const bool shift = name.rfind("shift-", 0) == 0;
        if (shift) name.erase(0, 6);
        out.push_back({at, key_named(name), shift});
        p = stop;
    }
    return out;
}

class Player {
public:
    Player(const File &file, const Mp4Video &video, int width, int height)
        : file_(file), video_(video), width_(width), height_(height), keys_(test_keys()) {}
    int run();
private:
    double media(double at) const { return running_ ? base_media_ + (at - base_time_) : base_media_; }
    void set_clock(double to, bool running) { base_media_ = std::clamp(to, 0.0, video_.duration); base_time_ = now(); running_ = running; }
    double next_vblank(double at) const;
    bool present();
    bool show(Item &item);
    bool band();
    void seek(double to);
    void key(int code, bool shift, bool repeat);
    void say(const char *text, double seconds) { message_ = text; message_until_ = now() + seconds; band_until_ = std::max(band_until_, message_until_); }

    const File &file_;
    const Mp4Video &video_;
    const int width_, height_; // before turning
    std::vector<TestKey> keys_;
    Display display_;
    Source source_;
    std::shared_ptr<Turning> turning_;
    int event_ = -1;
    double period_ = 1 / 59.993, last_flip_ = 0;

    double base_media_ = 0, base_time_ = 0;
    bool running_ = false, paused_ = false, at_end_ = false, quit_ = false, step_ = false, waiting_ = true; // waiting: for the first picture after a seek
    double goal_ = 0;      // while waiting
    std::uint64_t seek_ = 0;
    Item on_screen_, coming_; // coming: sent, its flip not finished
    bool flipping_ = false;

    struct Free { void operator()(void *p) const { std::free(p); } };
    std::unique_ptr<Canvas, Free> canvas_;
    std::string message_, band_text_;
    double band_until_ = 0, message_until_ = 0, info_until_ = 0;
    bool band_shown_ = false;
    int corrupt_ = 0;
    bool told_corrupt_ = false;

    // For the log.
    unsigned shown_ = 0, dropped_ = 0, late_ = 0, starved_ = 0;
    double first_at_ = 0, latest_ = 0;
};

double Player::next_vblank(double at) const
{
    if (last_flip_ <= 0 || at < last_flip_) return at + period_;
    return last_flip_ + std::ceil((at - last_flip_) / period_ + 0.02) * period_;
}

bool Player::show(Item &item)
{
    const Picture &p = item.picture;
    vop_buf *b = turning_ ? &display_.turned[p.buffer_id] : display_.buffer_of(p);
    if (!b) return false;
    const vop_rect src{p.crop_x, p.crop_y, p.crop_width, p.crop_height};
    vop_rect dst = vop_fit(display_.v, src.w, src.h);
    if (dst.w > src.w * 8 || dst.h > src.h * 8) { // more than the display controller enlarges
        dst.w = src.w * 8; dst.h = src.h * 8;
        dst.x = (vop_width(display_.v) - dst.w) / 2; dst.y = (vop_height(display_.v) - dst.h) / 2;
    }
    dst.w = std::max(dst.w, 2); dst.h = std::max(dst.h, 2); // a picture of a line
    // Not said: as players do, by the size.
    const bool bt709 = p.matrix_coefficients == 1 || (p.matrix_coefficients == 2 && std::max(width_, height_) >= 1280);
    vop_yuv(display_.v, bt709, p.full_range); // not there in older kernels: BT.601 then
    int e = vop_plane(display_.v, 0, b, &src, &dst);
    band(); // together: at 60 frames a second there is no vblank of its own for it
    if (e >= 0) e = vop_commit(display_.v);
    if (e < 0) { note("show: %s", std::strerror(-e)); return false; }
    flipping_ = true;
    coming_ = std::move(item);
    ++shown_;
    return true;
}

// Shows what is due. False: the display does not go on.
bool Player::present()
{
    std::vector<Item> late; // let go outside the lock
    Item item;
    bool have = false, ended = false;
    const double t = now(), vblank = next_vblank(t);
    {
        auto v = source_.pictures();
        while (!v.queue.empty() && v.queue.front().seek != seek_) { late.push_back(std::move(v.queue.front())); v.queue.pop_front(); }
        ended = v.ended && v.seek == seek_;
        const int ready = int(v.queue.size());
        if (waiting_) {
            if (!ready && !ended) return true;
            if (ready) { item = std::move(v.queue.front()); v.queue.pop_front(); have = true; }
        } else if (step_) {
            if (ready) { item = std::move(v.queue.front()); v.queue.pop_front(); have = true; step_ = false; }
        } else if (running_ && !paused_) {
            const double due = media(vblank) + period_ / 2;
            while (v.queue.size() > 1 && v.queue[1].picture.pts <= due) {
                late.push_back(std::move(v.queue.front()));
                v.queue.pop_front();
                ++dropped_;
            }
            if (ready && v.queue.front().picture.pts <= due) { item = std::move(v.queue.front()); v.queue.pop_front(); have = true; }
        }
        if (have && v.queue.empty() && !ended) ++starved_;
    }
    if (have || !late.empty()) source_.taken();
    if (waiting_) {
        waiting_ = false;
        at_end_ = !have;
        set_clock(have ? item.picture.pts : video_.duration, !paused_);
        if (have) base_time_ = vblank;
        if (!first_at_) first_at_ = t;
    } else if (have) {
        const double behind = media(vblank) - item.picture.pts;
        if (!paused_ && behind > 0.03) { ++late_; latest_ = std::max(latest_, behind); }
        // Slower than the video for long: go on from here rather than run after it.
        if (!paused_ && behind > 1) { note("late %.2f s at %.2f", behind, item.picture.pts); set_clock(item.picture.pts, true); }
        if (paused_) set_clock(item.picture.pts, false);
    } else if (ended && !paused_ && running_ && media(t) >= video_.duration) {
        at_end_ = true;
        paused_ = true;
        set_clock(video_.duration, false);
        band_until_ = t + 3;
    }
    if (!have) return true;
    corrupt_ = item.picture.corrupt ? corrupt_ + 1 : 0;
    if (corrupt_ >= 30 && !told_corrupt_) { told_corrupt_ = true; say(T("動画データが壊れています"), 4); }
    return show(item);
}

void Player::seek(double to)
{
    goal_ = std::clamp(to, 0.0, video_.duration);
    waiting_ = true;
    at_end_ = step_ = false;
    source_.seek(goal_);
    auto v = source_.pictures();
    seek_ = v.seek;
}

void Player::key(int code, bool shift, bool repeat)
{
    const double t = now(), at = waiting_ ? goal_ : media(t);
    const double step = shift ? 30 : 5;
    switch (code) {
    case KEY_ESC: case KEY_Q: quit_ = true; return;
    case KEY_SPACE:
        if (repeat) return;
        if (at_end_) { paused_ = false; seek(0); break; }
        paused_ = !paused_;
        if (!waiting_) set_clock(at, !paused_);
        break;
    case KEY_LEFT: seek(at - step); break;
    case KEY_RIGHT: seek(at + step); break;
    case KEY_UP: seek(at + 60); break;
    case KEY_DOWN: seek(at - 60); break;
    case KEY_HOME: seek(0); break;
    case KEY_DOT: if (paused_ && !waiting_ && !at_end_) step_ = true; break;
    case KEY_I: if (!repeat) info_until_ = info_until_ > t ? 0 : t + 6; break;
    default: return;
    }
    band_until_ = std::max(t + 3, info_until_);
}

std::string clock_text(double seconds)
{
    const long s = long(seconds);
    char out[32];
    if (s >= 3600) std::snprintf(out, sizeof out, "%ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
    else std::snprintf(out, sizeof out, "%ld:%02ld", s / 60, s % 60);
    return out;
}

// The line at the bottom: for three seconds after a key. Drawn when its text changes. True: plane 1 has
// something new for the next commit.
bool Player::band()
{
    const double t = now();
    const bool wanted = t < band_until_;
    if (!wanted) {
        if (!band_shown_ || vop_plane_off(display_.v, 1) < 0) return false;
        band_shown_ = false;
        band_text_.clear();
        return true;
    }
    char line[512];
    if (t < info_until_) {
        std::snprintf(line, sizeof line, T("%s  %d x %d  %.2f fps  回転 %d 度  VPU でデコード"), video_.codec == VideoCodec::h265 ? "H.265" : "H.264",
                      width_, height_, video_.duration > 0 ? double(video_.samples.size()) / video_.duration : 0.0, video_.rotation);
    } else {
        const std::string at = clock_text(waiting_ ? goal_ : media(t)), all = clock_text(video_.duration);
        if (t < message_until_) std::snprintf(line, sizeof line, "%s / %s  %s", at.c_str(), all.c_str(), message_.c_str());
        else std::snprintf(line, sizeof line, T("%s / %s  %s  Space 停止/再生  ←→ 5秒  ↑↓ 1分  Esc 終了"), at.c_str(), all.c_str(),
                           paused_ ? T("停止") : T("再生"));
    }
    if (band_shown_ && band_text_ == line) return false;
    const int next = display_.shown_band == 0 ? 1 : 0;
    vop_buf &b = display_.band[next];
    if (vop_buf_busy(display_.v, &b)) return false;
    canvas_fill(canvas_.get(), 0, 0, canvas_->w, canvas_->h, 0x000055);
    ng_text(canvas_.get(), 12, 0, line, 0xffffff, canvas_->w - 24);
    for (int y = 0; y < kBand; ++y) std::memcpy(b.map + std::size_t(y) * b.pitch[0], CANVAS_ROW(canvas_.get(), y), std::size_t(canvas_->w) * 4);
    const vop_rect dst{0, vop_height(display_.v) - kBand, canvas_->w, kBand};
    if (vop_plane(display_.v, 1, &b, nullptr, &dst) < 0) return false;
    display_.shown_band = next;
    band_shown_ = true;
    band_text_ = line;
    return true;
}

int Player::run()
{
    if (const int e = display_.open()) return e;
    period_ = 1 / std::max(1.0, vop_hz(display_.v));
    event_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    canvas_.reset(static_cast<Canvas *>(std::malloc(sizeof(Canvas)))); // only the pages of the band are ever touched
    if (event_ < 0 || !canvas_) return VIDEO_STOPPED;
    canvas_->w = vop_width(display_.v);
    canvas_->h = kBand;

    Source::Turn turn;
    if (video_.rotation) {
        const bool side = video_.rotation != 180;
        turning_ = std::make_shared<Turning>();
        turning_->degrees = video_.rotation;
        turning_->display = &display_;
        const vop_rect r = vop_fit(display_.v, side ? height_ : width_, side ? width_ : height_);
        turning_->size = {std::max(2, r.w), std::max(2, r.h)};
        for (; display_.turns < kHeld; ++display_.turns)
            if (vop_buf_new(display_.v, turning_->size.w, turning_->size.h, DRM_FORMAT_NV12, &display_.turned[display_.turns]) < 0) {
                if (display_.turns >= 3) break;
                return VIDEO_MEMORY;
            }
        turn = [t = turning_](Picture &p) { return Turning::run(t, p); };
    }
    std::string why;
    const int fd = event_;
    const int started = source_.start(file_, video_, turning_ ? 3 : kHeld, turn, [fd] {
        const std::uint64_t one = 1;
        if (write(fd, &one, sizeof one) < 0) {}
    }, why);
    if (started) { note("start: %s", why.c_str()); return started; }

    std::optional<Terminal> terminal(std::in_place);
    struct sigaction sa{};
    sa.sa_handler = on_signal;
    for (const int s : {SIGINT, SIGTERM, SIGHUP, SIGQUIT}) sigaction(s, &sa, nullptr);
    rmp_input_open(1, now());
    if (video_.has_sound) say(T("音は出ません"), 5);
    const double began = now();
    std::size_t typed = 0;
    int result = VIDEO_OK;
    while (!quit_ && !quit_signal) {
        // Keys.
        rmp_key_event keys[16];
        const int n = rmp_input_poll(keys, 16, now());
        for (int i = 0; i < n; ++i) {
            if (!keys[i].value) continue;
            if (keys[i].code == KEY_C && (rmp_input_key_down(KEY_LEFTCTRL) || rmp_input_key_down(KEY_RIGHTCTRL))) quit_ = true;
            key(keys[i].code, rmp_input_key_down(KEY_LEFTSHIFT) || rmp_input_key_down(KEY_RIGHTSHIFT), keys[i].value == 2);
        }
        while (typed < keys_.size() && first_at_ > 0 && now() - first_at_ >= keys_[typed].at) {
            key(keys_[typed].code, keys_[typed].shift, false);
            ++typed;
        }
        if (turning_) turning_->media = running_ && !paused_ && !waiting_ ? media(now()) : -1.0;
        // The flip that has finished, and the next one.
        if (vop_dispatch(display_.v) < 0) { result = VIDEO_DISPLAY; break; }
        if (!vop_pending(display_.v)) {
            if (flipping_) {
                flipping_ = false;
                std::uint32_t seq;
                std::int64_t us;
                vop_last_flip(display_.v, &seq, &us);
                last_flip_ = double(us) / 1e6;
                if (coming_.picture.hold) { on_screen_ = std::move(coming_); coming_ = Item(); source_.taken(); }
            }
            if (!present()) { result = VIDEO_DISPLAY; break; }
            if (!vop_pending(display_.v) && band() && vop_commit(display_.v) < 0) { result = VIDEO_DISPLAY; break; }
            if (vop_pending(display_.v)) flipping_ = true;
        }
        if (source_.pictures().failed) {
            bool shown;
            { auto v = source_.pictures(); shown = v.queue.empty(); }
            if (shown) { note("decoder: %s", source_.error().c_str()); result = VIDEO_STOPPED; break; }
        }
        // Until a key, a flip, a picture, or the time of the next one.
        double wait = 0.5;
        const double t = now();
        if (t < band_until_) wait = std::min(wait, 0.1);
        if (typed < keys_.size()) wait = std::min(wait, 0.01);
        if (!vop_pending(display_.v) && running_ && !paused_ && !waiting_) {
            auto v = source_.pictures();
            if (!v.queue.empty()) {
                // The vblank it belongs to, and the start of the frame before that.
                const double due = v.queue.front().picture.pts - period_ / 2 - media(next_vblank(t));
                wait = std::min(wait, due <= 0 ? 0 : next_vblank(t) - t + std::floor(due / period_) * period_ + 0.0005);
            } else if (v.ended) {
                wait = std::min(wait, std::max(0.0, video_.duration - media(t)));
            }
        }
        if (rmp_input_pending()) wait = 0;
        pollfd fds[4] = {{vop_pending(display_.v) ? vop_fd(display_.v) : -1, POLLIN, 0}, {rmp_input_fd(), POLLIN, 0},
                         {rmp_input_extra_fd(), POLLIN, 0}, {event_, POLLIN, 0}};
        if (poll(fds, 4, int(std::ceil(wait * 1000))) < 0 && errno != EINTR) { result = VIDEO_DISPLAY; break; }
        if (fds[3].revents & POLLIN) {
            std::uint64_t many;
            if (read(event_, &many, sizeof many) < 0) {}
        }
    }
    const double took = now() - began;
    note("result=%d shown=%u dropped=%u late=%u latest=%.3f empty=%u decoded=%llu buffers=%d seconds=%.2f turn_ms=%.2f left_out=%d",
         result, shown_, dropped_, late_, latest_, starved_, static_cast<unsigned long long>(source_.decoded()), source_.buffers(), took,
         turning_ && turning_->count ? turning_->seconds * 1000 / turning_->count : 0.0, turning_ ? turning_->left_out : 0);
    rmp_input_close();
    vop_restore(display_.v); // the console first: what follows can take a moment
    if (turning_) turning_->stop();
    terminal.reset();
    // A seek can be far from done. The kernel takes everything back by itself.
    static volatile std::sig_atomic_t last_result;
    last_result = result;
    std::signal(SIGALRM, [](int) { _exit(last_result); });
    alarm(2);
    source_.stop();
    alarm(0);
    return result;
}
} // namespace

int main(int argc, char **argv)
{
    bool check = false;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; ++i) {
        if (!std::strcmp(argv[i], "--")) { ++i; break; }
        if (!std::strcmp(argv[i], "--check")) check = true;
        else if (!std::strcmp(argv[i], "--lang") && i + 1 < argc) i18n_set(!std::strcmp(argv[++i], "en") ? I18N_EN : I18N_JA);
        else { std::fprintf(stderr, "usage: fdtp-video [--lang ja|en] [--check] [--] FILE\n"); return 2; }
    }
    if (i + 1 != argc) { std::fprintf(stderr, "usage: fdtp-video [--lang ja|en] [--check] [--] FILE\n"); return 2; }
    if (const char *path = std::getenv("FDTP_VIDEO_LOG"); path && *path) log_file = std::fopen(path, "a");
    std::signal(SIGPIPE, SIG_IGN);
    try {
        File file;
        Mp4Video video;
        std::string why;
        // Until the video begins, the signals end the program at once, and so does the time: FDTP waits for it.
        alarm(30);
        int width = 0, height = 0, code = file.open(argv[i]);
        if (!code) code = examine(file, video, width, height, why);
        alarm(0);
        note("%s: %d %s %dx%d %.2f s, turn %d", check ? "check" : "open", code, why.c_str(), width, height, video.duration, video.rotation);
        if (check) std::printf("%d %s\n", code, why.c_str());
        if (code || check) return code;
        return Player(file, video, width, height).run();
    } catch (const std::bad_alloc &) {
        return VIDEO_MEMORY;
    } catch (const std::exception &e) {
        note("%s", e.what());
        return VIDEO_STOPPED;
    }
}
