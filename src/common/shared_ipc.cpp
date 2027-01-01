#include "ios_vcam/shared_ipc.h"
#include "ios_vcam/image_convert.h"
#ifdef TJCAP_USE_RUST_CORE
#include "ios_vcam/tjcap_core_ffi.h"
#endif

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <new>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#include <sddl.h>
#include <cstdio>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ios_vcam {

#ifdef _WIN32
namespace {

std::wstring MakeLocalWinName(const std::string& shm_name, const wchar_t* suffix) {
    std::wstring wname = L"Local\\";
    for (char c : shm_name) {
        wname.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    }
    if (suffix) {
        wname += suffix;
    }
    return wname;
}

// Use the token user even when the elevated token's owner is Administrators.
// Consumers request only FILE_MAP_READ or SYNCHRONIZE.
struct CaptureSecurity {
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};
    ~CaptureSecurity() { if (attributes.lpSecurityDescriptor) LocalFree(attributes.lpSecurityDescriptor); }

    bool Init() {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
        alignas(TOKEN_USER) BYTE data[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
        DWORD size = 0;
        BOOL ok = GetTokenInformation(token, TokenUser, data, sizeof(data), &size);
        CloseHandle(token);
        if (!ok) return false;
        LPWSTR sid = nullptr;
        if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(data)->User.Sid, &sid)) return false;
        std::wstring acl = std::wstring(L"D:P(A;;GA;;;SY)(A;;GA;;;") + sid + L")";
        LocalFree(sid);
        return ConvertStringSecurityDescriptorToSecurityDescriptorW(
            acl.c_str(), SDDL_REVISION_1, &attributes.lpSecurityDescriptor, nullptr) != FALSE;
    }
};

}  // namespace
#endif

