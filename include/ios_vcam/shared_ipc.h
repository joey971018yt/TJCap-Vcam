#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ios_vcam {

inline constexpr uint32_t kShmMagic = 0x4956434DU;  // 'IVCM'
inline constexpr uint32_t kShmVersion = 2U;

inline constexpr uint32_t kDefaultCanvasWidth = 1920U;
inline constexpr uint32_t kDefaultCanvasHeight = 1080U;

// Supports up to 3840x2560 or 2560x3840 (covers all iPhone Pro Max 2868x1320, iPad Pro 13" 2752x2064, 2K QHD, 4K UHD)
inline constexpr uint32_t kMaxFrameDimension = 3840U;
inline constexpr size_t kMaxVideoPixels = 3840ULL * 2560ULL;
inline constexpr size_t kMaxNv12FrameBytes = kMaxVideoPixels * 3ULL / 2ULL;
inline constexpr size_t kVideoSlotCount = 3U;

// Aligns arbitrary device dimensions to 4-pixel width & 2-pixel height for DirectShow NV12/YUY2/RGB24 compatibility
inline void AlignAdaptiveDimensions(uint32_t in_w, uint32_t in_h, uint32_t& out_w, uint32_t& out_h) {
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
}

// Clamps source dimensions proportionally so neither width nor height exceeds max_long_edge, then 4x2-aligns
inline void ClampAdaptiveDimensionsToMax(
    uint32_t in_w,
    uint32_t in_h,
    uint32_t max_long_edge,
    uint32_t& out_w,
    uint32_t& out_h) {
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
}

// 48000 Hz, 16-bit signed stereo (4 bytes per stereo sample frame)
inline constexpr uint32_t kAudioSampleRate = 48000U;
inline constexpr uint32_t kAudioChannels = 2U;
inline constexpr uint32_t kAudioBytesPerFrame = 4U;
inline constexpr uint64_t kAudioRingFrames = 65536ULL;  // Power of two (~1.365s buffer)
inline constexpr uint64_t kAudioRingMask = kAudioRingFrames - 1ULL;

inline constexpr const char* kDefaultShmName = "IosUsbVcamSharedMemV2";

// Bitflags for VideoSlotHeader::stream_flags
inline constexpr uint32_t kStreamFlagHwAccelerated = 1U << 0;
inline constexpr uint32_t kStreamFlagMockSource    = 1U << 1;
inline constexpr uint32_t kStreamFlagAdaptiveRes   = 1U << 2;
inline constexpr uint32_t kStreamFlagHighRefresh   = 1U << 3;
// Bits 8..11 encode static_cast<uint32_t>(UsbLinkSpeed) & 0xFU

enum class StreamHealthGrade : uint8_t {
    Idle = 0,           // Capture host not running
    WaitingStream = 1,  // Host running, waiting for iOS/Android frames
    Excellent = 2,      // Smooth low-latency streaming
    StaticVfr = 3,      // Normal mobile VFR power-saving on untouched static screen
    Warning = 4,        // High decode latency (>14ms) or bandwidth/frame drop bottleneck
};

inline constexpr size_t kFrameTimeRingSize = 256U;  // Power of two (~4.2s @ 60fps, ~2.1s @ 120fps)
inline constexpr size_t kFrameTimeRingMask = kFrameTimeRingSize - 1U;
inline constexpr uint8_t kFrameTimeSampleFlagDecodeDrop = 1U << 0;

enum class FrameDropCause : uint8_t {
    Smooth = 0,        // Within frame budget, low USB jitter, low PC decode load
    PhoneVfr = 1,      // Mobile-side VFR / 30fps / static screen (phone PTS delta matches host arrival interval)
    UsbJitter = 2,     // USB cable or transport jitter (host arrival interval diverges sharply from phone PTS)
    PcDecodeLoad = 3,  // PC H.264 decode / NV12 scale pipeline exceeded budget or dropped a packet
};

