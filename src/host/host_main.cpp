#include "ios_vcam/adb_stream_session.h"
#include "ios_vcam/coremedia_codec.h"
#include "ios_vcam/diagnostics.h"
#include "ios_vcam/image_convert.h"
#include "ios_vcam/mf_h264_decoder.h"
#include "ios_vcam/mmcss_guard.h"
#include "ios_vcam/qt_session.h"
#include "ios_vcam/shared_ipc.h"
#include "ios_vcam/usb_android_probe.h"
#include "ios_vcam/usb_aoa_session.h"
#include "ios_vcam/usb_ios_transport.h"
#include "ios_vcam/video_decode_queue.h"
#include "ios_vcam/wasapi_renderer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#include <objbase.h>
#include <shellapi.h>
#endif

namespace {

using namespace ios_vcam;

std::atomic<bool> g_stop_flag{false};

#ifdef _WIN32
BOOL WINAPI ConsoleCtrlHandler(DWORD ctrl_type) {
    if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_BREAK_EVENT || ctrl_type == CTRL_CLOSE_EVENT) {
        g_stop_flag.store(true, std::memory_order_release);
        return TRUE;
    }
    return FALSE;
}

std::filesystem::path HostExeDir() {
    wchar_t buf[MAX_PATH * 2] = {0};
    GetModuleFileNameW(nullptr, buf, MAX_PATH * 2 - 1);
    return std::filesystem::path(buf).parent_path();
}

std::string WideArgToUtf8(const wchar_t* wstr) {
    if (!wstr || !*wstr) {
        return {};
    }
    int len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) {
        return {};
    }
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, out.data(), len, nullptr, nullptr);
    return out;
}
#else
void SignalHandler(int) {
    g_stop_flag.store(true, std::memory_order_release);
}

std::filesystem::path HostExeDir() {
    return std::filesystem::current_path();
}
#endif

enum class CapturePlatform {
    Ios,
    Android,
};

enum class ResolutionMode {
    NativeAdaptive,  // Device-native aspect ratio clamped to session max_dim (zero black bars)
    Fixed1440p,      // Fixed 2560x1440 (16:9 2K QHD) letterboxed canvas
    Fixed1080p,      // Fixed 1920x1080 (16:9 FHD) letterboxed canvas
    Fixed720p,       // Fixed 1280x720  (16:9 HD)  letterboxed canvas
};

enum class AndroidConnectionMode {
    AdbZeroApk,       // Default: USB Debugging (ADB + app_process, zero APK)
    UsbAoaCompanion,  // Fallback: No USB Debugging (TJCap Companion APK + MediaProjection + USB AOA)
    SmartAuto,        // Auto: Prefer ADB if USB Debugging active, else switch to USB AOA Companion
};

struct HostOptions {
    CapturePlatform platform = CapturePlatform::Ios;
    bool mock_mode = false;
    bool clean_status_bar = false;  // iOS status bar mode
    bool lock_orientation = true;   // Android orientation lock
    bool prefer_hw_decode = true;
    bool enable_device_audio = true;
    AdbAudioCaptureMode adb_audio_mode = AdbAudioCaptureMode::MutePhoneSmartPlayback;
    bool enable_audio_route = true;
    bool list_audio_only = false;
    AndroidConnectionMode android_conn = AndroidConnectionMode::AdbZeroApk;
    ResolutionMode res_mode = ResolutionMode::NativeAdaptive;
    uint32_t explicit_max_dim = 0;  // 0 = determine once from USB port speed before session starts
    uint32_t max_fps = 60U;         // Android target FPS (60 / 90 / 120)
    uint32_t explicit_bitrate_mbps = 0;
    std::string preferred_serial;
    std::string audio_out_match;
    std::string stop_event_name;
};

void PrintUsage() {
    std::cout
        << "TJCap — Unified iOS & Android Core Capture Host (ios_vcam_host.exe)\n"
        << "Usage: ios_vcam_host.exe [options]\n\n"
        << "General Options:\n"
        << "  --platform <ios|android>  Target mobile platform (default: ios)\n"
        << "  --res <mode>              Resolution & aspect mode (native / native1080 / 1440p / 1080p / 720p)\n"
        << "  --max-dim <px>            Lock max transmission long-edge (960 / 1280 / 1920 / 2560 / 3840)\n"
        << "  --mock                    Run self-test pipeline (color bars + 48kHz stereo tone)\n"
        << "  --audio-out <name|id>     Route 48kHz audio via WASAPI (__default__, <name>, or id:<guid>)\n"
        << "  --no-audio-route          Disable WASAPI PC audio monitoring/routing\n"
        << "  --list-audio              List active Windows audio playback endpoints and exit\n"
        << "  --sw-decode               Force CPU H.264 decoding instead of D3D11VA hardware acceleration\n"
        << "  --stop-event <name>       Win32 named event for graceful GUI stop signaling\n"
        << "\niOS Options:\n"
        << "  --mode <valeria|clean>    Status bar mode: 'valeria' (9:41 clean bar) or 'clean' (real bar)\n"
        << "  --udid <serial>           Connect to a specific iPhone/iPad serial/UDID substring\n"
        << "\nAndroid Options:\n"
        << "  --conn <adb|aoa|auto>     Transport mode: adb (default), aoa (Companion APK), or auto\n"
        << "  --fps <60|90|120>         Target maximum frame rate (default: 60)\n"
        << "  --orient <lock|auto>      Orientation policy: 'lock' (default) or 'auto'\n"
        << "  --bitrate-mbps <mbps>     Explicit H.264 target bitrate in Mbps\n"
        << "  --serial <id>             Connect to a specific Android device serial substring\n"
        << "  --mute-phone-audio        PC/OBS audio only, auto-mute phone speaker (Android 13+ smart playback)\n"
        << "  --media-audio-output      Game audio, no communication strategy overrides\n"
        << "  --mute-phone-audio-output PC/OBS audio only via REMOTE_SUBMIX output (compatibility fallback)\n"
        << "  --phone-audio-dup         Keep audio playing on both phone speaker and PC/OBS (Android 13+)\n"
        << "  --no-device-audio         Disable Android audio capture completely (video-only stream)\n"
        << "  --help                    Show this help message\n";
}

bool ParseArgs(const std::vector<std::string>& args, HostOptions& opts) {
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "--help" || arg == "-h") {
            PrintUsage();
            return false;
        } else if (arg == "--platform" && i + 1 < args.size()) {
            const std::string& p = args[++i];
            opts.platform = (p == "android") ? CapturePlatform::Android : CapturePlatform::Ios;
        } else if (arg == "--mock") {
            opts.mock_mode = true;
        } else if (arg == "--conn" && i + 1 < args.size()) {
            const std::string& c = args[++i];
            if (c == "aoa" || c == "companion") {
                opts.android_conn = AndroidConnectionMode::UsbAoaCompanion;
            } else if (c == "auto") {
                opts.android_conn = AndroidConnectionMode::SmartAuto;
            } else {
                opts.android_conn = AndroidConnectionMode::AdbZeroApk;
            }
        } else if (arg == "--res" && i + 1 < args.size()) {
            const std::string& r = args[++i];
            if (r == "native1080") {
                opts.res_mode = ResolutionMode::NativeAdaptive;
                if (opts.explicit_max_dim == 0) opts.explicit_max_dim = 1920U;
            } else if (r == "1440p" || r == "2k") {
                opts.res_mode = ResolutionMode::Fixed1440p;
            } else if (r == "1080p" || r == "fhd") {
                opts.res_mode = ResolutionMode::Fixed1080p;
            } else if (r == "720p" || r == "hd") {
                opts.res_mode = ResolutionMode::Fixed720p;
            } else {
                opts.res_mode = ResolutionMode::NativeAdaptive;
            }
        } else if (arg == "--max-dim" && i + 1 < args.size()) {
            int v = std::atoi(args[++i].c_str());
            if (v >= 320 && v <= 3840) opts.explicit_max_dim = static_cast<uint32_t>(v);
        } else if (arg == "--fps" && i + 1 < args.size()) {
            int f = std::atoi(args[++i].c_str());
            if (f >= 30 && f <= 144) opts.max_fps = static_cast<uint32_t>(f);
        } else if (arg == "--orient" && i + 1 < args.size()) {
            const std::string& o = args[++i];
            opts.lock_orientation = (o != "auto" && o != "unlocked");
        } else if (arg == "--bitrate-mbps" && i + 1 < args.size()) {
            int b = std::atoi(args[++i].c_str());
            if (b >= 2 && b <= 80) opts.explicit_bitrate_mbps = static_cast<uint32_t>(b);
        } else if (arg == "--mode" && i + 1 < args.size()) {
            const std::string& m = args[++i];
            opts.clean_status_bar = (m == "clean" || m == "native");
        } else if ((arg == "--udid" || arg == "--serial") && i + 1 < args.size()) {
            opts.preferred_serial = args[++i];
        } else if (arg == "--mute-phone-audio") {
            opts.enable_device_audio = true;
            opts.adb_audio_mode = AdbAudioCaptureMode::MutePhoneSmartPlayback;
        } else if (arg == "--media-audio-output") {
            opts.enable_device_audio = true;
            opts.adb_audio_mode = AdbAudioCaptureMode::MediaOnlyOutput;
        } else if (arg == "--mute-phone-audio-output") {
            opts.enable_device_audio = true;
            opts.adb_audio_mode = AdbAudioCaptureMode::MutePhoneDirectOutput;
        } else if (arg == "--phone-audio-dup") {
            opts.enable_device_audio = true;
            opts.adb_audio_mode = AdbAudioCaptureMode::PhoneAndPcDual;
        } else if (arg == "--no-device-audio") {
            opts.enable_device_audio = false;
        } else if (arg == "--audio-out" && i + 1 < args.size()) {
            opts.audio_out_match = args[++i];
        } else if (arg == "--no-audio-route") {
            opts.enable_audio_route = false;
        } else if (arg == "--list-audio") {
            opts.list_audio_only = true;
        } else if (arg == "--sw-decode") {
            opts.prefer_hw_decode = false;
        } else if (arg == "--stop-event" && i + 1 < args.size()) {
            opts.stop_event_name = args[++i];
        }
    }
    return true;
}

