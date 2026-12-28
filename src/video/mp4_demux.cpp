// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2026 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "mp4_demux.hpp"

#include <algorithm>
#include <limits>

namespace fdtp::video {
namespace {
// More than 18 hours at 30 fps; keeps a forged count from eating the memory.
constexpr std::uint32_t kMaxSamples = 2000000;

constexpr std::uint32_t cc(char a, char b, char c, char d)
{
    return std::uint32_t(std::uint8_t(a)) << 24 | std::uint32_t(std::uint8_t(b)) << 16 |
           std::uint32_t(std::uint8_t(c)) << 8 | std::uint32_t(std::uint8_t(d));
}

// A range of the file. Reads past the end give 0.
struct Span {
    const std::uint8_t *p = nullptr;
    std::size_t n = 0;
    std::uint8_t u8(std::size_t at) const { return at < n ? p[at] : std::uint8_t(0); }
    std::uint32_t u16(std::size_t at) const { return std::uint32_t(u8(at)) << 8 | u8(at + 1); }
    std::uint32_t u32(std::size_t at) const { return u16(at) << 16 | u16(at + 2); }
    std::uint64_t u64(std::size_t at) const { return std::uint64_t(u32(at)) << 32 | u32(at + 4); }
    Span from(std::size_t at) const { return at < n ? Span{p + at, n - at} : Span{}; }
    explicit operator bool() const { return p != nullptr; }
};

// Calls f(type, body) for each box; f returns false to stop. A box that claims more than
// its parent holds is cut to the parent.
template <class F> void each_box(Span in, F f)
{
    std::size_t at = 0;
    while (in.n - at >= 8) {
        std::uint64_t size = in.u32(at);
        const std::uint32_t type = in.u32(at + 4);
        std::size_t head = 8;
        if (size == 1) { size = in.u64(at + 8); head = 16; }
        const std::size_t left = in.n - at;
        if (size == 0 || size > left) size = left;
        if (size < head) return;
        if (!f(type, Span{in.p + at + head, std::size_t(size) - head})) return;
        at += std::size_t(size);
    }
}

Span child(Span in, std::uint32_t want)
{
    Span found;
    each_box(in, [&](std::uint32_t type, Span body) {
        if (type != want) return true;
        found = body;
        return false;
    });
    return found;
}

// Entries of a full box ("version/flags, count, entries") that really are in the file.
std::uint32_t entries(Span box, std::size_t entry_size, std::size_t head = 8)
{
    if (box.n < head) return 0;
    return std::uint32_t(std::min<std::uint64_t>(box.u32(head - 4), (box.n - head) / entry_size));
}

bool fail(std::string *why, const char *text)
{
    if (why) *why = text;
    return false;
}

bool read_avcc(Span c, Mp4Video &v)
{
    if (c.n < 7 || c.u8(0) != 1) return false;
    v.nal_length_size = (c.u8(4) & 3) + 1;
    if (v.nal_length_size == 3) return false;
    std::size_t at = 5;
    for (int kind = 0; kind < 2; ++kind) {
        const int count = kind ? c.u8(at) : c.u8(at) & 31;
        ++at;
        for (int i = 0; i < count; ++i) {
            const std::size_t len = c.u16(at);
            at += 2;
            if (at > c.n || len > c.n - at) return false;
            if (len) (kind ? v.pps : v.sps).emplace_back(c.p + at, c.p + at + len);
            at += len;
        }
    }
    return true;
}

bool read_hvcc(Span c, Mp4Video &v)
{
    if (c.n < 23) return false; // version: some writers left it 0
    v.nal_length_size = (c.u8(21) & 3) + 1;
    if (v.nal_length_size == 3) return false;
    std::size_t at = 23;
    for (int groups = c.u8(22); groups; --groups) {
        const int type = c.u8(at) & 63;
        const std::uint32_t count = c.u16(at + 1);
        at += 3;
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::size_t len = c.u16(at);
            at += 2;
            if (at > c.n || len > c.n - at) return false;
            auto *to = type == 32 ? &v.vps : type == 33 ? &v.sps : type == 34 ? &v.pps : nullptr;
            if (to && len) to->emplace_back(c.p + at, c.p + at + len);
            at += len;
        }
    }
    return true;
}

// The matrix of the track header; only quarter turns count (phones held upright write them).
int read_rotation(Span tkhd)
{
    const std::size_t at = tkhd.u8(0) == 1 ? 52 : 40;
    if (tkhd.n < at + 36) return 0;
    const auto sign = [&](std::size_t i) { const auto v = std::int32_t(tkhd.u32(at + i * 4)); return (v > 0) - (v < 0); };
    const int a = sign(0), b = sign(1), c = sign(3), d = sign(4);
    if (!a && !d && b * c == -1) return b > 0 ? 90 : 270;
    if (!b && !c && a == -1 && d == -1) return 180;
    return 0;
}

bool read_track(Span trak, std::uint32_t movie_scale, Mp4Video &v, std::string *why)
{
    const Span mdia = child(trak, cc('m', 'd', 'i', 'a'));
    if (child(mdia, cc('h', 'd', 'l', 'r')).u32(8) != cc('v', 'i', 'd', 'e'))
        return fail(why, "no video track");
    const Span stbl = child(child(mdia, cc('m', 'i', 'n', 'f')), cc('s', 't', 'b', 'l'));
    const Span stsd = child(stbl, cc('s', 't', 's', 'd'));
    Span entry;
    std::uint32_t format = 0;
    int descriptions = 0;
    each_box(stsd.from(8), [&](std::uint32_t type, Span body) {
        if (!descriptions++) { entry = body; format = type; }
        return true;
    });
    if (format == cc('h', 'v', 'c', '1') || format == cc('h', 'e', 'v', '1')) v.codec = VideoCodec::h265;
    else if (format != cc('a', 'v', 'c', '1') && format != cc('a', 'v', 'c', '3'))
        return fail(why, "the video is neither H.264 nor H.265");
    v.rotation = read_rotation(child(trak, cc('t', 'k', 'h', 'd')));
    if (descriptions != 1) return fail(why, "more than one sample description");
    const Span boxes = entry.from(78); // VisualSampleEntry
    if (v.codec == VideoCodec::h265) {
        if (!read_hvcc(child(boxes, cc('h', 'v', 'c', 'C')), v)) return fail(why, "bad hvcC");
    } else if (!read_avcc(child(boxes, cc('a', 'v', 'c', 'C')), v)) {
        return fail(why, "bad avcC");
    }
    if (const Span colr = child(boxes, cc('c', 'o', 'l', 'r')); colr.n >= 10) {
        const auto kind = colr.u32(0);
        if (kind == cc('n', 'c', 'l', 'x') || kind == cc('n', 'c', 'l', 'c')) {
            v.colour_primaries = int(colr.u16(4));
            v.transfer_characteristics = int(colr.u16(6));
            v.matrix_coefficients = int(colr.u16(8));
            v.full_range = kind == cc('n', 'c', 'l', 'x') && (colr.u8(10) & 0x80);
        }
    }

    const Span mdhd = child(mdia, cc('m', 'd', 'h', 'd'));
    const std::uint32_t scale = mdhd.u32(mdhd.u8(0) == 1 ? 20 : 12);
    if (!scale) return fail(why, "bad mdhd");

    // Sizes.
    const Span stsz = child(stbl, cc('s', 't', 's', 'z'));
    const std::uint32_t fixed = stsz.u32(4);
    std::uint32_t count = fixed ? stsz.u32(8) : entries(stsz, 4, 12);
    if (!count) return fail(why, "no samples");
    if (count > kMaxSamples || (fixed && std::uint64_t(fixed) * count > v.size))
        return fail(why, "too many samples");
    v.samples.resize(count);
    for (std::uint32_t i = 0; i < count; ++i) v.samples[i].size = fixed ? fixed : stsz.u32(12 + std::size_t(i) * 4);

    // Places: stsc runs over the chunks of stco/co64.
    const Span stco = child(stbl, cc('s', 't', 'c', 'o')), co64 = child(stbl, cc('c', 'o', '6', '4'));
    const Span stsc = child(stbl, cc('s', 't', 's', 'c'));
    const std::uint32_t chunks = stco ? entries(stco, 4) : entries(co64, 8);
    const std::uint32_t runs = entries(stsc, 12);
    std::uint32_t placed = 0;
    bool cut = false;
    for (std::uint32_t r = 0; r < runs && placed < count && !cut; ++r) {
        const std::size_t at = 8 + std::size_t(r) * 12;
        const std::uint32_t first = stsc.u32(at), per_chunk = stsc.u32(at + 4);
        const std::uint32_t next = r + 1 < runs ? stsc.u32(at + 12) : chunks + 1;
        if (!first || next < first || !per_chunk) return fail(why, "bad stsc");
        for (std::uint32_t c = first; c < next && c <= chunks && placed < count && !cut; ++c) {
            std::uint64_t offset = stco ? stco.u32(8 + std::size_t(c - 1) * 4) : co64.u64(8 + std::size_t(c - 1) * 8);
            for (std::uint32_t s = 0; s < per_chunk && placed < count; ++s) {
                Mp4Sample &sample = v.samples[placed];
                if (offset > v.size || sample.size > v.size - offset) { cut = true; break; }
                sample.offset = std::size_t(offset);
                offset += sample.size;
                ++placed;
            }
        }
    }
    if (!placed) return fail(why, "no sample data");
    count = placed;
    v.samples.resize(count);

    // Times, in track units.
    std::vector<std::int64_t> pts(count);
    const Span stts = child(stbl, cc('s', 't', 't', 's'));
    const std::uint32_t time_runs = entries(stts, 8);
    if (!time_runs) return fail(why, "bad stts");
    std::int64_t dts = 0;
    std::uint32_t delta = 0;
    for (std::uint32_t r = 0, i = 0; i < count; ++r) {
        const bool have = r < time_runs; // a short table keeps its last step
        const std::uint32_t n = have ? stts.u32(8 + std::size_t(r) * 8) : count;
        if (have) delta = stts.u32(12 + std::size_t(r) * 8);
        for (std::uint32_t k = 0; k < n && i < count; ++k, ++i) { pts[i] = dts; dts += delta; }
    }
    const Span ctts = child(stbl, cc('c', 't', 't', 's'));
    const std::uint32_t shifts = entries(ctts, 8);
    v.has_ctts = shifts > 0;
    for (std::uint32_t r = 0, i = 0; r < shifts && i < count; ++r) {
        const std::uint32_t n = ctts.u32(8 + std::size_t(r) * 8);
        // Version 1 is signed; version 0 files with negative offsets exist too.
        const auto shift = std::int64_t(std::int32_t(ctts.u32(12 + std::size_t(r) * 8)));
        for (std::uint32_t k = 0; k < n && i < count; ++k, ++i) pts[i] += shift;
    }

    // Sync samples. The first one always counts, or nothing could start.
    if (const Span stss = child(stbl, cc('s', 't', 's', 's'))) {
        const std::uint32_t n = entries(stss, 4);
        for (std::uint32_t i = 0; i < n; ++i)
            if (const std::uint32_t s = stss.u32(8 + std::size_t(i) * 4); s >= 1 && s <= count) v.samples[s - 1].sync = true;
        v.samples[0].sync = true;
    } else {
        for (auto &s : v.samples) s.sync = true;
    }

    // Edit list: the first real edit gives the start, and the end when it is the only one.
    // A leading empty edit (a delay) is dropped on purpose: the first picture is time 0.
    std::int64_t start = *std::min_element(pts.begin(), pts.end());
    std::int64_t end = std::numeric_limits<std::int64_t>::max();
    if (const Span elst = child(child(trak, cc('e', 'd', 't', 's')), cc('e', 'l', 's', 't'))) {
        const bool wide = elst.u8(0) == 1;
        const std::size_t step = wide ? 20 : 12;
        const std::uint32_t n = entries(elst, step);
        int real = 0;
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::size_t at = 8 + std::size_t(i) * step;
            const std::uint64_t length = wide ? elst.u64(at) : elst.u32(at);
            const std::int64_t from = wide ? std::int64_t(elst.u64(at + 8)) : std::int32_t(elst.u32(at + 4));
            if (from < 0) continue;
            if (real++) { end = std::numeric_limits<std::int64_t>::max(); break; }
            if (from > (std::int64_t(1) << 52)) continue;
            start = from;
            const double units = movie_scale ? double(length) * scale / movie_scale : 0;
            if (units > 0 && units < 4e15) end = start + std::int64_t(units + 0.5);
        }
    }
    // The picture on screen at the start of the edit stays, so a start that falls a tick
    // after a picture (rounding in the writer) does not lose it.
    std::int64_t keep = std::numeric_limits<std::int64_t>::min(), last = keep;
    for (const auto t : pts) {
        if (t <= start) keep = std::max(keep, t);
        last = std::max(last, t);
    }
    if (keep == std::numeric_limits<std::int64_t>::min()) start = *std::min_element(pts.begin(), pts.end());
    bool any = false;
    for (std::uint32_t i = 0; i < count; ++i) any = any || (pts[i] >= keep && pts[i] < end);
    if (!any) { keep = std::numeric_limits<std::int64_t>::min(); end = std::numeric_limits<std::int64_t>::max(); }
    for (std::uint32_t i = 0; i < count; ++i) {
        v.samples[i].shown = pts[i] >= keep && pts[i] < end;
        v.samples[i].pts = double(std::max<std::int64_t>(0, pts[i] - start)) / scale;
    }
    v.duration = double(std::max<std::int64_t>(0, std::min(end, last + std::int64_t(delta)) - start)) / scale;
    return true;
}
} // namespace