struct FrameTimeSample {
    uint64_t frame_seq = 0;         // Monotonic frame sequence number
    uint32_t frame_interval_us = 0; // Host inter-frame arrival interval (microseconds)
    uint32_t pts_delta_us = 0;      // Device PTS delta between consecutive frames (0 if unavailable)
    uint32_t decode_us = 0;         // Instantaneous PC H.264 decode duration (microseconds)
    uint32_t pipeline_us = 0;       // Instantaneous PC decode + scale/letterbox duration (microseconds)
    uint16_t stream_flags = 0;      // Low 16 bits of VideoSlotHeader::stream_flags
    uint8_t cause = 0;              // static_cast<uint8_t>(FrameDropCause)
    uint8_t flags = 0;              // Bit 0: kFrameTimeSampleFlagDecodeDrop
    uint32_t reserved = 0;
};
static_assert(sizeof(FrameTimeSample) == 32, "FrameTimeSample must remain 32 bytes for cache-aligned IPC ring");

struct FrameTimeWindowStats {
    size_t sample_count = 0;
    double avg_frame_ms = 0.0;
    double p99_frame_ms = 0.0;
    double low_1pct_fps = 0.0;
    double max_frame_ms = 0.0;
    double avg_pipeline_ms = 0.0;
    double max_pipeline_ms = 0.0;
    double avg_usb_jitter_ms = 0.0;
    double max_usb_jitter_ms = 0.0;

    uint32_t smooth_count = 0;
    uint32_t vfr_count = 0;
    uint32_t usb_jitter_count = 0;
    uint32_t pc_load_count = 0;
    FrameDropCause dominant_cause = FrameDropCause::Smooth;
};

struct FrameTelemetryMeta {
    uint32_t fps_x100 = 0;
    uint32_t decode_latency_us = 0;
    uint32_t pipeline_latency_us = 0;
    uint32_t stream_flags = 0;
    uint32_t dropped_frames = 0;
    uint32_t inst_decode_latency_us = 0;    // Per-frame instantaneous decode latency (0 => fallback to decode_latency_us)
    uint32_t inst_pipeline_latency_us = 0;  // Per-frame instantaneous pipeline latency (0 => fallback to pipeline_latency_us)
};

struct StreamHealthSnapshot {
    bool active = false;
    bool waiting_first_frame = false;
    StreamHealthGrade grade = StreamHealthGrade::Idle;

    double fps = 0.0;
    double bitrate_mbps = 0.0;
    double peak_bitrate_mbps = 0.0;
    double decode_latency_ms = 0.0;
    double pipeline_latency_ms = 0.0;

    uint32_t frame_width = 0;
    uint32_t frame_height = 0;
    uint32_t source_width = 0;
    uint32_t source_height = 0;

    uint64_t total_frames = 0;
    uint64_t total_video_bytes = 0;
    uint64_t total_audio_packets = 0;
    uint32_t dropped_frames = 0;
    uint64_t last_frame_age_ms = 0;

    bool hw_accelerated = false;
    bool mock_source = false;
    bool adaptive_res = false;
    bool high_refresh = false;
    uint8_t usb_speed_code = 0;
};

StreamHealthGrade EvaluateStreamHealthGrade(const StreamHealthSnapshot& s);

FrameDropCause ClassifyFrameTimeSample(
    uint32_t frame_interval_us,
    uint32_t pts_delta_us,
    uint32_t decode_us,
    uint32_t pipeline_us,
    uint32_t stream_flags,
    bool decode_drop_occurred = false);

FrameTimeWindowStats AnalyzeFrameTimeWindow(
    const FrameTimeSample* samples,
    size_t sample_count,
    bool high_refresh = false,
    bool mock_source = false,
    uint64_t last_frame_age_ms = 0ULL);

struct alignas(64) VideoSlotHeader {
    uint64_t frame_seq = 0;
    uint64_t pts_ns = 0;
    uint32_t frame_width = kDefaultCanvasWidth;
    uint32_t frame_height = kDefaultCanvasHeight;
    uint32_t source_width = kDefaultCanvasWidth;
    uint32_t source_height = kDefaultCanvasHeight;
    uint32_t bitrate_kbps = 0;
    uint32_t fps_x100 = 0;
    uint32_t decode_latency_us = 0;
    uint32_t pipeline_latency_us = 0;
    uint32_t stream_flags = 0;
    uint32_t dropped_frames = 0;
    uint64_t publish_mono_ms = 0;
};
static_assert(sizeof(VideoSlotHeader) == 64, "VideoSlotHeader must remain 64 bytes for IPC ABI compatibility");

struct alignas(64) SharedCaptureLayout {
    uint32_t magic = 0;
    uint32_t version = 0;

    std::atomic<uint64_t> producer_heartbeat_ms{0};
    std::atomic<uint32_t> producer_streaming{0};

