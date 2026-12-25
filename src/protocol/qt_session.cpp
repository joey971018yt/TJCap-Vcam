#include "ios_vcam/qt_session.h"

#include "ios_vcam/diagnostics.h"

#ifdef TJCAP_USE_RUST_CORE

#include "ios_vcam/tjcap_core_ffi.h"

namespace ios_vcam {

struct QtRsFacade {
    static uint8_t TrampolineSend(void* ctx, const uint8_t* pkt_ptr, size_t pkt_len) {
        auto* self = static_cast<QtStreamSession*>(ctx);
        if (!self || !self->send_fn_) {
            return 1U;
        }
        return self->send_fn_(std::span<const uint8_t>(pkt_ptr, pkt_len)) ? 1U : 0U;
    }

    static void TrampolineVideo(
        void* ctx,
        const uint8_t* annexb_ptr,
        size_t annexb_len,
        uint32_t width,
        uint32_t height,
        uint64_t pts_ns,
        uint8_t is_keyframe,
        uint64_t video_packets_total) {
        auto* self = static_cast<QtStreamSession*>(ctx);
        if (!self) {
            return;
        }
        self->video_packets_count_.store(video_packets_total, std::memory_order_relaxed);
        if (self->on_video_) {
            EncodedVideoPacket vpkt;
            if (annexb_ptr && annexb_len > 0) {
                vpkt.annexb_data.assign(annexb_ptr, annexb_ptr + annexb_len);
            }
            vpkt.width = width;
            vpkt.height = height;
            vpkt.pts_ns = pts_ns;
            vpkt.is_keyframe = (is_keyframe != 0);
            self->on_video_(std::move(vpkt));
        }
    }

    static void TrampolineAudio(
        void* ctx,
        const uint8_t* pcm_ptr,
        size_t pcm_len,
        uint32_t sample_rate,
        uint32_t channels,
        uint64_t pts_ns,
        uint64_t audio_packets_total) {
        auto* self = static_cast<QtStreamSession*>(ctx);
        if (!self) {
            return;
        }
        self->audio_packets_count_.store(audio_packets_total, std::memory_order_relaxed);
        if (self->on_audio_) {
            DecodedPcmPacket apkt;
            if (pcm_ptr && pcm_len > 0) {
                apkt.pcm_s16le.assign(pcm_ptr, pcm_ptr + pcm_len);
            }
            apkt.sample_rate = sample_rate;
            apkt.channels = channels;
            apkt.pts_ns = pts_ns;
            self->on_audio_(apkt);
        }
    }

    static void TrampolineStageLog(
        void* ctx,
        uint8_t stage,
        uint8_t state,
        const uint8_t* msg_ptr,
        size_t msg_len) {
        auto* self = static_cast<QtStreamSession*>(ctx);
        if (!self || !self->config_.on_log) {
            return;
        }
        StageTraceState trace_state = StageTraceState::Waiting;
        if (state == 1U) {
            trace_state = StageTraceState::Passed;
        } else if (state == 2U) {
            trace_state = StageTraceState::Failed;
        }
        std::string_view msg(
            reinterpret_cast<const char*>(msg_ptr ? msg_ptr : reinterpret_cast<const uint8_t*>("")),
            msg_ptr ? msg_len : 0U);
        self->config_.on_log(FormatHostStageLine(static_cast<int>(stage), trace_state, msg));
    }