uint64_t MonotonicMillisNow() {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

uint64_t MonotonicMicrosNow() {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}

#ifdef TJCAP_USE_RUST_CORE
static_assert(sizeof(FrameTimeSample) == sizeof(TjCapRsFrameTimeSample),
              "FrameTimeSample and TjCapRsFrameTimeSample sizes must match");
static_assert(offsetof(FrameTimeSample, frame_seq) == offsetof(TjCapRsFrameTimeSample, frame_seq) &&
                  offsetof(FrameTimeSample, frame_interval_us) == offsetof(TjCapRsFrameTimeSample, frame_interval_us) &&
                  offsetof(FrameTimeSample, pts_delta_us) == offsetof(TjCapRsFrameTimeSample, pts_delta_us) &&
                  offsetof(FrameTimeSample, decode_us) == offsetof(TjCapRsFrameTimeSample, decode_us) &&
                  offsetof(FrameTimeSample, pipeline_us) == offsetof(TjCapRsFrameTimeSample, pipeline_us) &&
                  offsetof(FrameTimeSample, stream_flags) == offsetof(TjCapRsFrameTimeSample, stream_flags) &&
                  offsetof(FrameTimeSample, cause) == offsetof(TjCapRsFrameTimeSample, cause) &&
                  offsetof(FrameTimeSample, flags) == offsetof(TjCapRsFrameTimeSample, flags),
              "FrameTimeSample and TjCapRsFrameTimeSample field layouts must match");
#endif

void AlignAdaptiveDimensions(uint32_t in_w, uint32_t in_h, uint32_t& out_w, uint32_t& out_h) {
#ifdef TJCAP_USE_RUST_CORE
    tjcap_rs_ipc_align_adaptive_dimensions(in_w, in_h, &out_w, &out_h);
#else
    if (in_w < 64 || in_h < 64) {
        out_w = kDefaultCanvasWidth;
        out_h = kDefaultCanvasHeight;
        return;
    }
    uint32_t w = std::min(in_w, kMaxFrameDimension);
    uint32_t h = std::min(in_h, kMaxFrameDimension);
    if (static_cast<uint64_t>(w) * h > kMaxVideoPixels) {
        // Scale down proportionally to fit within kMaxVideoPixels while keeping exact aspect ratio
        double scale = 0.999;
        while (static_cast<uint64_t>(w * scale) * static_cast<uint64_t>(h * scale) > kMaxVideoPixels) {
            scale *= 0.95;
        }
        w = static_cast<uint32_t>(w * scale);
        h = static_cast<uint32_t>(h * scale);
    }
    out_w = std::max(64U, (w + 2U) & ~3U);
    out_h = std::max(64U, h & ~1U);
#endif
}

void ClampAdaptiveDimensionsToMax(
    uint32_t in_w,
    uint32_t in_h,
    uint32_t max_long_edge,
    uint32_t& out_w,
    uint32_t& out_h) {
#ifdef TJCAP_USE_RUST_CORE
    tjcap_rs_ipc_clamp_adaptive_dimensions(in_w, in_h, max_long_edge, &out_w, &out_h);
#else
    if (in_w < 64 || in_h < 64) {
        out_w = kDefaultCanvasWidth;
        out_h = kDefaultCanvasHeight;
        return;
    }
    uint32_t cap = std::clamp(max_long_edge, 320U, kMaxFrameDimension);
    uint32_t cur_max = std::max(in_w, in_h);
    uint32_t scaled_w = in_w;
    uint32_t scaled_h = in_h;
    if (cur_max > cap) {
        scaled_w = static_cast<uint32_t>((static_cast<uint64_t>(in_w) * cap + cur_max / 2U) / cur_max);
        scaled_h = static_cast<uint32_t>((static_cast<uint64_t>(in_h) * cap + cur_max / 2U) / cur_max);
    }
    AlignAdaptiveDimensions(scaled_w, scaled_h, out_w, out_h);
#endif
}

StreamHealthGrade EvaluateStreamHealthGrade(const StreamHealthSnapshot& s) {
#ifdef TJCAP_USE_RUST_CORE
    return static_cast<StreamHealthGrade>(tjcap_rs_ipc_evaluate_stream_health_grade(
        s.active ? 1U : 0U,
        s.waiting_first_frame ? 1U : 0U,
        s.mock_source ? 1U : 0U,
        s.fps,
        s.bitrate_mbps,
        s.decode_latency_ms,
        s.pipeline_latency_ms,
        s.last_frame_age_ms));
#else
    if (!s.active) {
        return StreamHealthGrade::Idle;
    }
    if (s.waiting_first_frame) {
        return StreamHealthGrade::WaitingStream;
    }
    if (s.pipeline_latency_ms > 14.0 || s.decode_latency_ms > 12.0) {
        return StreamHealthGrade::Warning;
    }
    if (!s.mock_source && (s.last_frame_age_ms > 450ULL || (s.fps < 18.0 && s.bitrate_mbps < 3.5))) {
        return StreamHealthGrade::StaticVfr;
    }
    if (s.fps < 22.0 && s.bitrate_mbps >= 3.5) {
        return StreamHealthGrade::Warning;
    }
    return StreamHealthGrade::Excellent;
#endif
}

FrameDropCause ClassifyFrameTimeSample(
    uint32_t frame_interval_us,
    uint32_t pts_delta_us,
    uint32_t decode_us,
    uint32_t pipeline_us,
    uint32_t stream_flags,
    bool decode_drop_occurred) {
#ifdef TJCAP_USE_RUST_CORE
    return static_cast<FrameDropCause>(tjcap_rs_ipc_classify_frame_time_sample(
        frame_interval_us,
        pts_delta_us,
        decode_us,
        pipeline_us,
        stream_flags,
        decode_drop_occurred ? 1U : 0U));
#else
    const bool high_refresh = (stream_flags & kStreamFlagHighRefresh) != 0U;
    const bool mock_source = (stream_flags & kStreamFlagMockSource) != 0U;

    const uint32_t target_us = high_refresh ? 8333U : 16667U;
    const uint32_t smooth_cap_us = high_refresh ? 12500U : 22500U;
    const uint32_t pc_load_us = high_refresh ? 7000U : 13000U;
    const uint32_t usb_jitter_us = high_refresh ? 5000U : 8000U;

    // 1. PC decode / NV12 pipeline bottleneck (direct measurement or decoder drop)
    if (decode_drop_occurred ||
        pipeline_us >= pc_load_us ||
        decode_us >= (pc_load_us * 90U / 100U) ||
        (frame_interval_us > smooth_cap_us && pipeline_us >= (frame_interval_us * 55U / 100U))) {
        return FrameDropCause::PcDecodeLoad;
    }

    // 2. USB cable / transport jitter (host arrival timing diverges sharply from device PTS pacing)
    const bool valid_pts = (pts_delta_us >= 2000U && pts_delta_us <= 2000000U);
    if (valid_pts) {
        const uint32_t drift_us =
            (frame_interval_us >= pts_delta_us) ? (frame_interval_us - pts_delta_us) : (pts_delta_us - frame_interval_us);

        // Delayed arrival: USB stalled / retransmitted beyond device PTS pacing
        if (frame_interval_us > smooth_cap_us &&
            frame_interval_us > pts_delta_us + usb_jitter_us &&
            static_cast<uint64_t>(drift_us) * 100ULL >= static_cast<uint64_t>(pts_delta_us) * 22ULL) {
            return FrameDropCause::UsbJitter;
        }

        // Burst bunching: frames arrived back-to-back right after a USB stall release
        if (pts_delta_us >= (target_us * 75U / 100U) &&
            frame_interval_us <= (target_us * 45U / 100U) &&
            pts_delta_us >= frame_interval_us + usb_jitter_us) {
            return FrameDropCause::UsbJitter;
        }
    } else if (!mock_source && frame_interval_us > 0U && frame_interval_us <= (target_us * 40U / 100U)) {
        return FrameDropCause::UsbJitter;
    }

    // 3. Phone-side VFR / 30fps / ProMotion / static screen pacing
    if (frame_interval_us > smooth_cap_us) {
        if (valid_pts && pts_delta_us > smooth_cap_us) {
            return FrameDropCause::PhoneVfr;
        }
        if (!mock_source) {
            return FrameDropCause::PhoneVfr;
        }
    }

    return FrameDropCause::Smooth;
#endif
}

FrameTimeWindowStats AnalyzeFrameTimeWindow(
    const FrameTimeSample* samples,
    size_t sample_count,
    bool high_refresh,
    bool mock_source,
    uint64_t last_frame_age_ms) {
#ifdef TJCAP_USE_RUST_CORE
    TjCapRsFrameTimeWindowStats rs{};
    tjcap_rs_ipc_analyze_frame_time_window(
        reinterpret_cast<const TjCapRsFrameTimeSample*>(samples),
        sample_count,
        high_refresh ? 1U : 0U,
        mock_source ? 1U : 0U,
        last_frame_age_ms,
        &rs);
    FrameTimeWindowStats out{};
    out.sample_count = rs.sample_count;
    out.avg_frame_ms = rs.avg_frame_ms;
    out.p99_frame_ms = rs.p99_frame_ms;
    out.low_1pct_fps = rs.low_1pct_fps;
    out.max_frame_ms = rs.max_frame_ms;
    out.avg_pipeline_ms = rs.avg_pipeline_ms;
    out.max_pipeline_ms = rs.max_pipeline_ms;
    out.avg_usb_jitter_ms = rs.avg_usb_jitter_ms;
    out.max_usb_jitter_ms = rs.max_usb_jitter_ms;
    out.smooth_count = rs.smooth_count;
    out.vfr_count = rs.vfr_count;
    out.usb_jitter_count = rs.usb_jitter_count;
    out.pc_load_count = rs.pc_load_count;
    out.dominant_cause = static_cast<FrameDropCause>(rs.dominant_cause);
    return out;
#else
    FrameTimeWindowStats out{};
    if (!samples || sample_count == 0) {
        if (!mock_source && last_frame_age_ms > 250ULL) {
            out.dominant_cause = FrameDropCause::PhoneVfr;
        }
        return out;
    }

    out.sample_count = sample_count;
    std::vector<double> sorted_ms;
    sorted_ms.reserve(sample_count);

    double sum_ft_ms = 0.0;
    double sum_pipe_ms = 0.0;
    double sum_jitter_ms = 0.0;
    size_t jitter_samples = 0;

    for (size_t i = 0; i < sample_count; ++i) {
        const FrameTimeSample& s = samples[i];
        double ft_ms = static_cast<double>(s.frame_interval_us) / 1000.0;
        double pipe_ms = static_cast<double>(s.pipeline_us) / 1000.0;
        sorted_ms.push_back(ft_ms);
        sum_ft_ms += ft_ms;
        sum_pipe_ms += pipe_ms;
        if (ft_ms > out.max_frame_ms) out.max_frame_ms = ft_ms;
        if (pipe_ms > out.max_pipeline_ms) out.max_pipeline_ms = pipe_ms;

        if (s.pts_delta_us >= 2000U && s.pts_delta_us <= 2000000U) {
            uint32_t d = (s.frame_interval_us >= s.pts_delta_us)
                             ? (s.frame_interval_us - s.pts_delta_us)
                             : (s.pts_delta_us - s.frame_interval_us);
            double j_ms = static_cast<double>(d) / 1000.0;
            sum_jitter_ms += j_ms;
            ++jitter_samples;
            if (j_ms > out.max_usb_jitter_ms) out.max_usb_jitter_ms = j_ms;
        }

        switch (static_cast<FrameDropCause>(s.cause)) {
            case FrameDropCause::PhoneVfr:
                ++out.vfr_count;
                break;
            case FrameDropCause::UsbJitter:
                ++out.usb_jitter_count;
                break;
            case FrameDropCause::PcDecodeLoad:
                ++out.pc_load_count;
                break;
            case FrameDropCause::Smooth:
            default:
                ++out.smooth_count;
                break;
        }
    }

    out.avg_frame_ms = sum_ft_ms / static_cast<double>(sample_count);
    out.avg_pipeline_ms = sum_pipe_ms / static_cast<double>(sample_count);
    if (jitter_samples > 0) {
        out.avg_usb_jitter_ms = sum_jitter_ms / static_cast<double>(jitter_samples);
    }

    std::sort(sorted_ms.begin(), sorted_ms.end());
    size_t p99_idx = (sample_count * 99U) / 100U;
    if (p99_idx >= sample_count) p99_idx = sample_count - 1U;
    out.p99_frame_ms = sorted_ms[p99_idx];
    if (out.p99_frame_ms > 0.1) {
        out.low_1pct_fps = 1000.0 / out.p99_frame_ms;
    }

    const double pc_spike_ms = high_refresh ? 9.0 : 16.7;
    if (out.pc_load_count >= 2U || (out.pc_load_count >= 1U && out.max_pipeline_ms >= pc_spike_ms)) {
        out.dominant_cause = FrameDropCause::PcDecodeLoad;
    } else if (out.usb_jitter_count >= 2U || (out.usb_jitter_count >= 1U && out.max_usb_jitter_ms >= 16.0)) {
        out.dominant_cause = FrameDropCause::UsbJitter;
    } else if (out.vfr_count >= 2U || (!mock_source && last_frame_age_ms > 250ULL)) {
        out.dominant_cause = FrameDropCause::PhoneVfr;
    } else {
        out.dominant_cause = FrameDropCause::Smooth;
    }
    return out;
#endif
}

SharedCaptureProducer::~SharedCaptureProducer() {
    Close();
}

bool SharedCaptureProducer::Open(const std::string& shm_name) {
    Close();
    shm_name_ = shm_name;

#ifdef _WIN32
    std::wstring wname = MakeLocalWinName(shm_name, nullptr);
    DWORD size_low = static_cast<DWORD>(sizeof(SharedCaptureLayout) & 0xFFFFFFFFULL);
    DWORD size_high = static_cast<DWORD>((static_cast<uint64_t>(sizeof(SharedCaptureLayout)) >> 32) & 0xFFFFFFFFULL);

    CaptureSecurity security;
    if (!security.Init()) {
        std::fprintf(stderr, "[IPC] Capture ACL failed (%lu)\n", GetLastError());
        return false;
    }
    HANDLE hMap = CreateFileMappingW(
        INVALID_HANDLE_VALUE, &security.attributes, PAGE_READWRITE, size_high, size_low, wname.c_str());
    const DWORD mapping_error = GetLastError();
    if (!hMap) {
        std::fprintf(stderr, "[IPC] CreateFileMapping failed (%lu)\n", mapping_error);
        return false;
    }
    bool already_existed = mapping_error == ERROR_ALREADY_EXISTS;
    void* view = MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedCaptureLayout));
    if (!view) {
        CloseHandle(hMap);
        return false;
    }
    mapping_handle_ = hMap;
    layout_ = static_cast<SharedCaptureLayout*>(view);
    if (!already_existed || layout_->magic != kShmMagic || layout_->version != kShmVersion) {
        std::memset(view, 0, sizeof(SharedCaptureLayout));
        layout_ = new (view) SharedCaptureLayout();
        layout_->magic = kShmMagic;
        layout_->version = kShmVersion;
    }
    dshow_frame_event_ = CreateEventW(&security.attributes, FALSE, FALSE, MakeLocalWinName(shm_name, L"_EvtDShow").c_str());
    preview_frame_event_ = CreateEventW(&security.attributes, FALSE, FALSE, MakeLocalWinName(shm_name, L"_EvtPreview").c_str());