    // Active output dimensions advertised to newly connecting DirectShow consumers (e.g. OBS Device Default)
    std::atomic<uint32_t> active_width{2560U};
    std::atomic<uint32_t> active_height{1440U};

    // Triple-buffered lock-free video state + real-time telemetry counters (fits inside first 64B header cacheline)
    std::atomic<uint32_t> latest_video_slot{0};
    std::atomic<uint64_t> total_video_frames{0};
    std::atomic<uint64_t> total_video_bytes{0};
    std::atomic<uint64_t> total_audio_packets{0};
    std::atomic<uint32_t> live_bitrate_kbps{0};
    std::atomic<uint32_t> live_fps_x100{0};

    VideoSlotHeader slot_headers[kVideoSlotCount];
    alignas(64) uint8_t video_slots[kVideoSlotCount][kMaxNv12FrameBytes];

    // Lock-free SPMC (Single-Producer Multi-Consumer) 48kHz stereo LPCM ring buffer
    std::atomic<uint64_t> audio_write_frame_pos{0};
    alignas(64) int16_t audio_ring_samples[kAudioRingFrames * kAudioChannels];

    // Lock-free SPMC per-frame timing ring buffer for RivaTuner-style Frame-Time Graph HUD.
    // Appended after audio_ring_samples to preserve existing prefix byte offsets.
    alignas(64) std::atomic<uint64_t> frame_time_write_pos{0};
    alignas(64) FrameTimeSample frame_time_ring[kFrameTimeRingSize];
};

uint64_t MonotonicMillisNow();
uint64_t MonotonicMicrosNow();

enum class FrameWaitChannel : uint8_t {
    DShow = 0,
    Preview = 1,
};

class SharedCaptureProducer {
public:
    SharedCaptureProducer() = default;
    ~SharedCaptureProducer();

    SharedCaptureProducer(const SharedCaptureProducer&) = delete;
    SharedCaptureProducer& operator=(const SharedCaptureProducer&) = delete;

    bool Open(const std::string& shm_name = kDefaultShmName);
    void Close();
    bool IsOpen() const { return layout_ != nullptr; }

    void SetAdvertisedDimensions(uint32_t width, uint32_t height);
    void AddEncodedVideoBytes(uint64_t byte_count);
    void SetAudioPacketCount(uint64_t packet_count);

    // Direct write access to next backbuffer slot (capacity = kMaxNv12FrameBytes)
    uint8_t* AcquireBackbufferSlot(uint32_t& out_slot_index);
    void PublishBackbufferSlot(
        uint32_t slot_index,
        uint32_t frame_width,
        uint32_t frame_height,
        uint64_t pts_ns,
        uint32_t src_width,
        uint32_t src_height,
        uint32_t bitrate_kbps = 0,
        const FrameTelemetryMeta& meta = {});

    // Convenience helper when NV12 is already in a contiguous buffer of size (frame_width * frame_height * 3 / 2)
    void PublishNV12Frame(
        const uint8_t* nv12_data,
        uint32_t frame_width,
        uint32_t frame_height,
        uint64_t pts_ns,
        uint32_t src_width = 0,
        uint32_t src_height = 0,
        uint32_t bitrate_kbps = 0,
        const FrameTelemetryMeta& meta = {});

    // Writes 48kHz 16-bit stereo LPCM frames into the SPMC ring buffer
    void PushAudioPcmS16LE(const int16_t* stereo_samples, size_t stereo_frame_count);

    void TouchHeartbeat(bool active_streaming);

private:
    SharedCaptureLayout* layout_ = nullptr;
    uint32_t write_slot_cursor_ = 1;
    std::string shm_name_;
    uint64_t prev_publish_us_ = 0;
    uint64_t prev_pts_ns_ = 0;
    uint32_t prev_dropped_frames_ = 0;
    uint32_t prev_stream_flags_ = 0;
#ifdef _WIN32
    void* mapping_handle_ = nullptr;
    void* dshow_frame_event_ = nullptr;
    void* preview_frame_event_ = nullptr;
#else
    int shm_fd_ = -1;
    bool owns_unlink_ = false;
#endif
};

class SharedCaptureConsumer {
public:
    SharedCaptureConsumer() = default;
    ~SharedCaptureConsumer();

    SharedCaptureConsumer(const SharedCaptureConsumer&) = delete;
    SharedCaptureConsumer& operator=(const SharedCaptureConsumer&) = delete;

