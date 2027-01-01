// This file is part of FDTP (File & Directory Tool for Pomera).
// SPDX-FileCopyrightText: 2027 yasoteien
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "vpu_device.hpp"
#include "h265_controls.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <linux/media.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace fdtp::video {
namespace {
constexpr auto kInput = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
constexpr auto kPicture = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;

int call(int fd, unsigned long request, void *argument)
{
    int r;
    do r = ioctl(fd, request, argument); while (r < 0 && errno == EINTR);
    return r;
}
bool fail(std::string &why, const char *what)
{
    why = std::string(what) + ": " + std::strerror(errno);
    return false;
}
struct Fd {
    int fd = -1;
    Fd() = default;
    explicit Fd(int f) : fd(f) {}
    Fd(Fd &&o) noexcept : fd(o.fd) { o.fd = -1; }
    Fd &operator=(Fd &&o) noexcept { std::swap(fd, o.fd); return *this; }
    ~Fd() { if (fd >= 0) ::close(fd); }
    explicit operator bool() const { return fd >= 0; }
};
std::vector<std::string> nodes(const char *prefix)
{
    std::vector<std::string> out;
    if (DIR *dir = opendir("/dev")) {
        while (const dirent *e = readdir(dir))
            if (!std::strncmp(e->d_name, prefix, std::strlen(prefix)) && std::strspn(e->d_name + std::strlen(prefix), "0123456789") ==
                                                                             std::strlen(e->d_name + std::strlen(prefix)))
                out.emplace_back(e->d_name);
        closedir(dir);
    }
    std::sort(out.begin(), out.end());
    return out;
}
// Avoids opening webcams: sysfs names the driver without touching the device.
bool other_driver(const std::string &node, const char *driver)
{
    char link[256];
    const std::string path = "/sys/class/video4linux/" + node + "/device/driver";
    const ssize_t n = readlink(path.c_str(), link, sizeof link);
    if (n <= 0 || n == ssize_t(sizeof link)) return false;
    const std::string target(link, std::size_t(n));
    return target.substr(target.rfind('/') + 1) != driver;
}
timeval stamp(std::uint64_t id)
{
    timeval t{};
    t.tv_sec = decltype(t.tv_sec)(id / 1000000);
    t.tv_usec = decltype(t.tv_usec)(id % 1000000);
    return t;
}
template <class Out, std::size_t N> void raster(const std::array<std::uint8_t, N> &zigzag, int side, Out &out)
{
    int x = 0, y = 0;
    for (std::size_t i = 0; i < N; ++i) {
        out[y * side + x] = zigzag[i];
        if ((x + y) % 2 == 0) { // going up and right
            if (x == side - 1) ++y;
            else if (y == 0) ++x;
            else { ++x; --y; }
        } else {
            if (y == side - 1) ++x;
            else if (x == 0) ++y;
            else { --x; ++y; }
        }
    }
}
// Did the driver leave the input's size alone? The HEVC block has buffers in steps of 64x16
// and takes smaller pictures in them.
bool takes(const v4l2_format &f, std::uint32_t coded, int width, int height)
{
    const int w = int(f.fmt.pix_mp.width), h = int(f.fmt.pix_mp.height);
    if (f.fmt.pix_mp.pixelformat != coded) return false;
    return coded == V4L2_PIX_FMT_HEVC_SLICE ? w >= width && h >= height : w == width && h == height;
}
} // namespace

struct Device::Impl {
    Fd video, media;
    Layout layout;
    std::shared_ptr<BufferPool> pool;
    struct Input { void *map = nullptr; std::size_t size = 0; Fd request; bool busy = false; };
    std::vector<Input> inputs;
    std::uint32_t coded = V4L2_PIX_FMT_H264_SLICE;
    bool streaming = false, map = false;
    int width = 0, height = 0;