int RunMockPipeline(SharedCaptureProducer& producer, const HostOptions& opts) {
    uint32_t mock_w = 2560U, mock_h = 1440U;
    if (opts.res_mode == ResolutionMode::Fixed720p || (opts.explicit_max_dim > 0 && opts.explicit_max_dim <= 1280U)) {
        mock_w = 1280U;
        mock_h = 720U;
    } else if (opts.res_mode == ResolutionMode::Fixed1080p ||
               (opts.explicit_max_dim > 0 && opts.explicit_max_dim <= 1920U)) {
        mock_w = 1920U;
        mock_h = 1080U;
    }
    producer.SetAdvertisedDimensions(mock_w, mock_h);

    std::cout << "[Host] Starting --mock self-test generator (" << mock_w << "x" << mock_h
              << "@60fps NV12 + 48kHz Stereo LPCM)...\n"
              << "[Host] Open OBS / Discord / Zoom and select 'TJCap (Video)'!\n"
              << "[Host] Press Ctrl+C to stop.\n";

    constexpr uint64_t kFrameIntervalNs = 16666667ULL;  // 60.00 fps
    constexpr size_t kAudioFramesPerVideoFrame = 800;   // 48000 / 60 = 800 stereo frames
    std::vector<int16_t> pcm_chunk(kAudioFramesPerVideoFrame * 2);

    uint64_t frame_idx = 0;
    double phase_l = 0.0;
    double phase_r = 0.0;
    constexpr double kTwoPi = 6.28318530717958647692;
    constexpr uint64_t kMockSynthBytesPerFrame = 37500ULL;
    uint32_t ema_pipe_us = 450U;

    auto next_tick = std::chrono::steady_clock::now();

    while (!g_stop_flag.load(std::memory_order_relaxed)) {
        auto t0 = std::chrono::steady_clock::now();
        uint32_t slot = 0;
        uint8_t* dst_nv12 = producer.AcquireBackbufferSlot(slot);
        if (dst_nv12) {
            GenerateAnimatedColorBarsNV12(dst_nv12, mock_w, mock_h, frame_idx);
            auto t1 = std::chrono::steady_clock::now();
            uint32_t cur_us = static_cast<uint32_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count());
            ema_pipe_us = (frame_idx == 0) ? cur_us : ((ema_pipe_us * 3U + cur_us) / 4U);

            producer.AddEncodedVideoBytes(kMockSynthBytesPerFrame);
            FrameTelemetryMeta meta{};
            meta.fps_x100 = 6000U;
            meta.decode_latency_us = ema_pipe_us / 2U;
            meta.pipeline_latency_us = std::max(100U, ema_pipe_us);
            meta.stream_flags = kStreamFlagHwAccelerated | kStreamFlagMockSource | kStreamFlagAdaptiveRes;
            meta.dropped_frames = 0U;
            meta.inst_decode_latency_us = cur_us / 2U;
            meta.inst_pipeline_latency_us = std::max(100U, cur_us);

            producer.PublishBackbufferSlot(
                slot, mock_w, mock_h, frame_idx * kFrameIntervalNs, mock_w, mock_h, 18000U, meta);
        }

        for (size_t i = 0; i < kAudioFramesPerVideoFrame; ++i) {
            pcm_chunk[i * 2] = static_cast<int16_t>(std::sin(phase_l) * 4000.0);
            pcm_chunk[i * 2 + 1] = static_cast<int16_t>(std::sin(phase_r) * 4000.0);
            phase_l += kTwoPi * 440.0 / 48000.0;
            phase_r += kTwoPi * 554.365 / 48000.0;
            if (phase_l > kTwoPi) phase_l -= kTwoPi;
            if (phase_r > kTwoPi) phase_r -= kTwoPi;
        }
        producer.PushAudioPcmS16LE(pcm_chunk.data(), kAudioFramesPerVideoFrame);
        producer.SetAudioPacketCount(frame_idx + 1ULL);

        ++frame_idx;
        if (frame_idx % 300 == 0) {
            std::cout << "[Mock] Published " << frame_idx << " frames (" << mock_w << "x" << mock_h
                      << "@60fps, Latency: " << (ema_pipe_us / 1000.0) << " ms, 48kHz Stereo)\n";
        }

        next_tick += std::chrono::nanoseconds(kFrameIntervalNs);
        std::this_thread::sleep_until(next_tick);
    }
    return EXIT_SUCCESS;
}