    static void SyncTelemetry(QtStreamSession& self, const TjCapRsQtTelemetry& t) {
        self.ping_completed_.store(t.ping_completed != 0, std::memory_order_release);
        self.cwpa_completed_.store(t.cwpa_completed != 0, std::memory_order_release);
        self.afmt_completed_.store(t.afmt_completed != 0, std::memory_order_release);
        self.cvrp_completed_.store(t.cvrp_completed != 0, std::memory_order_release);
        self.total_rx_bytes_.store(t.total_rx_bytes, std::memory_order_relaxed);
        self.rx_packets_count_.store(t.rx_packets_count, std::memory_order_relaxed);
        self.resync_bytes_skipped_.store(t.resync_bytes_skipped, std::memory_order_relaxed);
        self.tx_packets_count_.store(t.tx_packets_count, std::memory_order_relaxed);
        self.tx_bytes_count_.store(t.tx_bytes_count, std::memory_order_relaxed);
        self.tx_fail_count_.store(t.tx_fail_count, std::memory_order_relaxed);
        self.feed_packets_count_.store(t.feed_packets_count, std::memory_order_relaxed);
        self.feed_parse_fail_count_.store(t.feed_parse_fail_count, std::memory_order_relaxed);
        self.video_packets_count_.store(t.video_packets_count, std::memory_order_relaxed);
        self.audio_packets_count_.store(t.audio_packets_count, std::memory_order_relaxed);
        self.last_rx_magic_.store(t.last_rx_magic, std::memory_order_relaxed);
        self.last_sync_subtype_.store(t.last_sync_subtype, std::memory_order_relaxed);
        self.last_asyn_subtype_.store(t.last_asyn_subtype, std::memory_order_relaxed);
        self.negotiated_codec_.store(t.negotiated_codec, std::memory_order_relaxed);
        self.diag_width_.store(t.diag_width, std::memory_order_relaxed);
        self.diag_height_.store(t.diag_height, std::memory_order_relaxed);
        self.diag_sps_count_.store(t.diag_sps_count, std::memory_order_relaxed);
        self.device_audio_clock_ref_ = t.device_audio_clock_ref;

        self.audio_format_.sample_rate = t.audio_format.sample_rate;
        self.audio_format_.format_id = t.audio_format.format_id;
        self.audio_format_.format_flags = t.audio_format.format_flags;
        self.audio_format_.bytes_per_packet = t.audio_format.bytes_per_packet;
        self.audio_format_.frames_per_packet = t.audio_format.frames_per_packet;
        self.audio_format_.bytes_per_frame = t.audio_format.bytes_per_frame;
        self.audio_format_.channels_per_frame = t.audio_format.channels_per_frame;
        self.audio_format_.bits_per_channel = t.audio_format.bits_per_channel;
        self.audio_format_.reserved = t.audio_format.reserved;
    }

    static TjCapRsQtTelemetry SnapshotAtomics(const QtStreamSession& self) {
        TjCapRsQtTelemetry t{};
        t.ping_completed = self.ping_completed_.load(std::memory_order_acquire) ? 1U : 0U;
        t.cwpa_completed = self.cwpa_completed_.load(std::memory_order_acquire) ? 1U : 0U;
        t.afmt_completed = self.afmt_completed_.load(std::memory_order_acquire) ? 1U : 0U;
        t.cvrp_completed = self.cvrp_completed_.load(std::memory_order_acquire) ? 1U : 0U;
        t.total_rx_bytes = self.total_rx_bytes_.load(std::memory_order_relaxed);
        t.rx_packets_count = self.rx_packets_count_.load(std::memory_order_relaxed);
        t.resync_bytes_skipped = self.resync_bytes_skipped_.load(std::memory_order_relaxed);
        t.tx_packets_count = self.tx_packets_count_.load(std::memory_order_relaxed);
        t.tx_bytes_count = self.tx_bytes_count_.load(std::memory_order_relaxed);
        t.tx_fail_count = self.tx_fail_count_.load(std::memory_order_relaxed);
        t.feed_packets_count = self.feed_packets_count_.load(std::memory_order_relaxed);
        t.feed_parse_fail_count = self.feed_parse_fail_count_.load(std::memory_order_relaxed);
        t.video_packets_count = self.video_packets_count_.load(std::memory_order_relaxed);
        t.audio_packets_count = self.audio_packets_count_.load(std::memory_order_relaxed);
        t.last_rx_magic = self.last_rx_magic_.load(std::memory_order_relaxed);
        t.last_sync_subtype = self.last_sync_subtype_.load(std::memory_order_relaxed);
        t.last_asyn_subtype = self.last_asyn_subtype_.load(std::memory_order_relaxed);
        t.negotiated_codec = self.negotiated_codec_.load(std::memory_order_relaxed);
        t.diag_width = self.diag_width_.load(std::memory_order_relaxed);
        t.diag_height = self.diag_height_.load(std::memory_order_relaxed);
        t.diag_sps_count = self.diag_sps_count_.load(std::memory_order_relaxed);
        return t;
    }