    Input *load(const std::vector<Piece> &pieces, std::size_t &used, std::string &why);
    bool queue(Input &in, std::size_t used, std::uint64_t id, int buffer, v4l2_ext_control *controls, std::size_t count,
               std::string &why);

    void stop()
    {
        if (streaming) {
            int type = kInput;
            call(video.fd, VIDIOC_STREAMOFF, &type);
            type = kPicture;
            call(video.fd, VIDIOC_STREAMOFF, &type);
            streaming = false;
        }
        for (auto &in : inputs) if (in.map) munmap(in.map, in.size);
        inputs.clear();
        if (pool) pool->retire(); // pictures still held keep theirs
        pool.reset();
        if (video) {
            for (const auto type : {kInput, kPicture}) {
                v4l2_requestbuffers r{};
                r.type = type;
                r.memory = V4L2_MEMORY_MMAP;
                call(video.fd, VIDIOC_REQBUFS, &r);
            }
        }
    }
    ~Impl() { stop(); }
};

Device::Device() : impl_(std::make_unique<Impl>()) {}
Device::~Device() = default;
Device::Device(Device &&) noexcept = default;
Device &Device::operator=(Device &&) noexcept = default;
void Device::close() { impl_ = std::make_unique<Impl>(); }
const Layout &Device::layout() const { return impl_->layout; }
const std::shared_ptr<BufferPool> &Device::pool() const { return impl_->pool; }

bool Device::open(VideoCodec codec, std::string &why)
{
    close();
    const bool hevc = codec == VideoCodec::h265;
    const char *const driver = hevc ? "rkvdec" : "hantro-vpu";
    impl_->coded = hevc ? V4L2_PIX_FMT_HEVC_SLICE : V4L2_PIX_FMT_H264_SLICE;
    why = hevc ? "no H.265 hardware decoder" : "no H.264 hardware decoder";
    for (const auto &node : nodes("video")) {
        if (other_driver(node, driver)) continue;
        Fd video(::open(("/dev/" + node).c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC));
        if (!video) {
            if (errno == EACCES) why = "/dev/" + node + ": " + std::strerror(errno);
            continue;
        }
        v4l2_capability cap{};
        if (call(video.fd, VIDIOC_QUERYCAP, &cap) < 0 || std::strcmp(reinterpret_cast<const char *>(cap.driver), driver)) continue;
        const std::uint32_t caps = cap.capabilities & V4L2_CAP_DEVICE_CAPS ? cap.device_caps : cap.capabilities;
        if (!(caps & V4L2_CAP_VIDEO_M2M_MPLANE) || !(caps & V4L2_CAP_STREAMING)) continue;
        bool found = false; // the encoder is a node of the same driver
        for (std::uint32_t i = 0; i < 64 && !found; ++i) {
            v4l2_fmtdesc f{};
            f.index = i;
            f.type = kInput;
            if (call(video.fd, VIDIOC_ENUM_FMT, &f) < 0) break;
            found = f.pixelformat == impl_->coded;
        }
        if (!found) continue;
        for (const auto &name : nodes("media")) {
            Fd media(::open(("/dev/" + name).c_str(), O_RDWR | O_CLOEXEC));
            media_device_info info{};
            if (!media || call(media.fd, MEDIA_IOC_DEVICE_INFO, &info) < 0) continue;
            if (std::strcmp(info.driver, driver) ||
                std::strncmp(info.bus_info, reinterpret_cast<const char *>(cap.bus_info), sizeof info.bus_info)) continue;
            impl_->video = std::move(video);
            impl_->media = std::move(media);
            return true;
        }
        why = "no media device for " + node;
    }
    return false;
}