#else
    std::string posix_name = "/" + shm_name;
    int fd = shm_open(posix_name.c_str(), O_CREAT | O_RDWR, 0666);
    if (fd < 0) {
        return false;
    }
    if (ftruncate(fd, static_cast<off_t>(sizeof(SharedCaptureLayout))) != 0) {
        close(fd);
        return false;
    }
    void* view = mmap(nullptr, sizeof(SharedCaptureLayout), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (view == MAP_FAILED) {
        close(fd);
        return false;
    }
    shm_fd_ = fd;
    owns_unlink_ = true;
    layout_ = static_cast<SharedCaptureLayout*>(view);
    if (layout_->magic != kShmMagic || layout_->version != kShmVersion) {
        std::memset(view, 0, sizeof(SharedCaptureLayout));
        layout_ = new (view) SharedCaptureLayout();
        layout_->magic = kShmMagic;
        layout_->version = kShmVersion;
    }
#endif

    layout_->audio_end_ns.store(0);
    layout_->video_pts_ns.store(0);
    layout_->video_at_ms.store(0);
    layout_->total_video_bytes.store(0, std::memory_order_release);
    layout_->total_audio_packets.store(0, std::memory_order_release);
    layout_->live_bitrate_kbps.store(0, std::memory_order_release);
    layout_->live_fps_x100.store(0, std::memory_order_release);
    layout_->frame_time_write_pos.store(0, std::memory_order_release);
    prev_publish_us_ = 0;
    prev_pts_ns_ = 0;
    prev_dropped_frames_ = 0;
    prev_stream_flags_ = 0;
    TouchHeartbeat(true);
    return true;
}

void SharedCaptureProducer::Close() {
    if (layout_) {
        layout_->producer_streaming.store(0, std::memory_order_release);
        layout_->producer_heartbeat_ms.store(0, std::memory_order_release);
#ifdef _WIN32
        if (dshow_frame_event_) SetEvent(static_cast<HANDLE>(dshow_frame_event_));
        if (preview_frame_event_) SetEvent(static_cast<HANDLE>(preview_frame_event_));
        UnmapViewOfFile(layout_);
#else
        munmap(layout_, sizeof(SharedCaptureLayout));
#endif
        layout_ = nullptr;
    }
#ifdef _WIN32
    if (dshow_frame_event_) {
        CloseHandle(static_cast<HANDLE>(dshow_frame_event_));
        dshow_frame_event_ = nullptr;
    }
    if (preview_frame_event_) {
        CloseHandle(static_cast<HANDLE>(preview_frame_event_));
        preview_frame_event_ = nullptr;
    }
    if (mapping_handle_) {
        CloseHandle(static_cast<HANDLE>(mapping_handle_));
        mapping_handle_ = nullptr;
    }
#else
    if (shm_fd_ >= 0) {
        close(shm_fd_);
        shm_fd_ = -1;
    }
    if (owns_unlink_ && !shm_name_.empty()) {
        std::string posix_name = "/" + shm_name_;
        shm_unlink(posix_name.c_str());
        owns_unlink_ = false;
    }
#endif
    prev_publish_us_ = 0;
    prev_pts_ns_ = 0;
    prev_dropped_frames_ = 0;
    prev_stream_flags_ = 0;
}

void SharedCaptureProducer::SetAdvertisedDimensions(uint32_t width, uint32_t height) {
    if (!layout_) return;
    uint32_t aw = 0, ah = 0;
    AlignAdaptiveDimensions(width, height, aw, ah);
    layout_->active_width.store(aw, std::memory_order_release);
    layout_->active_height.store(ah, std::memory_order_release);
}

void SharedCaptureProducer::AddEncodedVideoBytes(uint64_t byte_count) {
    if (!layout_ || byte_count == 0) return;
    layout_->total_video_bytes.fetch_add(byte_count, std::memory_order_acq_rel);
}

void SharedCaptureProducer::SetAudioPacketCount(uint64_t packet_count) {
    if (!layout_) return;
    layout_->total_audio_packets.store(packet_count, std::memory_order_release);
}

uint8_t* SharedCaptureProducer::AcquireBackbufferSlot(uint32_t& out_slot_index) {
    if (!layout_) {
        out_slot_index = 0;
        return nullptr;
    }
    uint32_t latest = layout_->latest_video_slot.load(std::memory_order_relaxed);
    if (write_slot_cursor_ == latest) {
        write_slot_cursor_ = (write_slot_cursor_ + 1U) % static_cast<uint32_t>(kVideoSlotCount);
    }
    out_slot_index = write_slot_cursor_;
    return layout_->video_slots[out_slot_index];
}