bool open_mp4(const std::uint8_t *data, std::size_t size, Mp4Video &out, std::string *why)
{
    const Span file{data, data ? size : 0};
    Span moov;
    bool fragmented = false;
    each_box(file, [&](std::uint32_t type, Span body) {
        if (type == cc('m', 'o', 'o', 'v') && !moov) moov = body;
        fragmented = fragmented || type == cc('m', 'o', 'o', 'f');
        return true;
    });
    if (!moov) return fail(why, "not an MP4 file");
    if (fragmented) return fail(why, "fragmented MP4");
    const Span mvhd = child(moov, cc('m', 'v', 'h', 'd'));
    const std::uint32_t movie_scale = mvhd.u32(mvhd.u8(0) == 1 ? 20 : 12);

    bool ok = false;
    int tried = 0; // video tracks that did not do; a file can hold thousands, each announcing millions of samples
    std::string reason = "no video track";
    each_box(moov, [&](std::uint32_t type, Span body) {
        if (type != cc('t', 'r', 'a', 'k')) return true;
        Mp4Video video;
        video.data = data;
        video.size = size;
        std::string text;
        ok = read_track(body, movie_scale, video, &text);
        if (ok) out = std::move(video);
        else if (text != "no video track") { reason = text; ++tried; }
        return !ok && tried < 8;
    });
    if (ok)
        each_box(moov, [&](std::uint32_t type, Span body) {
            if (type == cc('t', 'r', 'a', 'k') &&
                child(child(body, cc('m', 'd', 'i', 'a')), cc('h', 'd', 'l', 'r')).u32(8) == cc('s', 'o', 'u', 'n')) out.has_sound = true;
            return !out.has_sound;
        });
    if (!ok && why) *why = reason;
    return ok;
}

} // namespace fdtp::video