bool Device::configure(int width, int height, std::size_t max_bitstream, int inputs, int need, int want, bool map,
                       std::string &why)
{
    Impl &d = *impl_;
    if (!d.video) { why = "not open"; return false; }
    d.stop();
    v4l2_format f{};
    f.type = kInput;
    f.fmt.pix_mp.width = std::uint32_t(width);
    f.fmt.pix_mp.height = std::uint32_t(height);
    f.fmt.pix_mp.pixelformat = d.coded;
    f.fmt.pix_mp.num_planes = 1;
    f.fmt.pix_mp.plane_fmt[0].sizeimage = std::uint32_t(max_bitstream);
    if (call(d.video.fd, VIDIOC_S_FMT, &f) < 0) return fail(why, "S_FMT input");
    const bool hevc = d.coded == V4L2_PIX_FMT_HEVC_SLICE;
    if (!takes(f, d.coded, width, height)) {
        why = "size not supported by the VPU";
        return false;
    }
    if (hevc) {
        // rkvdec chooses the picture format by the SPS, and cannot do so any more once there are buffers.
        v4l2_ctrl_hevc_sps sps{};
        sps.pic_width_in_luma_samples = std::uint16_t(width);
        sps.pic_height_in_luma_samples = std::uint16_t(height);
        sps.chroma_format_idc = 1;
        v4l2_ext_control c{};
        c.id = V4L2_CID_STATELESS_HEVC_SPS;
        c.size = sizeof sps;
        c.ptr = &sps;
        v4l2_ext_controls all{};
        all.which = V4L2_CTRL_WHICH_CUR_VAL;
        all.count = 1;
        all.controls = &c;
        if (call(d.video.fd, VIDIOC_S_EXT_CTRLS, &all) < 0) return fail(why, "S_EXT_CTRLS format");
    }
    f = {};
    f.type = kPicture;
    f.fmt.pix_mp.width = std::uint32_t(width);
    f.fmt.pix_mp.height = std::uint32_t(height);
    f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
    f.fmt.pix_mp.num_planes = 1;
    if (call(d.video.fd, VIDIOC_S_FMT, &f) < 0) return fail(why, "S_FMT picture");
    const auto &pix = f.fmt.pix_mp;
    if (pix.pixelformat != V4L2_PIX_FMT_NV12 || pix.num_planes != 1 || int(pix.width) < width || int(pix.height) < height ||
        pix.plane_fmt[0].bytesperline < pix.width ||
        std::uint64_t(pix.plane_fmt[0].bytesperline) * pix.height * 3 / 2 > pix.plane_fmt[0].sizeimage) {
        why = "unexpected picture format";
        return false;
    }
    d.layout = {int(pix.width), int(pix.height), int(pix.plane_fmt[0].bytesperline),
                std::size_t(pix.plane_fmt[0].bytesperline) * pix.height, pix.plane_fmt[0].sizeimage};

    v4l2_requestbuffers r{};
    r.count = std::uint32_t(inputs);
    r.type = kInput;
    r.memory = V4L2_MEMORY_MMAP;
    if (call(d.video.fd, VIDIOC_REQBUFS, &r) < 0) return fail(why, "REQBUFS input");
    if (!(r.capabilities & V4L2_BUF_CAP_SUPPORTS_REQUESTS)) { why = "no request support"; return false; }
    for (std::uint32_t i = 0; i < r.count; ++i) {
        v4l2_buffer b{};
        v4l2_plane plane{};
        b.index = i;
        b.type = kInput;
        b.memory = V4L2_MEMORY_MMAP;
        b.m.planes = &plane;
        b.length = 1;
        if (call(d.video.fd, VIDIOC_QUERYBUF, &b) < 0) return fail(why, "QUERYBUF input");
        Impl::Input in;
        void *p = mmap(nullptr, plane.length, PROT_READ | PROT_WRITE, MAP_SHARED, d.video.fd, off_t(plane.m.mem_offset));
        if (p == MAP_FAILED) return fail(why, "mmap input");
        in.map = p;
        in.size = plane.length;
        d.inputs.push_back(std::move(in));
        int request = -1;
        if (call(d.media.fd, MEDIA_IOC_REQUEST_ALLOC, &request) < 0) return fail(why, "REQUEST_ALLOC");
        d.inputs.back().request = Fd(request);
    }
    if (d.inputs.empty()) { why = "no input buffers"; return false; }

    r = {};
    r.count = std::uint32_t(want);
    r.type = kPicture;
    r.memory = V4L2_MEMORY_MMAP;
    if (call(d.video.fd, VIDIOC_REQBUFS, &r) < 0) return fail(why, "REQBUFS picture");
    if (int(r.count) < need) { why = "not enough memory for the pictures"; return false; }
    static std::atomic<std::uint32_t> serial{0};
    auto pool = std::make_shared<BufferPool>();
    pool->size = d.layout.size;
    pool->serial = ++serial;
    for (std::uint32_t i = 0; i < r.count; ++i) {
        v4l2_exportbuffer e{};
        e.type = kPicture;
        e.index = i;
        e.flags = O_CLOEXEC | O_RDWR;
        if (call(d.video.fd, VIDIOC_EXPBUF, &e) < 0) return fail(why, "EXPBUF");
        pool->buffers.push_back({e.fd, nullptr});
        if (!map) continue;
        void *p = mmap(nullptr, pool->size, PROT_READ, MAP_SHARED, e.fd, 0);
        if (p == MAP_FAILED) return fail(why, "mmap picture");
        pool->buffers.back().map = p;
    }
    d.pool = std::move(pool);
    for (const auto type : {kInput, kPicture}) {
        int t = type;
        if (call(d.video.fd, VIDIOC_STREAMON, &t) < 0) return fail(why, "STREAMON");
        d.streaming = true;
    }
    d.width = width;
    d.height = height;
    d.map = map;
    return true;
}