    static void CopyStringSink(void* ctx, const uint8_t* ptr, size_t len) {
        auto* out = static_cast<std::string*>(ctx);
        if (out && ptr && len > 0) {
            out->assign(reinterpret_cast<const char*>(ptr), len);
        }
    }

    static void PushPacketSink(void* ctx, const uint8_t* ptr, size_t len) {
        auto* out = static_cast<std::vector<std::vector<uint8_t>>*>(ctx);
        if (out && ptr && len > 0) {
            out->emplace_back(ptr, ptr + len);
        }
    }
};

QtStreamSession::QtStreamSession(
    QtSessionConfig config,
    SendUsbPacketFn send_fn,
    OnVideoPacketFn on_video,
    OnAudioPacketFn on_audio)
    : config_(std::move(config)),
      send_fn_(std::move(send_fn)),
      on_video_(std::move(on_video)),
      on_audio_(std::move(on_audio)),
      clock_origin_(std::chrono::steady_clock::now()),
      rs_handle_(tjcap_rs_qt_session_new(
          config_.valeria_clean_status_bar ? 1U : 0U,
          config_.max_width,
          config_.max_height)) {}

QtStreamSession::~QtStreamSession() {
    if (rs_handle_) {
        tjcap_rs_qt_session_free(rs_handle_);
        rs_handle_ = nullptr;
    }
}

void QtStreamSession::Reset() {
    if (rs_handle_) {
        tjcap_rs_qt_session_reset(rs_handle_);
        TjCapRsQtTelemetry t{};
        tjcap_rs_qt_session_get_telemetry(rs_handle_, &t);
        QtRsFacade::SyncTelemetry(*this, t);
    }
}

std::string QtStreamSession::GetSessionDiagSummary() const {
    TjCapRsQtTelemetry snap = QtRsFacade::SnapshotAtomics(*this);
    std::string out;
    tjcap_rs_qt_format_diag_summary(&snap, &out, &QtRsFacade::CopyStringSink);
    return out;
}

bool QtStreamSession::FeedUsbBytes(std::span<const uint8_t> chunk) {
    if (!rs_handle_) {
        return false;
    }
    TjCapRsQtTelemetry t{};
    uint8_t ok = tjcap_rs_qt_session_feed(
        rs_handle_,
        chunk.data(),
        chunk.size(),
        this,
        send_fn_ ? 1U : 0U,
        &QtRsFacade::TrampolineSend,
        &QtRsFacade::TrampolineVideo,
        &QtRsFacade::TrampolineAudio,
        &QtRsFacade::TrampolineStageLog,
        &t);
    QtRsFacade::SyncTelemetry(*this, t);
    return ok != 0;
}

std::vector<std::vector<uint8_t>> QtStreamSession::BuildStopPackets() const {
    std::vector<std::vector<uint8_t>> pkts;
    if (rs_handle_) {
        tjcap_rs_qt_session_build_stop_packets(rs_handle_, &pkts, &QtRsFacade::PushPacketSink);
    }
    return pkts;
}

}  // namespace ios_vcam

#else  // !TJCAP_USE_RUST_CORE (fallback for cross-compilers without Rust std target)

#include <cstdio>
#include <cstring>

