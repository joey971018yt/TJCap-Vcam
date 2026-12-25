#pragma once

#include "ios_vcam/coremedia_codec.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#ifdef TJCAP_USE_RUST_CORE
struct TjCapRsQtSession;
#endif

namespace ios_vcam {

#ifdef TJCAP_USE_RUST_CORE
struct QtRsFacade;
#endif

struct EncodedVideoPacket {
    std::vector<uint8_t> annexb_data;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t pts_ns = 0;
    bool is_keyframe = false;
};

struct DecodedPcmPacket {
    std::vector<uint8_t> pcm_s16le;
    uint32_t sample_rate = 48000;
    uint32_t channels = 2;
    uint64_t pts_ns = 0;
};

struct QtSessionConfig {
    // true = QuickTime Valeria mode (clean 9:41 AM & 100% battery status bar)
    // false = Clean native mode (--mode clean, preserves real iPhone clock & battery bar)
    bool valeria_clean_status_bar = true;
    uint32_t max_width = 1920;
    uint32_t max_height = 1200;
    std::function<void(std::string_view)> on_log;
};

class QtStreamSession {
public:
    using SendUsbPacketFn = std::function<bool(std::span<const uint8_t>)>;
    using OnVideoPacketFn = std::function<void(EncodedVideoPacket&&)>;
    using OnAudioPacketFn = std::function<void(const DecodedPcmPacket&)>;

    explicit QtStreamSession(
        QtSessionConfig config = {},
        SendUsbPacketFn send_fn = {},
        OnVideoPacketFn on_video = {},
        OnAudioPacketFn on_audio = {});
    ~QtStreamSession();

    QtStreamSession(const QtStreamSession&) = delete;
    QtStreamSession& operator=(const QtStreamSession&) = delete;

    void Reset();

    // Feed arbitrary raw bytes received from the USB Bulk IN endpoint (supports fragmented/coalesced reads)
    bool FeedUsbBytes(std::span<const uint8_t> chunk);

    // Build graceful stop packets (HPA0 + HPD0) before releasing USB interface
    std::vector<std::vector<uint8_t>> BuildStopPackets() const;

    bool IsPingCompleted() const { return ping_completed_.load(std::memory_order_acquire); }
    bool IsCwpaCompleted() const { return cwpa_completed_.load(std::memory_order_acquire); }
    bool IsStreaming() const { return cvrp_completed_.load(std::memory_order_acquire); }
    uint64_t RawBytesReceived() const { return total_rx_bytes_.load(std::memory_order_relaxed); }
    uint64_t VideoFramesReceived() const { return video_packets_count_.load(std::memory_order_relaxed); }
    uint64_t AudioPacketsReceived() const { return audio_packets_count_.load(std::memory_order_relaxed); }
    AudioStreamBasicDescription NegotiatedAudioFormat() const { return audio_format_; }
    bool IsAfmtCompleted() const { return afmt_completed_.load(std::memory_order_acquire); }
    uint32_t NegotiatedVideoCodec() const { return negotiated_codec_.load(std::memory_order_relaxed); }

    // One-line snapshot of QuickTime handshake state & counters for the X-ray diagnostic dump
    std::string GetSessionDiagSummary() const;

private:
#ifdef TJCAP_USE_RUST_CORE
    friend struct QtRsFacade;
#endif
    bool HandleCompletePacket(std::span<const uint8_t> pkt);
    bool HandleSyncPacket(std::span<const uint8_t> pkt);
    bool HandleAsynPacket(std::span<const uint8_t> pkt);
    bool SendPacket(const std::vector<uint8_t>& pkt);
    CMTime CurrentMonotonicCMTime() const;

    QtSessionConfig config_;
    SendUsbPacketFn send_fn_;
    OnVideoPacketFn on_video_;
    OnAudioPacketFn on_audio_;

    std::vector<uint8_t> rx_buffer_;
    size_t rx_read_offset_ = 0;
    std::chrono::steady_clock::time_point clock_origin_;

    uint64_t next_local_clock_id_ = 0x00007FA66CE20CB0ULL;
    uint64_t device_audio_clock_ref_ = 0;
    uint64_t local_audio_clock_ref_ = 0;
    uint64_t device_video_clock_ref_ = 0;
    uint64_t local_video_clock_ref_ = 0;

    std::atomic<bool> ping_completed_{false};
    std::atomic<bool> cwpa_completed_{false};
    std::atomic<bool> cvrp_completed_{false};
    bool logged_first_feed_ = false;
    bool force_next_sps_pps_ = true;

    AvcDecoderConfig current_avc_config_;
    uint32_t current_width_ = 1920;
    uint32_t current_height_ = 1080;
    AudioStreamBasicDescription audio_format_;

    std::atomic<uint64_t> total_rx_bytes_{0};
    std::atomic<uint64_t> video_packets_count_{0};
    std::atomic<uint64_t> audio_packets_count_{0};

    // Diagnostic telemetry (read cross-thread by the watchdog via GetSessionDiagSummary)
    std::atomic<bool> afmt_completed_{false};
    std::atomic<uint64_t> rx_packets_count_{0};
    std::atomic<uint64_t> resync_bytes_skipped_{0};
    std::atomic<uint64_t> tx_packets_count_{0};
    std::atomic<uint64_t> tx_bytes_count_{0};
    std::atomic<uint64_t> tx_fail_count_{0};
    std::atomic<uint64_t> feed_packets_count_{0};
    std::atomic<uint64_t> feed_parse_fail_count_{0};
    std::atomic<uint32_t> last_rx_magic_{0};
    std::atomic<uint32_t> last_sync_subtype_{0};
    std::atomic<uint32_t> last_asyn_subtype_{0};
    std::atomic<uint32_t> negotiated_codec_{0};
    std::atomic<uint32_t> diag_width_{0};
    std::atomic<uint32_t> diag_height_{0};
    std::atomic<uint32_t> diag_sps_count_{0};
#ifdef TJCAP_USE_RUST_CORE
    ::TjCapRsQtSession* rs_handle_ = nullptr;
#endif
};

}  // namespace ios_vcam