bool Device::fits(int width, int height, std::size_t max_bitstream, int inputs, int need, bool map) const
{
    const Impl &d = *impl_;
    return d.pool && d.streaming && d.width == width && d.height == height && d.map == map &&
        int(d.inputs.size()) >= inputs && int(d.pool->buffers.size()) >= need &&
        std::all_of(d.inputs.begin(), d.inputs.end(), [&](const Impl::Input &i) { return !i.busy && i.size >= max_bitstream; });
}

bool Device::accepts(int width, int height, std::string &why)
{
    v4l2_format f{};
    f.type = kInput;
    f.fmt.pix_mp.width = std::uint32_t(width);
    f.fmt.pix_mp.height = std::uint32_t(height);
    f.fmt.pix_mp.pixelformat = impl_->coded;
    f.fmt.pix_mp.num_planes = 1;
    f.fmt.pix_mp.plane_fmt[0].sizeimage = 65536;
    if (call(impl_->video.fd, VIDIOC_TRY_FMT, &f) < 0) return fail(why, "TRY_FMT input");
    if (takes(f, impl_->coded, width, height)) return true;
    why = "size not supported by the VPU";
    return false;
}

Device::Impl::Input *Device::Impl::load(const std::vector<Piece> &pieces, std::size_t &used, std::string &why)
{
    const auto slot = std::find_if(inputs.begin(), inputs.end(), [](const Input &i) { return !i.busy; });
    if (slot == inputs.end()) { why = "no free input buffer"; return nullptr; }
    Input &in = *slot;
    used = 0;
    for (const Piece &piece : pieces) {
        if (in.size - used < 3 || piece.size > in.size - used - 3) { why = "picture too large"; return nullptr; }
        auto *to = static_cast<std::uint8_t *>(in.map) + used;
        to[0] = 0; to[1] = 0; to[2] = 1;
        std::memcpy(to + 3, piece.data, piece.size);
        used += piece.size + 3;
    }
    // The HEVC block reads up to 80 bytes on; it should not find an older picture there.
    if (coded == V4L2_PIX_FMT_HEVC_SLICE)
        std::memset(static_cast<std::uint8_t *>(in.map) + used, 0, std::min<std::size_t>(in.size - used, 80));
    return &in;
}

