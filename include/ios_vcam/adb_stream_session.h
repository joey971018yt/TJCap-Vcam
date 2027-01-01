#pragma once

#include "ios_vcam/android_stream_protocol.h"
#include "ios_vcam/usb_android_probe.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace ios_vcam {

enum class AdbAudioCaptureMode {
    MutePhoneSmartPlayback,  // Android 13+ uses `audio_source=playback audio_dup=false` (phone muted, volume-independent; some games opt out or re-route on mic); Android 11-12 uses `output`
    MediaOnlyOutput, // Never pin communication strategies
    MutePhoneDirectOutput,   // Opt-in: `audio_source=output` (`REMOTE_SUBMIX`) + Android 13+ TjCapAudioRoutingGuard (keeps game + voice chat routed to PC even when in-game mic opens!)
    PhoneAndPcDual,          // Android 13+: `audio_source=playback audio_dup=true` (both phone speaker and PC/OBS play sound)
};

struct AdbServerAudioArgs {
    std::string audio_extra_args;
    std::string guard_mode;  // "media", "submix", "monitor", or "off"
};

inline AdbServerAudioArgs BuildAdbServerAudioArgs(
    bool enable_audio,
    int android_sdk,
    AdbAudioCaptureMode audio_mode) {
    AdbServerAudioArgs out;
    if (!enable_audio) {
        out.guard_mode = "off";
        return out;
    }
    if (android_sdk >= 33) {
        if (audio_mode == AdbAudioCaptureMode::PhoneAndPcDual) {
            out.audio_extra_args = " audio_source=playback audio_dup=true";
            out.guard_mode = "monitor";
        } else if (audio_mode == AdbAudioCaptureMode::MutePhoneSmartPlayback) {
            out.audio_extra_args = " audio_source=playback audio_dup=false";
            out.guard_mode = "monitor";
        } else {
            // Opt-in on Android 13+: REMOTE_SUBMIX (`output`) + TjCapAudioRoutingGuard
            // Only explicit submix mode may change phone strategies.
            out.audio_extra_args = " audio_source=output";
            out.guard_mode = audio_mode == AdbAudioCaptureMode::MediaOnlyOutput ? "media" : "submix";
        }
    } else {
        out.audio_extra_args = " audio_source=output";
        out.guard_mode = "off";
    }
    return out;
}

struct AdbSessionConfig {
    std::filesystem::path adb_exe_path;
    std::filesystem::path server_jar_path;
    std::filesystem::path audio_guard_jar_path;  // Optional: defaults to tjcap-audio-guard.jar next to server_jar_path
    std::string preferred_serial;

    uint32_t max_size = 2560U;        // Locked session max long-edge
    uint32_t max_fps = 60U;           // 60 or 120
    uint32_t video_bit_rate = 20000000U;
    bool lock_initial_orientation = true;  // true => capture_orientation=@ (locked canvas, zero OBS flicker)
    bool enable_audio = true;
    AdbAudioCaptureMode audio_mode = AdbAudioCaptureMode::MutePhoneSmartPlayback;
};

struct ConnectedAndroidInfo {
    std::string serial;
    std::string display_model;
    int android_sdk = 0;
    std::string android_release;
    UsbLinkSpeed usb_speed = UsbLinkSpeed::Unknown;
};

class AdbStreamSession {
public:
    using OnVideoPacketFn = std::function<void(AndroidEncodedVideoPacket&&)>;
    using OnAudioPacketFn = std::function<void(const AndroidPcmAudioPacket&)>;
    using OnAudioDisabledFn = std::function<void(int android_sdk, bool is_error)>;

    AdbStreamSession();
    ~AdbStreamSession();

    AdbStreamSession(const AdbStreamSession&) = delete;
    AdbStreamSession& operator=(const AdbStreamSession&) = delete;

    // Discovers an authorized USB Android device, queries SDK/model + USB link speed,
    // pushes tjcap-server.jar to /data/local/tmp/, establishes `adb forward`, and launches app_process.
    bool ConnectAndStart(
        const AdbSessionConfig& cfg,
        ConnectedAndroidInfo& out_device_info,
        std::string* out_error = nullptr);

    // Runs dual-socket (Video H.264 + Audio 48kHz Stereo s16le PCM) streaming until stop_flag or disconnect.
    bool RunStreamLoop(
        const std::atomic<bool>& stop_flag,
        const OnVideoPacketFn& on_video,
        const OnAudioPacketFn& on_audio,
        const OnAudioDisabledFn& on_audio_disabled,
        std::string* out_error = nullptr);

    // Closes sockets, terminates remote server process, and removes `adb forward` rule cleanly.
    void StopAndCleanup();

    uint64_t AudioPacketsReceived() const { return audio_packets_.load(std::memory_order_relaxed); }

private:
    struct Impl;
    Impl* impl_ = nullptr;
    std::atomic<uint64_t> audio_packets_{0};
};

}  // namespace ios_vcam