int RunIosCaptureLoop(SharedCaptureProducer& producer, const HostOptions& opts) {
    UsbIosTransport usb;
    std::string usb_err;
    if (!usb.Initialize(&usb_err)) {
        DiagCode ucode = ClassifyUsbOrTransportError(usb_err);
        if (ucode == DiagCode::None) ucode = DiagCode::E101_MissingCoreFiles;
        std::cerr << FormatHostDiagLine(ucode, DiagSeverity::Critical, usb_err) << "\n";
        return EXIT_FAILURE;
    }

    const char* res_label = "Adaptive Native";
    if (opts.res_mode == ResolutionMode::Fixed1440p) res_label = "Fixed 2K 2560x1440";
    else if (opts.res_mode == ResolutionMode::Fixed1080p) res_label = "Fixed 1080p 1920x1080";
    else if (opts.res_mode == ResolutionMode::Fixed720p) res_label = "Fixed 720p 1280x720";

    std::cout << "[Host] Waiting for iPhone / iPad over USB (Mode: " << res_label;
    if (opts.explicit_max_dim > 0) {
        std::cout << ", Locked Max Edge: " << opts.explicit_max_dim << "px";
    }
    std::cout << ", Status bar: " << (opts.clean_status_bar ? "clean native" : "QuickTime Valeria") << ")...\n";

    DiagCode last_open_diag = DiagCode::None;

    while (!g_stop_flag.load(std::memory_order_relaxed)) {
        producer.TouchHeartbeat(false);

        UsbTransportConfig ucfg;
        ucfg.preferred_udid = opts.preferred_serial;
        ucfg.on_status_log = [&producer](std::string_view msg) {
            producer.TouchHeartbeat(false);
            std::cout << msg << "\n";
        };
        usb_err.clear();
        if (!usb.OpenAndClaimQuickTimeInterface(ucfg, &usb_err, &g_stop_flag)) {
            if (g_stop_flag.load(std::memory_order_acquire)) {
                break;
            }
            static auto last_log = std::chrono::steady_clock::now() - std::chrono::seconds(10);
            auto now = std::chrono::steady_clock::now();
            DiagCode cur_diag = ClassifyUsbOrTransportError(usb_err);
            if (cur_diag != DiagCode::None && cur_diag != last_open_diag) {
                last_open_diag = cur_diag;
                DiagSeverity sev = (cur_diag == DiagCode::E301_IosNotTrustedOrLocked)
                                       ? DiagSeverity::Warning
                                       : DiagSeverity::Error;
                std::cout << "[DiagDump] USB: " << usb.GetTransportDiagSummary() << "\n";
                std::cout << FormatHostDiagLine(cur_diag, sev, usb_err) << "\n";
                last_log = now;
            } else if (now - last_log >= std::chrono::seconds(5)) {
                std::cout << "[USB] " << usb_err << "\n";
                std::cout << "[DiagDump] USB: " << usb.GetTransportDiagSummary() << "\n";
                last_log = now;
            }
            for (int i = 0; i < 15 && !g_stop_flag.load(std::memory_order_relaxed); ++i) {
                producer.TouchHeartbeat(false);
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }
        last_open_diag = DiagCode::None;

        const UsbLinkSpeed conn_speed = usb.ConnectedLinkSpeed();
        const uint32_t locked_max_dim =
            (opts.explicit_max_dim > 0)
                ? opts.explicit_max_dim
                : MaxSelectableDimForUsbSpeed(conn_speed);

        std::cout << "[USB] Connected: " << usb.ConnectedDeviceDescription()
                  << " | Locked Max Resolution Edge: " << locked_max_dim << "px\n";

        MfH264Decoder decoder;
        std::string dec_err;
        if (!decoder.Initialize(opts.prefer_hw_decode, &dec_err)) {
            if (opts.prefer_hw_decode && decoder.Initialize(false, &dec_err)) {
                std::cout << FormatHostDiagLine(
                                 DiagCode::E402_GpuFallbackToSoftware,
                                 DiagSeverity::Warning,
                                 "GPU D3D11VA 硬體解碼初始化失敗，已自動切換為 CPU 軟體解碼模式。")
                          << "\n";
            } else {
                std::cout << FormatHostStageLine(12, StageTraceState::Failed, "Decoder init failed: " + dec_err)
                          << "\n";
                std::cerr << FormatHostDiagLine(DiagCode::E401_DecoderInitFailed, DiagSeverity::Critical, dec_err)
                          << "\n";
                usb.CloseAndRestoreUsbMux();
                return EXIT_FAILURE;
            }
        }
        std::cout << "[Decoder] Windows Media Foundation H.264 MFT initialized ("
                  << (decoder.IsHardwareAccelerated() ? "D3D11VA Hardware GPU" : "CPU Software Fallback")
                  << ") | " << decoder.GetDecoderDiagSummary() << "\n";

        std::atomic<uint32_t> session_flags{
            (decoder.IsHardwareAccelerated() ? kStreamFlagHwAccelerated : 0U) |
            ((opts.res_mode == ResolutionMode::NativeAdaptive) ? kStreamFlagAdaptiveRes : 0U) |
            ((static_cast<uint32_t>(conn_speed) & 0xFU) << 8)};

        std::atomic<bool> got_any_frame{false};
        std::atomic<bool> session_done{false};
        std::atomic<uint64_t> pending_console_video_bytes{0};
        std::atomic<uint64_t> pending_fast_video_bytes{0};
        std::atomic<uint32_t> decode_drops{0};

        BoundedVideoDecodeQueue<EncodedVideoPacket> decode_queue(2U);

        QtSessionConfig qcfg;
        qcfg.valeria_clean_status_bar = !opts.clean_status_bar;
        if (opts.res_mode == ResolutionMode::Fixed1440p) {
            qcfg.max_width = std::min<uint32_t>(2560U, locked_max_dim);
            qcfg.max_height = qcfg.max_width;
        } else if (opts.res_mode == ResolutionMode::Fixed1080p) {
            qcfg.max_width = std::min<uint32_t>(1920U, locked_max_dim);
            qcfg.max_height = qcfg.max_width;
        } else if (opts.res_mode == ResolutionMode::Fixed720p) {
            qcfg.max_width = 1280U;
            qcfg.max_height = 1280U;
        } else {
            qcfg.max_width = locked_max_dim;
            qcfg.max_height = locked_max_dim;
        }
        qcfg.on_log = [&producer, &got_any_frame](std::string_view msg) {
            producer.TouchHeartbeat(got_any_frame.load(std::memory_order_acquire));
            std::cout << msg << std::endl;
        };

        QtStreamSession session(
            qcfg,
            [&](std::span<const uint8_t> out_pkt) { return usb.SendBulk(out_pkt); },
            [&](EncodedVideoPacket&& vpkt) {
                const size_t pkt_bytes = vpkt.annexb_data.size();
                producer.AddEncodedVideoBytes(pkt_bytes);
                pending_console_video_bytes.fetch_add(pkt_bytes, std::memory_order_relaxed);
                pending_fast_video_bytes.fetch_add(pkt_bytes, std::memory_order_relaxed);
                if (decode_queue.Push(std::move(vpkt), std::chrono::steady_clock::now())) {
                    decode_drops.fetch_add(1U, std::memory_order_relaxed);
                }
            },
            [&](const DecodedPcmPacket& apkt) {
                size_t stereo_frames = apkt.pcm_s16le.size() / kAudioBytesPerFrame;
                if (stereo_frames > 0) {
                    producer.PushAudioPcmS16LE(
                        reinterpret_cast<const int16_t*>(apkt.pcm_s16le.data()), stereo_frames, apkt.pts_ns);
                    producer.SetAudioPacketCount(session.AudioPacketsReceived());
                }
            });

        std::thread video_decode_worker([&]() {
#ifdef _WIN32
            HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            struct ScopedCoUninit {
                bool active = false;
                ~ScopedCoUninit() {
                    if (active) CoUninitialize();
                }
            } co_guard{SUCCEEDED(co_hr)};
            ScopedMmcssPriority dec_mmcss(L"Playback", THREAD_PRIORITY_ABOVE_NORMAL);
#else
            ScopedMmcssPriority dec_mmcss(L"Playback", 1);
#endif

            uint64_t console_frames = 0;
            auto console_timer = std::chrono::steady_clock::now();

            uint64_t fast_frames = 0;
            auto fast_timer = console_timer;

            uint32_t latest_kbps = 0;
            uint32_t latest_fps_x100 = 6000U;
            uint32_t ema_dec_us = 0;
            uint32_t ema_pipe_us = 0;
            uint32_t consecutive_dec_failures = 0;
            bool warned_high_latency = false;
            bool latency_seeded = false;
            uint32_t last_src_w = 0, last_src_h = 0;

            QueuedVideoFrame<EncodedVideoPacket> qf;
            while (decode_queue.Pop(qf)) {
                const EncodedVideoPacket& vpkt = qf.packet;
                const auto pkt_t0 = qf.enqueue_tp;
                const auto dec_t0 = std::chrono::steady_clock::now();

                bool emitted_frame = false;
                bool dec_ok = decoder.DecodeAnnexB(
                    vpkt.annexb_data,
                    vpkt.pts_ns,
                    vpkt.width,
                    vpkt.height,
                    [&](const DecodedNV12View& view) {
                        emitted_frame = true;
                        if (!got_any_frame.exchange(true, std::memory_order_acq_rel)) {
                            char s12[192] = {0};
                            std::snprintf(
                                s12,
                                sizeof(s12),
                                "First NV12 frame decoded (%ux%u, %s)",
                                view.width,
                                view.height,
                                decoder.IsHardwareAccelerated() ? "D3D11-HW" : "Software");
                            std::cout << FormatHostStageLine(12, StageTraceState::Passed, s12) << std::endl;
                        }
                        consecutive_dec_failures = 0;

                        auto dec_t1 = std::chrono::steady_clock::now();
                        uint32_t cur_dec_us = static_cast<uint32_t>(
                            std::chrono::duration_cast<std::chrono::microseconds>(dec_t1 - dec_t0).count());

                        uint32_t out_w = 0, out_h = 0;
                        if (opts.res_mode == ResolutionMode::NativeAdaptive) {
                            ClampAdaptiveDimensionsToMax(view.width, view.height, locked_max_dim, out_w, out_h);
                        } else if (opts.res_mode == ResolutionMode::Fixed1440p) {
                            out_w = 2560U;
                            out_h = 1440U;
                        } else if (opts.res_mode == ResolutionMode::Fixed720p) {
                            out_w = 1280U;
                            out_h = 720U;
                        } else {
                            out_w = 1920U;
                            out_h = 1080U;
                        }

                        if (view.width != last_src_w || view.height != last_src_h) {
                            last_src_w = view.width;
                            last_src_h = view.height;
                            uint32_t g = std::gcd(last_src_w, last_src_h);
                            double aspect = (last_src_h > 0)
                                                ? (static_cast<double>(last_src_w) / static_cast<double>(last_src_h))
                                                : 1.777;
                            std::printf(
                                "[Video] iOS native resolution: %ux%u (ratio %.2f:1, %u:%u) -> Output %ux%u\n",
                                last_src_w, last_src_h, aspect,
                                g ? (last_src_w / g) : last_src_w,
                                g ? (last_src_h / g) : last_src_h,
                                out_w, out_h);
                            std::fflush(stdout);
                        }

                        ++console_frames;
                        ++fast_frames;
                        auto now = std::chrono::steady_clock::now();
                        double fast_dt = std::chrono::duration<double>(now - fast_timer).count();
                        if (fast_dt >= 0.45) {
                            uint64_t fbytes = pending_fast_video_bytes.exchange(0, std::memory_order_relaxed);
                            double inst_fps = static_cast<double>(fast_frames) / fast_dt;
                            double inst_mbps = (static_cast<double>(fbytes) * 8.0) / (fast_dt * 1e6);
                            latest_fps_x100 = static_cast<uint32_t>(inst_fps * 100.0 + 0.5);
                            latest_kbps = static_cast<uint32_t>(inst_mbps * 1000.0 + 0.5);
                            fast_frames = 0;
                            fast_timer = now;
                        }

                        uint32_t slot = 0;
                        uint8_t* dst_nv12 = producer.AcquireBackbufferSlot(slot);
                        if (dst_nv12) {
                            ScaleAndLetterboxNV12(
                                view.y_plane, view.y_stride,
                                view.uv_plane, view.uv_stride,
                                view.width, view.height,
                                dst_nv12, out_w, out_h);
                            auto pipe_t1 = std::chrono::steady_clock::now();
                            uint32_t cur_pipe_us = static_cast<uint32_t>(
                                std::chrono::duration_cast<std::chrono::microseconds>(pipe_t1 - pkt_t0).count());

                            if (!latency_seeded) {
                                ema_dec_us = cur_dec_us;
                                ema_pipe_us = cur_pipe_us;
                                latency_seeded = true;
                            } else {
                                ema_dec_us = (ema_dec_us * 3U + cur_dec_us) / 4U;
                                ema_pipe_us = (ema_pipe_us * 3U + cur_pipe_us) / 4U;
                            }

                            if (!warned_high_latency && console_frames > 90 && ema_pipe_us > 17500U) {
                                warned_high_latency = true;
                                char lbuf[160] = {0};
                                std::snprintf(
                                    lbuf, sizeof(lbuf),
                                    "解碼管線平均耗時 %.1f ms 超過 60fps 預算 (16.7 ms)，建議確認開啟 GPU D3D11VA 硬解或調降解析度上限。",
                                    ema_pipe_us / 1000.0);
                                std::cout << FormatHostDiagLine(
                                                 DiagCode::E403_HighDecodeLatency, DiagSeverity::Warning, lbuf)
                                          << "\n";
                            }

                            FrameTelemetryMeta meta{};
                            meta.fps_x100 = latest_fps_x100;
                            meta.decode_latency_us = ema_dec_us;
                            meta.pipeline_latency_us = ema_pipe_us;
                            meta.stream_flags = session_flags.load(std::memory_order_relaxed);
                            meta.dropped_frames = decode_drops.load(std::memory_order_relaxed);
                            meta.inst_decode_latency_us = cur_dec_us;
                            meta.inst_pipeline_latency_us = cur_pipe_us;

                            producer.PublishBackbufferSlot(
                                slot, out_w, out_h, view.pts_ns, view.width, view.height, latest_kbps, meta);
                        }

                        double elapsed = std::chrono::duration<double>(now - console_timer).count();
                        if (elapsed >= 4.0) {
                            uint64_t cbytes = pending_console_video_bytes.exchange(0, std::memory_order_relaxed);
                            double fps = static_cast<double>(console_frames) / elapsed;
                            double mbps = (static_cast<double>(cbytes) * 8.0) / (elapsed * 1e6);
                            std::printf(
                                "[Stream] %.1f fps | Bitrate: %.1f Mbps | Decode: %.2f ms (Total %.2f ms) | Output: %ux%u (Source %ux%u) | Audio pkts: %llu\n",
                                fps, mbps, ema_dec_us / 1000.0, ema_pipe_us / 1000.0,
                                out_w, out_h, last_src_w, last_src_h,
                                static_cast<unsigned long long>(session.AudioPacketsReceived()));
                            std::fflush(stdout);
                            console_frames = 0;
                            console_timer = now;
                        }
                    });

                if (!dec_ok) {
                    decode_drops.fetch_add(1U, std::memory_order_relaxed);
                    ++consecutive_dec_failures;
                    if (consecutive_dec_failures == 1U) {
                        std::cout << "[Decoder] Warning: H.264 MFT rejected video packet #"
                                  << session.VideoFramesReceived() << " (" << vpkt.annexb_data.size()
                                  << " bytes, keyframe=" << (vpkt.is_keyframe ? 1 : 0) << ")." << std::endl;
                    }
                    if (decoder.IsHardwareAccelerated() && consecutive_dec_failures >= 15U) {
                        decoder.Shutdown();
                        std::string fb_err;
                        if (decoder.Initialize(false, &fb_err)) {
                            consecutive_dec_failures = 0;
                            uint32_t prev_f = session_flags.load(std::memory_order_relaxed);
                            session_flags.store(prev_f & ~kStreamFlagHwAccelerated, std::memory_order_release);
                            std::cout << FormatHostDiagLine(
                                             DiagCode::E402_GpuFallbackToSoftware,
                                             DiagSeverity::Warning,
                                             "偵測到顯示卡 D3D11VA 硬體解碼連續異常，已自動熱切換至 CPU 軟體解碼維持輸出。")
                                      << "\n";
                        }
                    }
                } else if (emitted_frame) {
                    consecutive_dec_failures = 0;
                }
            }
        });

        std::thread session_watchdog([&]() {
            auto start_tp = std::chrono::steady_clock::now();
            bool warned_no_frames = false;
            while (!session_done.load(std::memory_order_acquire) &&
                   !g_stop_flag.load(std::memory_order_relaxed)) {
                producer.TouchHeartbeat(got_any_frame.load(std::memory_order_acquire));
                if (!warned_no_frames && !got_any_frame.load(std::memory_order_acquire)) {
                    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_tp).count();
                    if (sec >= 9.0) {
                        warned_no_frames = true;
                        uint64_t rx_bytes = session.RawBytesReceived();
                        uint64_t v_pkts = session.VideoFramesReceived();
                        uint8_t stall_stage = 12;
                        std::string stage_msg;
                        if (rx_bytes == 0 || !session.IsPingCompleted()) {
                            stall_stage = 9;
                            stage_msg =
                                "QuickTime 影音介面已認領但超過 9 秒未收到裝置 PING 封包 (rx=" +
                                std::to_string(rx_bytes) +
                                "B)：請確認裝置螢幕處於解鎖亮屏狀態並滑動一下螢幕；若仍無回應請重新插拔 USB 線。";
                        } else if (!session.IsCwpaCompleted()) {
                            stall_stage = 10;
                            stage_msg =
                                "QuickTime 握手停留在第 1/4 階段 (已回應 PING, rx=" +
                                std::to_string(rx_bytes) +
                                "B，未收到 SYNC CWPA)：請確認裝置螢幕保持解鎖亮屏並滑動一下畫面。";
                        } else if (!session.IsStreaming()) {
                            stall_stage = 11;
                            stage_msg =
                                "QuickTime 握手停留在第 2/4 階段 (已送出 HPD1/HPA1, rx=" +
                                std::to_string(rx_bytes) +
                                "B，未收到 SYNC CVRP)：請確認 iPad/iPhone 螢幕未鎖屏並滑動一下畫面。";
                        } else if (v_pkts == 0) {
                            stall_stage = 12;
                            stage_msg =
                                "QuickTime 4/4 握手已完成 (rx=" + std::to_string(rx_bytes) +
                                "B)，等待 iOS 傳送首張 H.264 關鍵影格：請解鎖亮屏並滑動一下螢幕觸發畫面更新！";
                        } else {
                            stall_stage = 12;
                            stage_msg =
                                "已收到 " + std::to_string(v_pkts) + " 個視訊封包 (rx=" +
                                std::to_string(rx_bytes) +
                                "B)，但 H.264 解碼器尚未輸出畫面：可嘗試關閉「GPU 硬體解碼 (D3D11VA)」改用軟體解碼。";
                        }
                        std::cout << FormatHostStageLine(stall_stage, StageTraceState::Failed, stage_msg)
                                  << std::endl;
                        std::cout << "[DiagDump] USB: " << usb.GetTransportDiagSummary()
                                  << " | QT: " << session.GetSessionDiagSummary()
                                  << " | Decoder: " << decoder.GetDecoderDiagSummary() << std::endl;
                        std::cout << FormatHostDiagLine(
                                         DiagCode::E303_HandshakeNoFrames,
                                         DiagSeverity::Warning,
                                         stage_msg)
                                  << std::endl;
                    }
                }
                for (int k = 0; k < 5 && !session_done.load(std::memory_order_acquire) &&
                                !g_stop_flag.load(std::memory_order_relaxed);
                     ++k) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
        });

        std::string loop_err;
        {
            ScopedMmcssPriority stream_mmcss(L"Pro Audio", THREAD_PRIORITY_ABOVE_NORMAL);
            usb.RunBulkReadLoop(
                g_stop_flag,
                [&](std::span<const uint8_t> usb_chunk) { return session.FeedUsbBytes(usb_chunk); },
                &loop_err);
        }

        session_done.store(true, std::memory_order_release);
        decode_queue.Stop(true);
        if (video_decode_worker.joinable()) {
            video_decode_worker.join();
        }
        if (session_watchdog.joinable()) {
            session_watchdog.join();
        }

        if (!g_stop_flag.load(std::memory_order_relaxed)) {
            if (!got_any_frame.load(std::memory_order_acquire) && !loop_err.empty()) {
                uint8_t fail_stage = 8;
                if (session.IsStreaming()) {
                    fail_stage = 12;
                } else if (session.IsCwpaCompleted()) {
                    fail_stage = 11;
                } else if (session.IsPingCompleted()) {
                    fail_stage = 10;
                }
                std::cout << FormatHostStageLine(
                                 fail_stage, StageTraceState::Failed, "Bulk read loop exited: " + loop_err)
                          << "\n";
            }
            std::cout << "[DiagDump] USB: " << usb.GetTransportDiagSummary()
                      << " | QT: " << session.GetSessionDiagSummary()
                      << " | Decoder: " << decoder.GetDecoderDiagSummary() << "\n";
        }

        const bool usb_alive = !usb.IsDeviceDisconnected();
        if (usb_alive) {
            for (const auto& spkt : session.BuildStopPackets()) {
                if (!usb.SendBulk(spkt)) {
                    break;
                }
            }
        }

        decoder.Shutdown();
        usb.CloseAndRestoreUsbMux(usb_alive && !usb.IsDeviceDisconnected());

        if (!g_stop_flag.load(std::memory_order_relaxed)) {
            DiagCode drop_code = ClassifyUsbOrTransportError(loop_err);
            if (drop_code != DiagCode::None) {
                std::cout << FormatHostDiagLine(
                                 drop_code,
                                 DiagSeverity::Warning,
                                 "USB 裝置連線中斷 (" + loop_err + ")，正在自動等待重連...")
                          << "\n";
            } else {
                std::cout << "[USB] Device disconnected (" << loop_err << "). Waiting for reconnect...\n";
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
        }
    }

    std::cout << "[Host] Shutting down cleanly and restoring iPhone standard USBMux configuration.\n";
    return EXIT_SUCCESS;
}

int RunAndroidCaptureLoop(SharedCaptureProducer& producer, const HostOptions& opts) {
    std::filesystem::path base_dir = HostExeDir();
    std::filesystem::path adb_exe = ResolveBundledAdbPath(base_dir);
    std::filesystem::path server_jar = ResolveBundledServerJarPath(base_dir);

    const char* conn_label = "ADB Zero-APK Direct";
    if (opts.android_conn == AndroidConnectionMode::UsbAoaCompanion) {
        conn_label = "USB AOA Companion APK (No USB Debugging)";
    } else if (opts.android_conn == AndroidConnectionMode::SmartAuto) {
        conn_label = "Smart Auto (ADB -> USB AOA Fallback)";
    }

    std::cout << "[Host] Waiting for Android device over USB-C (Transport: " << conn_label
              << ", Target FPS: " << opts.max_fps << ")...\n";

    DiagCode last_open_diag = DiagCode::None;

    while (!g_stop_flag.load(std::memory_order_relaxed)) {
        producer.TouchHeartbeat(false);

        bool any_usb = false;
        bool adb_iface = false;
        uint32_t usb_prob = 0;
        UsbLinkSpeed pre_speed = ProbeConnectedAndroidLinkSpeed(nullptr, &any_usb, &adb_iface, nullptr, &usb_prob);
        if (usb_prob != 0 && last_open_diag != DiagCode::E205_UsbDriverBlockedOrCodeError) {
            last_open_diag = DiagCode::E205_UsbDriverBlockedOrCodeError;
            std::cout << FormatHostDiagLine(
                             DiagCode::E205_UsbDriverBlockedOrCodeError,
                             DiagSeverity::Error,
                             "Windows 裝置管理員回報 Android USB 節點異常 (CM_PROB=" + std::to_string(usb_prob) +
                                 ")，請點擊「修復驅動」清理舊版過濾層或更換 USB-C 線材改插主機板後方原生孔。")
                      << "\n";
        }

        uint32_t locked_max_dim =
            (opts.explicit_max_dim > 0)
                ? opts.explicit_max_dim
                : MaxSelectableDimForUsbSpeed(pre_speed);
        if (opts.res_mode == ResolutionMode::Fixed1440p) {
            locked_max_dim = std::min<uint32_t>(2560U, locked_max_dim);
        } else if (opts.res_mode == ResolutionMode::Fixed1080p) {
            locked_max_dim = std::min<uint32_t>(1920U, locked_max_dim);
        } else if (opts.res_mode == ResolutionMode::Fixed720p) {
            locked_max_dim = 1280U;
        }

        const uint32_t target_bps =
            (opts.explicit_bitrate_mbps > 0)
                ? (opts.explicit_bitrate_mbps * 1000000U)
                : RecommendedBitrateBps(locked_max_dim, opts.max_fps, pre_speed);

        bool use_aoa_this_attempt = (opts.android_conn == AndroidConnectionMode::UsbAoaCompanion);
        if (opts.android_conn == AndroidConnectionMode::SmartAuto && any_usb && !adb_iface) {
            use_aoa_this_attempt = true;
        }

        AdbStreamSession adb_session;
        UsbAoaSession aoa_session;
        ConnectedAndroidInfo dev_info;
        std::string conn_err;
        bool connected = false;

        if (!use_aoa_this_attempt) {
            AdbSessionConfig acfg;
            acfg.adb_exe_path = adb_exe;
            acfg.server_jar_path = server_jar;
            acfg.preferred_serial = opts.preferred_serial;
            acfg.max_size = locked_max_dim;
            acfg.max_fps = opts.max_fps;
            acfg.video_bit_rate = target_bps;
            acfg.lock_initial_orientation = opts.lock_orientation;
            acfg.enable_audio = opts.enable_device_audio;
            acfg.audio_mode = opts.adb_audio_mode;
            connected = adb_session.ConnectAndStart(acfg, dev_info, &conn_err);
        } else {
            UsbAoaSessionConfig ucfg;
            ucfg.base_dir = base_dir;
            ucfg.max_size = locked_max_dim;
            ucfg.max_fps = opts.max_fps;
            ucfg.video_bit_rate = target_bps;
            ucfg.lock_initial_orientation = opts.lock_orientation;
            ucfg.enable_audio = opts.enable_device_audio;
            connected = aoa_session.OpenAndNegotiateAoa(ucfg, dev_info, &conn_err);
        }

        if (!connected) {
            static auto last_log = std::chrono::steady_clock::now() - std::chrono::seconds(10);
            auto now = std::chrono::steady_clock::now();
            DiagCode cur_diag = ClassifyUsbOrTransportError(conn_err);
            if (cur_diag != DiagCode::None && cur_diag != last_open_diag) {
                last_open_diag = cur_diag;
                DiagSeverity sev =
                    (cur_diag == DiagCode::E305_AndroidUsbDebugUnauthorized ||
                     cur_diag == DiagCode::E206_AndroidUsbDebugMissing)
                        ? DiagSeverity::Warning
                        : DiagSeverity::Error;
                std::cout << FormatHostDiagLine(cur_diag, sev, conn_err) << "\n";
                last_log = now;
            } else if (now - last_log >= std::chrono::seconds(5)) {
                std::cout << (use_aoa_this_attempt ? "[AOA] " : "[ADB] ") << conn_err << "\n";
                last_log = now;
            }

            for (int i = 0; i < 15 && !g_stop_flag.load(std::memory_order_relaxed); ++i) {
                producer.TouchHeartbeat(false);
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }
        last_open_diag = DiagCode::None;

        const UsbLinkSpeed conn_speed =
            (dev_info.usb_speed != UsbLinkSpeed::Unknown) ? dev_info.usb_speed : pre_speed;

        const char* audio_mode_desc = "Video-Only (No Device Audio)";
        if (opts.enable_device_audio) {
            if (use_aoa_this_attempt) {
                audio_mode_desc = "AOA Playback Capture";
            } else if (opts.adb_audio_mode == AdbAudioCaptureMode::PhoneAndPcDual && dev_info.android_sdk >= 33) {
                audio_mode_desc = "Phone + PC Dual Output (Playback Dup)";
            } else if (opts.adb_audio_mode == AdbAudioCaptureMode::MediaOnlyOutput) {
                audio_mode_desc = "Game output (media strategies only)";
            } else if (opts.adb_audio_mode == AdbAudioCaptureMode::MutePhoneDirectOutput) {
                audio_mode_desc = (dev_info.android_sdk >= 33)
                                      ? "PC/OBS Only (Submix + Game-Mic AudioGuard)"
                                      : "PC/OBS Only (Direct Submix Output)";
            } else if (dev_info.android_sdk < 33) {
                audio_mode_desc = "PC/OBS Only (Direct Submix Output)";
            } else {
                audio_mode_desc = "PC/OBS Only (Smart Playback Loopback, Phone Muted)";
            }
        }

        std::cout << (use_aoa_this_attempt ? "[USB-AOA] Connected: " : "[USB-ADB] Connected: ")
                  << dev_info.display_model
                  << " | Link: " << UsbLinkSpeedName(conn_speed)
                  << " | Locked Max Edge: " << locked_max_dim << "px"
                  << " | Target: " << (target_bps / 1000000U) << " Mbps @ " << opts.max_fps << "fps"
                  << " | Audio: " << audio_mode_desc << "\n";
        if (use_aoa_this_attempt) {
            std::cout << "[AOA] 請在手機彈出的「TJCap Companion」點擊開始螢幕錄製。\n";
        }

        MfH264Decoder decoder;
        std::string dec_err;
        if (!decoder.Initialize(opts.prefer_hw_decode, &dec_err)) {
            if (opts.prefer_hw_decode && decoder.Initialize(false, &dec_err)) {
                std::cout << FormatHostDiagLine(
                                 DiagCode::E402_GpuFallbackToSoftware,
                                 DiagSeverity::Warning,
                                 "GPU D3D11VA 硬體解碼初始化失敗，已自動切換為 CPU 軟體解碼模式。")
                          << "\n";
            } else {
                std::cerr << FormatHostDiagLine(DiagCode::E401_DecoderInitFailed, DiagSeverity::Critical, dec_err)
                          << "\n";
                adb_session.StopAndCleanup();
                aoa_session.StopAndClose();
                return EXIT_FAILURE;
            }
        }
        std::cout << "[Decoder] Windows Media Foundation H.264 MFT initialized ("
                  << (decoder.IsHardwareAccelerated() ? "D3D11VA Hardware GPU" : "CPU Software Fallback")
                  << ")\n";

        std::atomic<uint32_t> session_flags{
            (decoder.IsHardwareAccelerated() ? kStreamFlagHwAccelerated : 0U) |
            ((opts.res_mode == ResolutionMode::NativeAdaptive) ? kStreamFlagAdaptiveRes : 0U) |
            ((opts.max_fps >= 90U) ? kStreamFlagHighRefresh : 0U) |
            ((static_cast<uint32_t>(conn_speed) & 0xFU) << 8)};

        std::atomic<bool> got_any_frame{false};
        std::atomic<bool> session_done{false};
        const double no_frame_warn_sec = use_aoa_this_attempt ? 16.0 : 8.5;
        std::thread session_watchdog([&]() {
            auto start_tp = std::chrono::steady_clock::now();
            bool warned_no_frames = false;
            while (!session_done.load(std::memory_order_acquire) &&
                   !g_stop_flag.load(std::memory_order_relaxed)) {
                producer.TouchHeartbeat(got_any_frame.load(std::memory_order_acquire));
                if (!warned_no_frames && !got_any_frame.load(std::memory_order_acquire)) {
                    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_tp).count();
                    if (sec >= no_frame_warn_sec) {
                        warned_no_frames = true;
                        std::cout << FormatHostDiagLine(
                                         DiagCode::E303_HandshakeNoFrames,
                                         DiagSeverity::Warning,
                                         use_aoa_this_attempt
                                             ? "AOA 配件通道已連通但尚未收到畫面：請確認手機已安裝 TJCap Companion APK 並點擊開始螢幕錄製。"
                                             : "USB-C 影音通道已建立但超過 8 秒未收到畫面封包：請確認手機螢幕已點亮解鎖並滑動一下畫面。")
                                  << "\n";
                    }
                }
                for (int k = 0; k < 5 && !session_done.load(std::memory_order_acquire) &&
                                !g_stop_flag.load(std::memory_order_relaxed);
                     ++k) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
        });

        std::atomic<uint64_t> pending_console_video_bytes{0};
        std::atomic<uint64_t> pending_fast_video_bytes{0};
        std::atomic<uint32_t> decode_drops{0};

        BoundedVideoDecodeQueue<AndroidEncodedVideoPacket> decode_queue(2U);

        auto query_audio_pkt_count = [&]() -> uint64_t {
            return use_aoa_this_attempt ? aoa_session.AudioPacketsReceived()
                                        : adb_session.AudioPacketsReceived();
        };

        auto on_video_cb = [&](AndroidEncodedVideoPacket&& vpkt) {
            const size_t pkt_bytes = vpkt.annexb_data.size();
            producer.AddEncodedVideoBytes(pkt_bytes);
            pending_console_video_bytes.fetch_add(pkt_bytes, std::memory_order_relaxed);
            pending_fast_video_bytes.fetch_add(pkt_bytes, std::memory_order_relaxed);
            if (decode_queue.Push(std::move(vpkt), std::chrono::steady_clock::now())) {
                decode_drops.fetch_add(1U, std::memory_order_relaxed);
            }
        };

        std::thread video_decode_worker([&]() {
#ifdef _WIN32
            HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            struct ScopedCoUninit {
                bool active = false;
                ~ScopedCoUninit() {
                    if (active) CoUninitialize();
                }
            } co_guard{SUCCEEDED(co_hr)};
            ScopedMmcssPriority dec_mmcss(L"Playback", THREAD_PRIORITY_ABOVE_NORMAL);
#else
            ScopedMmcssPriority dec_mmcss(L"Playback", 1);
#endif

            uint64_t console_frames = 0;
            auto console_timer = std::chrono::steady_clock::now();

            uint64_t fast_frames = 0;
            auto fast_timer = console_timer;

            uint32_t latest_kbps = 0;
            uint32_t latest_fps_x100 = opts.max_fps * 100U;
            uint32_t ema_dec_us = 0;
            uint32_t ema_pipe_us = 0;
            uint32_t consecutive_dec_failures = 0;
            bool warned_high_latency = false;
            bool latency_seeded = false;
            uint32_t last_src_w = 0, last_src_h = 0;

            QueuedVideoFrame<AndroidEncodedVideoPacket> qf;
            while (decode_queue.Pop(qf)) {
                const AndroidEncodedVideoPacket& vpkt = qf.packet;
                const auto pkt_t0 = qf.enqueue_tp;
                const auto dec_t0 = std::chrono::steady_clock::now();

                bool emitted_frame = false;
                bool dec_ok = decoder.DecodeAnnexB(
                    vpkt.annexb_data,
                    vpkt.pts_ns,
                    vpkt.width,
                    vpkt.height,
                    [&](const DecodedNV12View& view) {
                        emitted_frame = true;
                        got_any_frame.store(true, std::memory_order_release);
                        consecutive_dec_failures = 0;

                        auto dec_t1 = std::chrono::steady_clock::now();
                        uint32_t cur_dec_us = static_cast<uint32_t>(
                            std::chrono::duration_cast<std::chrono::microseconds>(dec_t1 - dec_t0).count());

                        uint32_t out_w = 0, out_h = 0;
                        if (opts.res_mode == ResolutionMode::NativeAdaptive) {
                            ClampAdaptiveDimensionsToMax(view.width, view.height, locked_max_dim, out_w, out_h);
                        } else if (opts.res_mode == ResolutionMode::Fixed1440p) {
                            out_w = 2560U;
                            out_h = 1440U;
                        } else if (opts.res_mode == ResolutionMode::Fixed720p) {
                            out_w = 1280U;
                            out_h = 720U;
                        } else {
                            out_w = 1920U;
                            out_h = 1080U;
                        }

                        if (view.width != last_src_w || view.height != last_src_h) {
                            last_src_w = view.width;
                            last_src_h = view.height;
                            uint32_t g = std::gcd(last_src_w, last_src_h);
                            double aspect = (last_src_h > 0)
                                                ? (static_cast<double>(last_src_w) / static_cast<double>(last_src_h))
                                                : 1.777;
                            std::printf(
                                "[Video] Android native resolution: %ux%u (ratio %.2f:1, %u:%u) -> Output %ux%u\n",
                                last_src_w, last_src_h, aspect,
                                g ? (last_src_w / g) : last_src_w,
                                g ? (last_src_h / g) : last_src_h,
                                out_w, out_h);
                            std::fflush(stdout);
                        }

                        ++console_frames;
                        ++fast_frames;
                        auto now = std::chrono::steady_clock::now();
                        double fast_dt = std::chrono::duration<double>(now - fast_timer).count();
                        if (fast_dt >= 0.45) {
                            uint64_t fbytes = pending_fast_video_bytes.exchange(0, std::memory_order_relaxed);
                            double inst_fps = static_cast<double>(fast_frames) / fast_dt;
                            double inst_mbps = (static_cast<double>(fbytes) * 8.0) / (fast_dt * 1e6);
                            latest_fps_x100 = static_cast<uint32_t>(inst_fps * 100.0 + 0.5);
                            latest_kbps = static_cast<uint32_t>(inst_mbps * 1000.0 + 0.5);
                            fast_frames = 0;
                            fast_timer = now;
                        }

                        uint32_t slot = 0;
                        uint8_t* dst_nv12 = producer.AcquireBackbufferSlot(slot);
                        if (dst_nv12) {
                            ScaleAndLetterboxNV12(
                                view.y_plane, view.y_stride,
                                view.uv_plane, view.uv_stride,
                                view.width, view.height,
                                dst_nv12, out_w, out_h);
                            auto pipe_t1 = std::chrono::steady_clock::now();
                            uint32_t cur_pipe_us = static_cast<uint32_t>(
                                std::chrono::duration_cast<std::chrono::microseconds>(pipe_t1 - pkt_t0).count());

                            if (!latency_seeded) {
                                ema_dec_us = cur_dec_us;
                                ema_pipe_us = cur_pipe_us;
                                latency_seeded = true;
                            } else {
                                ema_dec_us = (ema_dec_us * 3U + cur_dec_us) / 4U;
                                ema_pipe_us = (ema_pipe_us * 3U + cur_pipe_us) / 4U;
                            }

                            if (!warned_high_latency && console_frames > 90 && ema_pipe_us > 17500U) {
                                warned_high_latency = true;
                                char lbuf[160] = {0};
                                std::snprintf(
                                    lbuf, sizeof(lbuf),
                                    "解碼管線平均耗時 %.1f ms 超過 60fps 預算 (16.7 ms)，建議確認開啟 GPU D3D11VA 硬解或調降解析度上限。",
                                    ema_pipe_us / 1000.0);
                                std::cout << FormatHostDiagLine(
                                                 DiagCode::E403_HighDecodeLatency, DiagSeverity::Warning, lbuf)
                                          << "\n";
                            }

                            FrameTelemetryMeta meta{};
                            meta.fps_x100 = latest_fps_x100;
                            meta.decode_latency_us = ema_dec_us;
                            meta.pipeline_latency_us = ema_pipe_us;
                            meta.stream_flags = session_flags.load(std::memory_order_relaxed);
                            meta.dropped_frames = decode_drops.load(std::memory_order_relaxed);
                            meta.inst_decode_latency_us = cur_dec_us;
                            meta.inst_pipeline_latency_us = cur_pipe_us;

                            producer.PublishBackbufferSlot(
                                slot, out_w, out_h, view.pts_ns, view.width, view.height, latest_kbps, meta);
                        }

                        double elapsed = std::chrono::duration<double>(now - console_timer).count();
                        if (elapsed >= 4.0) {
                            uint64_t cbytes = pending_console_video_bytes.exchange(0, std::memory_order_relaxed);
                            double fps = static_cast<double>(console_frames) / elapsed;
                            double mbps = (static_cast<double>(cbytes) * 8.0) / (elapsed * 1e6);
                            std::printf(
                                "[Stream] %.1f fps | Bitrate: %.1f Mbps | Decode: %.2f ms (Total %.2f ms) | Output: %ux%u (Source %ux%u) | Audio pkts: %llu\n",
                                fps, mbps, ema_dec_us / 1000.0, ema_pipe_us / 1000.0,
                                out_w, out_h, last_src_w, last_src_h,
                                static_cast<unsigned long long>(query_audio_pkt_count()));
                            std::fflush(stdout);
                            console_frames = 0;
                            console_timer = now;
                        }
                    });

                if (!dec_ok) {
                    decode_drops.fetch_add(1U, std::memory_order_relaxed);
                    ++consecutive_dec_failures;
                    if (decoder.IsHardwareAccelerated() && consecutive_dec_failures >= 15U) {
                        decoder.Shutdown();
                        std::string fb_err;
                        if (decoder.Initialize(false, &fb_err)) {
                            consecutive_dec_failures = 0;
                            uint32_t prev_f = session_flags.load(std::memory_order_relaxed);
                            session_flags.store(prev_f & ~kStreamFlagHwAccelerated, std::memory_order_release);
                            std::cout << FormatHostDiagLine(
                                             DiagCode::E402_GpuFallbackToSoftware,
                                             DiagSeverity::Warning,
                                             "偵測到顯示卡 D3D11VA 硬體解碼連續異常，已自動熱切換至 CPU 軟體解碼維持輸出。")
                                      << "\n";
                        }
                    }
                } else if (emitted_frame) {
                    consecutive_dec_failures = 0;
                }
            }
        });

        auto on_audio_cb = [&](const AndroidPcmAudioPacket& apkt) {
            size_t stereo_frames = apkt.pcm_s16le.size() / kAudioBytesPerFrame;
            if (opts.enable_device_audio && stereo_frames > 0) {
                producer.PushAudioPcmS16LE(
                    reinterpret_cast<const int16_t*>(apkt.pcm_s16le.data()), stereo_frames, apkt.pts_ns);
                producer.SetAudioPacketCount(query_audio_pkt_count());
            }
        };

        auto on_audio_disabled_cb = [&](int android_sdk, bool /*is_err*/) {
            if (!opts.enable_device_audio) return;
            char msg[192] = {0};
            std::snprintf(
                msg, sizeof(msg),
                "手機端未提供系統內錄音訊 (API %d)，已自動維持純畫面流暢輸出。",
                android_sdk);
            std::cout << FormatHostDiagLine(
                             DiagCode::E504_DeviceAudioUnsupported, DiagSeverity::Warning, msg)
                      << "\n";
        };

        std::string loop_err;
        {
#ifdef _WIN32
            ScopedMmcssPriority stream_mmcss(L"Pro Audio", THREAD_PRIORITY_ABOVE_NORMAL);
#else
            ScopedMmcssPriority stream_mmcss(L"Pro Audio", 1);
#endif
            if (!use_aoa_this_attempt) {
                adb_session.RunStreamLoop(g_stop_flag, on_video_cb, on_audio_cb, on_audio_disabled_cb, &loop_err);
            } else {
                aoa_session.RunBulkStreamLoop(g_stop_flag, on_video_cb, on_audio_cb, on_audio_disabled_cb, &loop_err);
            }
        }

        session_done.store(true, std::memory_order_release);
        decode_queue.Stop(true);
        if (video_decode_worker.joinable()) {
            video_decode_worker.join();
        }
        if (session_watchdog.joinable()) {
            session_watchdog.join();
        }

        decoder.Shutdown();
        adb_session.StopAndCleanup();
        aoa_session.StopAndClose();

        if (!g_stop_flag.load(std::memory_order_relaxed)) {
            DiagCode drop_code = ClassifyUsbOrTransportError(loop_err);
            if (drop_code != DiagCode::None) {
                std::cout << FormatHostDiagLine(
                                 drop_code,
                                 DiagSeverity::Warning,
                                 "Android USB 連線中斷 (" + loop_err + ")，正在自動等待重連...")
                          << "\n";
            } else {
                std::cout << "[USB-C] Device disconnected (" << loop_err << "). Waiting for reconnect...\n";
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(800));
        }
    }

    std::cout << "[Host] Shutting down cleanly.\n";
    return EXIT_SUCCESS;
}

}  // namespace

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;

#ifdef _WIN32
    SetDllDirectoryW(L"");
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCtrlHandler(ConsoleCtrlHandler, TRUE);
    timeBeginPeriod(1);
#else
    std::signal(SIGINT, SignalHandler);
    std::signal(SIGTERM, SignalHandler);
#endif

    std::vector<std::string> utf8_args;
#ifdef _WIN32
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (wargv && wargc > 0) {
        utf8_args.reserve(static_cast<size_t>(wargc));
        for (int i = 0; i < wargc; ++i) {
            utf8_args.push_back(WideArgToUtf8(wargv[i]));
        }
        LocalFree(wargv);
    } else
#endif
    {
        utf8_args.reserve(static_cast<size_t>(argc));
        for (int i = 0; i < argc; ++i) {
            utf8_args.emplace_back(argv[i] ? argv[i] : "");
        }
    }

    HostOptions opts;
    if (!ParseArgs(utf8_args, opts)) {
#ifdef _WIN32
        timeEndPeriod(1);
#endif
        return EXIT_SUCCESS;
    }

#ifdef _WIN32
    struct ScopedStopEventWatcher {
        HANDLE stop_evt = nullptr;
        HANDLE exit_evt = nullptr;
        std::thread thr;
        ~ScopedStopEventWatcher() {
            if (exit_evt) SetEvent(exit_evt);
            if (thr.joinable()) thr.join();
            if (exit_evt) CloseHandle(exit_evt);
            if (stop_evt) CloseHandle(stop_evt);
        }
    } stop_watcher;

    if (!opts.stop_event_name.empty()) {
        std::wstring wname(opts.stop_event_name.begin(), opts.stop_event_name.end());
        stop_watcher.stop_evt = OpenEventW(SYNCHRONIZE, FALSE, wname.c_str());
        if (stop_watcher.stop_evt) {
            stop_watcher.exit_evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            stop_watcher.thr = std::thread([hStop = stop_watcher.stop_evt, hExit = stop_watcher.exit_evt]() {
                HANDLE handles[2] = {hStop, hExit};
                DWORD rc = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
                if (rc == WAIT_OBJECT_0) {
                    g_stop_flag.store(true, std::memory_order_release);
                }
            });
        }
    }
#endif

    if (opts.list_audio_only) {
        auto endpoints = WasapiAudioRouter::EnumerateRenderEndpoints();
        std::cout << "Active Windows Audio Render Endpoints (" << endpoints.size() << "):\n";
        for (const auto& ep : endpoints) {
            std::cout << "  - " << ep.friendly_name_utf8 << "\n";
        }
#ifdef _WIN32
        timeEndPeriod(1);
#endif
        return EXIT_SUCCESS;
    }

#ifdef _WIN32
    // Exclusive single-instance host lock: prevents two host processes from fighting over USB/SHM.
    struct ScopedHostLock {
        HANDLE mtx = nullptr;
        ~ScopedHostLock() {
            if (mtx) {
                ReleaseMutex(mtx);
                CloseHandle(mtx);
            }
        }
    } host_usb_lock;
    host_usb_lock.mtx = CreateMutexW(nullptr, TRUE, L"Local\\TJCap_UsbCaptureHostLock");
    if (!host_usb_lock.mtx) {
        std::cerr << "[Host] Cannot acquire capture mutex, Win32 error " << GetLastError() << "\n";
        timeEndPeriod(1);
        return EXIT_FAILURE;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(host_usb_lock.mtx);
        host_usb_lock.mtx = nullptr;
        std::cerr << FormatHostDiagLine(
                         DiagCode::E204_UsbInterfaceBusy,
                         DiagSeverity::Error,
                         "偵測到另一個 TJCap 擷取背景程序 (ios_vcam_host.exe) 正在使用 USB 接口，已阻止重複搶佔。")
                  << "\n";
        timeEndPeriod(1);
        return EXIT_FAILURE;
    }
#endif

    SharedCaptureProducer producer;
    if (!producer.Open(kDefaultShmName)) {
        std::cerr << FormatHostDiagLine(
                         DiagCode::E502_SharedMemInitFailed,
                         DiagSeverity::Critical,
                         "無法建立跨行程共享記憶體 (" + std::string(kDefaultShmName) + ")。")
                  << "\n";
#ifdef _WIN32
        timeEndPeriod(1);
#endif
        return EXIT_FAILURE;
    }

    if (opts.res_mode == ResolutionMode::Fixed720p || (opts.explicit_max_dim > 0 && opts.explicit_max_dim <= 1280U)) {
        producer.SetAdvertisedDimensions(1280, 720);
    } else if (opts.res_mode == ResolutionMode::Fixed1080p ||
               (opts.explicit_max_dim > 0 && opts.explicit_max_dim <= 1920U)) {
        producer.SetAdvertisedDimensions(1920, 1080);
    } else {
        producer.SetAdvertisedDimensions(2560, 1440);
    }

    WasapiAudioRouter audio_router;
    const bool want_audio = opts.mock_mode || opts.platform == CapturePlatform::Ios || opts.enable_device_audio;
    if (opts.enable_audio_route && want_audio) {
        if (audio_router.StartAutoRoute(kDefaultShmName, opts.audio_out_match)) {
            std::cout << "[Audio] Low-latency WASAPI router active -> \""
                      << audio_router.ActiveEndpointName() << "\"\n";
        } else if (!opts.audio_out_match.empty()) {
            std::cerr << "[Audio] Warning: No playback endpoint matched \"" << opts.audio_out_match << "\".\n";
        } else {
            std::cout << "[Audio] DirectShow 'TJCap (Audio)' active (48kHz LPCM).\n";
        }
    } else if (!want_audio) {
        std::cout << "[Audio] Device audio capture disabled (--no-device-audio, video-only mode).\n";
    }

    if (opts.mock_mode) {
        int rc = RunMockPipeline(producer, opts);
        audio_router.Stop();
        producer.Close();
#ifdef _WIN32
        timeEndPeriod(1);
#endif
        return rc;
    }

    int rc = (opts.platform == CapturePlatform::Android)
                 ? RunAndroidCaptureLoop(producer, opts)
                 : RunIosCaptureLoop(producer, opts);

    audio_router.Stop();
    producer.Close();
#ifdef _WIN32
    timeEndPeriod(1);
#endif
    return rc;
}