bool Device::submit(const h265::Job &job, std::string &why)
{
    std::size_t used = 0;
    Impl::Input *in = impl_->load(*job.pieces, used, why);
    if (!in) return false;
    h265::Controls c(job);
    return impl_->queue(*in, used, job.id, job.buffer, c.list.data(), c.list.size(), why);
}

bool Device::submit(const Job &job, std::string &why)
{
    std::size_t used = 0;
    Impl::Input *in = impl_->load(*job.pieces, used, why);
    if (!in) return false;

    const Sps &s = *job.sps;
    v4l2_ctrl_h264_sps sps{};
    sps.profile_idc = std::uint8_t(s.profile_idc);
    sps.constraint_set_flags = std::uint8_t(s.constraint_flags);
    sps.level_idc = std::uint8_t(s.level_idc);
    sps.seq_parameter_set_id = std::uint8_t(s.id);
    sps.chroma_format_idc = 1;
    sps.log2_max_frame_num_minus4 = std::uint8_t(s.log2_max_frame_num - 4);
    sps.pic_order_cnt_type = std::uint8_t(s.poc_type);
    sps.log2_max_pic_order_cnt_lsb_minus4 = std::uint8_t(s.log2_max_poc_lsb - 4);
    sps.max_num_ref_frames = std::uint8_t(s.num_ref_frames);
    sps.num_ref_frames_in_pic_order_cnt_cycle = std::uint8_t(s.offset_for_ref_frame.size());
    std::copy(s.offset_for_ref_frame.begin(), s.offset_for_ref_frame.end(), sps.offset_for_ref_frame);
    sps.offset_for_non_ref_pic = s.offset_for_non_ref_pic;
    sps.offset_for_top_to_bottom_field = s.offset_for_top_to_bottom_field;
    sps.pic_width_in_mbs_minus1 = std::uint16_t(s.width / 16 - 1);
    sps.pic_height_in_map_units_minus1 = std::uint16_t(s.height / 16 - 1);
    sps.flags = V4L2_H264_SPS_FLAG_FRAME_MBS_ONLY;
    if (s.delta_pic_order_always_zero) sps.flags |= V4L2_H264_SPS_FLAG_DELTA_PIC_ORDER_ALWAYS_ZERO;
    if (s.gaps_allowed) sps.flags |= V4L2_H264_SPS_FLAG_GAPS_IN_FRAME_NUM_VALUE_ALLOWED;
    if (s.direct_8x8_inference) sps.flags |= V4L2_H264_SPS_FLAG_DIRECT_8X8_INFERENCE;

    const Pps &p = *job.pps;
    ScalingLists lists;
    const bool scaled = scaling_lists(s, p, lists);
    v4l2_ctrl_h264_pps pps{};
    pps.pic_parameter_set_id = std::uint8_t(p.id);
    pps.seq_parameter_set_id = std::uint8_t(p.sps_id);
    pps.num_ref_idx_l0_default_active_minus1 = std::uint8_t(p.num_ref_idx[0] - 1);
    pps.num_ref_idx_l1_default_active_minus1 = std::uint8_t(p.num_ref_idx[1] - 1);
    pps.weighted_bipred_idc = std::uint8_t(p.weighted_bipred_idc);
    pps.pic_init_qp_minus26 = std::int8_t(p.pic_init_qp_minus26);
    pps.pic_init_qs_minus26 = std::int8_t(p.pic_init_qs_minus26);
    pps.chroma_qp_index_offset = std::int8_t(p.chroma_qp_index_offset);
    pps.second_chroma_qp_index_offset = std::int8_t(p.second_chroma_qp_index_offset);
    if (p.cabac) pps.flags |= V4L2_H264_PPS_FLAG_ENTROPY_CODING_MODE;
    if (p.pic_order_present) pps.flags |= V4L2_H264_PPS_FLAG_BOTTOM_FIELD_PIC_ORDER_IN_FRAME_PRESENT;
    if (p.weighted_pred) pps.flags |= V4L2_H264_PPS_FLAG_WEIGHTED_PRED;
    if (p.deblocking_control_present) pps.flags |= V4L2_H264_PPS_FLAG_DEBLOCKING_FILTER_CONTROL_PRESENT;
    if (p.constrained_intra_pred) pps.flags |= V4L2_H264_PPS_FLAG_CONSTRAINED_INTRA_PRED;
    if (p.redundant_pic_cnt_present) pps.flags |= V4L2_H264_PPS_FLAG_REDUNDANT_PIC_CNT_PRESENT;
    if (p.transform_8x8) pps.flags |= V4L2_H264_PPS_FLAG_TRANSFORM_8X8_MODE;
    if (scaled) pps.flags |= V4L2_H264_PPS_FLAG_SCALING_MATRIX_PRESENT;

    v4l2_ctrl_h264_scaling_matrix matrix;
    std::memset(&matrix, 16, sizeof matrix);
    for (std::size_t i = 0; i < 6; ++i) raster(lists.m4[i], 4, matrix.scaling_list_4x4[i]);
    for (std::size_t i = 0; i < 2; ++i) raster(lists.m8[i], 8, matrix.scaling_list_8x8[i]);

    const SliceHeader &h = *job.slice;
    v4l2_ctrl_h264_decode_params params{};
    std::size_t n = 0;
    for (const Reference &r : *job.references) {
        if (n == V4L2_H264_NUM_DPB_ENTRIES) break;
        // 8.2.4.2.3: frames that were never sent do not enter the lists of B slices (type 0).
        if (r.missing && job.has_b && s.poc_type == 0) continue;
        auto &e = params.dpb[n++];
        e.reference_ts = r.id * 1000; // stamp() in nanoseconds
        e.frame_num = std::uint16_t(r.long_term ? r.long_term_idx : r.frame_num);
        const int number = r.frame_num > h.frame_num ? r.frame_num - (1 << s.log2_max_frame_num) : r.frame_num;
        e.pic_num = std::uint32_t(r.long_term ? r.long_term_idx : number);
        e.fields = V4L2_H264_FRAME_REF;
        e.top_field_order_cnt = r.top;
        e.bottom_field_order_cnt = r.bottom;
        e.flags = V4L2_H264_DPB_ENTRY_FLAG_VALID | V4L2_H264_DPB_ENTRY_FLAG_ACTIVE;
        if (r.long_term) e.flags |= V4L2_H264_DPB_ENTRY_FLAG_LONG_TERM;
    }
    params.nal_ref_idc = std::uint16_t(h.nal_ref_idc);
    params.frame_num = std::uint16_t(h.frame_num);
    params.top_field_order_cnt = job.picture.top;
    params.bottom_field_order_cnt = job.picture.bottom;
    params.idr_pic_id = std::uint16_t(h.idr_pic_id);
    params.pic_order_cnt_lsb = std::uint16_t(h.poc_lsb);
    params.delta_pic_order_cnt_bottom = h.delta_poc_bottom;
    params.delta_pic_order_cnt0 = h.delta_poc[0];
    params.delta_pic_order_cnt1 = h.delta_poc[1];
    params.dec_ref_pic_marking_bit_size = std::uint32_t(h.marking_bits);
    params.pic_order_cnt_bit_size = std::uint32_t(h.poc_bits);
    if (h.idr) params.flags |= V4L2_H264_DECODE_PARAM_FLAG_IDR_PIC;
    if (job.has_b) params.flags |= V4L2_H264_DECODE_PARAM_FLAG_BFRAME;
    else if (job.has_p) params.flags |= V4L2_H264_DECODE_PARAM_FLAG_PFRAME;

    v4l2_ext_control c[4]{};
    c[0].id = V4L2_CID_STATELESS_H264_SPS; c[0].size = sizeof sps; c[0].ptr = &sps;
    c[1].id = V4L2_CID_STATELESS_H264_PPS; c[1].size = sizeof pps; c[1].ptr = &pps;
    c[2].id = V4L2_CID_STATELESS_H264_SCALING_MATRIX; c[2].size = sizeof matrix; c[2].ptr = &matrix;
    c[3].id = V4L2_CID_STATELESS_H264_DECODE_PARAMS; c[3].size = sizeof params; c[3].ptr = &params;
    return impl_->queue(*in, used, job.id, job.buffer, c, 4, why);
}