void SharedCaptureProducer::PublishBackbufferSlot(
    uint32_t slot_index,
    uint32_t frame_width,
    uint32_t frame_height,
    uint64_t pts_ns,
    uint32_t src_width,
    uint32_t src_height,
    uint32_t bitrate_kbps,
    const FrameTelemetryMeta& meta) {
    if (!layout_ || slot_index >= kVideoSlotCount) {
        return;
    }
    uint32_t fw = 0, fh = 0;
    AlignAdaptiveDimensions(frame_width, frame_height, fw, fh);

    const uint64_t now_us = MonotonicMicrosNow();
    const uint64_t now_ms = now_us / 1000ULL;
    const uint64_t seq = layout_->total_video_frames.load(std::memory_order_relaxed) + 1ULL;
    VideoSlotHeader& hdr = layout_->slot_headers[slot_index];
    hdr.frame_seq = seq;
    hdr.pts_ns = pts_ns;
    hdr.frame_width = fw;
    hdr.frame_height = fh;
    hdr.source_width = src_width > 0 ? src_width : fw;
    hdr.source_height = src_height > 0 ? src_height : fh;
    hdr.bitrate_kbps = bitrate_kbps;
    hdr.fps_x100 = meta.fps_x100;
    hdr.decode_latency_us = meta.decode_latency_us;
    hdr.pipeline_latency_us = meta.pipeline_latency_us;
    hdr.stream_flags = meta.stream_flags;
    hdr.dropped_frames = meta.dropped_frames;
    hdr.publish_mono_ms = now_ms;

    // Record per-frame timing sample into lock-free ring buffer for Frame-Time Graph HUD
    {
        FrameTimeSample sample{};
#ifdef TJCAP_USE_RUST_CORE
        TjCapRsFramePublishTrackerState tracker{};
        tracker.prev_publish_us = prev_publish_us_;
        tracker.prev_pts_ns = prev_pts_ns_;
        tracker.prev_dropped_frames = prev_dropped_frames_;
        tracker.prev_stream_flags = prev_stream_flags_;
        TjCapRsFrameTimeSample rs_sample{};
        tjcap_rs_ipc_build_frame_time_sample(
            &tracker,
            seq,
            now_us,
            pts_ns,
            meta.decode_latency_us,
            meta.pipeline_latency_us,
            meta.inst_decode_latency_us,
            meta.inst_pipeline_latency_us,
            meta.stream_flags,
            meta.dropped_frames,
            &rs_sample);
        sample.frame_seq = rs_sample.frame_seq;
        sample.frame_interval_us = rs_sample.frame_interval_us;
        sample.pts_delta_us = rs_sample.pts_delta_us;
        sample.decode_us = rs_sample.decode_us;
        sample.pipeline_us = rs_sample.pipeline_us;
        sample.stream_flags = rs_sample.stream_flags;
        sample.cause = rs_sample.cause;
        sample.flags = rs_sample.flags;
        sample.reserved = rs_sample.reserved;
        prev_publish_us_ = tracker.prev_publish_us;
        prev_pts_ns_ = tracker.prev_pts_ns;
        prev_dropped_frames_ = tracker.prev_dropped_frames;
        prev_stream_flags_ = tracker.prev_stream_flags;
#else
        const uint32_t target_us = (meta.stream_flags & kStreamFlagHighRefresh) ? 8333U : 16667U;
        const bool session_reset =
            (prev_publish_us_ == 0ULL) ||
            (now_us < prev_publish_us_) ||
            (meta.dropped_frames < prev_dropped_frames_) ||
            ((meta.stream_flags & (kStreamFlagMockSource | kStreamFlagHighRefresh)) !=
             (prev_stream_flags_ & (kStreamFlagMockSource | kStreamFlagHighRefresh))) ||
            (prev_pts_ns_ > 0ULL && pts_ns > 0ULL && pts_ns < prev_pts_ns_);

        uint32_t frame_interval_us = target_us;
        uint32_t pts_delta_us = 0U;
        bool decode_drop_delta = false;

        if (!session_reset) {
            const uint64_t raw_interval_us = (now_us >= prev_publish_us_) ? (now_us - prev_publish_us_) : 0ULL;
            if (prev_pts_ns_ > 0ULL && pts_ns > prev_pts_ns_) {
                uint64_t raw_pts_us = (pts_ns - prev_pts_ns_) / 1000ULL;
                if (raw_pts_us <= 2000000ULL) {
                    pts_delta_us = static_cast<uint32_t>(std::min<uint64_t>(raw_pts_us, 500000ULL));
                }
            }
            if (raw_interval_us > 2500000ULL && pts_delta_us == 0U) {
                // Reconnect / long idle gap without continuous PTS
                frame_interval_us = target_us;
            } else {
                frame_interval_us = static_cast<uint32_t>(std::clamp<uint64_t>(raw_interval_us, 500ULL, 500000ULL));
            }
            decode_drop_delta = (meta.dropped_frames > prev_dropped_frames_);
        }

        const uint32_t inst_dec_us =
            (meta.inst_decode_latency_us > 0U) ? meta.inst_decode_latency_us : meta.decode_latency_us;
        const uint32_t inst_pipe_us =
            (meta.inst_pipeline_latency_us > 0U) ? meta.inst_pipeline_latency_us : meta.pipeline_latency_us;

        const FrameDropCause cause = ClassifyFrameTimeSample(
            frame_interval_us, pts_delta_us, inst_dec_us, inst_pipe_us, meta.stream_flags, decode_drop_delta);

        sample.frame_seq = seq;
        sample.frame_interval_us = frame_interval_us;
        sample.pts_delta_us = pts_delta_us;
        sample.decode_us = inst_dec_us;
        sample.pipeline_us = inst_pipe_us;
        sample.stream_flags = static_cast<uint16_t>(meta.stream_flags & 0xFFFFU);
        sample.cause = static_cast<uint8_t>(cause);
        sample.flags = decode_drop_delta ? kFrameTimeSampleFlagDecodeDrop : 0U;

        prev_publish_us_ = now_us;
        prev_pts_ns_ = pts_ns;
        prev_dropped_frames_ = meta.dropped_frames;
        prev_stream_flags_ = meta.stream_flags;
#endif
        const uint64_t wpos = layout_->frame_time_write_pos.load(std::memory_order_relaxed);
        layout_->frame_time_ring[static_cast<size_t>(wpos & kFrameTimeRingMask)] = sample;
        layout_->frame_time_write_pos.store(wpos + 1ULL, std::memory_order_release);
    }

    layout_->active_width.store(fw, std::memory_order_release);
    layout_->active_height.store(fh, std::memory_order_release);
    if (bitrate_kbps > 0) {
        layout_->live_bitrate_kbps.store(bitrate_kbps, std::memory_order_release);
    }
    if (meta.fps_x100 > 0) {
        layout_->live_fps_x100.store(meta.fps_x100, std::memory_order_release);
    }
    layout_->video_pts_ns.store(pts_ns, std::memory_order_relaxed);
    layout_->video_at_ms.store(now_ms, std::memory_order_release);
    layout_->latest_video_slot.store(slot_index, std::memory_order_release);
    layout_->total_video_frames.store(seq, std::memory_order_release);
    layout_->producer_heartbeat_ms.store(now_ms, std::memory_order_release);
    layout_->producer_streaming.store(1U, std::memory_order_release);

#ifdef _WIN32
    if (dshow_frame_event_) SetEvent(static_cast<HANDLE>(dshow_frame_event_));
    if (preview_frame_event_) SetEvent(static_cast<HANDLE>(preview_frame_event_));
#endif

    write_slot_cursor_ = (slot_index + 1U) % static_cast<uint32_t>(kVideoSlotCount);
}