    bool Open(const std::string& shm_name = kDefaultShmName);
    void Close();
    bool IsOpen() const { return layout_ != nullptr; }

    bool IsProducerAlive(uint64_t max_age_ms = 1500ULL) const;

    // Queries currently advertised active resolution from producer (returns false if no live producer)
    bool QueryAdvertisedDimensions(uint32_t& out_width, uint32_t& out_height) const;

    // Waits up to timeout_ms for a published frame newer than last_seen_seq using a cross-process
    // Windows Named Event (or low-overhead timed wait fallback). Returns true when a new frame is ready.
    bool WaitForNewVideoFrame(
        uint64_t last_seen_seq,
        uint32_t timeout_ms,
        FrameWaitChannel channel = FrameWaitChannel::DShow);

    // Copies latest NV12 frame into out_nv12 (must have capacity >= out_frame_w * out_frame_h * 3 / 2, up to kMaxNv12FrameBytes)
    bool ReadLatestNV12Frame(
        uint8_t* out_nv12,
        size_t out_capacity,
        uint32_t& out_frame_w,
        uint32_t& out_frame_h,
        uint64_t& out_frame_seq,
        uint64_t& out_pts_ns,
        uint32_t* out_src_w = nullptr,
        uint32_t* out_src_h = nullptr);

    enum class VideoReadStatus : uint8_t {
        NoLiveProducer = 0,
        Unchanged = 1,
        NewFrame = 2,
    };

    // Zero-intermediate-copy video consumer for DirectShow: invokes on_nv12 directly on the mapped
    // shared-memory NV12 slot (with seqlock consistency check and single retry). When skip_if_unchanged
    // is true and frame_seq == io_last_seq, returns Unchanged without touching pixel memory.
    VideoReadStatus VisitLatestNV12Frame(
        uint64_t& io_last_seq,
        bool skip_if_unchanged,
        const std::function<void(const uint8_t* nv12_data, uint32_t frame_w, uint32_t frame_h, uint64_t frame_seq, uint64_t pts_ns)>& on_nv12);

    // Zero-intermediate-copy live preview sampler: directly scales mapped NV12 slot to aspect-fitted BGRA32.
    // Skips pixel conversion completely when frame_seq == io_last_seq and !force_refresh.
    bool ReadLatestPreviewBGRA32(
        uint32_t box_w,
        uint32_t box_h,
        bool force_refresh,
        uint64_t& io_last_seq,
        std::vector<uint8_t>& out_bgra_topdown,
        uint32_t& out_fit_w,
        uint32_t& out_fit_h,
        uint32_t& out_src_w,
        uint32_t& out_src_h,
        bool* out_pixels_updated = nullptr,
        uint32_t* out_bitrate_kbps = nullptr);

    // Captures full 1:1 native-resolution top-down BGRA32 frame for lossless PNG screenshots & clipboard
    bool CaptureLatestFullResBGRA32(
        std::vector<uint8_t>& out_bgra_topdown,
        uint32_t& out_width,
        uint32_t& out_height);

    // Reads real-time FPS, Mbps bitrate, peak Mbps, decode/pipeline ms latency, and health grade in O(1) without touching pixel buffers
    bool ReadStreamHealth(StreamHealthSnapshot& out_snapshot);

    // Lock-free snapshot of the most recent per-frame timing samples (oldest -> newest) for Frame-Time Graph HUD
    size_t ReadRecentFrameTimeSamples(
        std::vector<FrameTimeSample>& out_samples,
        size_t max_samples = 160U) const;

    size_t ReadAudioPcmS16LE(int16_t* out_stereo_samples, size_t requested_stereo_frames);

private:
    SharedCaptureLayout* layout_ = nullptr;
    std::string shm_name_;
    uint64_t audio_read_cursor_ = 0;
    bool audio_cursor_initialized_ = false;

    uint64_t telem_prev_mono_ms_ = 0;
    uint64_t telem_prev_frames_ = 0;
    uint64_t telem_prev_bytes_ = 0;
    double telem_ema_fps_ = 0.0;
    double telem_ema_mbps_ = 0.0;
    double telem_peak_mbps_ = 0.0;
#ifdef _WIN32
    void* mapping_handle_ = nullptr;
    void* dshow_frame_event_ = nullptr;
    void* preview_frame_event_ = nullptr;
#else
    int shm_fd_ = -1;
#endif
};

}  // namespace ios_vcam