bool Device::Impl::queue(Input &in, std::size_t used, std::uint64_t id, int buffer, v4l2_ext_control *controls,
                         std::size_t count, std::string &why)
{
    v4l2_ext_controls all{};
    all.which = V4L2_CTRL_WHICH_REQUEST_VAL;
    all.request_fd = in.request.fd;
    all.count = std::uint32_t(count);
    all.controls = controls;
    if (call(video.fd, VIDIOC_S_EXT_CTRLS, &all) < 0) return fail(why, "S_EXT_CTRLS");

    v4l2_buffer b{};
    v4l2_plane plane{};
    b.type = kPicture;
    b.memory = V4L2_MEMORY_MMAP;
    b.index = std::uint32_t(buffer);
    b.m.planes = &plane;
    b.length = 1;
    if (call(video.fd, VIDIOC_QBUF, &b) < 0) return fail(why, "QBUF picture");
    b = {};
    plane = {};
    b.type = kInput;
    b.memory = V4L2_MEMORY_MMAP;
    b.index = std::uint32_t(&in - inputs.data());
    b.m.planes = &plane;
    b.length = 1;
    plane.bytesused = std::uint32_t(used);
    b.timestamp = stamp(id);
    b.flags = V4L2_BUF_FLAG_REQUEST_FD;
    b.request_fd = in.request.fd;
    if (call(video.fd, VIDIOC_QBUF, &b) < 0) return fail(why, "QBUF input");
    if (call(in.request.fd, MEDIA_REQUEST_IOC_QUEUE, nullptr) < 0) return fail(why, "REQUEST_QUEUE");
    in.busy = true;
    return true;
}