void SharedCaptureProducer::PublishNV12Frame(
    const uint8_t* nv12_data,
    uint32_t frame_width,
    uint32_t frame_height,
    uint64_t pts_ns,
    uint32_t src_width,
    uint32_t src_height,
    uint32_t bitrate_kbps,
    const FrameTelemetryMeta& meta) {
    if (!layout_ || !nv12_data) {
        return;
    }
    uint32_t fw = 0, fh = 0;
    AlignAdaptiveDimensions(frame_width, frame_height, fw, fh);
    size_t frame_bytes = static_cast<size_t>(fw) * fh * 3ULL / 2ULL;
    if (frame_bytes > kMaxNv12FrameBytes) {
        return;
    }
    uint32_t slot = 0;
    uint8_t* dst = AcquireBackbufferSlot(slot);
    if (!dst) {
        return;
    }
    std::memcpy(dst, nv12_data, frame_bytes);
    PublishBackbufferSlot(slot, fw, fh, pts_ns, src_width, src_height, bitrate_kbps, meta);
}

void SharedCaptureProducer::PushAudioPcmS16LE(const int16_t* stereo_samples, size_t stereo_frame_count, uint64_t pts_ns) {
    if (!layout_ || !stereo_samples || stereo_frame_count == 0) {
        return;
    }
    layout_->audio_end_ns.store(pts_ns ? pts_ns + stereo_frame_count * 1000000000ULL / kAudioSampleRate : 0,
                                std::memory_order_relaxed);
    uint64_t wpos = layout_->audio_write_frame_pos.load(std::memory_order_relaxed);
#ifdef TJCAP_USE_RUST_CORE
    const uint64_t next_wpos = tjcap_rs_ipc_audio_ring_write(
        layout_->audio_ring_samples,
        wpos,
        stereo_samples,
        stereo_frame_count);
    layout_->audio_write_frame_pos.store(next_wpos, std::memory_order_release);
#else
    if (stereo_frame_count > kAudioRingFrames / 2ULL) {
        stereo_samples += (stereo_frame_count - kAudioRingFrames / 2ULL) * kAudioChannels;
        stereo_frame_count = kAudioRingFrames / 2ULL;
    }

    const size_t start_frame = static_cast<size_t>(wpos & kAudioRingMask);
    const size_t first_part = std::min<size_t>(
        stereo_frame_count, static_cast<size_t>(kAudioRingFrames) - start_frame);
    std::memcpy(
        layout_->audio_ring_samples + start_frame * kAudioChannels,
        stereo_samples,
        first_part * kAudioBytesPerFrame);
    const size_t second_part = stereo_frame_count - first_part;
    if (second_part > 0) {
        std::memcpy(
            layout_->audio_ring_samples,
            stereo_samples + first_part * kAudioChannels,
            second_part * kAudioBytesPerFrame);
    }
    layout_->audio_write_frame_pos.store(wpos + stereo_frame_count, std::memory_order_release);
#endif
    TouchHeartbeat(true);
}

void SharedCaptureProducer::TouchHeartbeat(bool active_streaming) {
    if (!layout_) {
        return;
    }
    layout_->producer_heartbeat_ms.store(MonotonicMillisNow(), std::memory_order_release);
    layout_->producer_streaming.store(active_streaming ? 1U : 0U, std::memory_order_release);
}

SharedCaptureConsumer::~SharedCaptureConsumer() {
    Close();
}

bool SharedCaptureConsumer::Open(const std::string& shm_name) {
    if (layout_) {
        return true;
    }
#ifdef _WIN32
    std::wstring wname = MakeLocalWinName(shm_name, nullptr);
    HANDLE hMap = OpenFileMappingW(FILE_MAP_READ, FALSE, wname.c_str());
    if (!hMap) {
        return false;
    }
    void* view = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, sizeof(SharedCaptureLayout));
    if (!view) {
        CloseHandle(hMap);
        return false;
    }
    auto* candidate = static_cast<SharedCaptureLayout*>(view);
    if (candidate->magic != kShmMagic || candidate->version != kShmVersion) {
        UnmapViewOfFile(view);
        CloseHandle(hMap);
        return false;
    }
    mapping_handle_ = hMap;
    layout_ = candidate;
#else
    std::string posix_name = "/" + shm_name;
    int fd = shm_open(posix_name.c_str(), O_RDONLY, 0666);
    if (fd < 0) {
        return false;
    }
    void* view = mmap(nullptr, sizeof(SharedCaptureLayout), PROT_READ, MAP_SHARED, fd, 0);
    if (view == MAP_FAILED) {
        close(fd);
        return false;
    }
    auto* candidate = static_cast<SharedCaptureLayout*>(view);
    if (candidate->magic != kShmMagic || candidate->version != kShmVersion) {
        munmap(view, sizeof(SharedCaptureLayout));
        close(fd);
        return false;
    }
    shm_fd_ = fd;
    layout_ = candidate;
#endif
    shm_name_ = shm_name;
    audio_cursor_initialized_ = false;
    return true;
}

void SharedCaptureConsumer::Close() {
    if (layout_) {
#ifdef _WIN32
        UnmapViewOfFile(layout_);
#else
        munmap(layout_, sizeof(SharedCaptureLayout));
#endif
        layout_ = nullptr;
    }
#ifdef _WIN32
    if (dshow_frame_event_) {
        CloseHandle(static_cast<HANDLE>(dshow_frame_event_));
        dshow_frame_event_ = nullptr;
    }
    if (preview_frame_event_) {
        CloseHandle(static_cast<HANDLE>(preview_frame_event_));
        preview_frame_event_ = nullptr;
    }
    if (mapping_handle_) {
        CloseHandle(static_cast<HANDLE>(mapping_handle_));
        mapping_handle_ = nullptr;
    }
#else
    if (shm_fd_ >= 0) {
        close(shm_fd_);
        shm_fd_ = -1;
    }
#endif
    shm_name_.clear();
    audio_cursor_initialized_ = false;
    telem_prev_mono_ms_ = 0;
    telem_prev_frames_ = 0;
    telem_prev_bytes_ = 0;
    telem_ema_fps_ = 0.0;
    telem_ema_mbps_ = 0.0;
    telem_peak_mbps_ = 0.0;
}

bool SharedCaptureConsumer::IsProducerAlive(uint64_t max_age_ms) const {
    if (!layout_) {
        return false;
    }
    if (layout_->producer_streaming.load(std::memory_order_acquire) == 0U) {
        return false;
    }
    uint64_t hb = layout_->producer_heartbeat_ms.load(std::memory_order_acquire);
    uint64_t now = MonotonicMillisNow();
    return (now >= hb) ? ((now - hb) <= max_age_ms) : true;
}

bool SharedCaptureConsumer::QueryAdvertisedDimensions(uint32_t& out_width, uint32_t& out_height) const {
    if (!layout_) {
        return false;
    }
    uint64_t hb = layout_->producer_heartbeat_ms.load(std::memory_order_acquire);
    uint64_t now = MonotonicMillisNow();
    if (now > hb && (now - hb) > 2500ULL) {
        return false;
    }
    uint32_t w = layout_->active_width.load(std::memory_order_acquire);
    uint32_t h = layout_->active_height.load(std::memory_order_acquire);
    if (w < 64 || h < 64 || static_cast<uint64_t>(w) * h > kMaxVideoPixels) {
        return false;
    }
    AlignAdaptiveDimensions(w, h, out_width, out_height);
    return true;
}

bool SharedCaptureConsumer::WaitForNewVideoFrame(
    uint64_t last_seen_seq,
    uint32_t timeout_ms,
    FrameWaitChannel channel) {
    if (!layout_) {
        if (timeout_ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min<uint32_t>(timeout_ms, 8U)));
        }
        return false;
    }
    if (!IsProducerAlive()) {
        return false;
    }
    uint64_t cur = layout_->total_video_frames.load(std::memory_order_acquire);
    if (cur > 0 && cur != last_seen_seq) {
        return true;
    }
    if (timeout_ms == 0) {
        return false;
    }