namespace ios_vcam {

namespace {
constexpr size_t kMaxPacketSize = 16 * 1024 * 1024;  // 16 MB safety bound for 1080p60 IDR frames

// Renders a big-endian FourCC value (e.g. 0x61766331) as printable ASCII ("avc1"); non-printables become '.'
std::string FourCcToAscii(uint32_t v) {
    if (v == 0) {
        return "none";
    }
    std::string out(4, '.');
    for (int i = 0; i < 4; ++i) {
        char c = static_cast<char>((v >> (24 - 8 * i)) & 0xFFU);
        out[static_cast<size_t>(i)] = (c >= 0x20 && c <= 0x7E) ? c : '.';
    }
    return out;
}
}  // namespace

QtStreamSession::QtStreamSession(
    QtSessionConfig config,
    SendUsbPacketFn send_fn,
    OnVideoPacketFn on_video,
    OnAudioPacketFn on_audio)
    : config_(std::move(config)),
      send_fn_(std::move(send_fn)),
      on_video_(std::move(on_video)),
      on_audio_(std::move(on_audio)),
      clock_origin_(std::chrono::steady_clock::now()) {
    rx_buffer_.reserve(256 * 1024);
}

QtStreamSession::~QtStreamSession() = default;

void QtStreamSession::Reset() {
    rx_buffer_.clear();
    rx_read_offset_ = 0;
    clock_origin_ = std::chrono::steady_clock::now();
    next_local_clock_id_ = 0x00007FA66CE20CB0ULL;
    device_audio_clock_ref_ = 0;
    local_audio_clock_ref_ = 0;
    device_video_clock_ref_ = 0;
    local_video_clock_ref_ = 0;
    ping_completed_ = false;
    cwpa_completed_ = false;
    cvrp_completed_ = false;
    logged_first_feed_ = false;
    force_next_sps_pps_ = true;
    current_avc_config_ = {};
    current_width_ = 1920;
    current_height_ = 1080;
    audio_format_ = {};
    total_rx_bytes_ = 0;
    video_packets_count_ = 0;
    audio_packets_count_ = 0;
    afmt_completed_ = false;
    rx_packets_count_ = 0;
    resync_bytes_skipped_ = 0;
    tx_packets_count_ = 0;
    tx_bytes_count_ = 0;
    tx_fail_count_ = 0;
    feed_packets_count_ = 0;
    feed_parse_fail_count_ = 0;
    last_rx_magic_ = 0;
    last_sync_subtype_ = 0;
    last_asyn_subtype_ = 0;
    negotiated_codec_ = 0;
    diag_width_ = 0;
    diag_height_ = 0;
    diag_sps_count_ = 0;
}

std::string QtStreamSession::GetSessionDiagSummary() const {
    const uint32_t codec = negotiated_codec_.load(std::memory_order_relaxed);
    char buf[640] = {0};
    std::snprintf(
        buf,
        sizeof(buf),
        "ping=%d cwpa=%d afmt=%d cvrp=%d rx_bytes=%llu rx_pkts=%llu resync_skip=%llu "
        "tx_pkts=%llu tx_bytes=%llu tx_fail=%llu last_rx=%s last_sync=%s last_asyn=%s "
        "feed=%llu feed_parse_fail=%llu video_out=%llu audio_out=%llu codec=%s(0x%08X) dims=%ux%u sps=%u",
        IsPingCompleted() ? 1 : 0,
        IsCwpaCompleted() ? 1 : 0,
        IsAfmtCompleted() ? 1 : 0,
        IsStreaming() ? 1 : 0,
        static_cast<unsigned long long>(total_rx_bytes_.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(rx_packets_count_.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(resync_bytes_skipped_.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(tx_packets_count_.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(tx_bytes_count_.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(tx_fail_count_.load(std::memory_order_relaxed)),
        FourCcToAscii(last_rx_magic_.load(std::memory_order_relaxed)).c_str(),
        FourCcToAscii(last_sync_subtype_.load(std::memory_order_relaxed)).c_str(),
        FourCcToAscii(last_asyn_subtype_.load(std::memory_order_relaxed)).c_str(),
        static_cast<unsigned long long>(feed_packets_count_.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(feed_parse_fail_count_.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(video_packets_count_.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(audio_packets_count_.load(std::memory_order_relaxed)),
        FourCcToAscii(codec).c_str(),
        codec,
        diag_width_.load(std::memory_order_relaxed),
        diag_height_.load(std::memory_order_relaxed),
        diag_sps_count_.load(std::memory_order_relaxed));
    return std::string(buf);
}

bool QtStreamSession::FeedUsbBytes(std::span<const uint8_t> chunk) {
    if (chunk.empty()) {
        return true;
    }
    total_rx_bytes_ += chunk.size();

    // Compact sliding window only when fully drained or prefix slack grows large
    if (rx_read_offset_ > 0) {
        if (rx_read_offset_ >= rx_buffer_.size()) {
            rx_buffer_.clear();
            rx_read_offset_ = 0;
        } else if (rx_read_offset_ >= 65536U || rx_read_offset_ * 2U >= rx_buffer_.size()) {
            const size_t remaining = rx_buffer_.size() - rx_read_offset_;
            std::memmove(rx_buffer_.data(), rx_buffer_.data() + rx_read_offset_, remaining);
            rx_buffer_.resize(remaining);
            rx_read_offset_ = 0;
        }
    }

    rx_buffer_.insert(rx_buffer_.end(), chunk.begin(), chunk.end());

    size_t cursor = rx_read_offset_;
    while (rx_buffer_.size() - cursor >= 8) {
        std::span<const uint8_t> view(rx_buffer_.data() + cursor, rx_buffer_.size() - cursor);
        uint32_t pkt_len = CoreMediaCodec::ReadU32LE(view, 0);
        uint32_t pkt_magic = CoreMediaCodec::ReadU32LE(view, 4);

        // Validate packet header synchronization
        bool known_magic = (pkt_magic == magic::kPing || pkt_magic == magic::kSync ||
                            pkt_magic == magic::kAsyn || pkt_magic == magic::kRply);
        if (!known_magic || pkt_len < 16 || pkt_len > kMaxPacketSize) {
            // Resynchronize stream by scanning byte-by-byte for a valid top-level packet header
            ++cursor;
            ++resync_bytes_skipped_;
            continue;
        }

        if (view.size() < pkt_len) {
            break;  // Wait for remaining USB bulk fragments
        }

        if (!HandleCompletePacket(view.subspan(0, pkt_len))) {
            rx_read_offset_ = cursor + pkt_len;
            if (rx_read_offset_ >= rx_buffer_.size()) {
                rx_buffer_.clear();
                rx_read_offset_ = 0;
            }
            return false;
        }
        cursor += pkt_len;
    }

    if (cursor >= rx_buffer_.size()) {
        rx_buffer_.clear();
        rx_read_offset_ = 0;
    } else {
        rx_read_offset_ = cursor;
    }
    return true;
}

bool QtStreamSession::HandleCompletePacket(std::span<const uint8_t> pkt) {
    uint32_t top_magic = CoreMediaCodec::ReadU32LE(pkt, 4);
    ++rx_packets_count_;
    last_rx_magic_ = top_magic;
    if (top_magic == magic::kPing) {
        bool first_ping = !ping_completed_;
        ping_completed_ = true;
        bool ok = SendPacket(CoreMediaCodec::BuildPingPacket());
        if (first_ping && config_.on_log) {
            config_.on_log(FormatHostStageLine(
                9,
                ok ? StageTraceState::Passed : StageTraceState::Failed,
                ok ? "[QT] Handshake 1/4: PING received -> sent PING reply."
                   : "[QT] Error: Failed sending PING reply on Bulk OUT."));
        }
        return ok;
    }
    if (top_magic == magic::kSync) {
        return HandleSyncPacket(pkt);
    }
    if (top_magic == magic::kAsyn) {
        return HandleAsynPacket(pkt);
    }
    return true;
}

bool QtStreamSession::HandleSyncPacket(std::span<const uint8_t> pkt) {
    // SYNC header: [0..3] len, [4..7] 'sync', [8..15] clock_ref, [16..19] subtype, [20..27] correlation_id
    if (pkt.size() < 28) {
        return true;
    }
    uint32_t subtype = CoreMediaCodec::ReadU32LE(pkt, 16);
    uint64_t correlation_id = CoreMediaCodec::ReadU64LE(pkt, 20);
    last_sync_subtype_ = subtype;

    switch (subtype) {
        case magic::kCwpa: {
            if (pkt.size() < 36) {
                return true;
            }
            bool first_cwpa = !cwpa_completed_;
            device_audio_clock_ref_ = CoreMediaCodec::ReadU64LE(pkt, 28);
            local_audio_clock_ref_ = next_local_clock_id_++;
            cwpa_completed_ = true;

            if (!SendPacket(CoreMediaCodec::BuildRplyClockRef(correlation_id, local_audio_clock_ref_))) {
                if (first_cwpa && config_.on_log) {
                    config_.on_log(FormatHostStageLine(
                        10, StageTraceState::Failed, "[QT] Error: Failed sending CWPA clock RPLY on Bulk OUT."));
                }
                return false;
            }

            // Immediately advertise HPD1 (Video Display Capabilities) and HPA1 (Audio Capabilities)
            auto hpd1_dict = CoreMediaCodec::BuildHpd1DeviceInfoDict(
                config_.valeria_clean_status_bar, config_.max_width, config_.max_height);
            if (!SendPacket(CoreMediaCodec::BuildAsynDictPacket(magic::kHpd1, magic::kEmptyCFType, hpd1_dict))) {
                if (first_cwpa && config_.on_log) {
                    config_.on_log(FormatHostStageLine(
                        10, StageTraceState::Failed, "[QT] Error: Failed sending HPD1 capabilities on Bulk OUT."));
                }
                return false;
            }

            auto hpa1_dict = CoreMediaCodec::BuildHpa1DeviceInfoDict();
            bool ok = SendPacket(CoreMediaCodec::BuildAsynDictPacket(magic::kHpa1, device_audio_clock_ref_, hpa1_dict));
            if (first_cwpa && config_.on_log) {
                config_.on_log(FormatHostStageLine(
                    10,
                    ok ? StageTraceState::Passed : StageTraceState::Failed,
                    ok ? "[QT] Handshake 2/4: SYNC CWPA received -> sent HPD1/HPA1 capabilities."
                       : "[QT] Error: Failed sending HPD1/HPA1 on Bulk OUT."));
            }
            return ok;
        }

        case magic::kAfmt: {
            if (pkt.size() >= 68) {
                auto asbd = CoreMediaCodec::ParseAudioStreamBasicDescription(pkt.subspan(28));
                if (asbd.has_value()) {
                    audio_format_ = *asbd;
                }
            }
            bool ok = SendPacket(CoreMediaCodec::BuildRplyAfmtOk(correlation_id));
            afmt_completed_ = ok;
            if (config_.on_log) {
                char msg[160] = {0};
                std::snprintf(
                    msg,
                    sizeof(msg),
                    "[QT] Handshake 3/4: SYNC AFMT negotiated (%.0f Hz, %u ch).",
                    audio_format_.sample_rate > 0.0 ? audio_format_.sample_rate : 48000.0,
                    audio_format_.channels_per_frame > 0 ? audio_format_.channels_per_frame : 2U);
                config_.on_log(FormatHostStageLine(
                    11, ok ? StageTraceState::Waiting : StageTraceState::Failed, msg));
            }
            return ok;
        }

        case magic::kCvrp: {
            if (pkt.size() < 36) {
                return true;
            }
            bool first_cvrp = !cvrp_completed_;
            device_video_clock_ref_ = CoreMediaCodec::ReadU64LE(pkt, 28);
            local_video_clock_ref_ = next_local_clock_id_++;

            // Parse optional CVRP dictionary containing initial FormatDescription (SPS/PPS)
            if (pkt.size() > 36) {
                auto dict = CoreMediaCodec::ParseStringDict(pkt.subspan(36));
                if (dict.has_value()) {
                    for (const auto& entry : dict->entries) {
                        if (std::holds_alternative<FormatDescription>(entry.value)) {
                            const auto& fd = std::get<FormatDescription>(entry.value);
                            if (fd.codec != 0) {
                                negotiated_codec_ = fd.codec;
                            }
                            if (!fd.avc_config.sps_list.empty()) {
                                current_avc_config_ = fd.avc_config;
                                force_next_sps_pps_ = true;
                            }
                            if (fd.width > 0 && fd.height > 0) {
                                current_width_ = fd.width;
                                current_height_ = fd.height;
                            }
                        }
                    }
                }
            }

            cvrp_completed_ = true;
            diag_width_ = current_width_;
            diag_height_ = current_height_;
            diag_sps_count_ = static_cast<uint32_t>(current_avc_config_.sps_list.size());
            if (!SendPacket(CoreMediaCodec::BuildRplyClockRef(correlation_id, local_video_clock_ref_))) {
                if (first_cvrp && config_.on_log) {
                    config_.on_log(FormatHostStageLine(
                        11, StageTraceState::Failed, "[QT] Error: Failed sending CVRP clock RPLY on Bulk OUT."));
                }
                return false;
            }
            bool ok = SendPacket(CoreMediaCodec::BuildAsynNeedPacket(device_video_clock_ref_));
            if (first_cvrp && config_.on_log) {
                config_.on_log(FormatHostStageLine(
                    11,
                    ok ? StageTraceState::Passed : StageTraceState::Failed,
                    ok ? "[QT] Handshake 4/4: SYNC CVRP received -> video clock ready, sent NEED."
                       : "[QT] Error: Failed sending initial NEED packet."));
            }
            return ok;
        }

        case magic::kClok: {
            uint64_t new_clock = next_local_clock_id_++;
            return SendPacket(CoreMediaCodec::BuildRplyClockRef(correlation_id, new_clock));
        }

        case magic::kTime: {
            return SendPacket(CoreMediaCodec::BuildRplyCMTime(correlation_id, CurrentMonotonicCMTime()));
        }

        case magic::kSkew: {
            double nominal_rate = audio_format_.sample_rate > 0.0 ? audio_format_.sample_rate : 48000.0;
            return SendPacket(CoreMediaCodec::BuildRplySkew(correlation_id, nominal_rate));
        }

        case magic::kOg:
        case magic::kStop: {
            return SendPacket(CoreMediaCodec::BuildRplyZero64(correlation_id));
        }

        default: {
            // Gracefully acknowledge any future SYNC subtype with 8 zero bytes so iOS never stalls
            return SendPacket(CoreMediaCodec::BuildRplyZero64(correlation_id));
        }
    }
}

bool QtStreamSession::HandleAsynPacket(std::span<const uint8_t> pkt) {
    // ASYN header: [0..3] len, [4..7] 'asyn', [8..15] clock_ref, [16..19] subtype
    if (pkt.size() < 20) {
        return true;
    }
    uint32_t subtype = CoreMediaCodec::ReadU32LE(pkt, 16);
    last_asyn_subtype_ = subtype;

    if (subtype == magic::kFeed) {
        if (pkt.size() <= 20) {
            return true;
        }
        ++feed_packets_count_;
        auto sbuf = CoreMediaCodec::ParseSampleBufferView(pkt.subspan(20), magic::kVide);
        if (!sbuf.has_value()) {
            ++feed_parse_fail_count_;
        }
        if (sbuf.has_value()) {
            uint32_t fd_codec = 0;
            if (sbuf->has_format_description) {
                const auto& fd = sbuf->format_description;
                fd_codec = fd.codec;
                if (fd_codec != 0) {
                    negotiated_codec_ = fd_codec;
                }
                if (!fd.avc_config.sps_list.empty()) {
                    current_avc_config_ = fd.avc_config;
                    force_next_sps_pps_ = true;
                }
                if (fd.width > 0 && fd.height > 0) {
                    current_width_ = fd.width;
                    current_height_ = fd.height;
                }
            }
            diag_width_ = current_width_;
            diag_height_ = current_height_;
            diag_sps_count_ = static_cast<uint32_t>(current_avc_config_.sps_list.size());

            if (!logged_first_feed_ && config_.on_log) {
                logged_first_feed_ = true;
                const uint32_t eff_codec = (fd_codec != 0) ? fd_codec : negotiated_codec_.load(std::memory_order_relaxed);
                const bool is_hevc = (eff_codec == 0x68766331U /* 'hvc1' */ || eff_codec == 0x68657631U /* 'hev1' */);
                char msg[256] = {0};
                if (is_hevc) {
                    std::snprintf(
                        msg,
                        sizeof(msg),
                        "[QT] First FEED video sample arrived with unsupported HEVC codec (%s/0x%08X, %zu bytes, %ux%u) instead of H.264!",
                        FourCcToAscii(eff_codec).c_str(),
                        eff_codec,
                        sbuf->sample_data.size(),
                        current_width_,
                        current_height_);
                } else {
                    std::snprintf(
                        msg,
                        sizeof(msg),
                        "[QT] First FEED video sample arrived (%zu bytes, %ux%u, sps=%zu, pps=%zu, nal_len=%u, codec=%s/0x%08X).",
                        sbuf->sample_data.size(),
                        current_width_,
                        current_height_,
                        current_avc_config_.sps_list.size(),
                        current_avc_config_.pps_list.size(),
                        static_cast<unsigned>(current_avc_config_.nal_length_size),
                        FourCcToAscii(eff_codec).c_str(),
                        eff_codec);
                }
                config_.on_log(FormatHostStageLine(
                    12, is_hevc ? StageTraceState::Failed : StageTraceState::Waiting, msg));
            }

            // Send next-frame NEED right away (strict 1 FEED <-> 1 NEED flow control) so iOS starts
            // transmitting the next frame into our async Bulk IN URB ring while Windows decodes this frame.
            bool need_ok = true;
            if (device_video_clock_ref_ != 0) {
                need_ok = SendPacket(CoreMediaCodec::BuildAsynNeedPacket(device_video_clock_ref_));
            }

            if (need_ok && !sbuf->sample_data.empty() && on_video_) {
                bool is_idr = false;
                uint8_t nal_len_size = current_avc_config_.nal_length_size > 0
                                           ? current_avc_config_.nal_length_size
                                           : 4;
                const AvcDecoderConfig* param_sets =
                    !current_avc_config_.sps_list.empty() ? &current_avc_config_ : nullptr;
                const bool only_on_idr = !force_next_sps_pps_;
                auto annexb = CoreMediaCodec::ConvertAvccToAnnexB(
                    sbuf->sample_data, nal_len_size, param_sets, &is_idr, only_on_idr);
                if (param_sets != nullptr && (is_idr || force_next_sps_pps_)) {
                    force_next_sps_pps_ = false;
                }

                if (!annexb.empty()) {
                    EncodedVideoPacket vpkt;
                    vpkt.annexb_data = std::move(annexb);
                    vpkt.width = current_width_;
                    vpkt.height = current_height_;
                    vpkt.pts_ns = static_cast<uint64_t>(sbuf->pts.Seconds() * 1e9);
                    vpkt.is_keyframe = is_idr;
                    ++video_packets_count_;
                    on_video_(std::move(vpkt));
                }
            }
            return need_ok;
        }

        // Fallback NEED if sample buffer failed to parse so stream never stalls
        if (device_video_clock_ref_ != 0) {
            return SendPacket(CoreMediaCodec::BuildAsynNeedPacket(device_video_clock_ref_));
        }
        return true;
    }

    if (subtype == magic::kEat) {
        if (pkt.size() <= 20) {
            return true;
        }
        auto sbuf = CoreMediaCodec::ParseSampleBufferView(pkt.subspan(20), magic::kSoun);
        if (sbuf.has_value() && !sbuf->sample_data.empty() && on_audio_) {
            DecodedPcmPacket apkt;
            apkt.pcm_s16le.assign(sbuf->sample_data.begin(), sbuf->sample_data.end());
            apkt.sample_rate = audio_format_.sample_rate > 0.0
                                   ? static_cast<uint32_t>(audio_format_.sample_rate)
                                   : 48000U;
            apkt.channels = audio_format_.channels_per_frame > 0 ? audio_format_.channels_per_frame : 2U;
            apkt.pts_ns = static_cast<uint64_t>(sbuf->pts.Seconds() * 1e9);
            ++audio_packets_count_;
            on_audio_(apkt);
        }
        return true;
    }

    // SPRP, SRAT, TBAS, TJMP, RELS require no response
    return true;
}

bool QtStreamSession::SendPacket(const std::vector<uint8_t>& pkt) {
    if (!send_fn_) {
        return true;
    }
    bool ok = send_fn_(pkt);
    if (ok) {
        ++tx_packets_count_;
        tx_bytes_count_ += pkt.size();
    } else {
        ++tx_fail_count_;
    }
    return ok;
}

std::vector<std::vector<uint8_t>> QtStreamSession::BuildStopPackets() const {
    std::vector<std::vector<uint8_t>> pkts;
    if (device_audio_clock_ref_ != 0) {
        pkts.push_back(CoreMediaCodec::BuildAsynHpa0Packet(device_audio_clock_ref_));
    }
    pkts.push_back(CoreMediaCodec::BuildAsynHpd0Packet());
    return pkts;
}

CMTime QtStreamSession::CurrentMonotonicCMTime() const {
    auto elapsed = std::chrono::steady_clock::now() - clock_origin_;
    uint64_t ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
    CMTime t;
    t.value = ns;
    t.timescale = 1000000000U;
    t.flags = 1U;
    t.epoch = 0;
    return t;
}

}  // namespace ios_vcam

#endif  // TJCAP_USE_RUST_CORE