bool Device::wait(int &buffer, bool &corrupt, int timeout_ms, std::string &why)
{
    Impl &d = *impl_;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    const auto dequeue = [&](v4l2_buf_type type, v4l2_buffer &b, v4l2_plane &plane) {
        for (;;) {
            b = {};
            plane = {};
            b.type = type;
            b.memory = V4L2_MEMORY_MMAP;
            b.m.planes = &plane;
            b.length = 1;
            if (!call(d.video.fd, VIDIOC_DQBUF, &b)) return true;
            if (errno != EAGAIN) return fail(why, "DQBUF");
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
            if (left <= 0) { why = "the VPU did not answer"; return false; }
            pollfd p{d.video.fd, short(type == kPicture ? POLLIN : POLLOUT), 0};
            if (poll(&p, 1, int(left)) < 0 && errno != EINTR) return fail(why, "poll");
            if (p.revents & POLLERR) { why = "poll: device error"; return false; }
        }
    };
    v4l2_buffer b;
    v4l2_plane plane;
    if (!dequeue(kPicture, b, plane)) return false;
    buffer = int(b.index);
    corrupt = b.flags & V4L2_BUF_FLAG_ERROR;
    if (!dequeue(kInput, b, plane)) return false; // finished together with the picture
    if (b.index >= d.inputs.size()) { why = "DQBUF: bad index"; return false; }
    Impl::Input &in = d.inputs[b.index];
    if (call(in.request.fd, MEDIA_REQUEST_IOC_REINIT, nullptr) < 0) return fail(why, "REQUEST_REINIT");
    in.busy = false;
    return true;
}

} // namespace fdtp::video