#ifdef _WIN32
    void*& evt_slot = (channel == FrameWaitChannel::Preview) ? preview_frame_event_ : dshow_frame_event_;
    if (!evt_slot && !shm_name_.empty()) {
        const wchar_t* suffix = (channel == FrameWaitChannel::Preview) ? L"_EvtPreview" : L"_EvtDShow";
        evt_slot = OpenEventW(SYNCHRONIZE, FALSE, MakeLocalWinName(shm_name_, suffix).c_str());
    }
    HANDLE evt = static_cast<HANDLE>(evt_slot);
#else
    (void)channel;
#endif

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
        auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            return false;
        }
        uint32_t rem_ms = static_cast<uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        if (rem_ms == 0) {
            rem_ms = 1U;
        }

#ifdef _WIN32
        if (evt) {
            WaitForSingleObject(evt, rem_ms);
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min<uint32_t>(rem_ms, 2U)));
        }
#else
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min<uint32_t>(rem_ms, 1U)));
#endif

        if (!IsProducerAlive()) {
            return false;
        }
        cur = layout_->total_video_frames.load(std::memory_order_acquire);
        if (cur > 0 && cur != last_seen_seq) {
            return true;
        }
    }
}

bool SharedCaptureConsumer::ReadLatestNV12Frame(
    uint8_t* out_nv12,
    size_t out_capacity,
    uint32_t& out_frame_w,
    uint32_t& out_frame_h,
    uint64_t& out_frame_seq,
    uint64_t& out_pts_ns,
    uint32_t* out_src_w,
    uint32_t* out_src_h) {
    if (!layout_ || !out_nv12 || !IsProducerAlive()) {
        return false;
    }
    uint64_t total = layout_->total_video_frames.load(std::memory_order_acquire);
    if (total == 0) {
        return false;
    }

    for (int attempt = 0; attempt < 2; ++attempt) {
        uint32_t slot = layout_->latest_video_slot.load(std::memory_order_acquire);
        if (slot >= kVideoSlotCount) {
            return false;
        }

        const uint64_t seq_before = *static_cast<const volatile uint64_t*>(&layout_->slot_headers[slot].frame_seq);
        std::atomic_thread_fence(std::memory_order_acquire);
        const VideoSlotHeader hdr = layout_->slot_headers[slot];
        uint32_t fw = 0, fh = 0;
        AlignAdaptiveDimensions(hdr.frame_width, hdr.frame_height, fw, fh);
        size_t needed_bytes = static_cast<size_t>(fw) * fh * 3ULL / 2ULL;
        if (needed_bytes > out_capacity || needed_bytes > kMaxNv12FrameBytes) {
            return false;
        }

        std::memcpy(out_nv12, layout_->video_slots[slot], needed_bytes);

        std::atomic_thread_fence(std::memory_order_acquire);
        const uint64_t seq_after = *static_cast<const volatile uint64_t*>(&layout_->slot_headers[slot].frame_seq);
        if (seq_after != seq_before && attempt == 0) {
            continue;
        }

        out_frame_w = fw;
        out_frame_h = fh;
        out_frame_seq = hdr.frame_seq;
        out_pts_ns = hdr.pts_ns;
        if (out_src_w) {
            *out_src_w = hdr.source_width;
        }
        if (out_src_h) {
            *out_src_h = hdr.source_height;
        }
        return true;
    }
    return false;
}

SharedCaptureConsumer::VideoReadStatus SharedCaptureConsumer::VisitLatestNV12Frame(
    uint64_t& io_last_seq,
    bool skip_if_unchanged,
    const std::function<void(const uint8_t* nv12_data, uint32_t frame_w, uint32_t frame_h, uint64_t frame_seq, uint64_t pts_ns)>& on_nv12) {
    if (!layout_ || !on_nv12 || !IsProducerAlive()) {
        return VideoReadStatus::NoLiveProducer;
    }
    uint64_t total = layout_->total_video_frames.load(std::memory_order_acquire);
    if (total == 0) {
        return VideoReadStatus::NoLiveProducer;
    }

    for (int attempt = 0; attempt < 2; ++attempt) {
        uint32_t slot = layout_->latest_video_slot.load(std::memory_order_acquire);
        if (slot >= kVideoSlotCount) {
            return VideoReadStatus::NoLiveProducer;
        }

        const uint64_t seq_before = *static_cast<const volatile uint64_t*>(&layout_->slot_headers[slot].frame_seq);
        std::atomic_thread_fence(std::memory_order_acquire);
        const VideoSlotHeader hdr = layout_->slot_headers[slot];
        if (hdr.frame_seq == 0) {
            return VideoReadStatus::NoLiveProducer;
        }
        if (skip_if_unchanged && hdr.frame_seq == io_last_seq) {
            return VideoReadStatus::Unchanged;
        }

        uint32_t fw = 0, fh = 0;
        AlignAdaptiveDimensions(hdr.frame_width, hdr.frame_height, fw, fh);
        size_t needed_bytes = static_cast<size_t>(fw) * fh * 3ULL / 2ULL;
        if (needed_bytes == 0 || needed_bytes > kMaxNv12FrameBytes) {
            return VideoReadStatus::NoLiveProducer;
        }

        on_nv12(layout_->video_slots[slot], fw, fh, hdr.frame_seq, hdr.pts_ns);

        std::atomic_thread_fence(std::memory_order_acquire);
        const uint64_t seq_after = *static_cast<const volatile uint64_t*>(&layout_->slot_headers[slot].frame_seq);
        if (seq_after != seq_before && attempt == 0) {
            continue;
        }

        io_last_seq = hdr.frame_seq;
        return VideoReadStatus::NewFrame;
    }
    return VideoReadStatus::NoLiveProducer;
}

bool SharedCaptureConsumer::ReadLatestPreviewBGRA32(
    uint32_t box_w,
    uint32_t box_h,
    bool force_refresh,
    uint64_t& io_last_seq,
    std::vector<uint8_t>& out_bgra_topdown,
    uint32_t& out_fit_w,
    uint32_t& out_fit_h,
    uint32_t& out_src_w,
    uint32_t& out_src_h,
    bool* out_pixels_updated,
    uint32_t* out_bitrate_kbps) {
    if (out_pixels_updated) *out_pixels_updated = false;
    if (!layout_ || box_w < 2 || box_h < 2 || !IsProducerAlive()) {
        return false;
    }
    uint64_t total = layout_->total_video_frames.load(std::memory_order_acquire);
    if (total == 0) {
        return false;
    }
    uint32_t slot = layout_->latest_video_slot.load(std::memory_order_acquire);
    if (slot >= kVideoSlotCount) {
        return false;
    }

    const VideoSlotHeader hdr = layout_->slot_headers[slot];
    uint32_t fw = 0, fh = 0;
    AlignAdaptiveDimensions(hdr.frame_width, hdr.frame_height, fw, fh);
    size_t nv12_bytes = static_cast<size_t>(fw) * fh * 3ULL / 2ULL;
    if (nv12_bytes > kMaxNv12FrameBytes) {
        return false;
    }

    LetterboxRect fit = ComputeAspectFitRect(fw, fh, box_w, box_h);
    out_fit_w = fit.width;
    out_fit_h = fit.height;
    out_src_w = fw;
    out_src_h = fh;
    if (out_bitrate_kbps) {
        *out_bitrate_kbps = hdr.bitrate_kbps;
    }

    const size_t target_bgra_bytes = static_cast<size_t>(fit.width) * fit.height * 4ULL;
    if (!force_refresh && hdr.frame_seq == io_last_seq && out_bgra_topdown.size() == target_bgra_bytes) {
        return true;
    }

    out_bgra_topdown.resize(target_bgra_bytes);
    SampleNV12ToBGRA32Bilinear(
        layout_->video_slots[slot],
        fw,
        fh,
        out_bgra_topdown.data(),
        fit.width,
        fit.height);

    io_last_seq = hdr.frame_seq;
    if (out_pixels_updated) *out_pixels_updated = true;
    return true;
}

bool SharedCaptureConsumer::CaptureLatestFullResBGRA32(
    std::vector<uint8_t>& out_bgra_topdown,
    uint32_t& out_width,
    uint32_t& out_height) {
    if (!layout_ || !IsProducerAlive()) {
        return false;
    }
    uint64_t total = layout_->total_video_frames.load(std::memory_order_acquire);
    if (total == 0) {
        return false;
    }
    uint32_t slot = layout_->latest_video_slot.load(std::memory_order_acquire);
    if (slot >= kVideoSlotCount) {
        return false;
    }

    const VideoSlotHeader hdr = layout_->slot_headers[slot];
    uint32_t fw = 0, fh = 0;
    AlignAdaptiveDimensions(hdr.frame_width, hdr.frame_height, fw, fh);
    size_t nv12_bytes = static_cast<size_t>(fw) * fh * 3ULL / 2ULL;
    if (nv12_bytes > kMaxNv12FrameBytes) {
        return false;
    }

    out_bgra_topdown.resize(static_cast<size_t>(fw) * fh * 4ULL);
    ConvertNV12ToBGRA32TopDown(layout_->video_slots[slot], fw, fh, out_bgra_topdown.data());
    out_width = fw;
    out_height = fh;
    return true;
}

bool SharedCaptureConsumer::ReadStreamHealth(StreamHealthSnapshot& out_snapshot) {
    auto reset_telem = [&]() {
        telem_prev_mono_ms_ = 0;
        telem_prev_frames_ = 0;
        telem_prev_bytes_ = 0;
        telem_ema_fps_ = 0.0;
        telem_ema_mbps_ = 0.0;
        telem_peak_mbps_ = 0.0;
        out_snapshot = StreamHealthSnapshot{};
    };

    if (!layout_) {
        reset_telem();
        return false;
    }

    uint64_t hb = layout_->producer_heartbeat_ms.load(std::memory_order_acquire);
    uint64_t now_ms = MonotonicMillisNow();
    bool hb_fresh = (hb > 0) && ((now_ms >= hb) ? ((now_ms - hb) <= 2200ULL) : true);
    if (!hb_fresh) {
        reset_telem();
        return false;
    }

    uint32_t streaming = layout_->producer_streaming.load(std::memory_order_acquire);
    uint64_t cur_frames = layout_->total_video_frames.load(std::memory_order_acquire);
    if (streaming == 0U || cur_frames == 0ULL) {
        telem_prev_mono_ms_ = 0;
        out_snapshot = StreamHealthSnapshot{};
        out_snapshot.active = true;
        out_snapshot.waiting_first_frame = true;
        out_snapshot.grade = StreamHealthGrade::WaitingStream;
        return true;
    }

    uint32_t slot = layout_->latest_video_slot.load(std::memory_order_acquire);
    if (slot >= kVideoSlotCount) {
        reset_telem();
        return false;
    }

    const VideoSlotHeader hdr = layout_->slot_headers[slot];
    uint64_t cur_bytes = layout_->total_video_bytes.load(std::memory_order_acquire);
    uint64_t cur_aud = layout_->total_audio_packets.load(std::memory_order_acquire);
    uint64_t age_ms =
        (hdr.publish_mono_ms > 0 && now_ms >= hdr.publish_mono_ms) ? (now_ms - hdr.publish_mono_ms) : 0ULL;

    double host_fps = static_cast<double>(hdr.fps_x100) / 100.0;
    double host_mbps = static_cast<double>(hdr.bitrate_kbps) / 1000.0;

#ifdef TJCAP_USE_RUST_CORE
    {
        TjCapRsStreamHealthEmaState ema{};
        ema.prev_mono_ms = telem_prev_mono_ms_;
        ema.prev_frames = telem_prev_frames_;
        ema.prev_bytes = telem_prev_bytes_;
        ema.ema_fps = telem_ema_fps_;
        ema.ema_mbps = telem_ema_mbps_;
        ema.peak_mbps = telem_peak_mbps_;
        tjcap_rs_ipc_update_stream_health_ema(&ema, now_ms, cur_frames, cur_bytes, age_ms, host_fps, host_mbps);
        telem_prev_mono_ms_ = ema.prev_mono_ms;
        telem_prev_frames_ = ema.prev_frames;
        telem_prev_bytes_ = ema.prev_bytes;
        telem_ema_fps_ = ema.ema_fps;
        telem_ema_mbps_ = ema.ema_mbps;
        telem_peak_mbps_ = ema.peak_mbps;
    }
#else
    if (telem_prev_mono_ms_ == 0 || cur_frames < telem_prev_frames_ || cur_bytes < telem_prev_bytes_) {
        telem_prev_mono_ms_ = now_ms;
        telem_prev_frames_ = cur_frames;
        telem_prev_bytes_ = cur_bytes;
        telem_ema_fps_ = (age_ms > 800ULL) ? 0.0 : host_fps;
        telem_ema_mbps_ = (age_ms > 800ULL) ? 0.0 : host_mbps;
    } else if (now_ms > telem_prev_mono_ms_) {
        double dt_sec = static_cast<double>(now_ms - telem_prev_mono_ms_) / 1000.0;
        if (dt_sec >= 0.20) {
            uint64_t df = cur_frames - telem_prev_frames_;
            uint64_t db = cur_bytes - telem_prev_bytes_;
            double inst_fps = static_cast<double>(df) / dt_sec;
            double inst_mbps = (static_cast<double>(db) * 8.0) / (dt_sec * 1e6);

            if (df == 0 && age_ms > 500ULL) {
                telem_ema_fps_ = (telem_ema_fps_ < 0.4) ? 0.0 : (telem_ema_fps_ * 0.35);
                telem_ema_mbps_ = (telem_ema_mbps_ < 0.08) ? 0.0 : (telem_ema_mbps_ * 0.35);
            } else {
                telem_ema_fps_ = (telem_ema_fps_ <= 0.1) ? inst_fps : (telem_ema_fps_ * 0.50 + inst_fps * 0.50);
                telem_ema_mbps_ = (telem_ema_mbps_ <= 0.05) ? inst_mbps : (telem_ema_mbps_ * 0.50 + inst_mbps * 0.50);
            }
            telem_prev_mono_ms_ = now_ms;
            telem_prev_frames_ = cur_frames;
            telem_prev_bytes_ = cur_bytes;
        } else {
            if (host_fps > 0.0 && telem_ema_fps_ <= 0.01 && age_ms <= 500ULL) {
                telem_ema_fps_ = host_fps;
            }
            if (host_mbps > 0.0 && telem_ema_mbps_ <= 0.01 && age_ms <= 500ULL) {
                telem_ema_mbps_ = host_mbps;
            }
        }
    }

    telem_peak_mbps_ = std::max({telem_peak_mbps_, telem_ema_mbps_, host_mbps});
#endif

    out_snapshot = StreamHealthSnapshot{};
    out_snapshot.active = true;
    out_snapshot.waiting_first_frame = false;
    out_snapshot.fps = telem_ema_fps_;
    out_snapshot.bitrate_mbps = telem_ema_mbps_;
    out_snapshot.peak_bitrate_mbps = telem_peak_mbps_;
    out_snapshot.decode_latency_ms = static_cast<double>(hdr.decode_latency_us) / 1000.0;
    out_snapshot.pipeline_latency_ms = static_cast<double>(hdr.pipeline_latency_us) / 1000.0;
    out_snapshot.frame_width = hdr.frame_width;
    out_snapshot.frame_height = hdr.frame_height;
    out_snapshot.source_width = hdr.source_width;
    out_snapshot.source_height = hdr.source_height;
    out_snapshot.total_frames = cur_frames;
    out_snapshot.total_video_bytes = cur_bytes;
    out_snapshot.total_audio_packets = cur_aud;
    out_snapshot.dropped_frames = hdr.dropped_frames;
    out_snapshot.last_frame_age_ms = age_ms;
    out_snapshot.hw_accelerated = (hdr.stream_flags & kStreamFlagHwAccelerated) != 0;
    out_snapshot.mock_source = (hdr.stream_flags & kStreamFlagMockSource) != 0;
    out_snapshot.adaptive_res = (hdr.stream_flags & kStreamFlagAdaptiveRes) != 0;
    out_snapshot.high_refresh = (hdr.stream_flags & kStreamFlagHighRefresh) != 0;
    out_snapshot.usb_speed_code = static_cast<uint8_t>((hdr.stream_flags >> 8) & 0xFU);
    out_snapshot.grade = EvaluateStreamHealthGrade(out_snapshot);
    return true;
}

size_t SharedCaptureConsumer::ReadRecentFrameTimeSamples(
    std::vector<FrameTimeSample>& out_samples,
    size_t max_samples) const {
    out_samples.clear();
    if (!layout_ || max_samples == 0) {
        return 0;
    }
    if (!IsProducerAlive(2200ULL)) {
        return 0;
    }

    const size_t safe_cap = std::min<size_t>(max_samples, kFrameTimeRingSize - 4U);
    for (int attempt = 0; attempt < 2; ++attempt) {
        const uint64_t wpos_before = layout_->frame_time_write_pos.load(std::memory_order_acquire);
        if (wpos_before == 0ULL) {
            return 0;
        }
        const size_t count = static_cast<size_t>(std::min<uint64_t>(wpos_before, safe_cap));
        const uint64_t start_pos = wpos_before - count;

        out_samples.resize(count);
        for (size_t i = 0; i < count; ++i) {
            out_samples[i] = layout_->frame_time_ring[static_cast<size_t>((start_pos + i) & kFrameTimeRingMask)];
        }

        std::atomic_thread_fence(std::memory_order_acquire);
        const uint64_t wpos_after = layout_->frame_time_write_pos.load(std::memory_order_acquire);
        if (wpos_after < start_pos || (wpos_after - start_pos) > (kFrameTimeRingSize - 2U)) {
            if (attempt == 0) {
                continue;
            }
            out_samples.clear();
            return 0;
        }
        return out_samples.size();
    }
    out_samples.clear();
    return 0;
}

size_t SharedCaptureConsumer::ReadAudioPcmS16LE(int16_t* out_stereo_samples, size_t requested_stereo_frames) {
    if (!out_stereo_samples || requested_stereo_frames == 0) {
        return 0;
    }
    if (!layout_ || !IsProducerAlive()) {
        std::memset(out_stereo_samples, 0, requested_stereo_frames * kAudioBytesPerFrame);
        audio_cursor_initialized_ = false;
        return 0;
    }

    uint64_t wpos = layout_->audio_write_frame_pos.load(std::memory_order_acquire);
    if (audio_cursor_initialized_ && wpos >= audio_read_cursor_) {
        const auto age = MonotonicMillisNow() - layout_->video_at_ms.load(std::memory_order_acquire);
        const int slew = AudioSlew(layout_->audio_end_ns.load(), layout_->video_pts_ns.load(), age,
                                   wpos - audio_read_cursor_, requested_stereo_frames);
        if (slew && wpos == layout_->audio_write_frame_pos.load(std::memory_order_acquire)) {
            // Interpolate stereo pairs with the same fractional position. Never allocate on the audio thread.
            const size_t input = static_cast<size_t>(static_cast<int>(requested_stereo_frames) + slew);
            const size_t denom = requested_stereo_frames - 1;
            for (size_t i = 0; i < requested_stereo_frames; ++i) {
                const size_t pos = i * (input - 1);
                const size_t base = pos / denom;
                const int frac = static_cast<int>(pos % denom);
                const size_t left = ((audio_read_cursor_ + base) & kAudioRingMask) * 2;
                const size_t right = ((audio_read_cursor_ + base + (frac != 0)) & kAudioRingMask) * 2;
                for (size_t c = 0; c < 2; ++c) {
                    const int a = layout_->audio_ring_samples[left + c];
                    const int b = layout_->audio_ring_samples[right + c];
                    out_stereo_samples[i * 2 + c] = static_cast<int16_t>(a + (b - a) * frac / static_cast<int>(denom));
                }
            }
            audio_read_cursor_ += input;
            return requested_stereo_frames;
        }
    }
#ifdef TJCAP_USE_RUST_CORE
    uint8_t init_flag = audio_cursor_initialized_ ? 1U : 0U;
    const size_t copied = tjcap_rs_ipc_audio_ring_read(
        layout_->audio_ring_samples,
        wpos,
        &audio_read_cursor_,
        &init_flag,
        out_stereo_samples,
        requested_stereo_frames);
    audio_cursor_initialized_ = (init_flag != 0U);
    return copied;
#else
    if (!audio_cursor_initialized_) {
        audio_read_cursor_ = (wpos > 480ULL) ? (wpos - 480ULL) : wpos;
        audio_cursor_initialized_ = true;
    }

    if (wpos > audio_read_cursor_ + 7200ULL || audio_read_cursor_ > wpos) {
        audio_read_cursor_ = (wpos > 480ULL) ? (wpos - 480ULL) : wpos;
    }

    uint64_t avail = wpos - audio_read_cursor_;
    size_t to_copy = static_cast<size_t>(std::min<uint64_t>(avail, requested_stereo_frames));

    if (to_copy > 0) {
        const size_t start_frame = static_cast<size_t>(audio_read_cursor_ & kAudioRingMask);
        const size_t first_part = std::min<size_t>(
            to_copy, static_cast<size_t>(kAudioRingFrames) - start_frame);
        std::memcpy(
            out_stereo_samples,
            layout_->audio_ring_samples + start_frame * kAudioChannels,
            first_part * kAudioBytesPerFrame);
        const size_t second_part = to_copy - first_part;
        if (second_part > 0) {
            std::memcpy(
                out_stereo_samples + first_part * kAudioChannels,
                layout_->audio_ring_samples,
                second_part * kAudioBytesPerFrame);
        }
        audio_read_cursor_ += to_copy;
    }

    if (to_copy < requested_stereo_frames) {
        std::memset(
            out_stereo_samples + to_copy * kAudioChannels,
            0,
            (requested_stereo_frames - to_copy) * kAudioBytesPerFrame);
    }
    return to_copy;
#endif
}

}  // namespace ios_vcam
