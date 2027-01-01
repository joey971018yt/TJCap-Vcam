#include "ios_vcam/adb_stream_session.h"
#include "ios_vcam/android_stream_protocol.h"
#include "ios_vcam/app_resource.h"
#include "ios_vcam/app_updater.h"
#include "ios_vcam/coremedia_codec.h"
#include "ios_vcam/diagnostics.h"
#include "ios_vcam/image_convert.h"
#include "ios_vcam/ios_lockdown_plist.h"
#include "ios_vcam/ios_pair_crypto.h"
#include "ios_vcam/ios_standalone_pair.h"
#include "ios_vcam/qt_session.h"
#include "ios_vcam/screenshot_util.h"
#include "ios_vcam/shared_ipc.h"
#include "ios_vcam/usb_android_probe.h"
#include "ios_vcam/usb_ios_transport.h"
#include "ios_vcam/video_decode_queue.h"
#ifdef TJCAP_USE_RUST_CORE
#include "ios_vcam/tjcap_core_ffi.h"
#endif

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <ncrypt.h>
#include <security.h>
#include <schannel.h>
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

using namespace ios_vcam;

#define ASSERT_TRUE(cond, msg)                                                           \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "[FAIL] " << __FUNCTION__ << ":" << __LINE__ << " - " << (msg)  \
                      << std::endl;                                                      \
            return false;                                                                \
        }                                                                                \
    } while (0)

std::vector<uint8_t> HexToBytes(const char* hex) {
    std::vector<uint8_t> out;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    int hi = -1;
    for (const char* p = hex; *p != '\0'; ++p) {
        int v = nibble(*p);
        if (v < 0) continue;
        if (hi < 0) {
            hi = v;
        } else {
            out.push_back(static_cast<uint8_t>((hi << 4) | v));
            hi = -1;
        }
    }
    return out;
}

bool TestExactQuickTimeHexVectors() {
    auto expected_ping = HexToBytes("10000000 676E6970 00000000 01000000");
    auto actual_ping = CoreMediaCodec::BuildPingPacket();
    ASSERT_TRUE(actual_ping == expected_ping, "PING packet hex mismatch");

    auto expected_valeria_dict = HexToBytes(
        "28000000 74636964 20000000 7679656B 0F000000 6B727473 56616C65 726961 09000000 766C7562 01");
    StringDict d;
    d.entries.push_back({"Valeria", true});
    auto actual_valeria_dict = CoreMediaCodec::SerializeStringDict(d);
    ASSERT_TRUE(actual_valeria_dict == expected_valeria_dict, "Valeria dictionary TLV hex mismatch");

    auto parsed = CoreMediaCodec::ParseStringDict(actual_valeria_dict);
    ASSERT_TRUE(parsed.has_value() && parsed->entries.size() == 1, "Failed to parse Valeria dict");
    ASSERT_TRUE(parsed->entries[0].key == "Valeria" && std::get<bool>(parsed->entries[0].value) == true,
                "Parsed Valeria entry mismatch");

    auto expected_afmt_rply = HexToBytes(
        "3E000000 796C7072 809D2213 01000000 00000000 2A000000 74636964 "
        "22000000 7679656B 0D000000 6B727473 4572726F 720D0000 0076626D 6E030000 0000");
    uint64_t corr_id = CoreMediaCodec::ReadU64LE(HexToBytes("809D2213 01000000"), 0);
    auto actual_afmt_rply = CoreMediaCodec::BuildRplyAfmtOk(corr_id);
    ASSERT_TRUE(actual_afmt_rply == expected_afmt_rply, "AFMT RPLY packet hex mismatch");

    auto expected_need = HexToBytes("14000000 6E797361 A08D5313 01000000 6465656E");
    uint64_t dev_vclock = CoreMediaCodec::ReadU64LE(HexToBytes("A08D5313 01000000"), 0);
    auto actual_need = CoreMediaCodec::BuildAsynNeedPacket(dev_vclock);
    ASSERT_TRUE(actual_need == expected_need, "ASYN NEED packet hex mismatch");

    return true;
}

bool TestSpsResolutionAndAvccConversion() {
    auto sps_1080p = HexToBytes("67640028AC2CA501E0089F970110000003001000000303C8F1831960");
    auto dims = CoreMediaCodec::ParseH264SpsDimensions(sps_1080p);
    ASSERT_TRUE(dims.has_value(), "Failed to parse 1920x1080 SPS");
    ASSERT_TRUE(dims->width == 1920 && dims->height == 1080, "Expected 1920x1080 dimensions from SPS");

    std::vector<uint8_t> pps = {0x68, 0xEE, 0x3C, 0xB0};
    std::vector<uint8_t> avcc = {0x01, 0x64, 0x00, 0x28, 0xFF, 0xE1};
    avcc.push_back(static_cast<uint8_t>((sps_1080p.size() >> 8) & 0xFF));
    avcc.push_back(static_cast<uint8_t>(sps_1080p.size() & 0xFF));
    avcc.insert(avcc.end(), sps_1080p.begin(), sps_1080p.end());
    avcc.push_back(0x01);
    avcc.push_back(0x00);
    avcc.push_back(static_cast<uint8_t>(pps.size()));
    avcc.insert(avcc.end(), pps.begin(), pps.end());

    auto cfg = CoreMediaCodec::ParseAvcC(avcc);
    ASSERT_TRUE(cfg.has_value(), "Failed to parse avcC");
    ASSERT_TRUE(cfg->nal_length_size == 4 && cfg->width == 1920 && cfg->height == 1080,
                "avcC parsed metadata mismatch");

    std::vector<uint8_t> avcc_idr = {0x00, 0x00, 0x00, 0x05, 0x65, 0x88, 0x84, 0x21, 0xA0};
    bool is_idr = false;
    auto annexb = CoreMediaCodec::ConvertAvccToAnnexB(avcc_idr, 4, &(*cfg), &is_idr);
    ASSERT_TRUE(is_idr, "IDR NALU should be flagged as keyframe");
    ASSERT_TRUE(annexb.size() == 4 + sps_1080p.size() + 4 + pps.size() + 4 + 5,
                "Annex-B output length mismatch");
    ASSERT_TRUE(annexb[0] == 0 && annexb[1] == 0 && annexb[2] == 0 && annexb[3] == 1 && annexb[4] == 0x67,
                "Annex-B should start with SPS start code");

    return true;
}

bool TestFragmentedHandshakeAndMediaSession() {
    std::vector<std::vector<uint8_t>> tx_packets;
    std::vector<EncodedVideoPacket> rx_videos;
    std::vector<DecodedPcmPacket> rx_audios;
    std::vector<std::string> milestone_logs;

    QtSessionConfig cfg;
    cfg.valeria_clean_status_bar = true;
    cfg.max_width = 3840;
    cfg.max_height = 3840;
    cfg.on_log = [&](std::string_view msg) { milestone_logs.emplace_back(msg); };
    QtStreamSession session(
        cfg,
        [&](std::span<const uint8_t> pkt) {
            tx_packets.emplace_back(pkt.begin(), pkt.end());
            return true;
        },
        [&](const EncodedVideoPacket& v) { rx_videos.push_back(v); },
        [&](const DecodedPcmPacket& a) { rx_audios.push_back(a); });

    ASSERT_TRUE(!session.IsPingCompleted() && !session.IsCwpaCompleted() && !session.IsStreaming() &&
                    session.RawBytesReceived() == 0,
                "Initial QtStreamSession state must be clear");

    std::vector<uint8_t> wire_stream;
    auto append = [&](const std::vector<uint8_t>& b) {
        wire_stream.insert(wire_stream.end(), b.begin(), b.end());
    };

    append(HexToBytes("10000000 676E6970 00000000 01000000"));
    append(HexToBytes("24000000 636E7973 01000000 00000000 61707763 E03D5713 01000000 E0740000 5A130040"));
    append(HexToBytes(
        "44000000 636E7973 B00CE26C A67F0000 746D6661 809D2213 01000000 "
        "00000000 0070E740 6D63706C 0C000000 04000000 01000000 04000000 02000000 10000000 00000000"));

    std::vector<uint8_t> cvrp;
    CoreMediaCodec::WriteU32LE(cvrp, 36U);
    CoreMediaCodec::WriteU32LE(cvrp, magic::kSync);
    CoreMediaCodec::WriteU64LE(cvrp, magic::kEmptyCFType);
    CoreMediaCodec::WriteU32LE(cvrp, magic::kCvrp);
    CoreMediaCodec::WriteU64LE(cvrp, 0x01135659D0ULL);
    CoreMediaCodec::WriteU64LE(cvrp, 0x0113538DA0ULL);
    append(cvrp);

    append(HexToBytes("1C000000 636E7973 5002D16C A67F0000 6B6F6C63 70495813 01000000"));
    append(HexToBytes("1C000000 636E7973 8079C17C A67F0000 656D6974 503D2213 01000000"));
    append(HexToBytes("1C000000 636E7973 8079C17C A67F0000 77656B73 60B9FD02 01000000"));

    std::vector<uint8_t> sdat_atom;
    std::vector<uint8_t> avcc_nalu = {0x00, 0x00, 0x00, 0x04, 0x65, 0xAA, 0xBB, 0xCC};
    CoreMediaCodec::WriteU32LE(sdat_atom, static_cast<uint32_t>(8 + avcc_nalu.size()));
    CoreMediaCodec::WriteU32LE(sdat_atom, magic::kSdat);
    sdat_atom.insert(sdat_atom.end(), avcc_nalu.begin(), avcc_nalu.end());

    std::vector<uint8_t> sbuf_video;
    CoreMediaCodec::WriteU32LE(sbuf_video, static_cast<uint32_t>(8 + sdat_atom.size()));
    CoreMediaCodec::WriteU32LE(sbuf_video, magic::kSbuf);
    sbuf_video.insert(sbuf_video.end(), sdat_atom.begin(), sdat_atom.end());

    std::vector<uint8_t> feed_pkt;
    CoreMediaCodec::WriteU32LE(feed_pkt, static_cast<uint32_t>(20 + sbuf_video.size()));
    CoreMediaCodec::WriteU32LE(feed_pkt, magic::kAsyn);
    CoreMediaCodec::WriteU64LE(feed_pkt, 0x11223344ULL);
    CoreMediaCodec::WriteU32LE(feed_pkt, magic::kFeed);
    feed_pkt.insert(feed_pkt.end(), sbuf_video.begin(), sbuf_video.end());
    append(feed_pkt);

    std::vector<uint8_t> pcm_bytes(480 * 4, 0x12);
    std::vector<uint8_t> audio_sdat;
    CoreMediaCodec::WriteU32LE(audio_sdat, static_cast<uint32_t>(8 + pcm_bytes.size()));
    CoreMediaCodec::WriteU32LE(audio_sdat, magic::kSdat);
    audio_sdat.insert(audio_sdat.end(), pcm_bytes.begin(), pcm_bytes.end());

    std::vector<uint8_t> sbuf_audio;
    CoreMediaCodec::WriteU32LE(sbuf_audio, static_cast<uint32_t>(8 + audio_sdat.size()));
    CoreMediaCodec::WriteU32LE(sbuf_audio, magic::kSbuf);
    sbuf_audio.insert(sbuf_audio.end(), audio_sdat.begin(), audio_sdat.end());

    std::vector<uint8_t> eat_pkt;
    CoreMediaCodec::WriteU32LE(eat_pkt, static_cast<uint32_t>(20 + sbuf_audio.size()));
    CoreMediaCodec::WriteU32LE(eat_pkt, magic::kAsyn);
    CoreMediaCodec::WriteU64LE(eat_pkt, 0x11223344ULL);
    CoreMediaCodec::WriteU32LE(eat_pkt, magic::kEat);
    eat_pkt.insert(eat_pkt.end(), sbuf_audio.begin(), sbuf_audio.end());
    append(eat_pkt);

    for (size_t off = 0; off < wire_stream.size(); off += 7) {
        size_t len = std::min<size_t>(7, wire_stream.size() - off);
        ASSERT_TRUE(session.FeedUsbBytes(std::span<const uint8_t>(wire_stream.data() + off, len)),
                    "Session failed during fragmented USB stream feed");
    }

    ASSERT_TRUE(session.IsPingCompleted() && session.IsCwpaCompleted() && session.IsStreaming(),
                "Session should complete PING, CWPA, and CVRP handshake stages");
    ASSERT_TRUE(session.RawBytesReceived() == wire_stream.size(), "RawBytesReceived must match total wire bytes");
    ASSERT_TRUE(milestone_logs.size() == 5 &&
                    milestone_logs[0].find("Handshake 1/4") != std::string::npos &&
                    milestone_logs[1].find("Handshake 2/4") != std::string::npos &&
                    milestone_logs[2].find("Handshake 3/4") != std::string::npos &&
                    milestone_logs[3].find("Handshake 4/4") != std::string::npos &&
                    milestone_logs[4].find("First FEED") != std::string::npos,
                "Expected all 5 QuickTime handshake & first-FEED milestone logs");
    ASSERT_TRUE(rx_videos.size() == 1 && rx_videos[0].is_keyframe, "Expected 1 decoded Annex-B keyframe");
    ASSERT_TRUE(rx_audios.size() == 1 && rx_audios[0].pcm_s16le.size() == 1920, "Expected 1920B PCM packet");
    ASSERT_TRUE(tx_packets.size() >= 10, "Expected handshake RPLY + HPD1/HPA1 + NEED packets");

    session.Reset();
    ASSERT_TRUE(!session.IsPingCompleted() && !session.IsCwpaCompleted() && !session.IsStreaming() &&
                    session.RawBytesReceived() == 0,
                "Reset() must clear QuickTime handshake stages and byte counters");

    return true;
}

bool Test2KPlusAdaptiveAspectAndMultiReaderIpc() {
    // 1. Verify AlignAdaptiveDimensions preserves exact device aspect ratio with 4x2 alignment
    uint32_t aw = 0, ah = 0;
    AlignAdaptiveDimensions(2622, 1206, aw, ah);  // iPhone 16 Pro (2622 -> 2624, 1206 -> 1206)
    ASSERT_TRUE((aw % 4) == 0 && (ah % 2) == 0 && aw == 2624 && ah == 1206,
                "Expected 4x2-aligned 2K+ iPhone 16 Pro dimensions");

    // 2. Portrait 540x960 NV12 -> Landscape 1920x1080 NV12 pillarbox verification
    const uint32_t sw = 540, sh = 960;
    std::vector<uint8_t> src_nv12(sw * sh * 3 / 2, 200);
    std::memset(src_nv12.data() + sw * sh, 100, sw * sh / 2);

    std::vector<uint8_t> dst_1080p(1920 * 1080 * 3 / 2, 0);
    ScaleAndLetterboxNV12(
        src_nv12.data(), sw, src_nv12.data() + sw * sh, sw, sw, sh,
        dst_1080p.data(), 1920, 1080);

    ASSERT_TRUE(dst_1080p[540 * 1920 + 10] == 16, "Left pillarbox should be BT.709 black (Y=16)");
    ASSERT_TRUE(dst_1080p[540 * 1920 + 960] == 200, "Center active area should preserve source luma");

    // 3. Shared memory v2: 2K+ Native iPhone Pro Max (2868x1320, 19.5:9) + SPMC audio ring buffer
#ifdef _WIN32
    int pid = _getpid();
#else
    int pid = static_cast<int>(getpid());
#endif
    std::string test_shm = "IosVcamUnitTestShmV2_" + std::to_string(pid);

    SharedCaptureProducer producer;
    ASSERT_TRUE(producer.Open(test_shm), "Producer failed to open v2 shared memory");

    SharedCaptureConsumer obs_consumer;
    SharedCaptureConsumer discord_consumer;
    ASSERT_TRUE(obs_consumer.Open(test_shm), "OBS consumer failed to open shared memory");
    ASSERT_TRUE(discord_consumer.Open(test_shm), "Discord consumer failed to open shared memory");

    // Publish native 2868x1320 (2.8K 19.5:9) frame
    const uint32_t native_w = 2868, native_h = 1320;
    std::vector<uint8_t> native_2k_frame(static_cast<size_t>(native_w) * native_h * 3 / 2, 212);
    producer.PublishNV12Frame(native_2k_frame.data(), native_w, native_h, 16666667ULL, native_w, native_h, 24500);

    uint32_t adv_w = 0, adv_h = 0;
    ASSERT_TRUE(obs_consumer.QueryAdvertisedDimensions(adv_w, adv_h) && adv_w == 2868 && adv_h == 1320,
                "Advertised native 2.8K dimensions mismatch");

    std::vector<uint8_t> read_nv12(kMaxNv12FrameBytes, 0);
    uint32_t out_fw = 0, out_fh = 0, out_sw = 0, out_sh = 0;
    uint64_t seq = 0, pts = 0;
    ASSERT_TRUE(obs_consumer.ReadLatestNV12Frame(
                    read_nv12.data(), read_nv12.size(), out_fw, out_fh, seq, pts, &out_sw, &out_sh),
                "OBS consumer failed to read 2.8K NV12 frame");
    ASSERT_TRUE(seq == 1 && out_fw == 2868 && out_fh == 1320 && read_nv12[600 * 2868 + 1400] == 212,
                "Shared memory 2.8K NV12 frame integrity check failed");

    // Push 960 stereo frames (20ms @ 48kHz) and verify SPMC audio delivery
    std::vector<int16_t> pcm_in(960 * 2);
    for (size_t i = 0; i < 960; ++i) {
        pcm_in[i * 2] = static_cast<int16_t>(1000 + static_cast<int>(i));
        pcm_in[i * 2 + 1] = static_cast<int16_t>(-1000 - static_cast<int>(i));
    }
    producer.PushAudioPcmS16LE(pcm_in.data(), 960);

    std::vector<int16_t> obs_pcm(480 * 2, 0);
    std::vector<int16_t> discord_pcm(480 * 2, 0);
    size_t n_obs = obs_consumer.ReadAudioPcmS16LE(obs_pcm.data(), 480);
    size_t n_disc = discord_consumer.ReadAudioPcmS16LE(discord_pcm.data(), 480);
    ASSERT_TRUE(n_obs == 480 && n_disc == 480, "Both consumers must independently receive full 480 stereo frames");
    ASSERT_TRUE(obs_pcm == discord_pcm, "SPMC audio ring buffer must deliver identical samples to all readers");

    return true;
}

bool TestUsbSpeedResolutionGatingAndMaxClamp() {
    // Verify USB port link speed -> selectable max resolution ceiling mapping
    ASSERT_TRUE(MaxSelectableDimForUsbSpeed(UsbLinkSpeed::Low_1_5Mbps) == 1280U,
                "USB 1.0 should cap selectable max resolution at 1280p");
    ASSERT_TRUE(MaxSelectableDimForUsbSpeed(UsbLinkSpeed::Full_12Mbps) == 1280U,
                "USB 1.1 should cap selectable max resolution at 1280p");
    ASSERT_TRUE(MaxSelectableDimForUsbSpeed(UsbLinkSpeed::High_480Mbps) == 2560U,
                "USB 2.0 (480Mbps) should cap selectable max resolution at 2560p (2K)");
    ASSERT_TRUE(MaxSelectableDimForUsbSpeed(UsbLinkSpeed::Super_5Gbps) == 3840U,
                "USB 3.0 (5Gbps) should unlock full 3840p native resolution");
    ASSERT_TRUE(MaxSelectableDimForUsbSpeed(UsbLinkSpeed::SuperPlus_10Gbps) == 3840U,
                "USB 3.2 Gen 2 (10Gbps) should unlock full 3840p native resolution");
    ASSERT_TRUE(MaxSelectableDimForUsbSpeed(UsbLinkSpeed::SuperPlus_20Gbps) == 3840U,
                "USB 3.2 Gen 2x2 (20Gbps) should unlock full 3840p native resolution");

    // Verify proportional clamping preserves exact device aspect ratio & 4x2 alignment
    uint32_t w = 0, h = 0;
    // iPhone 16 Pro Max (2868x1320) unlocked on USB 3.x (3840 cap) -> unchanged 2868x1320
    ClampAdaptiveDimensionsToMax(2868, 1320, 3840, w, h);
    ASSERT_TRUE(w == 2868 && h == 1320, "3840 cap should keep native 2868x1320 untouched");

    // iPhone 16 Pro Max (2868x1320) capped at 2560p (USB 2.0 max) -> 2560x1178 (4x2 aligned)
    ClampAdaptiveDimensionsToMax(2868, 1320, 2560, w, h);
    ASSERT_TRUE(w == 2560 && (h % 2) == 0 && h >= 1176 && h <= 1180,
                "2560 cap should proportionally clamp 2868x1320 to ~2560x1178");

    // iPhone 16 Pro Max (2868x1320) capped at 1920p -> 1920x884 (4x2 aligned)
    ClampAdaptiveDimensionsToMax(2868, 1320, 1920, w, h);
    ASSERT_TRUE(w == 1920 && h == 884, "1920 cap should proportionally clamp 2868x1320 to 1920x884");

    return true;
}

bool TestGitHubReleasesJsonAndSemVerUpdater() {
    // 1. SemVer comparison checks
    ASSERT_TRUE(!IsRemoteVersionNewer("1.5.0", "v1.5.0"), "Identical version must not trigger update");
    ASSERT_TRUE(!IsRemoteVersionNewer("1.5.0.0", "v1.4.0"), "Older remote tag must never downgrade");
    ASSERT_TRUE(!IsRemoteVersionNewer("1.5.0", "v1.5.0-beta.1"), "Pre-release must not outrank final release");
    ASSERT_TRUE(IsRemoteVersionNewer("1.5.0", "v1.5.1"), "Patch bump should trigger update");
    ASSERT_TRUE(IsRemoteVersionNewer("1.5.0", "v1.6.0"), "Minor bump should trigger update");
    ASSERT_TRUE(IsRemoteVersionNewer("1.5.0", "2.0.0"), "Major bump without v prefix should trigger update");

    // 2. Realistic GitHub REST API /releases/latest JSON with nested author/uploader html_url, emoji surrogates, and sha256 digest
    const char* sample_github_json = R"JSON({
      "url": "https://api.github.com/repos/joey971018yt/TJCap-Vcam/releases/123456",
      "html_url": "https://github.com/joey971018yt/TJCap-Vcam/releases/tag/v3.0.0",
      "tag_name": "v3.0.0",
      "name": "TJCap v3.0.0 \uD83D\uDE80",
      "draft": false,
      "prerelease": false,
      "published_at": "2026-12-03T19:00:00Z",
      "author": {
        "login": "joey971018yt",
        "html_url": "https://github.com/joey971018yt"
      },
      "body": "## What's New\r\n- Unified iOS + Android TJCap\n- SHA-256 verification",
      "assets": [
        {
          "name": "TJCap-Portable-v3.0.0.zip",
          "size": 1480000,
          "digest": "sha256:73e2b1258f14c2c9ccfae1b544ea0fd7412ef7060ca1c6ed5bed4b095eac48ec",
          "browser_download_url": "https://github.com/joey971018yt/TJCap-Vcam/releases/download/v3.0.0/TJCap-Portable-v3.0.0.zip",
          "uploader": { "html_url": "https://github.com/actions-user" }
        },
        {
          "name": "TJCap-Setup-v3.0.0.exe",
          "size": 2850000,
          "digest": "SHA256:4321E761BB1FFE42930028BD96AFEA0067A089D22DE0A7DB04FB76F4F7F51F99",
          "browser_download_url": "https://github.com/joey971018yt/TJCap-Vcam/releases/download/v3.0.0/TJCap-Setup-v3.0.0.exe"
        }
      ]
    })JSON";

    GitHubReleaseInfo info;
    std::string err;
    ASSERT_TRUE(ParseGitHubReleaseJson(sample_github_json, info, &err),
                ("Failed to parse GitHub release JSON: " + err).c_str());
    ASSERT_TRUE(info.tag_name == "v3.0.0", "Parsed tag_name mismatch");
    ASSERT_TRUE(info.html_url == "https://github.com/joey971018yt/TJCap-Vcam/releases/tag/v3.0.0",
                "Top-level html_url must not collide with nested author.html_url");
    ASSERT_TRUE(info.title.find("\xF0\x9F\x9A\x80") != std::string::npos,
                "UTF-16 surrogate pair \\uD83D\\uDE80 should decode to UTF-8 rocket emoji");
    ASSERT_TRUE(!info.draft && !info.prerelease, "Draft/prerelease flags should be false");
    ASSERT_TRUE(info.assets.size() == 2, "Expected 2 parsed release assets");
    ASSERT_TRUE(info.setup_exe.name == "TJCap-Setup-v3.0.0.exe" && info.setup_exe.size_bytes == 2850000ULL,
                "Setup.exe asset selection mismatch");
    ASSERT_TRUE(info.setup_exe.sha256_hex == "4321e761bb1ffe42930028bd96afea0067a089d22de0a7db04fb76f4f7f51f99",
                "Expected normalized lowercase 64-char SHA-256 hex for Setup.exe");
    ASSERT_TRUE(info.portable_zip.name == "TJCap-Portable-v3.0.0.zip" &&
                    info.portable_zip.size_bytes == 1480000ULL,
                "Portable.zip asset selection mismatch");
    ASSERT_TRUE(IsRemoteVersionNewer("2.2.6", info.tag_name), "v3.0.0 should be detected as newer than 2.2.6");

    return true;
}

bool TestPreviewDownscaleAndFullResScreenshotPipeline() {
    // 1. Verify ComputeAspectFitRect for 19.5:9 landscape, 9:19.5 portrait, and 4:3 iPad Pro
    LetterboxRect r_land = ComputeAspectFitRect(2868, 1320, 355, 147);
    ASSERT_TRUE(r_land.height == 147 && r_land.width >= 318 && r_land.width <= 320 && r_land.y == 0,
                "2868x1320 landscape inside 355x147 inline preview should fit full height (~319x147)");

    LetterboxRect r_port = ComputeAspectFitRect(1320, 2868, 355, 147);
    ASSERT_TRUE(r_port.height == 147 && r_port.width >= 67 && r_port.width <= 69 && r_port.x > 140,
                "1320x2868 portrait inside 355x147 inline preview should pillarbox center (~68x147)");

    LetterboxRect r_ipad = ComputeAspectFitRect(2732, 2048, 1920, 1080);
    ASSERT_TRUE(r_ipad.height == 1080 && r_ipad.width >= 1440 && r_ipad.width <= 1442,
                "2732x2048 iPad Pro inside 1920x1080 fullscreen monitor should fit ~1441x1080");

    // 2. Verify zero-copy preview sampling, duplicate-seq CPU skip, and 1:1 native 2K+ screenshot capture
#ifdef _WIN32
    int pid = _getpid();
#else
    int pid = static_cast<int>(getpid());
#endif
    std::string test_shm = "IosUsbVcamPreviewShotTest_" + std::to_string(pid);

    SharedCaptureProducer producer;
    ASSERT_TRUE(producer.Open(test_shm), "Failed to create shared memory producer for preview/screenshot test");

    SharedCaptureConsumer preview_consumer;
    ASSERT_TRUE(preview_consumer.Open(test_shm), "Failed to open shared memory consumer for preview/screenshot test");

    const uint32_t kNativeW = 2868;
    const uint32_t kNativeH = 1320;
    std::vector<uint8_t> nv12_src(static_cast<size_t>(kNativeW) * kNativeH * 3ULL / 2ULL, 0);
    GenerateAnimatedColorBarsNV12(nv12_src.data(), kNativeW, kNativeH, 7);

    producer.SetAdvertisedDimensions(kNativeW, kNativeH);
    producer.PublishNV12Frame(nv12_src.data(), kNativeW, kNativeH, 111'000'000ULL, kNativeW, kNativeH, 32500U);

    uint64_t last_seq = 0;
    bool updated = false;
    uint32_t fit_w = 0, fit_h = 0, sw = 0, sh = 0, kbps = 0;
    std::vector<uint8_t> preview_bgra;

    ASSERT_TRUE(
        preview_consumer.ReadLatestPreviewBGRA32(
            355, 147, false, last_seq, preview_bgra, fit_w, fit_h, sw, sh, &updated, &kbps),
        "ReadLatestPreviewBGRA32 should succeed on live 2868x1320 frame");
    ASSERT_TRUE(updated && last_seq == 1ULL, "First preview tick must report out_pixels_updated == true");
    ASSERT_TRUE(sw == kNativeW && sh == kNativeH && kbps == 32500U, "Preview metadata mismatch");
    ASSERT_TRUE(fit_h == 147 && fit_w >= 318 && fit_w <= 320, "Preview fit dimensions mismatch");
    ASSERT_TRUE(preview_bgra.size() == static_cast<size_t>(fit_w) * fit_h * 4ULL && preview_bgra[3] == 255U,
                "Preview BGRA buffer size or alpha channel invalid");

    // Calling ReadLatestPreviewBGRA32 again with unchanged frame_seq and force_refresh=false MUST skip pixel work!
    bool updated_dup = true;
    ASSERT_TRUE(
        preview_consumer.ReadLatestPreviewBGRA32(
            355, 147, false, last_seq, preview_bgra, fit_w, fit_h, sw, sh, &updated_dup, &kbps),
        "Duplicate ReadLatestPreviewBGRA32 should still report producer alive");
    ASSERT_TRUE(!updated_dup, "Unchanged frame_seq with !force_refresh must skip pixel conversion (0% idle CPU)");

    // Resizing the monitor window (force_refresh=true) must resample cleanly to the new box
    bool updated_resize = false;
    ASSERT_TRUE(
        preview_consumer.ReadLatestPreviewBGRA32(
            1280, 720, true, last_seq, preview_bgra, fit_w, fit_h, sw, sh, &updated_resize, &kbps),
        "Resized ReadLatestPreviewBGRA32 should resample cleanly");
    ASSERT_TRUE(updated_resize && fit_w == 1280 && fit_h >= 588 && fit_h <= 590,
                "Resized 1280x720 preview fit dimensions mismatch");

    // Full 1:1 native-resolution lossless screenshot capture must return exact 2868x1320 BGRA32
    std::vector<uint8_t> full_shot_bgra;
    uint32_t shot_w = 0, shot_h = 0;
    ASSERT_TRUE(preview_consumer.CaptureLatestFullResBGRA32(full_shot_bgra, shot_w, shot_h),
                "CaptureLatestFullResBGRA32 failed");
    ASSERT_TRUE(shot_w == kNativeW && shot_h == kNativeH &&
                    full_shot_bgra.size() == static_cast<size_t>(kNativeW) * kNativeH * 4ULL,
                "Full-resolution screenshot dimensions must be exact 1:1 2868x1320");
    // Top-left bar of 75% broadcast HD color bars (Y=180, U=128, V=128) decodes to RGB(191, 191, 191), A=255
    ASSERT_TRUE(full_shot_bgra[0] >= 188 && full_shot_bgra[0] <= 194 &&
                    full_shot_bgra[1] >= 188 && full_shot_bgra[1] <= 194 &&
                    full_shot_bgra[2] >= 188 && full_shot_bgra[2] <= 194 &&
                    full_shot_bgra[3] == 255,
                "Top-left 75% broadcast white bar pixel in full-res screenshot should be ~191 with A=255");

    // Verify timestamped screenshot filename convention
    std::filesystem::path tmp_dir = std::filesystem::temp_directory_path() / ("tjcap_shot_test_" + std::to_string(pid));
    std::filesystem::path shot_path = BuildTimestampedScreenshotPath(tmp_dir, shot_w, shot_h);
    std::string fname_u8 = shot_path.filename().string();
    ASSERT_TRUE(fname_u8.find("TJCap_") == 0 && fname_u8.find("_2868x1320.png") != std::string::npos,
                "BuildTimestampedScreenshotPath filename format mismatch");

#ifdef _WIN32
    // On Windows (MSVC CI & Windows hosts), verify end-to-end WIC lossless PNG encoding & PNG IHDR header
    std::string png_err;
    ASSERT_TRUE(SaveTopDownBGRA32AsPng(full_shot_bgra.data(), shot_w, shot_h, shot_path, &png_err),
                ("SaveTopDownBGRA32AsPng failed on Windows: " + png_err).c_str());
    std::ifstream png_in(shot_path, std::ios::binary);
    uint8_t hdr[24] = {0};
    png_in.read(reinterpret_cast<char*>(hdr), sizeof(hdr));
    png_in.close();
    const uint8_t kPngMagic[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    ASSERT_TRUE(std::memcmp(hdr, kPngMagic, 8) == 0, "Saved screenshot does not start with valid PNG magic signature");
    uint32_t ihdr_w = (static_cast<uint32_t>(hdr[16]) << 24) | (static_cast<uint32_t>(hdr[17]) << 16) |
                      (static_cast<uint32_t>(hdr[18]) << 8) | static_cast<uint32_t>(hdr[19]);
    uint32_t ihdr_h = (static_cast<uint32_t>(hdr[20]) << 24) | (static_cast<uint32_t>(hdr[21]) << 16) |
                      (static_cast<uint32_t>(hdr[22]) << 8) | static_cast<uint32_t>(hdr[23]);
    ASSERT_TRUE(ihdr_w == kNativeW && ihdr_h == kNativeH, "PNG IHDR dimensions must match 1:1 2868x1320");
    std::error_code ec;
    std::filesystem::remove_all(tmp_dir, ec);
#endif

    preview_consumer.Close();
    producer.Close();
    return true;
}

bool TestStreamHealthTelemetryAndGrading() {
    ASSERT_TRUE(sizeof(VideoSlotHeader) == 64U, "VideoSlotHeader must remain 64 bytes");

    // 1. Deterministic health grade classifier checks
    StreamHealthSnapshot s_idle{};
    ASSERT_TRUE(EvaluateStreamHealthGrade(s_idle) == StreamHealthGrade::Idle, "Inactive stream must be Idle");

    StreamHealthSnapshot s_wait{};
    s_wait.active = true;
    s_wait.waiting_first_frame = true;
    ASSERT_TRUE(EvaluateStreamHealthGrade(s_wait) == StreamHealthGrade::WaitingStream,
                "Waiting for first frame must grade as WaitingStream");

    StreamHealthSnapshot s_exc{};
    s_exc.active = true;
    s_exc.fps = 59.9;
    s_exc.bitrate_mbps = 28.4;
    s_exc.decode_latency_ms = 1.1;
    s_exc.pipeline_latency_ms = 1.6;
    s_exc.hw_accelerated = true;
    ASSERT_TRUE(EvaluateStreamHealthGrade(s_exc) == StreamHealthGrade::Excellent,
                "60fps 28.4Mbps 1.6ms D3D11VA stream must grade as Excellent");

    StreamHealthSnapshot s_vfr = s_exc;
    s_vfr.fps = 5.0;
    s_vfr.bitrate_mbps = 0.35;
    s_vfr.pipeline_latency_ms = 1.2;
    ASSERT_TRUE(EvaluateStreamHealthGrade(s_vfr) == StreamHealthGrade::StaticVfr,
                "Low-FPS low-bitrate fast-decode iOS untouched screen must grade as StaticVfr, not Warning");

    StreamHealthSnapshot s_cpu_lag = s_exc;
    s_cpu_lag.decode_latency_ms = 14.5;
    s_cpu_lag.pipeline_latency_ms = 16.9;
    s_cpu_lag.hw_accelerated = false;
    ASSERT_TRUE(EvaluateStreamHealthGrade(s_cpu_lag) == StreamHealthGrade::Warning,
                "Over-budget >14ms pipeline latency must trigger Warning grade");

    StreamHealthSnapshot s_bw_drop = s_exc;
    s_bw_drop.fps = 14.0;
    s_bw_drop.bitrate_mbps = 12.0;
    ASSERT_TRUE(EvaluateStreamHealthGrade(s_bw_drop) == StreamHealthGrade::Warning,
                "High motion bitrate with <22fps drop must trigger Warning grade");

    // 2. End-to-end lock-free IPC telemetry roundtrip
#ifdef _WIN32
    int pid = _getpid();
#else
    int pid = static_cast<int>(getpid());
#endif
    std::string test_shm = "IosUsbVcamTelemetryTest_" + std::to_string(pid);

    SharedCaptureProducer producer;
    ASSERT_TRUE(producer.Open(test_shm), "Failed to open producer for telemetry test");
    producer.TouchHeartbeat(false);

    SharedCaptureConsumer consumer;
    ASSERT_TRUE(consumer.Open(test_shm), "Failed to open consumer for telemetry test");

    StreamHealthSnapshot snap{};
    ASSERT_TRUE(consumer.ReadStreamHealth(snap), "ReadStreamHealth should return true while host heartbeat is alive");
    ASSERT_TRUE(snap.active && snap.waiting_first_frame && snap.grade == StreamHealthGrade::WaitingStream,
                "Before first video frame, ReadStreamHealth should report WaitingStream");

    const uint32_t kW = 2868, kH = 1320;
    std::vector<uint8_t> nv12(static_cast<size_t>(kW) * kH * 3ULL / 2ULL, 128);
    producer.AddEncodedVideoBytes(1420000ULL);
    producer.SetAudioPacketCount(420ULL);

    FrameTelemetryMeta meta{};
    meta.fps_x100 = 5994U;
    meta.decode_latency_us = 1150U;
    meta.pipeline_latency_us = 1680U;
    meta.stream_flags =
        kStreamFlagHwAccelerated | kStreamFlagAdaptiveRes | (static_cast<uint32_t>(UsbLinkSpeed::Super_5Gbps) << 8);
    meta.dropped_frames = 0U;

    producer.PublishNV12Frame(nv12.data(), kW, kH, 16666667ULL, kW, kH, 28400U, meta);

    ASSERT_TRUE(consumer.ReadStreamHealth(snap), "ReadStreamHealth should succeed on active 2K+ stream");
    ASSERT_TRUE(snap.active && !snap.waiting_first_frame, "Snapshot must be active streaming");
    ASSERT_TRUE(snap.fps > 59.8 && snap.fps < 60.1, "Snapshot FPS mismatch");
    ASSERT_TRUE(snap.bitrate_mbps > 28.3 && snap.bitrate_mbps < 28.5, "Snapshot Mbps mismatch");
    ASSERT_TRUE(snap.peak_bitrate_mbps >= 28.4, "Snapshot peak Mbps mismatch");
    ASSERT_TRUE(snap.decode_latency_ms > 1.14 && snap.decode_latency_ms < 1.16, "Decode latency ms mismatch");
    ASSERT_TRUE(snap.pipeline_latency_ms > 1.67 && snap.pipeline_latency_ms < 1.69, "Pipeline latency ms mismatch");
    ASSERT_TRUE(snap.hw_accelerated && snap.adaptive_res && !snap.mock_source, "Stream flags mismatch");
    ASSERT_TRUE(snap.usb_speed_code == static_cast<uint8_t>(UsbLinkSpeed::Super_5Gbps), "USB speed code mismatch");
    ASSERT_TRUE(snap.total_video_bytes == 1420000ULL && snap.total_audio_packets == 420ULL,
                "Cumulative byte/audio counters mismatch");
    ASSERT_TRUE(snap.grade == StreamHealthGrade::Excellent, "Active 2K+60fps stream grade must be Excellent");

    producer.Close();
    ASSERT_TRUE(!consumer.ReadStreamHealth(snap) && !snap.active && snap.grade == StreamHealthGrade::Idle,
                "After producer Close(), ReadStreamHealth must reset cleanly to Idle");
    consumer.Close();
    return true;
}

bool TestFaultDiagnosticsAndRedaction() {
    // 1. Verify LookupDiagSpec covers all E101..E504 codes with non-empty Chinese root-cause & fix steps
    const DiagCode kAllCodes[] = {
        DiagCode::E101_MissingCoreFiles,
        DiagCode::E102_MissingAppleService,
        DiagCode::E103_MissingMediaFoundation,
        DiagCode::E104_DshowNotRegistered,
        DiagCode::E105_AdbDaemonStartFailed,
        DiagCode::E201_ZadigDriverConflict,
        DiagCode::E202_UpperFilterMissing,
        DiagCode::E203_UsbOpenAccessDenied,
        DiagCode::E204_UsbInterfaceBusy,
        DiagCode::E205_UsbDriverBlockedOrCodeError,
        DiagCode::E206_AndroidUsbDebugMissing,
        DiagCode::E207_AdbVersionConflict,
        DiagCode::E208_AdbTunnelForwardFailed,
        DiagCode::E209_AndroidDeviceOffline,
        DiagCode::E301_IosNotTrustedOrLocked,
        DiagCode::E302_SetConfigFailed,
        DiagCode::E303_HandshakeNoFrames,
        DiagCode::E304_UsbTransferIoDrop,
        DiagCode::E305_AndroidUsbDebugUnauthorized,
        DiagCode::E306_AndroidAgentStartFailed,
        DiagCode::E401_DecoderInitFailed,
        DiagCode::E402_GpuFallbackToSoftware,
        DiagCode::E403_HighDecodeLatency,
        DiagCode::E501_AudioEndpointLost,
        DiagCode::E502_SharedMemInitFailed,
        DiagCode::E503_HostUnexpectedExit,
        DiagCode::E504_DeviceAudioUnsupported,
    };
    for (DiagCode dc : kAllCodes) {
        const auto& sp = LookupDiagSpec(dc);
        ASSERT_TRUE(sp.code == dc, "LookupDiagSpec code mismatch");
        ASSERT_TRUE(std::strncmp(sp.code_str, "TJCAP-E", 7) == 0, "DiagCodeSpec code_str prefix mismatch");
        ASSERT_TRUE(std::strlen(sp.title_utf8) > 6 && std::strlen(sp.cause_utf8) > 10 &&
                        std::strlen(sp.fix_steps_utf8) > 10,
                    "DiagCodeSpec must have non-empty Chinese title, cause, and fix steps");
        ASSERT_TRUE(ParseDiagCodeToken(sp.code_str) == dc, "ParseDiagCodeToken full TJCAP-Exxx failed");
        ASSERT_TRUE(ParseDiagCodeToken(sp.code_str + 6) == dc, "ParseDiagCodeToken short Exxx failed");
    }
    // Backward compatibility: legacy JCAST- token prefix still parses cleanly
    ASSERT_TRUE(ParseDiagCodeToken("JCAST-E301") == DiagCode::E301_IosNotTrustedOrLocked,
                "ParseDiagCodeToken must stay backward-compatible with legacy JCAST-Exxx");

    // 2. Verify FormatHostDiagLine -> ParseHostDiagLine structured IPC stdout roundtrip
    {
        std::string line = FormatHostDiagLine(
            DiagCode::E402_GpuFallbackToSoftware,
            DiagSeverity::Warning,
            "D3D11VA TDR reset detected; switched seamlessly to CPU software decoder");
        ASSERT_TRUE(line.rfind("[TJCAP-DIAG|E402|WARN] ", 0) == 0, "FormatHostDiagLine header mismatch");
        ParsedDiagEvent ev{};
        ASSERT_TRUE(ParseHostDiagLine(line, ev), "ParseHostDiagLine failed on valid line");
        ASSERT_TRUE(ev.code == DiagCode::E402_GpuFallbackToSoftware &&
                        ev.severity == DiagSeverity::Warning &&
                        ev.detail_utf8.find("D3D11VA TDR reset") != std::string::npos,
                    "ParsedDiagEvent roundtrip fields mismatch");

        ParsedDiagEvent legacy_ev{};
        ASSERT_TRUE(ParseHostDiagLine("[JCAST-DIAG|E301|WARN] legacy host line", legacy_ev) &&
                        legacy_ev.code == DiagCode::E301_IosNotTrustedOrLocked &&
                        legacy_ev.severity == DiagSeverity::Warning,
                    "ParseHostDiagLine must stay backward-compatible with legacy [JCAST-DIAG|...]");

        ParsedDiagEvent normal_ev{};
        ASSERT_TRUE(!ParseHostDiagLine("[Host] Connected: Product=0x12A8", normal_ev),
                    "Normal host log line must NOT parse as [TJCAP-DIAG|...]");
    }

    // 3. Verify ClassifyUsbOrTransportError accurately maps libusb / transport errors
    ASSERT_TRUE(
        ClassifyUsbOrTransportError("Failed to load libusb-1.0.dll (missing file)") ==
            DiagCode::E101_MissingCoreFiles,
        "Missing libusb-1.0.dll should classify as E101");
    ASSERT_TRUE(
        ClassifyUsbOrTransportError("libusb_open failed (code -3: LIBUSB_ERROR_ACCESS)") ==
            DiagCode::E203_UsbOpenAccessDenied,
        "libusb_open (-3) should classify as E203");
    ASSERT_TRUE(
        ClassifyUsbOrTransportError(
            "Found iPhone/iPad (VID 05AC), but libusb_open failed (code -5: Entity not found).") ==
            DiagCode::E202_UpperFilterMissing,
        "libusb_open (-5: Entity not found) should classify as E202");
    ASSERT_TRUE(
        ClassifyUsbOrTransportError("Failed to claim QuickTime USB interface (code -6: LIBUSB_ERROR_BUSY)") ==
            DiagCode::E204_UsbInterfaceBusy,
        "claim_interface (-6) should classify as E204");
    ASSERT_TRUE(
        ClassifyUsbOrTransportError("HVCI Memory Integrity blocked libusb0.sys (Code 39, auto rollback completed)") ==
            DiagCode::E205_UsbDriverBlockedOrCodeError,
        "HVCI / Code 39 / rollback should classify as E205");
    ASSERT_TRUE(
        ClassifyUsbOrTransportError("control_transfer failed (-12: LIBUSB_ERROR_NOT_SUPPORTED)") ==
            DiagCode::E205_UsbDriverBlockedOrCodeError,
        "LIBUSB_ERROR_NOT_SUPPORTED (-12) should classify as E205");
    ASSERT_TRUE(
        ClassifyUsbOrTransportError("libusb_set_configuration(5) failed (-5)") ==
            DiagCode::E302_SetConfigFailed,
        "set_configuration failure should classify as E302");
    ASSERT_TRUE(
        ClassifyUsbOrTransportError("Device did not expose QuickTime SubClass 0x2A after re-enumeration") ==
            DiagCode::E301_IosNotTrustedOrLocked,
        "Missing SubClass 0x2A should classify as E301");
    ASSERT_TRUE(
        ClassifyUsbOrTransportError("USB Bulk IN transfer failed (-1: LIBUSB_ERROR_IO)") ==
            DiagCode::E304_UsbTransferIoDrop,
        "Bulk IN (-1) drop should classify as E304");

    // 4. Verify Windows NTSTATUS / Win32 exit code translation
    ASSERT_TRUE(DescribeProcessExitCode(0xC0000135U).find("STATUS_DLL_NOT_FOUND") != std::string::npos,
                "0xC0000135 must decode to STATUS_DLL_NOT_FOUND");
    ASSERT_TRUE(DescribeProcessExitCode(0xC0000005U).find("STATUS_ACCESS_VIOLATION") != std::string::npos,
                "0xC0000005 must decode to STATUS_ACCESS_VIOLATION");

    // 5. Verify privacy-safe redaction scrubs Windows user folder names & modern/classic Apple UDIDs
    std::string sensitive =
        "Path: C:\\Users\\JoeyChen\\Pictures\\TJCap Screenshots\\shot.png\n"
        "PublicPath: C:\\Users\\Public\\Documents\\ok.txt\n"
        "[Host] Connected: Product=0x12A8 Serial=00008130-001A2B3C4D5E6F70 LinkSpeed=USB 3.0\n"
        "RawUDID1: 00008120-0099AABBCCDDEEFF and LegacyUDID: 41f2a9c088b1234567890abcdef1234567890abc\n";
    std::string redacted = RedactSensitiveReportText(sensitive);
    ASSERT_TRUE(redacted.find("JoeyChen") == std::string::npos &&
                    redacted.find("C:\\Users\\<USER>\\Pictures") != std::string::npos,
                "Windows user profile directory must be redacted to <USER>");
    ASSERT_TRUE(redacted.find("C:\\Users\\Public\\Documents") != std::string::npos,
                "C:\\Users\\Public must not be redacted");
    ASSERT_TRUE(redacted.find("001A2B3C4D5E6F70") == std::string::npos &&
                    redacted.find("Serial=0000****-REDACTED") != std::string::npos,
                "Serial= Apple UDID must be redacted");
    ASSERT_TRUE(redacted.find("0099AABBCCDDEEFF") == std::string::npos &&
                    redacted.find("41f2a9c088b1234567890abcdef1234567890abc") == std::string::npos &&
                    redacted.find("41f2****-REDACTED") != std::string::npos,
                "Standalone 25-char and 40-char Apple UDIDs must be redacted");

    // 6. Verify GitHub New Issue URL builder produces safe HTTPS GitHub URL with encoded summary
    std::string gh_url = BuildGitHubNewIssueUrl(
        "joey971018yt",
        "TJCap-Vcam",
        "3.0.0",
        DiagCode::E301_IosNotTrustedOrLocked,
        "User C:\\Users\\Alice\\Desktop Serial=00008130-0011223344556677");
    ASSERT_TRUE(
        gh_url.rfind("https://github.com/joey971018yt/TJCap-Vcam/issues/new?title=", 0) == 0,
        "BuildGitHubNewIssueUrl prefix mismatch");
    ASSERT_TRUE(gh_url.find("TJCAP-E301") != std::string::npos &&
                    gh_url.find("Alice") == std::string::npos &&
                    gh_url.find("0011223344556677") == std::string::npos,
                "BuildGitHubNewIssueUrl must include error code and redact sensitive summary fields");

    return true;
}

bool TestLanguageSettingsAndEnglishLocalization() {
    // 1. Config value serialization & case-insensitive parsing
    ASSERT_TRUE(std::string(LanguagePrefToConfigValue(AppLanguagePref::Auto)) == "auto",
                "Auto config value mismatch");
    ASSERT_TRUE(std::string(LanguagePrefToConfigValue(AppLanguagePref::ZhTW)) == "zh-TW",
                "ZhTW config value mismatch");
    ASSERT_TRUE(std::string(LanguagePrefToConfigValue(AppLanguagePref::EnUS)) == "en-US",
                "EnUS config value mismatch");

    ASSERT_TRUE(ParseLanguagePrefValue("en-US") == AppLanguagePref::EnUS, "Parse en-US failed");
    ASSERT_TRUE(ParseLanguagePrefValue("English") == AppLanguagePref::EnUS, "Parse English failed");
    ASSERT_TRUE(ParseLanguagePrefValue("zh-TW") == AppLanguagePref::ZhTW, "Parse zh-TW failed");
    ASSERT_TRUE(ParseLanguagePrefValue("zh_Hant") == AppLanguagePref::Auto ||
                    ParseLanguagePrefValue("zh-Hant") == AppLanguagePref::ZhTW,
                "Parse zh-Hant failed");
    ASSERT_TRUE(ParseLanguagePrefValue("auto") == AppLanguagePref::Auto, "Parse auto failed");
    ASSERT_TRUE(ParseLanguagePrefValue("") == AppLanguagePref::Auto, "Empty string must fall back to Auto");

    // 2. Effective language resolution against Windows UI LANGIDs
    // 0x0404 = zh-TW, 0x0804 = zh-CN, 0x0409 = en-US, 0x0411 = ja-JP
    ASSERT_TRUE(ResolveEffectiveLanguage(AppLanguagePref::Auto, 0x0404U) == AppLanguage::ZhTW,
                "Auto + zh-TW LANGID must resolve to ZhTW");
    ASSERT_TRUE(ResolveEffectiveLanguage(AppLanguagePref::Auto, 0x0409U) == AppLanguage::EnUS,
                "Auto + en-US LANGID must resolve to EnUS");
    ASSERT_TRUE(ResolveEffectiveLanguage(AppLanguagePref::Auto, 0x0411U) == AppLanguage::EnUS,
                "Auto + non-Chinese LANGID must resolve to EnUS");
    ASSERT_TRUE(ResolveEffectiveLanguage(AppLanguagePref::EnUS, 0x0404U) == AppLanguage::EnUS,
                "Explicit EnUS preference must override zh-TW OS locale");
    ASSERT_TRUE(ResolveEffectiveLanguage(AppLanguagePref::ZhTW, 0x0409U) == AppLanguage::ZhTW,
                "Explicit ZhTW preference must override en-US OS locale");

    // 3. Bilingual text selector helpers
    ASSERT_TRUE(std::wstring(LText(AppLanguage::ZhTW, L"設定", L"Settings")) == L"設定",
                "LText ZhTW mismatch");
    ASSERT_TRUE(std::wstring(LText(AppLanguage::EnUS, L"設定", L"Settings")) == L"Settings",
                "LText EnUS mismatch");
    ASSERT_TRUE(std::string(LTextUtf8(AppLanguage::EnUS, "中文", "English")) == "English",
                "LTextUtf8 EnUS mismatch");

    // 4. Verify all 27 diagnostic specs exist in English and differ from ZhTW
    const DiagCode kAllCodes[] = {
        DiagCode::E101_MissingCoreFiles,
        DiagCode::E102_MissingAppleService,
        DiagCode::E103_MissingMediaFoundation,
        DiagCode::E104_DshowNotRegistered,
        DiagCode::E105_AdbDaemonStartFailed,
        DiagCode::E201_ZadigDriverConflict,
        DiagCode::E202_UpperFilterMissing,
        DiagCode::E203_UsbOpenAccessDenied,
        DiagCode::E204_UsbInterfaceBusy,
        DiagCode::E205_UsbDriverBlockedOrCodeError,
        DiagCode::E206_AndroidUsbDebugMissing,
        DiagCode::E207_AdbVersionConflict,
        DiagCode::E208_AdbTunnelForwardFailed,
        DiagCode::E209_AndroidDeviceOffline,
        DiagCode::E301_IosNotTrustedOrLocked,
        DiagCode::E302_SetConfigFailed,
        DiagCode::E303_HandshakeNoFrames,
        DiagCode::E304_UsbTransferIoDrop,
        DiagCode::E305_AndroidUsbDebugUnauthorized,
        DiagCode::E306_AndroidAgentStartFailed,
        DiagCode::E401_DecoderInitFailed,
        DiagCode::E402_GpuFallbackToSoftware,
        DiagCode::E403_HighDecodeLatency,
        DiagCode::E501_AudioEndpointLost,
        DiagCode::E502_SharedMemInitFailed,
        DiagCode::E503_HostUnexpectedExit,
        DiagCode::E504_DeviceAudioUnsupported,
    };
    for (DiagCode dc : kAllCodes) {
        const auto& sp_zh = LookupDiagSpec(dc, AppLanguage::ZhTW);
        const auto& sp_en = LookupDiagSpec(dc, AppLanguage::EnUS);
        ASSERT_TRUE(sp_en.code == dc && std::strcmp(sp_en.code_str, sp_zh.code_str) == 0,
                    "English DiagCodeSpec code_str mismatch");
        ASSERT_TRUE(std::strlen(sp_en.title_utf8) > 8 && std::strlen(sp_en.cause_utf8) > 12 &&
                        std::strlen(sp_en.fix_steps_utf8) > 12,
                    "English DiagCodeSpec text too short");
        ASSERT_TRUE(std::strcmp(sp_en.title_utf8, sp_zh.title_utf8) != 0,
                    "English DiagCodeSpec title must be translated into English");
    }

    // 5. English exit code & GitHub Issue URL
    std::string exit_en = DescribeProcessExitCode(0xC0000135U, AppLanguage::EnUS);
    ASSERT_TRUE(exit_en.find("missing required system DLL") != std::string::npos,
                "English exit code description mismatch");
    std::string issue_en = BuildGitHubNewIssueUrl(
        "joey971018yt",
        "TJCap-Vcam",
        "3.0.0",
        DiagCode::E201_ZadigDriverConflict,
        "Conflict",
        AppLanguage::EnUS);
    ASSERT_TRUE(issue_en.find("Bug%20Report") != std::string::npos &&
                    issue_en.find("TJCAP-E201") != std::string::npos,
                "English GitHub Issue URL must use English title & error code");

    return true;
}

bool TestUsbDeviceFilterSafetyRules() {
    // 1. Strict Apple iOS normal-mode PID range (0x1290..0x12AF)
    ASSERT_TRUE(IsAppleIosProductId(0x12A8), "iPhone normal PID 0x12A8 must be accepted");
    ASSERT_TRUE(IsAppleIosProductId(0x12AB), "iPad normal PID 0x12AB must be accepted");
    ASSERT_TRUE(IsAppleIosProductId(0x1290) && IsAppleIosProductId(0x12AF),
                "Boundary iOS PIDs 0x1290 and 0x12AF must be accepted");
    ASSERT_TRUE(!IsAppleIosProductId(0x1227), "DFU mode PID 0x1227 must be rejected");
    ASSERT_TRUE(!IsAppleIosProductId(0x1281), "Recovery mode PID 0x1281 must be rejected");
    ASSERT_TRUE(!IsAppleIosProductId(0x1209), "Classic iPod PID 0x1209 must be rejected");
    ASSERT_TRUE(!IsAppleIosProductId(0x12B0), "Out-of-range PID 0x12B0 must be rejected");

    // 2. Strict parent USB device Hardware ID matcher (must reject child &MI_ interfaces and DFU/Recovery)
    ASSERT_TRUE(IsAppleIosParentHardwareId("USB\\VID_05AC&PID_12A8&REV_1502"),
                "Standard iPhone composite parent HWID must match");
    ASSERT_TRUE(IsAppleIosParentHardwareId("usb\\vid_05ac&pid_12ab"),
                "Lowercase iPad parent HWID must match");
    ASSERT_TRUE(!IsAppleIosParentHardwareId("USB\\VID_05AC&PID_12A8&REV_1502&MI_00"),
                "Composite child interface &MI_00 must NEVER match UpperFilters target");
    ASSERT_TRUE(!IsAppleIosParentHardwareId("USB\\VID_05AC&PID_1227&REV_0000"),
                "Apple DFU mode HWID must NEVER receive UpperFilters");
    ASSERT_TRUE(!IsAppleIosParentHardwareId("USB\\VID_05AC&PID_1281&REV_0000"),
                "Apple Recovery mode HWID must NEVER receive UpperFilters");
    ASSERT_TRUE(!IsAppleIosParentHardwareId("USB\\VID_046D&PID_12A8"),
                "Non-Apple VID must be rejected");

    // 3. Conflicting Zadig/standalone function driver detector (prevents kernel filter self-stacking)
    ASSERT_TRUE(IsConflictingUsbFunctionDriver("winusb"), "winusb must be flagged as conflicting");
    ASSERT_TRUE(IsConflictingUsbFunctionDriver("WinUSB"), "WinUSB case-insensitive check failed");
    ASSERT_TRUE(IsConflictingUsbFunctionDriver("libusbK"), "libusbK must be flagged as conflicting");
    ASSERT_TRUE(IsConflictingUsbFunctionDriver("libusb0"), "libusb0 as function driver must be flagged as conflicting");
    ASSERT_TRUE(!IsConflictingUsbFunctionDriver("usbccgp"), "Windows usbccgp parent driver must be allowed");
    ASSERT_TRUE(!IsConflictingUsbFunctionDriver("usbaapl64"), "Apple usbaapl64 driver must be allowed");
    ASSERT_TRUE(!IsConflictingUsbFunctionDriver(""), "Empty service name must not be flagged as conflicting");

    // 4. Live USB configuration descriptor parser (bypasses libusb0.dll stale filename descriptor cache)
    const std::vector<uint8_t> raw_cfg4 = {
        9, 0x02, 55, 0x00, 2, 4, 0, 0xC0, 250,              // Config #4 (wTotalLength=55, 2 interfaces)
        9, 0x04, 1, 0, 2, 0xFF, 0xFE, 0x02, 0,              // Interface #1: Apple USBMux (0xFF/0xFE/0x02)
        7, 0x05, 0x04, 0x02, 0x00, 0x02, 0,                 // EP OUT 0x04 Bulk (512B)
        7, 0x05, 0x85, 0x02, 0x00, 0x02, 0,                 // EP IN  0x85 Bulk (512B)
        9, 0x04, 2, 0, 2, 0xFF, 0xFD, 0x00, 0,              // Interface #2: 0xFD (must NOT be mistaken for 0x2A)
        7, 0x05, 0x06, 0x02, 0x00, 0x02, 0,
        7, 0x05, 0x87, 0x02, 0x00, 0x02, 0,
    };
    const std::vector<uint8_t> raw_cfg5 = {
        9, 0x02, 55, 0x00, 2, 5, 0, 0xC0, 250,              // Config #5 Valeria (wTotalLength=55, 2 interfaces)
        9, 0x04, 1, 0, 2, 0xFF, 0xFE, 0x02, 0,              // Interface #1: Coexisting USBMux (0xFF/0xFE/0x02)
        7, 0x05, 0x04, 0x02, 0x00, 0x02, 0,                 // EP OUT 0x04 Bulk (512B)
        7, 0x05, 0x85, 0x02, 0x00, 0x02, 0,                 // EP IN  0x85 Bulk (512B)
        9, 0x04, 2, 0, 2, 0xFF, 0x2A, 0xFF, 0,              // Interface #2: QuickTime Valeria AV (0xFF/0x2A)
        7, 0x05, 0x05, 0x02, 0x00, 0x02, 0,                 // EP OUT 0x05 Bulk (512B)
        7, 0x05, 0x86, 0x02, 0x00, 0x02, 0,                 // EP IN  0x86 Bulk (512B)
    };
    QtUsbConfigMatch live_m;
    ASSERT_TRUE(AccumulateRawUsbConfigDescriptor(raw_cfg4, live_m), "Failed parsing raw Config #4");
    ASSERT_TRUE(!live_m.found_qt && live_m.found_usbmux && live_m.usbmux_config_value == 4 &&
                    live_m.usbmux_interface_number == 1 && live_m.usbmux_in_ep == 0x85 && live_m.usbmux_out_ep == 0x04,
                "Config #4 USBMux metadata mismatch");
    ASSERT_TRUE(AccumulateRawUsbConfigDescriptor(raw_cfg5, live_m), "Failed parsing raw Config #5");
    ASSERT_TRUE(live_m.found_qt && live_m.qt_config_value == 5 && live_m.qt_interface_number == 2 &&
                    live_m.bulk_in_ep == 0x86 && live_m.bulk_out_ep == 0x05 &&
                    live_m.found_qt_usbmux && live_m.qt_usbmux_interface_number == 1 &&
                    live_m.qt_usbmux_in_ep == 0x85 && live_m.qt_usbmux_out_ep == 0x04,
                "Config #5 Valeria + coexisting USBMux metadata mismatch");

    return true;
}

bool TestStandaloneItunesFreePairingEngine() {
    // 1. XML Plist roundtrip + 4-byte Big-Endian lockdownd packet framing
    LockdownPlistDict inner;
    inner["ExtendedPairingErrors"] = LockdownPlistNode(true);
    inner["HostID"] = LockdownPlistNode("5D9462DF-AB7D-486E-823F-B5C19BF3BF80");

    LockdownPlistDict root;
    root["Label"] = LockdownPlistNode("TJCapForiOS & <Test>");
    root["Request"] = LockdownPlistNode("Pair");
    root["ProtocolVersion"] = LockdownPlistNode(2);
    root["RawBlob"] = LockdownPlistNode(std::vector<uint8_t>{0xDE, 0xAD, 0xBE, 0xEF, 0x42});
    root["PairingOptions"] = LockdownPlistNode(inner);

    std::vector<uint8_t> framed = FrameLockdownPacket(root);
    ASSERT_TRUE(framed.size() > 64, "Framed lockdownd plist too short");

    std::vector<uint8_t> stream_buf = framed;
    LockdownPlistDict parsed_root;
    std::string perr;
    ASSERT_TRUE(TryPopLockdownPacket(stream_buf, parsed_root, &perr) && stream_buf.empty(),
                ("TryPopLockdownPacket failed: " + perr).c_str());
    LockdownPlistNode pwrap(parsed_root);
    ASSERT_TRUE(pwrap.GetString("Label") == "TJCapForiOS & <Test>", "XML entity unescape mismatch");
    ASSERT_TRUE(pwrap.GetString("Request") == "Pair", "Plist Request string mismatch");
    ASSERT_TRUE(pwrap.Find("ProtocolVersion") && pwrap.Find("ProtocolVersion")->AsInt() == 2,
                "Plist integer roundtrip mismatch");
    ASSERT_TRUE(pwrap.GetData("RawBlob") == (std::vector<uint8_t>{0xDE, 0xAD, 0xBE, 0xEF, 0x42}),
                "Plist Base64 <data> roundtrip mismatch");
    ASSERT_TRUE(pwrap.Find("PairingOptions") &&
                    pwrap.Find("PairingOptions")->GetBool("ExtendedPairingErrors") == true,
                "Nested plist <dict> boolean mismatch");

    // 2. PEM RSA Public Key parsing & X.509v3 DER certificate generation
    RsaPublicKeyComponents synth_pub;
    synth_pub.modulus.assign(256, 0xABU);
    synth_pub.modulus[0] = 0xC3U;  // High bit set to verify unsigned INTEGER 0x00 padding in DER!
    synth_pub.exponent = {0x01U, 0x00U, 0x01U};  // 65537

    std::vector<uint8_t> pkcs1_der = EncodePkcs1RsaPublicKeyDer(synth_pub);
    std::vector<uint8_t> pub_pem = WrapDerAsPem(pkcs1_der, "RSA PUBLIC KEY");

    RsaPublicKeyComponents parsed_pub;
    ASSERT_TRUE(ParseRsaPublicKeyFromPem(pub_pem, parsed_pub, &perr),
                ("ParseRsaPublicKeyFromPem failed: " + perr).c_str());
    ASSERT_TRUE(parsed_pub.modulus == synth_pub.modulus && parsed_pub.exponent == synth_pub.exponent,
                "Parsed RSA modulus/exponent mismatch");

    std::vector<uint8_t> cert_der;
    bool sign_called = false;
    ASSERT_TRUE(
        BuildSignedIosX509CertificateDer(
            parsed_pub,
            false,
            true,
            true,
            {},
            [&](std::span<const uint8_t> tbs, std::vector<uint8_t>& out_sig) {
                sign_called = !tbs.empty() && tbs[0] == 0x30U;
                out_sig.assign(256, 0x5AU);
                return sign_called;
            },
            cert_der,
            &perr),
        ("BuildSignedIosX509CertificateDer failed: " + perr).c_str());
    ASSERT_TRUE(sign_called && cert_der.size() > 550 && cert_der[0] == 0x30U,
                "Generated X.509v3 DER certificate header/size invalid");

    // 2b. Verify 24-hex-character USB serial normalization to canonical Apple 8-16 hyphenated UDID
    ASSERT_TRUE(NormalizeUsbSerialToUdid("00008110001A2B3C4D5E6F70") == "00008110-001A2B3C4D5E6F70",
                "24-hex USB serial must normalize to 8-16 hyphenated UDID");
    ASSERT_TRUE(NormalizeUsbSerialToUdid("00008110-001A2B3C4D5E6F70") == "00008110-001A2B3C4D5E6F70",
                "Already hyphenated UDID must remain unchanged");
    ASSERT_TRUE(NormalizeUsbSerialToUdid("61b75e9f2e0c9f0c60e7221b6cec287820e7539b") ==
                    "61b75e9f2e0c9f0c60e7221b6cec287820e7539b",
                "Classic 40-hex iOS UDID must remain unchanged");

#ifdef _WIN32
    // On Windows (MSVC CI & MinGW), exercise real Windows CNG BCrypt 2048-bit RSA keygen + X.509 signing
    // AND real Windows Schannel TLS 1.2 mutual authentication (Client HostCertificate <-> Server DeviceCertificate)!
    {
        BCRYPT_ALG_HANDLE rsa_alg = nullptr;
        BCRYPT_KEY_HANDLE dev_key = nullptr;
        ASSERT_TRUE(BCryptOpenAlgorithmProvider(&rsa_alg, BCRYPT_RSA_ALGORITHM, nullptr, 0) == 0,
                    "BCryptOpenAlgorithmProvider(RSA) failed in test");
        ASSERT_TRUE(BCryptGenerateKeyPair(rsa_alg, &dev_key, 2048, 0) == 0 &&
                        BCryptFinalizeKeyPair(dev_key, 0) == 0,
                    "BCryptGenerateKeyPair(2048) failed in test");

        ULONG cb_full = 0;
        ASSERT_TRUE(BCryptExportKey(dev_key, nullptr, BCRYPT_RSAFULLPRIVATE_BLOB, nullptr, 0, &cb_full, 0) == 0 &&
                        cb_full > sizeof(BCRYPT_RSAKEY_BLOB),
                    "BCryptExportKey size failed in test");
        std::vector<uint8_t> dev_blob(cb_full);
        ASSERT_TRUE(BCryptExportKey(dev_key, nullptr, BCRYPT_RSAFULLPRIVATE_BLOB, dev_blob.data(), cb_full, &cb_full, 0) == 0,
                    "BCryptExportKey failed in test");
        BCryptDestroyKey(dev_key);
        BCryptCloseAlgorithmProvider(rsa_alg, 0);

        const auto* bhdr = reinterpret_cast<const BCRYPT_RSAKEY_BLOB*>(dev_blob.data());
        const uint8_t* bp = dev_blob.data() + sizeof(BCRYPT_RSAKEY_BLOB);
        RsaPublicKeyComponents real_dev_pub;
        real_dev_pub.exponent.assign(bp, bp + bhdr->cbPublicExp);
        bp += bhdr->cbPublicExp;
        real_dev_pub.modulus.assign(bp, bp + bhdr->cbModulus);

        std::vector<uint8_t> real_dev_pub_pem =
            WrapDerAsPem(EncodePkcs1RsaPublicKeyDer(real_dev_pub), "RSA PUBLIC KEY");

        IosPairRecord real_win_rec;
        std::string win_err;
        ASSERT_TRUE(
            GenerateIosPairRecordForDevice(
                real_dev_pub_pem,
                "B0911AB5-84F7-436F-936E-DEA460F6EA3A",
                "5D9462DF-AB7D-486E-823F-B5C19BF3BF80",
                real_win_rec,
                &win_err),
            ("Windows BCrypt GenerateIosPairRecordForDevice failed: " + win_err).c_str());
        ASSERT_TRUE(real_win_rec.IsValidForSession() && real_win_rec.HasHostPrivateKey() &&
                        !real_win_rec.root_private_key_pem.empty(),
                    "BCrypt generated PairRecord missing required PEM certificates/keys");

        // Build real Schannel TLS 1.2 Server credential using DeviceCertificate + dev_blob (BCRYPT_RSAFULLPRIVATE_BLOB)
        DWORD dev_cert_der_len = 0;
        CryptStringToBinaryA(
            reinterpret_cast<LPCSTR>(real_win_rec.device_certificate_pem.data()),
            static_cast<DWORD>(real_win_rec.device_certificate_pem.size()),
            CRYPT_STRING_BASE64HEADER,
            nullptr,
            &dev_cert_der_len,
            nullptr,
            nullptr);
        std::vector<uint8_t> dev_cert_der(dev_cert_der_len);
        ASSERT_TRUE(
            CryptStringToBinaryA(
                reinterpret_cast<LPCSTR>(real_win_rec.device_certificate_pem.data()),
                static_cast<DWORD>(real_win_rec.device_certificate_pem.size()),
                CRYPT_STRING_BASE64HEADER,
                dev_cert_der.data(),
                &dev_cert_der_len,
                nullptr,
                nullptr) != FALSE,
            "Failed to decode DeviceCertificate PEM in test");

        PCCERT_CONTEXT srv_cert = CertCreateCertificateContext(
            X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
            dev_cert_der.data(),
            dev_cert_der_len);
        ASSERT_TRUE(srv_cert != nullptr, "CertCreateCertificateContext(DeviceCertificate) failed");

        wchar_t srv_cname[64] = {0};
        std::swprintf(srv_cname, std::size(srv_cname), L"tjcap_srv_test_%lu", static_cast<unsigned long>(GetCurrentProcessId()));
        NCRYPT_PROV_HANDLE srv_prov = 0;
        NCRYPT_KEY_HANDLE srv_nkey = 0;
        ASSERT_TRUE(NCryptOpenStorageProvider(&srv_prov, MS_KEY_STORAGE_PROVIDER, 0) == ERROR_SUCCESS,
                    "NCryptOpenStorageProvider failed for server test");
        NCryptBuffer sname_buf{
            static_cast<ULONG>((std::wcslen(srv_cname) + 1U) * sizeof(wchar_t)),
            NCRYPTBUFFER_PKCS_KEY_NAME,
            srv_cname};
        NCryptBufferDesc sparam{NCRYPTBUFFER_VERSION, 1, &sname_buf};
        ASSERT_TRUE(
            NCryptImportKey(
                srv_prov,
                0,
                BCRYPT_RSAFULLPRIVATE_BLOB,
                &sparam,
                &srv_nkey,
                dev_blob.data(),
                static_cast<ULONG>(dev_blob.size()),
                NCRYPT_SILENT_FLAG | NCRYPT_OVERWRITE_KEY_FLAG) == ERROR_SUCCESS,
            "NCryptImportKey(BCRYPT_RSAFULLPRIVATE_BLOB) failed for server test");

        CRYPT_KEY_PROV_INFO skpi{};
        skpi.pwszContainerName = srv_cname;
        skpi.pwszProvName = const_cast<LPWSTR>(MS_KEY_STORAGE_PROVIDER);
        skpi.dwProvType = 0;
        skpi.dwKeySpec = AT_KEYEXCHANGE;
        ASSERT_TRUE(CertSetCertificateContextProperty(srv_cert, CERT_KEY_PROV_INFO_PROP_ID, 0, &skpi) != FALSE,
                    "CertSetCertificateContextProperty failed for server test");

        SCHANNEL_CRED srv_sc{};
        srv_sc.dwVersion = SCHANNEL_CRED_VERSION;
        srv_sc.cCreds = 1;
        srv_sc.paCred = &srv_cert;
        srv_sc.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
        srv_sc.dwFlags = SCH_CRED_NO_SYSTEM_MAPPER | SCH_USE_STRONG_CRYPTO;

        CredHandle srv_cred{};
        TimeStamp srv_exp{};
        ASSERT_TRUE(
            AcquireCredentialsHandleW(
                nullptr,
                const_cast<SEC_WCHAR*>(UNISP_NAME_W),
                SECPKG_CRED_INBOUND,
                nullptr,
                &srv_sc,
                nullptr,
                nullptr,
                &srv_cred,
                &srv_exp) == SEC_E_OK,
            "Server AcquireCredentialsHandleW failed");

        CtxtHandle srv_ctx{};
        bool srv_has_ctx = false;
        bool srv_handshake_done = false;
        bool srv_verified_client_cert = false;
        bool srv_got_stop_session = false;
        std::vector<uint8_t> srv_tls_in;
        std::vector<uint8_t> srv_plain_in;
        std::deque<std::vector<uint8_t>> tls_dev_to_host;
        uint16_t tls_mux_tx_seq = 0;
        uint16_t tls_mux_rx_seq = 0;
        uint32_t tls_dev_seq = 9000U;

        auto push_tls_mux_tcp = [&](uint16_t sport, uint16_t dport, uint32_t ack, uint8_t flags,
                                    const std::vector<uint8_t>& pl) {
            std::vector<uint8_t> pkt(16U + 20U + pl.size(), 0);
            uint32_t tot = static_cast<uint32_t>(pkt.size());
            pkt[3] = 6U;
            pkt[4] = static_cast<uint8_t>((tot >> 24) & 0xFFU);
            pkt[5] = static_cast<uint8_t>((tot >> 16) & 0xFFU);
            pkt[6] = static_cast<uint8_t>((tot >> 8) & 0xFFU);
            pkt[7] = static_cast<uint8_t>(tot & 0xFFU);
            pkt[8] = 0xFA; pkt[9] = 0xCE; pkt[10] = 0xFA; pkt[11] = 0xCE;
            pkt[12] = static_cast<uint8_t>((tls_mux_tx_seq >> 8) & 0xFFU);
            pkt[13] = static_cast<uint8_t>(tls_mux_tx_seq & 0xFFU);
            pkt[14] = static_cast<uint8_t>((tls_mux_rx_seq >> 8) & 0xFFU);
            pkt[15] = static_cast<uint8_t>(tls_mux_rx_seq & 0xFFU);
            ++tls_mux_tx_seq;

            uint8_t* th = pkt.data() + 16U;
            th[0] = static_cast<uint8_t>((sport >> 8) & 0xFFU);
            th[1] = static_cast<uint8_t>(sport & 0xFFU);
            th[2] = static_cast<uint8_t>((dport >> 8) & 0xFFU);
            th[3] = static_cast<uint8_t>(dport & 0xFFU);
            th[4] = static_cast<uint8_t>((tls_dev_seq >> 24) & 0xFFU);
            th[5] = static_cast<uint8_t>((tls_dev_seq >> 16) & 0xFFU);
            th[6] = static_cast<uint8_t>((tls_dev_seq >> 8) & 0xFFU);
            th[7] = static_cast<uint8_t>(tls_dev_seq & 0xFFU);
            th[8] = static_cast<uint8_t>((ack >> 24) & 0xFFU);
            th[9] = static_cast<uint8_t>((ack >> 16) & 0xFFU);
            th[10] = static_cast<uint8_t>((ack >> 8) & 0xFFU);
            th[11] = static_cast<uint8_t>(ack & 0xFFU);
            th[12] = (5U << 4);
            th[13] = flags;
            th[14] = 0x02; th[15] = 0x00;
            if (!pl.empty()) {
                std::memcpy(th + 20U, pl.data(), pl.size());
                tls_dev_seq += static_cast<uint32_t>(pl.size());
            }
            if ((flags & 0x02U) != 0) tls_dev_seq += 1U;
            tls_dev_to_host.push_back(std::move(pkt));
        };

        UsbmuxRawIoCallbacks tls_io;
        tls_io.bulk_write = [&](std::span<const uint8_t> pkt) -> bool {
            uint32_t proto = (static_cast<uint32_t>(pkt[0]) << 24) | (static_cast<uint32_t>(pkt[1]) << 16) |
                             (static_cast<uint32_t>(pkt[2]) << 8) | static_cast<uint32_t>(pkt[3]);
            if (proto == 0U) {
                std::vector<uint8_t> vp(20, 0);
                vp[7] = 20U; vp[11] = 2U;
                tls_dev_to_host.push_back(std::move(vp));
                return true;
            }
            if (proto == 2U) return true;
            if (proto == 6U && pkt.size() >= 36U) {
                tls_mux_rx_seq = static_cast<uint16_t>((static_cast<uint16_t>(pkt[12]) << 8) | pkt[13]);
                const uint8_t* th = pkt.data() + 16U;
                uint16_t hsport = static_cast<uint16_t>((static_cast<uint16_t>(th[0]) << 8) | th[1]);
                uint16_t hdport = static_cast<uint16_t>((static_cast<uint16_t>(th[2]) << 8) | th[3]);
                uint32_t hseq = (static_cast<uint32_t>(th[4]) << 24) | (static_cast<uint32_t>(th[5]) << 16) |
                                (static_cast<uint32_t>(th[6]) << 8) | static_cast<uint32_t>(th[7]);
                uint8_t flags = th[13];
                size_t pl_len = pkt.size() - 36U;
                if ((flags & 0x04U) != 0) return true;
                if ((flags & 0x02U) != 0) {
                    push_tls_mux_tcp(hdport, hsport, hseq + 1U, 0x12U, {});
                    return true;
                }
                if (pl_len > 0) {
                    if (flags != 0x10U) {
                        // Enforce Apple usbmux TH_ACK-only rule on TLS segments too!
                        push_tls_mux_tcp(hdport, hsport, hseq, 0x04U, {});
                        return true;
                    }
                    srv_tls_in.insert(srv_tls_in.end(), th + 20U, th + 20U + pl_len);
                    uint32_t ack_num = hseq + static_cast<uint32_t>(pl_len);

                    while (!srv_tls_in.empty()) {
                        if (!srv_handshake_done) {
                            SecBuffer in_b[2]{};
                            in_b[0].BufferType = SECBUFFER_TOKEN;
                            in_b[0].cbBuffer = static_cast<ULONG>(srv_tls_in.size());
                            in_b[0].pvBuffer = srv_tls_in.data();
                            in_b[1].BufferType = SECBUFFER_EMPTY;
                            SecBufferDesc in_d{SECBUFFER_VERSION, 2, in_b};

                            SecBuffer out_b{0, SECBUFFER_TOKEN, nullptr};
                            SecBufferDesc out_d{SECBUFFER_VERSION, 1, &out_b};
                            ULONG sattrs = 0;

                            SECURITY_STATUS ass = AcceptSecurityContext(
                                &srv_cred,
                                srv_has_ctx ? &srv_ctx : nullptr,
                                &in_d,
                                ASC_REQ_MUTUAL_AUTH | ASC_REQ_CONFIDENTIALITY | ASC_REQ_STREAM | ASC_REQ_ALLOCATE_MEMORY,
                                0,
                                srv_has_ctx ? nullptr : &srv_ctx,
                                &out_d,
                                &sattrs,
                                &srv_exp);
                            if (ass == SEC_E_INCOMPLETE_MESSAGE) {
                                if (out_b.pvBuffer) FreeContextBuffer(out_b.pvBuffer);
                                push_tls_mux_tcp(hdport, hsport, ack_num, 0x10U, {});
                                break;
                            }
                            srv_has_ctx = true;
                            size_t extra = (in_b[1].BufferType == SECBUFFER_EXTRA) ? in_b[1].cbBuffer : 0U;
                            size_t cons = (extra < srv_tls_in.size()) ? (srv_tls_in.size() - extra) : srv_tls_in.size();
                            srv_tls_in.erase(srv_tls_in.begin(), srv_tls_in.begin() + static_cast<ptrdiff_t>(cons));

                            std::vector<uint8_t> reply_tok;
                            if (out_b.pvBuffer) {
                                if (out_b.cbBuffer > 0) {
                                    const auto* p = static_cast<const uint8_t*>(out_b.pvBuffer);
                                    reply_tok.assign(p, p + out_b.cbBuffer);
                                }
                                FreeContextBuffer(out_b.pvBuffer);
                            }
                            push_tls_mux_tcp(hdport, hsport, ack_num, 0x10U, reply_tok);

                            if (ass == SEC_E_OK) {
                                srv_handshake_done = true;
                                PCCERT_CONTEXT peer_cert = nullptr;
                                if (QueryContextAttributesW(&srv_ctx, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &peer_cert) == SEC_E_OK &&
                                    peer_cert != nullptr) {
                                    srv_verified_client_cert = true;
                                    CertFreeCertificateContext(peer_cert);
                                }
                            } else if (ass != SEC_I_CONTINUE_NEEDED) {
                                break;
                            }
                        } else {
                            SecBuffer dec_b[4]{};
                            dec_b[0].BufferType = SECBUFFER_DATA;
                            dec_b[0].cbBuffer = static_cast<ULONG>(srv_tls_in.size());
                            dec_b[0].pvBuffer = srv_tls_in.data();
                            dec_b[1].BufferType = SECBUFFER_EMPTY;
                            dec_b[2].BufferType = SECBUFFER_EMPTY;
                            dec_b[3].BufferType = SECBUFFER_EMPTY;
                            SecBufferDesc dec_d{SECBUFFER_VERSION, 4, dec_b};

                            SECURITY_STATUS dss = DecryptMessage(&srv_ctx, &dec_d, 0, nullptr);
                            if (dss == SEC_E_INCOMPLETE_MESSAGE) {
                                break;
                            }
                            size_t extra = 0;
                            for (int bi = 0; bi < 4; ++bi) {
                                if (dec_b[bi].BufferType == SECBUFFER_DATA && dec_b[bi].cbBuffer > 0) {
                                    const auto* dp = static_cast<const uint8_t*>(dec_b[bi].pvBuffer);
                                    srv_plain_in.insert(srv_plain_in.end(), dp, dp + dec_b[bi].cbBuffer);
                                } else if (dec_b[bi].BufferType == SECBUFFER_EXTRA) {
                                    extra = dec_b[bi].cbBuffer;
                                }
                            }
                            size_t cons = (extra < srv_tls_in.size()) ? (srv_tls_in.size() - extra) : srv_tls_in.size();
                            srv_tls_in.erase(srv_tls_in.begin(), srv_tls_in.begin() + static_cast<ptrdiff_t>(cons));
                            push_tls_mux_tcp(hdport, hsport, ack_num, 0x10U, {});

                            LockdownPlistDict dec_plist;
                            while (TryPopLockdownPacket(srv_plain_in, dec_plist, nullptr)) {
                                LockdownPlistNode dn(dec_plist);
                                if (dn.GetString("Request") == "StopSession" &&
                                    dn.GetString("SessionID") == "SESSION-TLS-TEST") {
                                    srv_got_stop_session = true;
                                }
                            }
                            if (dss != SEC_E_OK) break;
                        }
                    }
                }
            }
            return true;
        };
        tls_io.bulk_read = [&](uint8_t* buf, size_t max_len, uint32_t) -> int {
            if (tls_dev_to_host.empty()) return 0;
            auto f = std::move(tls_dev_to_host.front());
            tls_dev_to_host.pop_front();
            size_t n = std::min(max_len, f.size());
            std::memcpy(buf, f.data(), n);
            return static_cast<int>(n);
        };

        {
            UsbmuxLockdownClient tls_mux_client(tls_io);
            std::string tls_test_err;
            ASSERT_TRUE(tls_mux_client.OpenTcpConnection(62078, nullptr, &tls_test_err),
                        ("TLS test OpenTcpConnection failed: " + tls_test_err).c_str());
            bool tls_ok = PerformLockdownSessionTlsHandshake(
                tls_mux_client,
                real_win_rec,
                "SESSION-TLS-TEST",
                nullptr,
                &tls_test_err);
            if (srv_has_ctx) DeleteSecurityContext(&srv_ctx);
            FreeCredentialsHandle(&srv_cred);
            CertFreeCertificateContext(srv_cert);
            NCryptDeleteKey(srv_nkey, 0);
            NCryptFreeObject(srv_prov);

            ASSERT_TRUE(tls_ok, ("PerformLockdownSessionTlsHandshake failed: " + tls_test_err).c_str());
            ASSERT_TRUE(srv_handshake_done && srv_verified_client_cert && srv_got_stop_session,
                        "Windows Schannel server must verify client HostCertificate and decrypt StopSession plist");
        }
    }
#endif

    // 3. Simulated iPhone/iPad usbmux v2 (0xFEEDFACE / 0xFACEFACE) + USB 2.0 512B fragmentation +
    //    strict TH_ACK (0x10) enforcement + concatenated mux frames + duplicate TCP retransmission!
    std::deque<std::vector<uint8_t>> dev_to_host_queue;
    uint16_t sim_mux_tx_seq = 0;
    uint16_t sim_mux_rx_seq = 0;
    uint32_t sim_dev_seq = 5000U;
    bool got_v2_setup = false;
    bool saw_illegal_tcp_push_flag = false;
    bool got_untrusted_buid_before_pair = false;
    bool current_buid_set = false;
    int get_pubkey_calls = 0;
    int pair_calls = 0;
    int start_session_calls = 0;
    std::vector<uint8_t> sim_rx_plist_buf;

    auto make_mux_v2_pkt = [&](uint32_t proto, const std::vector<uint8_t>& body, bool v1_framing = false) {
        size_t hdr_sz = v1_framing ? 8U : 16U;
        std::vector<uint8_t> p(hdr_sz + body.size(), 0);
        uint32_t tot = static_cast<uint32_t>(p.size());
        p[0] = static_cast<uint8_t>((proto >> 24) & 0xFFU);
        p[1] = static_cast<uint8_t>((proto >> 16) & 0xFFU);
        p[2] = static_cast<uint8_t>((proto >> 8) & 0xFFU);
        p[3] = static_cast<uint8_t>(proto & 0xFFU);
        p[4] = static_cast<uint8_t>((tot >> 24) & 0xFFU);
        p[5] = static_cast<uint8_t>((tot >> 16) & 0xFFU);
        p[6] = static_cast<uint8_t>((tot >> 8) & 0xFFU);
        p[7] = static_cast<uint8_t>(tot & 0xFFU);
        if (!v1_framing) {
            // Device-to-host magic is 0xFACEFACE in Apple USBMUX2!
            p[8] = 0xFA; p[9] = 0xCE; p[10] = 0xFA; p[11] = 0xCE;
            p[12] = static_cast<uint8_t>((sim_mux_tx_seq >> 8) & 0xFFU);
            p[13] = static_cast<uint8_t>(sim_mux_tx_seq & 0xFFU);
            p[14] = static_cast<uint8_t>((sim_mux_rx_seq >> 8) & 0xFFU);
            p[15] = static_cast<uint8_t>(sim_mux_rx_seq & 0xFFU);
            ++sim_mux_tx_seq;
        }
        std::memcpy(p.data() + hdr_sz, body.data(), body.size());
        return p;
    };

    auto make_sim_tcp_mux = [&](uint16_t sport, uint16_t dport, uint32_t seq_override, uint32_t ack,
                                uint8_t flags, const std::vector<uint8_t>& payload, bool advance_seq = true) {
        std::vector<uint8_t> body(20 + payload.size(), 0);
        body[0] = static_cast<uint8_t>((sport >> 8) & 0xFFU);
        body[1] = static_cast<uint8_t>(sport & 0xFFU);
        body[2] = static_cast<uint8_t>((dport >> 8) & 0xFFU);
        body[3] = static_cast<uint8_t>(dport & 0xFFU);
        body[4] = static_cast<uint8_t>((seq_override >> 24) & 0xFFU);
        body[5] = static_cast<uint8_t>((seq_override >> 16) & 0xFFU);
        body[6] = static_cast<uint8_t>((seq_override >> 8) & 0xFFU);
        body[7] = static_cast<uint8_t>(seq_override & 0xFFU);
        body[8] = static_cast<uint8_t>((ack >> 24) & 0xFFU);
        body[9] = static_cast<uint8_t>((ack >> 16) & 0xFFU);
        body[10] = static_cast<uint8_t>((ack >> 8) & 0xFFU);
        body[11] = static_cast<uint8_t>(ack & 0xFFU);
        body[12] = (5U << 4);
        body[13] = flags;
        body[14] = 0x02; body[15] = 0x00;  // Window
        if (!payload.empty()) {
            std::memcpy(body.data() + 20, payload.data(), payload.size());
            if (advance_seq) {
                sim_dev_seq += static_cast<uint32_t>(payload.size());
            }
        }
        if (advance_seq && (flags & 0x02U) != 0) {
            sim_dev_seq += 1U;
        }
        return make_mux_v2_pkt(6U, body, false);
    };

    auto push_sim_tcp = [&](uint16_t sport, uint16_t dport, uint32_t ack, uint8_t flags,
                            const std::vector<uint8_t>& payload) {
        dev_to_host_queue.push_back(make_sim_tcp_mux(sport, dport, sim_dev_seq, ack, flags, payload, true));
    };

    UsbmuxRawIoCallbacks mock_io;
    mock_io.bulk_write = [&](std::span<const uint8_t> pkt) -> bool {
        if (pkt.size() < 8U) return false;
        uint32_t proto = (static_cast<uint32_t>(pkt[0]) << 24) |
                         (static_cast<uint32_t>(pkt[1]) << 16) |
                         (static_cast<uint32_t>(pkt[2]) << 8) |
                         static_cast<uint32_t>(pkt[3]);
        if (proto == 0U) {
            std::vector<uint8_t> vh(12, 0);
            vh[3] = 2U;  // major = 2
            dev_to_host_queue.push_back(make_mux_v2_pkt(0U, vh, true));
            return true;
        }
        if (pkt.size() < 16U) return false;
        sim_mux_rx_seq = static_cast<uint16_t>((static_cast<uint16_t>(pkt[12]) << 8) | pkt[13]);
        if (proto == 2U) {
            got_v2_setup = (pkt.size() == 17U && pkt[16] == 0x07U);
            return true;
        }
        if (proto == 6U && pkt.size() >= 36U) {
            const uint8_t* th = pkt.data() + 16;
            uint16_t host_sport = static_cast<uint16_t>((static_cast<uint16_t>(th[0]) << 8) | th[1]);
            uint16_t host_dport = static_cast<uint16_t>((static_cast<uint16_t>(th[2]) << 8) | th[3]);
            uint32_t host_seq = (static_cast<uint32_t>(th[4]) << 24) |
                                (static_cast<uint32_t>(th[5]) << 16) |
                                (static_cast<uint32_t>(th[6]) << 8) |
                                static_cast<uint32_t>(th[7]);
            uint8_t flags = th[13];
            const uint8_t* pl = th + 20;
            size_t pl_len = pkt.size() - 36U;

            if ((flags & 0x04U) != 0) {
                sim_rx_plist_buf.clear();
                return true;
            }
            if ((flags & 0x02U) != 0) {
                sim_rx_plist_buf.clear();
                push_sim_tcp(host_dport, host_sport, host_seq + 1U, 0x12U /* SYN|ACK */, {});
                return true;
            }
            if (pl_len > 0) {
                // REGRESSION GUARD FOR message.txt BUG:
                // Real iOS/iPadOS usbmuxd immediately tears down (TH_RST) any connected TCP segment
                // whose flags != TH_ACK (0x10) (e.g. TH_ACK | TH_PUSH = 0x18)!
                if (flags != 0x10U) {
                    saw_illegal_tcp_push_flag = true;
                    push_sim_tcp(host_dport, host_sport, host_seq, 0x04U /* TH_RST */, {});
                    return true;
                }

                sim_rx_plist_buf.insert(sim_rx_plist_buf.end(), pl, pl + pl_len);
                uint32_t ack_num = host_seq + static_cast<uint32_t>(pl_len);
                LockdownPlistDict req_dict;
                while (TryPopLockdownPacket(sim_rx_plist_buf, req_dict, nullptr)) {
                    LockdownPlistNode rnode(req_dict);
                    std::string req_type = rnode.GetString("Request");
                    LockdownPlistDict reply;
                    reply["Request"] = LockdownPlistNode(req_type);
                    if (req_type == "QueryType") {
                        reply["Type"] = LockdownPlistNode("com.apple.mobile.lockdown");
                    } else if (req_type == "GetValue") {
                        std::string k = rnode.GetString("Key");
                        if (k == "ProductVersion") {
                            reply["Value"] = LockdownPlistNode("18.2");
                        } else if (k == "DevicePublicKey") {
                            if (++get_pubkey_calls == 1) {
                                reply["Error"] = LockdownPlistNode("PasswordProtected");
                            } else {
                                reply["Value"] = LockdownPlistNode(pub_pem);
                            }
                        } else if (k == "WiFiAddress") {
                            reply["Value"] = LockdownPlistNode("aa:bb:cc:dd:ee:ff");
                        }
                    } else if (req_type == "SetValue") {
                        if (rnode.GetString("Key") == "UntrustedHostBUID") {
                            current_buid_set = !rnode.GetString("Value").empty();
                        }
                    } else if (req_type == "Pair") {
                        if (current_buid_set) {
                            got_untrusted_buid_before_pair = true;
                        }
                        if (++pair_calls == 1) {
                            reply["Error"] = LockdownPlistNode("PairingDialogResponsePending");
                        } else {
                            reply["EscrowBag"] = LockdownPlistNode(std::vector<uint8_t>{0x01, 0x02, 0x03});
                        }
                    } else if (req_type == "StartSession") {
                        reply["SessionID"] = LockdownPlistNode("SESSION-OK-1234");
                        reply["EnableSessionSSL"] = LockdownPlistNode(true);
                        ++start_session_calls;
                    }

                    std::vector<uint8_t> framed_reply = FrameLockdownPacket(reply);
                    if (req_type == "GetValue" && rnode.GetString("Key") == "DevicePublicKey" &&
                        get_pubkey_calls >= 2) {
                        // Simulate USB 2.0 High-Speed (wMaxPacketSize = 512) multi-chunk Bulk IN splits (< 16384B)!
                        std::vector<uint8_t> full_mux =
                            make_sim_tcp_mux(host_dport, host_sport, sim_dev_seq, ack_num, 0x10U, framed_reply, true);
                        for (size_t off = 0; off < full_mux.size(); off += 512U) {
                            size_t clen = std::min<size_t>(512U, full_mux.size() - off);
                            dev_to_host_queue.emplace_back(full_mux.begin() + static_cast<ptrdiff_t>(off),
                                                           full_mux.begin() + static_cast<ptrdiff_t>(off + clen));
                        }
                    } else if (req_type == "QueryType" && framed_reply.size() > 4U) {
                        // Simulate TWO concatenated mux packets in a single Bulk IN transfer
                        // (4-byte length TCP segment + XML body TCP segment) PLUS a duplicate TCP retransmission!
                        uint32_t first_seq = sim_dev_seq;
                        std::vector<uint8_t> hdr4(framed_reply.begin(), framed_reply.begin() + 4);
                        std::vector<uint8_t> xml_rest(framed_reply.begin() + 4, framed_reply.end());
                        std::vector<uint8_t> mux1 =
                            make_sim_tcp_mux(host_dport, host_sport, sim_dev_seq, ack_num, 0x10U, hdr4, true);
                        std::vector<uint8_t> mux1_dup =
                            make_sim_tcp_mux(host_dport, host_sport, first_seq, ack_num, 0x10U, hdr4, false);
                        std::vector<uint8_t> mux2 =
                            make_sim_tcp_mux(host_dport, host_sport, sim_dev_seq, ack_num, 0x10U, xml_rest, true);

                        std::vector<uint8_t> coalesced;
                        coalesced.insert(coalesced.end(), mux1.begin(), mux1.end());
                        coalesced.insert(coalesced.end(), mux1_dup.begin(), mux1_dup.end());
                        coalesced.insert(coalesced.end(), mux2.begin(), mux2.end());
                        dev_to_host_queue.push_back(std::move(coalesced));
                    } else {
                        push_sim_tcp(host_dport, host_sport, ack_num, 0x10U, framed_reply);
                    }
                }
            }
        }
        return true;
    };

    mock_io.bulk_read = [&](uint8_t* buf, size_t max_len, uint32_t /*timeout_ms*/) -> int {
        if (dev_to_host_queue.empty()) return 0;
        auto front = std::move(dev_to_host_queue.front());
        dev_to_host_queue.pop_front();
        size_t n = std::min(max_len, front.size());
        std::memcpy(buf, front.data(), n);
        return static_cast<int>(n);
    };

    // Pass 24-hex unhyphenated USB serial to verify end-to-end canonical UDID caching!
    std::string raw_usb_serial = "00008130ABCDEF0123456789";
    DeleteCachedPairRecordForUdid(raw_usb_serial);

    UsbmuxLockdownClient mux_client(mock_io);
    std::string mux_err;
    ASSERT_TRUE(mux_client.InitializeMuxVersion(nullptr, &mux_err),
                ("InitializeMuxVersion failed: " + mux_err).c_str());
    ASSERT_TRUE(mux_client.NegotiatedMuxVersion() == 2U && got_v2_setup,
                "Expected usbmux v2 negotiation and 0x07 setup packet");

    auto synth_cert_gen = [](std::span<const uint8_t> dev_pem,
                             std::string_view buid,
                             std::string_view hid,
                             IosPairRecord& out_rec,
                             std::string* err) -> bool {
        RsaPublicKeyComponents dpub;
        if (!ParseRsaPublicKeyFromPem(dev_pem, dpub, err)) return false;
        std::vector<uint8_t> cder;
        if (!BuildSignedIosX509CertificateDer(
                dpub, false, true, true, {},
                [](std::span<const uint8_t>, std::vector<uint8_t>& sig) {
                    sig.assign(256, 0x33U);
                    return true;
                },
                cder, err)) {
            return false;
        }
        auto pem = WrapDerAsPem(cder, "CERTIFICATE");
        auto dummy_priv = WrapDerAsPem(std::vector<uint8_t>{0x30, 0x02, 0x02, 0x00}, "PRIVATE KEY");
        out_rec.system_buid = std::string(buid);
        out_rec.host_id = std::string(hid);
        out_rec.root_certificate_pem = pem;
        out_rec.root_private_key_pem = dummy_priv;
        out_rec.host_certificate_pem = pem;
        out_rec.host_private_key_pem = dummy_priv;
        out_rec.device_certificate_pem = pem;
        return true;
    };

    std::vector<std::string> pair_logs;
    StandalonePairOutcome outcome = RunLockdownTrustHandshake(
        mux_client,
        raw_usb_serial,
        nullptr,
        [&](std::string_view m) { pair_logs.emplace_back(m); },
        &mux_err,
        synth_cert_gen);

    ASSERT_TRUE(!saw_illegal_tcp_push_flag,
                "UsbmuxLockdownClient MUST send TH_ACK (0x10) only without TH_PUSH (0x08)");
    ASSERT_TRUE(outcome == StandalonePairOutcome::PairedAndVerified,
                ("RunLockdownTrustHandshake failed: " + mux_err).c_str());
    ASSERT_TRUE(got_untrusted_buid_before_pair && get_pubkey_calls == 2 && pair_calls == 2 &&
                    start_session_calls == 1,
                "Expected UntrustedHostBUID + unlock retry + Trust prompt retry + StartSession verification");
    ASSERT_TRUE(LoadCachedPairRecordForUdid("00008130-ABCDEF0123456789").has_value(),
                "PairRecord should be persisted under canonical hyphenated UDID");

    // Second run on the same UDID must hit the fast-path StartSession (+ TLS callback) without calling Pair again!
    int prev_pair_calls = pair_calls;
    bool fast_tls_invoked = false;
    StandalonePairOutcome fast_outcome = RunLockdownTrustHandshake(
        mux_client,
        raw_usb_serial,
        nullptr,
        nullptr,
        &mux_err,
        synth_cert_gen,
        [&](UsbmuxLockdownClient&, const IosPairRecord&, std::string_view sid, const std::atomic<bool>*, std::string*) {
            fast_tls_invoked = (sid == "SESSION-OK-1234");
            return fast_tls_invoked;
        });
    ASSERT_TRUE(fast_outcome == StandalonePairOutcome::PairedAndVerified &&
                    fast_tls_invoked && pair_calls == prev_pair_calls,
                "Cached PairRecord must verify via fast-path StartSession + TLS without re-prompting Trust");

    // Third run: simulate device revoking trust during TLS handshake (LOCKDOWN_E_SSL_ERROR) -> must delete stale
    // record, re-pair automatically, and succeed!
    int tls_attempt_idx = 0;
    StandalonePairOutcome recovery_outcome = RunLockdownTrustHandshake(
        mux_client,
        raw_usb_serial,
        nullptr,
        nullptr,
        &mux_err,
        synth_cert_gen,
        [&](UsbmuxLockdownClient&, const IosPairRecord&, std::string_view, const std::atomic<bool>*, std::string* err) {
            if (++tls_attempt_idx == 1) {
                if (err) *err = "simulated revoked cert";
                return false;
            }
            return true;
        });
    ASSERT_TRUE(recovery_outcome == StandalonePairOutcome::PairedAndVerified &&
                    tls_attempt_idx == 2 && pair_calls == prev_pair_calls + 1,
                "Rejected cached TLS session must auto-delete stale PairRecord and complete fresh Pair");

    DeleteCachedPairRecordForUdid(raw_usb_serial);

    // 4. Verify 36-char HostID/SystemBUID UUID redaction while preserving DirectShow CLSID
    std::string uuid_sample =
        "HostID=5D9462DF-AB7D-486E-823F-B5C19BF3BF80 CLSID=8E74A2B1-5C19-4D83-9A41-2F6C8D90E101";
    std::string uuid_redacted = RedactSensitiveReportText(uuid_sample);
    ASSERT_TRUE(uuid_redacted.find("AB7D-486E") == std::string::npos &&
                    uuid_redacted.find("5D94****-UUID-REDACTED") != std::string::npos,
                "HostID/SystemBUID 36-char UUID must be redacted");
    ASSERT_TRUE(uuid_redacted.find("8E74A2B1-5C19-4D83-9A41-2F6C8D90E101") != std::string::npos,
                "Public DirectShow CLSID must not be redacted");

    return true;
}

bool TestAndroidProtocolAdbAoaAndSafety() {
#ifdef TJCAP_USE_RUST_CORE
    ASSERT_TRUE(tjcap_rs_core_abi_version() == 5U, "Rust tjcap_core ABI version mismatch");
    {
        const uint8_t sps_sample[] = {0x00, 0x00, 0x00, 0x01, 0x67, 0x64, 0x00, 0x33};
        const uint8_t idr_sample[] = {0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, 0x21};
        ASSERT_TRUE(tjcap_rs_contains_h264_sps_nalu(sps_sample, sizeof(sps_sample)) == 1U,
                    "Rust SPS NALU scanner failed to detect 4-byte start-code SPS");
        ASSERT_TRUE(tjcap_rs_contains_h264_sps_nalu(idr_sample, sizeof(idr_sample)) == 0U,
                    "Rust SPS NALU scanner falsely flagged IDR as SPS");
        auto sps_1080p = HexToBytes("67640028 ACD94078 0227E5C0 44000003 00040000 0300F03C 60C658");
        uint32_t rw = 0, rh = 0;
        ASSERT_TRUE(tjcap_rs_cm_parse_h264_sps_dimensions(sps_1080p.data(), sps_1080p.size(), &rw, &rh) == 1U &&
                        rw == 1920U && rh == 1080U,
                    "Rust CoreMedia H.264 SPS parser must decode 1920x1080");
        const char* v_cur = "3.1.1";
        const char* v_rem = "v3.2.2";
        ASSERT_TRUE(tjcap_rs_upd_is_remote_newer(
                        reinterpret_cast<const uint8_t*>(v_cur), 5U,
                        reinterpret_cast<const uint8_t*>(v_rem), 6U) == 1U,
                    "Rust SemVer comparator must detect v3.2.2 > 3.1.1");
        const char* diag_tok = "TJCAP-E301";
        ASSERT_TRUE(tjcap_rs_diag_parse_code_token(reinterpret_cast<const uint8_t*>(diag_tok), 10U) == 301U,
                    "Rust DiagCode parser must decode TJCAP-E301 -> 301");
        TjCapRsLetterboxRect lr{};
        tjcap_rs_img_compute_aspect_fit_rect(1920U, 1080U, 1000U, 1000U, &lr);
        ASSERT_TRUE(lr.width == 1000U && lr.height == 563U && lr.x == 0U && lr.y == 218U,
                    "Rust ComputeAspectFitRect mismatch");
        uint32_t aw = 0, ah = 0;
        tjcap_rs_ipc_align_adaptive_dimensions(2622U, 1206U, &aw, &ah);
        ASSERT_TRUE(aw == 2624U && ah == 1206U, "Rust AlignAdaptiveDimensions mismatch");
        ASSERT_TRUE(tjcap_rs_ipc_classify_frame_time_sample(34000U, 16667U, 1800U, 2600U, 0U, 0U) ==
                        static_cast<uint8_t>(FrameDropCause::UsbJitter),
                    "Rust ClassifyFrameTimeSample must identify USB jitter");
    }
#endif
    // 1. Scrcpy v5.0.1 fragmented video wire parser + SPS/PPS prepending + dynamic session meta
    {
        std::string got_dev_name;
        std::vector<AndroidEncodedVideoPacket> out_pkts;
        ScrcpyVideoStreamParser parser(
            true,
            [&](const std::string& name) { got_dev_name = name; },
            [&](const AndroidEncodedVideoPacket& pkt) { out_pkts.push_back(pkt); });

        std::vector<uint8_t> stream = BuildScrcpyVideoWireHeader("Samsung SM-S9280", true, kScrcpyCodecIdH264);
        auto meta1 = BuildScrcpySessionMetaRecord(3120, 1440, false);
        stream.insert(stream.end(), meta1.begin(), meta1.end());

        const std::vector<uint8_t> sps_pps = {
            0x00, 0x00, 0x00, 0x01, 0x67, 0x64, 0x00, 0x33,
            0x00, 0x00, 0x00, 0x01, 0x68, 0xEE, 0x3C, 0x80};
        auto cfg_pkt = BuildScrcpyFramePacket(sps_pps, 0, true, false);
        stream.insert(stream.end(), cfg_pkt.begin(), cfg_pkt.end());

        const std::vector<uint8_t> idr_nalu = {0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x84, 0x21, 0xAA};
        auto idr_pkt = BuildScrcpyFramePacket(idr_nalu, 16667ULL, false, true);
        stream.insert(stream.end(), idr_pkt.begin(), idr_pkt.end());

        const std::vector<uint8_t> p_nalu = {0x00, 0x00, 0x00, 0x01, 0x41, 0x9A, 0x12, 0x34};
        auto p_pkt = BuildScrcpyFramePacket(p_nalu, 33333ULL, false, false);
        stream.insert(stream.end(), p_pkt.begin(), p_pkt.end());

        auto meta2 = BuildScrcpySessionMetaRecord(1440, 3120, false);
        stream.insert(stream.end(), meta2.begin(), meta2.end());
        auto p_pkt2 = BuildScrcpyFramePacket(p_nalu, 50000ULL, false, false);
        stream.insert(stream.end(), p_pkt2.begin(), p_pkt2.end());

        for (size_t i = 0; i < stream.size(); i += 3) {
            size_t n = std::min<size_t>(3, stream.size() - i);
            std::string err;
            ASSERT_TRUE(parser.FeedBytes(std::span<const uint8_t>(stream.data() + i, n), &err) && err.empty(),
                        ("Scrcpy video parser failed: " + err).c_str());
        }
        ASSERT_TRUE(got_dev_name == "Samsung SM-S9280" && out_pkts.size() == 3U,
                    "Scrcpy device name or packet count mismatch");
        ASSERT_TRUE(out_pkts[0].is_keyframe && out_pkts[0].width == 3120U && out_pkts[0].height == 1440U &&
                        out_pkts[0].pts_ns == 16667000ULL &&
                        out_pkts[0].annexb_data.size() == sps_pps.size() + idr_nalu.size(),
                    "Scrcpy keyframe SPS/PPS prepending mismatch");
        ASSERT_TRUE(!out_pkts[1].is_keyframe && out_pkts[1].annexb_data == p_nalu,
                    "Scrcpy P-frame payload mismatch");
        ASSERT_TRUE(out_pkts[2].width == 1440U && out_pkts[2].height == 3120U,
                    "Scrcpy dynamic orientation session meta mismatch");
    }

    // 2. Scrcpy RAW PCM audio parser & Android < 11 graceful disable
    {
        std::vector<AndroidPcmAudioPacket> audio_out;
        bool disabled_called = false;
        ScrcpyAudioStreamParser aparser(
            [&](bool) { disabled_called = true; },
            [&](const AndroidPcmAudioPacket& pkt) { audio_out.push_back(pkt); });

        std::vector<uint8_t> wire = {0x00, 0x72, 0x61, 0x77};
        std::vector<uint8_t> pcm_bytes(800 * 4, 0x5A);
        auto apkt = BuildScrcpyFramePacket(pcm_bytes, 20000ULL, false, true);
        wire.insert(wire.end(), apkt.begin(), apkt.end());
        std::string err;
        ASSERT_TRUE(aparser.FeedBytes(wire, &err) && !disabled_called && audio_out.size() == 1U &&
                        audio_out[0].pcm_s16le.size() == pcm_bytes.size(),
                    "Scrcpy RAW PCM audio parsing failed");

        aparser.Reset();
        const uint8_t disable_hdr[4] = {0x00, 0x00, 0x00, 0x00};
        ASSERT_TRUE(aparser.FeedBytes(disable_hdr, &err) && disabled_called && aparser.IsDisabledByDevice(),
                    "Scrcpy audio disable header handling failed");
    }

    // 3. TJCap Companion APK + USB AOA ('JCAO') multiplexed AV wire parser
    {
        auto ctrl = BuildTJCapAoaControlFrame(kAoaCmdStartStream, 120, 2560, 24000000, true, true);
        ASSERT_TRUE(ctrl.size() == kTJCapAoaCtrlFrameBytes &&
                        ctrl[0] == 'J' && ctrl[1] == 'C' && ctrl[2] == 'A' && ctrl[3] == 'O',
                    "AOA control frame magic/size invalid");

        std::string hello_model;
        int hello_sdk = 0;
        std::vector<AndroidEncodedVideoPacket> vpkts;
        std::vector<AndroidPcmAudioPacket> apkts;
        TJCapAoaStreamParser aoa_parser(
            [&](const std::string& m, int sdk, uint32_t w, uint32_t h) {
                hello_model = m;
                hello_sdk = sdk;
                if (w != 2400U || h != 1080U) hello_sdk = -1;
            },
            [&](const AndroidEncodedVideoPacket& vp) { vpkts.push_back(vp); },
            [&](const AndroidPcmAudioPacket& ap) { apkts.push_back(ap); });

        std::vector<uint8_t> bulk_stream;
        std::vector<uint8_t> hello_body(76, 0);
        const char* mstr = "ASUS ROG Phone 9";
        std::memcpy(hello_body.data(), mstr, std::strlen(mstr));
        hello_body[67] = 35;
        hello_body[70] = (2400 >> 8) & 0xFF;
        hello_body[71] = 2400 & 0xFF;
        hello_body[74] = (1080 >> 8) & 0xFF;
        hello_body[75] = 1080 & 0xFF;
        auto p_hello = BuildTJCapAoaStreamPacket(kAoaPktHelloDeviceMeta, 0, hello_body);
        bulk_stream.insert(bulk_stream.end(), p_hello.begin(), p_hello.end());

        auto p_hb = BuildTJCapAoaStreamPacket(kAoaPktHeartbeat, 0, {});
        bulk_stream.insert(bulk_stream.end(), p_hb.begin(), p_hb.end());

        const std::vector<uint8_t> sps_pps = {0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x28};
        uint64_t wh_meta = (2400ULL << 32) | 1080ULL;
        auto p_csd = BuildTJCapAoaStreamPacket(kAoaPktVideoConfigSpsPps, wh_meta, sps_pps);
        bulk_stream.insert(bulk_stream.end(), p_csd.begin(), p_csd.end());

        const std::vector<uint8_t> idr = {0x00, 0x00, 0x00, 0x01, 0x65, 0xAA, 0xBB};
        auto p_idr = BuildTJCapAoaStreamPacket(kAoaPktVideoH264Keyframe, 8333ULL, idr);
        bulk_stream.insert(bulk_stream.end(), p_idr.begin(), p_idr.end());

        const std::vector<uint8_t> pcm(1024 * 4, 0x11);
        auto p_aud = BuildTJCapAoaStreamPacket(kAoaPktAudioPcmS16LE, 10000ULL, pcm);
        bulk_stream.insert(bulk_stream.end(), p_aud.begin(), p_aud.end());

        for (size_t i = 0; i < bulk_stream.size(); i += 7) {
            size_t n = std::min<size_t>(7, bulk_stream.size() - i);
            std::string err;
            ASSERT_TRUE(aoa_parser.FeedUsbBulkBytes(std::span<const uint8_t>(bulk_stream.data() + i, n), &err),
                        ("AOA bulk parser failed: " + err).c_str());
        }
        ASSERT_TRUE(hello_model == "ASUS ROG Phone 9" && hello_sdk == 35 &&
                        vpkts.size() == 1U && vpkts[0].is_keyframe &&
                        vpkts[0].annexb_data.size() == sps_pps.size() + idr.size() &&
                        apkts.size() == 1U && apkts[0].pcm_s16le.size() == pcm.size(),
                    "AOA multiplexed AV stream parse mismatch");
    }

    // 4. ADB devices output parser & bitrate recommendation
    {
        const char* raw_adb =
            "* daemon not running; starting now at tcp:5037\n"
            "* daemon started successfully\n"
            "List of devices attached\n"
            "192.168.1.88:5555      device product:husky model:Pixel_8_Pro device:husky transport_id:4\n"
            "R5CW90ABCDE            device usb:1-2 product:e3qzhx model:SM_S9280 device:e3q transport_id:2\n"
            "ABCD123456             unauthorized usb:1-3 transport_id:3\n"
            "OFF998877              offline transport_id:5\n";
        auto list = ParseAdbDevicesOutput(raw_adb);
        ASSERT_TRUE(list.size() == 4U, "ParseAdbDevicesOutput count mismatch");
        ASSERT_TRUE(list[0].is_wireless && list[0].state == AdbDeviceState::Authorized && list[0].model == "Pixel 8 Pro",
                    "Wireless ADB entry mismatch");
        ASSERT_TRUE(!list[1].is_wireless && list[1].state == AdbDeviceState::Authorized && list[1].model == "SM S9280",
                    "USB ADB entry mismatch");
        ASSERT_TRUE(list[2].state == AdbDeviceState::Unauthorized && list[3].state == AdbDeviceState::Offline,
                    "Unauthorized/Offline ADB state mismatch");
        ASSERT_TRUE(RecommendedBitrateBps(3840, 60, UsbLinkSpeed::SuperPlus_10Gbps) == 32000000U &&
                        RecommendedBitrateBps(2560, 60, UsbLinkSpeed::High_480Mbps) == 18000000U,
                    "RecommendedBitrateBps mismatch");
    }

    // 5. Strict opt-in Android AOA USB filter safety rules
    ASSERT_TRUE(!IsStrictAoaCandidateUsbNode(
                    {L"USB\\VID_0E8D&PID_0616&REV_0100"}, {L"USB\\Class_E0&SubClass_01&Prot_01"}, L"usbccgp", L"Bluetooth"),
                "MediaTek Bluetooth must NEVER match AOA filter");
    ASSERT_TRUE(!IsStrictAoaCandidateUsbNode(
                    {L"USB\\VID_05C6&PID_90DB"}, {L"USB\\COMPOSITE"}, L"usbccgp", L"USB"),
                "Qualcomm WWAN/BT must NEVER match AOA filter");
    ASSERT_TRUE(!IsStrictAoaCandidateUsbNode(
                    {L"USB\\VID_04E8&PID_2F00"}, {L"USB\\Class_09&SubClass_00"}, L"USBHUB3", L"USB"),
                "USB Hub must NEVER match AOA filter");
    ASSERT_TRUE(!IsStrictAoaCandidateUsbNode(
                    {L"USB\\VID_2717&PID_5013"}, {L"USB\\Class_03&SubClass_01&Prot_02"}, L"HidUsb", L"HIDClass"),
                "HID receiver must NEVER match AOA filter");
    ASSERT_TRUE(!IsStrictAoaCandidateUsbNode(
                    {L"USB\\VID_18D1&PID_4EE7&MI_01"}, {L"USB\\Class_FF&SubClass_42&Prot_01"}, L"WinUsb", L"AndroidUsbDeviceClass"),
                "Child MI_01 interface must NEVER match AOA filter");
    ASSERT_TRUE(IsStrictAoaCandidateUsbNode(
                    {L"USB\\VID_18D1&PID_2D00&REV_0404"}, {L"USB\\Class_FF&SubClass_FF&Prot_00"}, L"", L"USB"),
                "Google AOA accessory node must match");
    ASSERT_TRUE(IsStrictAoaCandidateUsbNode(
                    {L"USB\\VID_04E8&PID_6860&REV_0400"}, {L"USB\\DevClass_00&SubClass_00&Prot_00", L"USB\\COMPOSITE"}, L"usbccgp", L"USB"),
                "Samsung composite phone node must match");

    // 6. Platform mode config, Android diagnostics classification, ADB serial redaction & version check
    ASSERT_TRUE(std::string(PlatformModeToConfigValue(DevicePlatformMode::Ios)) == "ios" &&
                    std::string(PlatformModeToConfigValue(DevicePlatformMode::Android)) == "android",
                "PlatformModeToConfigValue mismatch");
    ASSERT_TRUE(ParsePlatformModeValue("android") == DevicePlatformMode::Android &&
                    ParsePlatformModeValue("Android") == DevicePlatformMode::Android &&
                    ParsePlatformModeValue("ios") == DevicePlatformMode::Ios &&
                    ParsePlatformModeValue("") == DevicePlatformMode::Ios,
                "ParsePlatformModeValue mismatch");

    ASSERT_TRUE(ClassifyUsbOrTransportError("Android device is unauthorized") ==
                    DiagCode::E305_AndroidUsbDebugUnauthorized,
                "Unauthorized Android must classify as E305");
    ASSERT_TRUE(ClassifyUsbOrTransportError("adb server version (41) doesn't match") ==
                    DiagCode::E207_AdbVersionConflict,
                "ADB version conflict must classify as E207");
    ASSERT_TRUE(ClassifyUsbOrTransportError("Android device is offline") ==
                    DiagCode::E209_AndroidDeviceOffline,
                "Offline Android must classify as E209");
    ASSERT_TRUE(ClassifyUsbOrTransportError("USB debugging is disabled on phone") ==
                    DiagCode::E206_AndroidUsbDebugMissing,
                "Missing USB debugging must classify as E206");

    std::string adb_sensitive = "adb -s R5CW90887766 push /home/joey/file.jar /data/local/tmp";
    std::string adb_redacted = RedactSensitiveReportText(adb_sensitive);
    ASSERT_TRUE(adb_redacted.find("R5CW90887766") == std::string::npos &&
                    adb_redacted.find("R5CW****-REDACTED") != std::string::npos &&
                    adb_redacted.find("/home/<USER>/") != std::string::npos,
                "ADB serial and Linux home path redaction failed");

    AdbSessionConfig default_adb_cfg{};
    ASSERT_TRUE(default_adb_cfg.enable_audio &&
                    default_adb_cfg.audio_mode == AdbAudioCaptureMode::MutePhoneSmartPlayback,
                "Default Android audio policy must avoid forcing phone routes");
    ASSERT_TRUE(IOS_VCAM_VER_MAJOR >= 3 && std::string(IOS_VCAM_VER_DISPLAY_STR) == "3.2.2",
                "Unified TJCap version must be 3.2.2");

    return true;
}

bool TestPipelineStageTraceAndPinpoint() {
    // 1. Empty log -> no session
    PipelineTraceAnalysis empty_tr = AnalyzeLogIntoPipelineTrace("[就緒] TJCap 已啟動。\n");
    ASSERT_TRUE(!empty_tr.has_session && empty_tr.failed_stage == 0 && empty_tr.waiting_stage == 0,
                "Log without wired capture session should report has_session=false");
    std::string empty_rpt = FormatPipelineTraceReport(empty_tr, AppLanguage::ZhTW);
    ASSERT_TRUE(empty_rpt.find("尚未發起有線擷取") != std::string::npos,
                "Empty session report should explain to start capture first");

    // 2. Re-enumeration timeout at S05 followed by a second retry attempt that stalls at S01
    std::string log_sample;
    log_sample += "[啟動] 有線擷取（解析度：原生比例）\n";
    log_sample += FormatHostStageLine(1, StageTraceState::Passed, "libusb0 slot=\\\\.\\libusb0-0001 VID=05AC PID=12AB") + "\n";
    log_sample += FormatHostStageLine(2, StageTraceState::Passed, "bNumConfigurations=4 live_cfgs=4") + "\n";
    log_sample += FormatHostStageLine(3, StageTraceState::Passed, "USBMux v2 TCP:62078 connected") + "\n";
    log_sample += FormatHostStageLine(4, StageTraceState::Passed, "Model=iPad11,6, iOS=17.5, TLS1.2-OK") + "\n";
    log_sample += FormatHostStageLine(5, StageTraceState::Waiting, "0x52 sent rc=0; waiting Config #5") + "\n";
    log_sample += FormatHostStageLine(5, StageTraceState::Failed, "Timed out after 60 polls (saw_detach=0)") + "\n";
    // Host retries OpenAndClaim from S01
    log_sample += FormatHostStageLine(1, StageTraceState::Failed, "No Apple USB device found (busses=1)") + "\n";

    PipelineTraceAnalysis tr = AnalyzeLogIntoPipelineTrace(log_sample);
    ASSERT_TRUE(tr.has_session, "Trace must mark has_session=true");
    ASSERT_TRUE(tr.attempt_count == 2, "Trace must count 2 attempts after S01 retry");
    ASSERT_TRUE(tr.prior_failed_stage == 5 && tr.prior_furthest_stage == 5,
                "Prior attempt failure at S05 must be preserved across host retry");
    ASSERT_TRUE(tr.prior_fail_detail_utf8.find("saw_detach=0") != std::string::npos,
                "Prior attempt S05 failure detail must be preserved");
    ASSERT_TRUE(tr.failed_stage == 1, "Latest attempt failed at S01");
    std::string rpt_zh = FormatPipelineTraceReport(tr, AppLanguage::ZhTW);
    ASSERT_TRUE(rpt_zh.find("明確故障環節定位：S01") != std::string::npos &&
                    rpt_zh.find("上一次嘗試故障於：S05") != std::string::npos &&
                    rpt_zh.find("saw_detach=0") != std::string::npos,
                "ZhTW report must highlight both latest S01 failure and prior S05 failure");

    // 3. New capture session resets previous session completely and verifies all 12 stages PASS
    std::string log_full = log_sample;
    log_full += "[Start] Wired capture (Resolution: Native)\n";
    for (uint8_t st = 1; st <= 11; ++st) {
        log_full += FormatHostStageLine(st, StageTraceState::Passed, "ok") + "\n";
    }
    log_full += FormatHostStageLine(12, StageTraceState::Waiting, "[QT] First FEED video sample arrived") + "\n";
    PipelineTraceAnalysis wait_tr = AnalyzeLogIntoPipelineTrace(log_full);
    ASSERT_TRUE(wait_tr.attempt_count == 1 && wait_tr.prior_failed_stage == 0 &&
                    wait_tr.failed_stage == 0 && wait_tr.waiting_stage == 12 &&
                    wait_tr.last_passed_stage == 11,
                "Fresh session must reset prior failure and identify S12 WAIT");
    std::string wait_rpt_en = FormatPipelineTraceReport(wait_tr, AppLanguage::EnUS);
    ASSERT_TRUE(wait_rpt_en.find("CURRENT STALLED / WAITING STAGE: S12") != std::string::npos,
                "EnUS report must pinpoint S12 waiting stage");

    log_full += FormatHostStageLine(12, StageTraceState::Passed, "First NV12 frame decoded (1920x1080, D3D11-HW)") + "\n";
    PipelineTraceAnalysis ok_tr = AnalyzeLogIntoPipelineTrace(log_full);
    ASSERT_TRUE(ok_tr.failed_stage == 0 && ok_tr.waiting_stage == 0 && ok_tr.last_passed_stage == 12,
                "All 12 stages passed must clear waiting_stage and set last_passed_stage=12");
    std::string ok_rpt = FormatPipelineTraceReport(ok_tr, AppLanguage::ZhTW);
    ASSERT_TRUE(ok_rpt.find("全部 12 階段皆已通過") != std::string::npos,
                "All-pass report must confirm all 12 stages passed");

    return true;
}

bool TestBatch1SmoothnessOptimizations() {
    // 1. Single-pass ConvertAvccToAnnexB(..., only_prepend_on_idr=true)
    AvcDecoderConfig avc;
    avc.nal_length_size = 4;
    avc.sps_list.push_back({0x67, 0x42, 0x00, 0x1E});
    avc.pps_list.push_back({0x68, 0xCE, 0x38, 0x80});

    std::vector<uint8_t> p_slice = {0x00, 0x00, 0x00, 0x04, 0x41, 0x11, 0x22, 0x33};  // NAL type 1 (non-IDR)
    bool is_idr_p = true;
    auto annex_p = CoreMediaCodec::ConvertAvccToAnnexB(p_slice, 4, &avc, &is_idr_p, true);
    ASSERT_TRUE(!is_idr_p && annex_p.size() == 8 && annex_p[4] == 0x41,
                "only_prepend_on_idr=true must NOT prepend SPS/PPS onto non-IDR P-frames");

    std::vector<uint8_t> idr_slice = {0x00, 0x00, 0x00, 0x04, 0x65, 0xAA, 0xBB, 0xCC};  // NAL type 5 (IDR)
    bool is_idr_i = false;
    auto annex_i = CoreMediaCodec::ConvertAvccToAnnexB(idr_slice, 4, &avc, &is_idr_i, true);
    ASSERT_TRUE(is_idr_i && annex_i.size() == (8 + 8 + 8) && annex_i[4] == 0x67 &&
                    annex_i[12] == 0x68 && annex_i[20] == 0x65,
                "only_prepend_on_idr=true MUST prepend SPS+PPS onto IDR keyframes in a single pass");

    // 2. Verify FEED sends NEED before invoking on_video_ AND sliding-window rx_buffer handles >100KB multi-packet streams
    std::vector<std::string> event_order;
    int need_count = 0;
    int video_count = 0;

    QtSessionConfig qcfg;
    QtStreamSession session(
        qcfg,
        [&](std::span<const uint8_t> pkt) {
            if (pkt.size() >= 20 && CoreMediaCodec::ReadU32LE(pkt, 4) == magic::kAsyn &&
                CoreMediaCodec::ReadU32LE(pkt, 16) == magic::kNeed) {
                ++need_count;
                event_order.push_back("NEED");
            }
            return true;
        },
        [&](const EncodedVideoPacket&) {
            ++video_count;
            event_order.push_back("VIDEO");
        },
        {});

    // Complete CVRP to arm device_video_clock_ref_ (emits initial NEED #1)
    std::vector<uint8_t> cvrp;
    CoreMediaCodec::WriteU32LE(cvrp, 36U);
    CoreMediaCodec::WriteU32LE(cvrp, magic::kSync);
    CoreMediaCodec::WriteU64LE(cvrp, magic::kEmptyCFType);
    CoreMediaCodec::WriteU32LE(cvrp, magic::kCvrp);
    CoreMediaCodec::WriteU64LE(cvrp, 0x01135659D0ULL);
    CoreMediaCodec::WriteU64LE(cvrp, 0x0113538DA0ULL);
    ASSERT_TRUE(session.FeedUsbBytes(cvrp), "CVRP feed failed");
    ASSERT_TRUE(need_count == 1, "CVRP must send initial NEED");
    event_order.clear();

    // Build 12 FEED packets (~12KB each -> >144KB total) to exercise rx_read_offset_ compaction (>64KB)
    auto make_feed = [](uint8_t nal_hdr, size_t payload_sz) {
        std::vector<uint8_t> avcc(4 + payload_sz, 0x55);
        uint32_t nlen = static_cast<uint32_t>(payload_sz);
        avcc[0] = static_cast<uint8_t>((nlen >> 24) & 0xFFU);
        avcc[1] = static_cast<uint8_t>((nlen >> 16) & 0xFFU);
        avcc[2] = static_cast<uint8_t>((nlen >> 8) & 0xFFU);
        avcc[3] = static_cast<uint8_t>(nlen & 0xFFU);
        avcc[4] = nal_hdr;

        std::vector<uint8_t> sdat;
        CoreMediaCodec::WriteU32LE(sdat, static_cast<uint32_t>(8 + avcc.size()));
        CoreMediaCodec::WriteU32LE(sdat, magic::kSdat);
        sdat.insert(sdat.end(), avcc.begin(), avcc.end());

        std::vector<uint8_t> sbuf;
        CoreMediaCodec::WriteU32LE(sbuf, static_cast<uint32_t>(8 + sdat.size()));
        CoreMediaCodec::WriteU32LE(sbuf, magic::kSbuf);
        sbuf.insert(sbuf.end(), sdat.begin(), sdat.end());

        std::vector<uint8_t> feed;
        CoreMediaCodec::WriteU32LE(feed, static_cast<uint32_t>(20 + sbuf.size()));
        CoreMediaCodec::WriteU32LE(feed, magic::kAsyn);
        CoreMediaCodec::WriteU64LE(feed, 0x11223344ULL);
        CoreMediaCodec::WriteU32LE(feed, magic::kFeed);
        feed.insert(feed.end(), sbuf.begin(), sbuf.end());
        return feed;
    };

    std::vector<uint8_t> big_stream;
    for (int i = 0; i < 12; ++i) {
        auto f = make_feed(i == 0 ? 0x65U : 0x41U, 12000U);
        big_stream.insert(big_stream.end(), f.begin(), f.end());
    }
    // Feed in awkward 4093-byte unaligned chunks so sliding-window offset stays non-zero across many calls
    for (size_t off = 0; off < big_stream.size(); off += 4093U) {
        size_t clen = std::min<size_t>(4093U, big_stream.size() - off);
        ASSERT_TRUE(session.FeedUsbBytes(std::span<const uint8_t>(big_stream.data() + off, clen)),
                    "Sliding-window multi-chunk FEED failed");
    }
    ASSERT_TRUE(video_count == 12 && need_count == 13,
                "Expected strict 1:1 NEED per FEED across 12 frames (1 initial + 12)");
    ASSERT_TRUE(event_order.size() == 24 && event_order[0] == "NEED" && event_order[1] == "VIDEO" &&
                    event_order[2] == "NEED" && event_order[3] == "VIDEO",
                "NEED must be transmitted BEFORE synchronous video decode callback to overlap USB RX and decode");

    // 3. Zero-intermediate-copy VisitLatestNV12Frame + static-screen skip_if_unchanged behavior
    const std::string shm_name = "IosUsbVcamTestBatch1_" + std::to_string(MonotonicMillisNow());
    SharedCaptureProducer prod;
    SharedCaptureConsumer cons;
    ASSERT_TRUE(prod.Open(shm_name) && cons.Open(shm_name), "Failed opening test SHM for VisitLatestNV12Frame");

    uint64_t last_seq = 0;
    int visit_calls = 0;
    auto st0 = cons.VisitLatestNV12Frame(
        last_seq, true, [&](const uint8_t*, uint32_t, uint32_t, uint64_t, uint64_t) { ++visit_calls; });
    ASSERT_TRUE(st0 == SharedCaptureConsumer::VideoReadStatus::NoLiveProducer && visit_calls == 0,
                "Before any published frame, VisitLatestNV12Frame must return NoLiveProducer");

    std::vector<uint8_t> f1(320U * 180U * 3U / 2U, 0x42U);
    prod.PublishNV12Frame(f1.data(), 320U, 180U, 1000ULL);
    uint8_t seen_byte = 0;
    uint32_t seen_w = 0, seen_h = 0;
    auto st1 = cons.VisitLatestNV12Frame(
        last_seq, true, [&](const uint8_t* ptr, uint32_t w, uint32_t h, uint64_t, uint64_t) {
            ++visit_calls;
            seen_byte = ptr[0];
            seen_w = w;
            seen_h = h;
        });
    ASSERT_TRUE(st1 == SharedCaptureConsumer::VideoReadStatus::NewFrame && visit_calls == 1 &&
                    seen_byte == 0x42U && seen_w == 320U && seen_h == 180U && last_seq == 1ULL,
                "First frame must invoke callback directly with mapped SHM pixels");

    // Static screen with skip_if_unchanged=true -> callback skipped (cache hit!)
    auto st2 = cons.VisitLatestNV12Frame(
        last_seq, true, [&](const uint8_t*, uint32_t, uint32_t, uint64_t, uint64_t) { ++visit_calls; });
    ASSERT_TRUE(st2 == SharedCaptureConsumer::VideoReadStatus::Unchanged && visit_calls == 1,
                "Unchanged frame with skip_if_unchanged=true must return Unchanged without invoking callback");

    // Static screen with skip_if_unchanged=false -> 1:1 NV12 fast path still reads directly once
    auto st3 = cons.VisitLatestNV12Frame(
        last_seq, false, [&](const uint8_t* ptr, uint32_t, uint32_t, uint64_t, uint64_t) {
            ++visit_calls;
            seen_byte = ptr[0];
        });
    ASSERT_TRUE(st3 == SharedCaptureConsumer::VideoReadStatus::NewFrame && visit_calls == 2 && seen_byte == 0x42U,
                "skip_if_unchanged=false must still deliver mapped frame for 1:1 NV12 zero-cache path");

    // Publish frame #2 -> must wake cache and deliver updated bytes
    std::vector<uint8_t> f2(320U * 180U * 3U / 2U, 0x99U);
    prod.PublishNV12Frame(f2.data(), 320U, 180U, 2000ULL);
    auto st4 = cons.VisitLatestNV12Frame(
        last_seq, true, [&](const uint8_t* ptr, uint32_t, uint32_t, uint64_t, uint64_t) {
            ++visit_calls;
            seen_byte = ptr[0];
        });
    ASSERT_TRUE(st4 == SharedCaptureConsumer::VideoReadStatus::NewFrame && visit_calls == 3 &&
                    seen_byte == 0x99U && last_seq == 2ULL,
                "New published frame must invalidate static cache and deliver updated pixels");

    cons.Close();
    prod.Close();
    return true;
}

bool TestFrameTimeGraphClassificationAndShmRing() {
    // 1. 60fps & 120fps smooth baselines
    ASSERT_TRUE(
        ClassifyFrameTimeSample(16700U, 16667U, 1800U, 3200U, kStreamFlagHwAccelerated, false) ==
            FrameDropCause::Smooth,
        "Steady 60fps with fast decode must classify as Smooth");
    ASSERT_TRUE(
        ClassifyFrameTimeSample(
            8350U, 8333U, 1400U, 2400U, kStreamFlagHwAccelerated | kStreamFlagHighRefresh, false) ==
            FrameDropCause::Smooth,
        "Steady 120fps with fast decode must classify as Smooth");

    // 2. Phone-side VFR (30fps pacing, long static pause, or 60fps under 120fps target)
    ASSERT_TRUE(
        ClassifyFrameTimeSample(33500U, 33333U, 1700U, 2900U, kStreamFlagHwAccelerated, false) ==
            FrameDropCause::PhoneVfr,
        "30fps mobile pacing matching PTS delta must classify as PhoneVfr");
    ASSERT_TRUE(
        ClassifyFrameTimeSample(500000U, 492000U, 1500U, 2600U, kStreamFlagHwAccelerated, false) ==
            FrameDropCause::PhoneVfr,
        "500ms static screen VFR pause with <2% drift must classify as PhoneVfr (not USB jitter)");
    ASSERT_TRUE(
        ClassifyFrameTimeSample(
            16700U, 16667U, 1500U, 2600U, kStreamFlagHwAccelerated | kStreamFlagHighRefresh, false) ==
            FrameDropCause::PhoneVfr,
        "60fps phone output under 120fps target must classify as PhoneVfr");

    // 3. USB cable / transport jitter (delayed arrival vs steady PTS, plus catch-up burst bunching)
    ASSERT_TRUE(
        ClassifyFrameTimeSample(38500U, 16667U, 1600U, 3000U, kStreamFlagHwAccelerated, false) ==
            FrameDropCause::UsbJitter,
        "38.5ms host arrival on 16.7ms phone PTS with fast PC decode must classify as UsbJitter");
    ASSERT_TRUE(
        ClassifyFrameTimeSample(4000U, 16667U, 1500U, 2800U, kStreamFlagHwAccelerated, false) ==
            FrameDropCause::UsbJitter,
        "4ms burst catch-up arrival on 16.7ms phone PTS must classify as UsbJitter");

    // 4. PC decode / pipeline load (high decode/pipeline ms or decoder packet drop)
    ASSERT_TRUE(
        ClassifyFrameTimeSample(24000U, 16667U, 12800U, 15200U, 0U, false) ==
            FrameDropCause::PcDecodeLoad,
        "15.2ms PC decode+scale load at 60fps must classify as PcDecodeLoad");
    ASSERT_TRUE(
        ClassifyFrameTimeSample(
            11500U, 8333U, 6400U, 7800U, kStreamFlagHighRefresh, false) ==
            FrameDropCause::PcDecodeLoad,
        "7.8ms PC decode+scale load at 120fps must classify as PcDecodeLoad");
    ASSERT_TRUE(
        ClassifyFrameTimeSample(16700U, 16667U, 2000U, 3000U, kStreamFlagHwAccelerated, true) ==
            FrameDropCause::PcDecodeLoad,
        "Decoder frame drop must always classify as PcDecodeLoad");

    // 5. Rolling window analyzer (P99, 1% Low FPS, dominant bottleneck verdict)
    {
        std::vector<FrameTimeSample> vfr_win(100);
        for (size_t i = 0; i < vfr_win.size(); ++i) {
            vfr_win[i].frame_seq = i + 1U;
            vfr_win[i].frame_interval_us = (i % 5U == 0U) ? 33400U : 16700U;
            vfr_win[i].pts_delta_us = (i % 5U == 0U) ? 33333U : 16667U;
            vfr_win[i].pipeline_us = 2900U;
            vfr_win[i].cause = static_cast<uint8_t>(
                (i % 5U == 0U) ? FrameDropCause::PhoneVfr : FrameDropCause::Smooth);
        }
        FrameTimeWindowStats st = AnalyzeFrameTimeWindow(vfr_win.data(), vfr_win.size(), false, false, 16ULL);
        ASSERT_TRUE(st.dominant_cause == FrameDropCause::PhoneVfr && st.vfr_count == 20U &&
                        st.usb_jitter_count == 0U && st.pc_load_count == 0U,
                    "VFR window dominant cause and counts mismatch");
        ASSERT_TRUE(st.p99_frame_ms >= 33.0 && st.low_1pct_fps > 28.0 && st.low_1pct_fps < 32.0,
                    "P99 and 1% Low FPS calculation mismatch");
    }
    {
        std::vector<FrameTimeSample> usb_win(60);
        for (size_t i = 0; i < usb_win.size(); ++i) {
            usb_win[i].frame_seq = i + 1U;
            usb_win[i].pts_delta_us = 16667U;
            usb_win[i].pipeline_us = 3000U;
            if (i == 20U || i == 40U) {
                usb_win[i].frame_interval_us = 41000U;
                usb_win[i].cause = static_cast<uint8_t>(FrameDropCause::UsbJitter);
            } else {
                usb_win[i].frame_interval_us = 16700U;
                usb_win[i].cause = static_cast<uint8_t>(FrameDropCause::Smooth);
            }
        }
        FrameTimeWindowStats st = AnalyzeFrameTimeWindow(usb_win.data(), usb_win.size(), false, false, 16ULL);
        ASSERT_TRUE(st.dominant_cause == FrameDropCause::UsbJitter && st.usb_jitter_count == 2U &&
                        st.max_usb_jitter_ms > 20.0,
                    "USB jitter window dominant cause and jitter metrics mismatch");
    }

    // 6. End-to-end lock-free SHM ring wraparound (300 frames > 256 ring slots)
    const std::string shm_name = "TJCapUnitTestFrameTimeRingV1";
    SharedCaptureProducer prod;
    SharedCaptureConsumer cons;
    ASSERT_TRUE(prod.Open(shm_name), "Failed to open SHM producer for frame-time ring test");
    ASSERT_TRUE(cons.Open(shm_name), "Failed to open SHM consumer for frame-time ring test");

    std::vector<uint8_t> nv12(320U * 180U * 3U / 2U, 0x80U);
    constexpr uint32_t kPublishCount = 300U;
    for (uint32_t i = 0; i < kPublishCount; ++i) {
        FrameTelemetryMeta meta{};
        meta.fps_x100 = 6000U;
        meta.decode_latency_us = 2500U;
        meta.pipeline_latency_us = 3200U;
        meta.stream_flags = kStreamFlagHwAccelerated | kStreamFlagMockSource;
        meta.dropped_frames = (i >= 295U) ? 1U : 0U;
        meta.inst_decode_latency_us = (i == 290U) ? 14200U : 1900U;
        meta.inst_pipeline_latency_us = (i == 290U) ? 16800U : 3100U;
        prod.PublishNV12Frame(
            nv12.data(), 320U, 180U, static_cast<uint64_t>(i + 1U) * 16666667ULL, 320U, 180U, 18000U, meta);
    }

    std::vector<FrameTimeSample> ring_samples;
    size_t got = cons.ReadRecentFrameTimeSamples(ring_samples, 160U);
    ASSERT_TRUE(got == 160U && ring_samples.size() == 160U,
                "ReadRecentFrameTimeSamples must return exact 160 samples after 300-frame wraparound");
    ASSERT_TRUE(ring_samples.front().frame_seq == 141ULL && ring_samples.back().frame_seq == 300ULL,
                "Frame-time ring ordering / wraparound sequence mismatch");
    for (size_t i = 1; i < ring_samples.size(); ++i) {
        ASSERT_TRUE(ring_samples[i].frame_seq == ring_samples[i - 1U].frame_seq + 1ULL,
                    "Frame-time ring sequences must be strictly contiguous");
    }

    // Index 150 corresponds to frame_seq 291 (i == 290, 16.8ms PC spike); index 155 is frame_seq 296 (i == 295, drop)
    ASSERT_TRUE(ring_samples[150].pipeline_us == 16800U &&
                    static_cast<FrameDropCause>(ring_samples[150].cause) == FrameDropCause::PcDecodeLoad,
                "Instantaneous PC pipeline spike must be preserved in SHM frame-time ring");
    ASSERT_TRUE((ring_samples[155].flags & kFrameTimeSampleFlagDecodeDrop) != 0U &&
                    static_cast<FrameDropCause>(ring_samples[155].cause) == FrameDropCause::PcDecodeLoad,
                "Decode drop flag must be recorded and classified as PcDecodeLoad");

    prod.Close();
    ASSERT_TRUE(cons.ReadRecentFrameTimeSamples(ring_samples, 160U) == 0U,
                "ReadRecentFrameTimeSamples must return 0 once producer closes");
    cons.Close();
    return true;
}

bool TestBatch2PerformanceOptimizations() {
    auto scalar_bt709_bgra = [](uint8_t y_byte, uint8_t u_byte, uint8_t v_byte, uint8_t out[4]) {
        int u = static_cast<int>(u_byte) - 128;
        int v = static_cast<int>(v_byte) - 128;
        int c = std::max(0, static_cast<int>(y_byte) - 16);
        int y_scaled = (298 * c + 128) >> 8;
        out[0] = static_cast<uint8_t>(std::clamp(y_scaled + ((541 * u) >> 8), 0, 255));
        out[1] = static_cast<uint8_t>(std::clamp(y_scaled - ((55 * u + 136 * v) >> 8), 0, 255));
        out[2] = static_cast<uint8_t>(std::clamp(y_scaled + ((459 * v) >> 8), 0, 255));
        out[3] = 255U;
    };

    // 1. Bit-exact SSE2 ConvertNV12ToYUY2, ConvertNV12ToBGRA32TopDown, ConvertNV12ToRGB24BottomUp & SampleNV12ToBGRA32Bilinear
    {
        const uint32_t kW = 38, kH = 10;  // 38 = 2*16 + 6 tail for YUY2, 4*8 + 6 tail for BGRA/RGB24
        std::vector<uint8_t> nv12(static_cast<size_t>(kW) * kH * 3U / 2U);
        for (uint32_t y = 0; y < kH; ++y) {
            for (uint32_t x = 0; x < kW; ++x) {
                nv12[y * kW + x] = static_cast<uint8_t>((x * 17U + y * 31U) & 0xFFU);
            }
        }
        uint8_t* uv = nv12.data() + static_cast<size_t>(kW) * kH;
        for (uint32_t y = 0; y < kH / 2U; ++y) {
            for (uint32_t x = 0; x < kW; x += 2U) {
                uv[y * kW + x] = static_cast<uint8_t>((x * 13U + y * 53U) & 0xFFU);
                uv[y * kW + x + 1U] = static_cast<uint8_t>((255U - x * 7U + y * 41U) & 0xFFU);
            }
        }
        // Boundary Y/U/V values (0, 16, 128, 235, 255)
        nv12[0] = 0; nv12[1] = 16; nv12[2] = 128; nv12[3] = 235; nv12[4] = 255; nv12[5] = 255;
        uv[0] = 0; uv[1] = 0; uv[2] = 255; uv[3] = 255; uv[4] = 0; uv[5] = 255;

        std::vector<uint8_t> yuy2(static_cast<size_t>(kW) * kH * 2U, 0xCC);
        ConvertNV12ToYUY2(nv12.data(), kW, kH, yuy2.data());
        for (uint32_t y = 0; y < kH; ++y) {
            for (uint32_t x = 0; x < kW; x += 2U) {
                size_t o = (static_cast<size_t>(y) * kW + x) * 2U;
                ASSERT_TRUE(
                    yuy2[o + 0] == nv12[y * kW + x] &&
                    yuy2[o + 1] == uv[(y / 2U) * kW + x] &&
                    yuy2[o + 2] == nv12[y * kW + x + 1U] &&
                    yuy2[o + 3] == uv[(y / 2U) * kW + x + 1U],
                    "SSE2 ConvertNV12ToYUY2 must match scalar bit-for-bit including tail");
            }
        }

        std::vector<uint8_t> bgra(static_cast<size_t>(kW) * kH * 4U, 0);
        ConvertNV12ToBGRA32TopDown(nv12.data(), kW, kH, bgra.data());
        for (uint32_t y = 0; y < kH; ++y) {
            for (uint32_t x = 0; x < kW; ++x) {
                uint8_t ref[4]{};
                uint32_t ux = x & ~1U;
                scalar_bt709_bgra(nv12[y * kW + x], uv[(y / 2U) * kW + ux], uv[(y / 2U) * kW + ux + 1U], ref);
                size_t o = (static_cast<size_t>(y) * kW + x) * 4U;
                ASSERT_TRUE(
                    bgra[o + 0] == ref[0] && bgra[o + 1] == ref[1] &&
                    bgra[o + 2] == ref[2] && bgra[o + 3] == 255U,
                    "SSE2 ConvertNV12ToBGRA32TopDown must match scalar BT.709 bit-for-bit");
            }
        }

        std::vector<uint8_t> rgb24(static_cast<size_t>(kW) * kH * 3U, 0);
        ConvertNV12ToRGB24BottomUp(nv12.data(), kW, kH, rgb24.data());
        for (uint32_t y = 0; y < kH; ++y) {
            for (uint32_t x = 0; x < kW; ++x) {
                uint8_t ref[4]{};
                uint32_t ux = x & ~1U;
                scalar_bt709_bgra(nv12[y * kW + x], uv[(y / 2U) * kW + ux], uv[(y / 2U) * kW + ux + 1U], ref);
                size_t o = (static_cast<size_t>(kH - 1U - y) * kW + x) * 3U;
                ASSERT_TRUE(
                    rgb24[o + 0] == ref[0] && rgb24[o + 1] == ref[1] && rgb24[o + 2] == ref[2],
                    "SSE2 ConvertNV12ToRGB24BottomUp must match scalar BT.709 bit-for-bit");
            }
        }

        const uint32_t kDW = 35, kDH = 19;  // Non-multiple-of-8 odd width exercises SSE2 + tail
        std::vector<uint8_t> scaled_bgra(static_cast<size_t>(kDW) * kDH * 4U, 0);
        SampleNV12ToBGRA32Bilinear(nv12.data(), kW, kH, scaled_bgra.data(), kDW, kDH);
        const uint32_t uv_max_x = (kW - 2U) & ~1U;
        const uint32_t uv_max_y = (kH / 2U) - 1U;
        const uint64_t x_step = (static_cast<uint64_t>(kW - 1U) << 8) / (kDW - 1U);
        const uint64_t y_step = (static_cast<uint64_t>(kH - 1U) << 8) / (kDH - 1U);
        uint64_t sy_fp = 0;
        for (uint32_t dy = 0; dy < kDH; ++dy, sy_fp += y_step) {
            uint32_t sy0 = std::min(static_cast<uint32_t>(sy_fp >> 8), kH - 1U);
            uint32_t sy1 = std::min(sy0 + 1U, kH - 1U);
            uint32_t wy = static_cast<uint32_t>(sy_fp & 0xFFU);
            const uint8_t* y0 = nv12.data() + static_cast<size_t>(sy0) * kW;
            const uint8_t* y1 = nv12.data() + static_cast<size_t>(sy1) * kW;
            const uint8_t* uvr = uv + static_cast<size_t>(std::min(sy0 >> 1, uv_max_y)) * kW;
            uint64_t sx_fp = 0;
            for (uint32_t dx = 0; dx < kDW; ++dx, sx_fp += x_step) {
                uint32_t sx0 = std::min(static_cast<uint32_t>(sx_fp >> 8), kW - 1U);
                uint32_t sx1 = std::min(sx0 + 1U, kW - 1U);
                uint32_t wx = static_cast<uint32_t>(sx_fp & 0xFFU);
                uint32_t top = y0[sx0] * (256U - wx) + y0[sx1] * wx;
                uint32_t bot = y1[sx0] * (256U - wx) + y1[sx1] * wx;
                uint8_t yv = static_cast<uint8_t>((top * (256U - wy) + bot * wy + 32768U) >> 16);
                uint32_t ux = std::min(sx0 & ~1U, uv_max_x);
                uint8_t ref[4]{};
                scalar_bt709_bgra(yv, uvr[ux], uvr[ux + 1U], ref);
                size_t o = (static_cast<size_t>(dy) * kDW + dx) * 4U;
                ASSERT_TRUE(
                    scaled_bgra[o + 0] == ref[0] && scaled_bgra[o + 1] == ref[1] &&
                    scaled_bgra[o + 2] == ref[2] && scaled_bgra[o + 3] == 255U,
                    "SSE2+LUT SampleNV12ToBGRA32Bilinear must match scalar BT.709 bit-for-bit");
            }
        }
    }

    // 2. ScaleAndLetterboxNV12 margin-only clear & aspect-matched LUT scaling
    {
        const uint32_t kSW = 64, kSH = 36;
        std::vector<uint8_t> src(static_cast<size_t>(kSW) * kSH * 3U / 2U);
        std::fill(src.begin(), src.begin() + static_cast<size_t>(kSW) * kSH, static_cast<uint8_t>(200U));
        std::fill(src.begin() + static_cast<size_t>(kSW) * kSH, src.end(), static_cast<uint8_t>(90U));

        std::vector<uint8_t> dst_full(128U * 72U * 3U / 2U, 0x55U);
        ResizeNV12Fast(src.data(), kSW, kSH, dst_full.data(), 128U, 72U);
        ASSERT_TRUE(dst_full[0] == 200U && dst_full[128U * 72U - 1U] == 200U &&
                        dst_full[128U * 72U] == 90U && dst_full.back() == 90U,
                    "Aspect-matched ScaleAndLetterboxNV12 must fill entire Y and UV planes cleanly");

        std::vector<uint8_t> dst_lb(100U * 100U * 3U / 2U, 0x77U);
        ResizeNV12Fast(src.data(), kSW, kSH, dst_lb.data(), 100U, 100U);
        ASSERT_TRUE(dst_lb[0] == 16U && dst_lb[99U * 100U + 50U] == 16U &&
                        dst_lb[50U * 100U + 50U] == 200U &&
                        dst_lb[100U * 100U] == 128U && dst_lb[100U * 100U + 25U * 100U + 50U] == 90U,
                    "Letterboxed ScaleAndLetterboxNV12 must fill studio black margins accurately");
    }

    // 3. Zero-copy ParseSampleBufferView points directly into input buffer
    {
        std::vector<uint8_t> payload = {0x00, 0x00, 0x00, 0x04, 0x65, 0xDE, 0xAD, 0xBE};
        std::vector<uint8_t> sdat;
        CoreMediaCodec::WriteU32LE(sdat, static_cast<uint32_t>(8 + payload.size()));
        CoreMediaCodec::WriteU32LE(sdat, magic::kSdat);
        sdat.insert(sdat.end(), payload.begin(), payload.end());
        std::vector<uint8_t> sbuf;
        CoreMediaCodec::WriteU32LE(sbuf, static_cast<uint32_t>(8 + sdat.size()));
        CoreMediaCodec::WriteU32LE(sbuf, magic::kSbuf);
        sbuf.insert(sbuf.end(), sdat.begin(), sdat.end());

        auto view = CoreMediaCodec::ParseSampleBufferView(sbuf, magic::kVide);
        ASSERT_TRUE(view.has_value() && view->sample_data.size() == payload.size(),
                    "ParseSampleBufferView failed to parse sbuf/sdat");
        ASSERT_TRUE(view->sample_data.data() == sbuf.data() + 16U &&
                        std::memcmp(view->sample_data.data(), payload.data(), payload.size()) == 0,
                    "ParseSampleBufferView must be true zero-copy pointing into input buffer");
    }

    // 4. BoundedVideoDecodeQueue IDR-preserving anti-latency drop policy for both iOS and Android packets
    {
        BoundedVideoDecodeQueue<EncodedVideoPacket> q(2U);
        auto make_pkt = [](uint8_t tag, bool idr) {
            EncodedVideoPacket p;
            p.annexb_data = {0, 0, 0, 1, tag};
            p.pts_ns = tag;
            p.is_keyframe = idr;
            return p;
        };

        ASSERT_TRUE(!q.Push(make_pkt(1, true)), "Push #1 should not drop");
        ASSERT_TRUE(!q.Push(make_pkt(2, false)), "Push #2 should not drop");
        ASSERT_TRUE(q.Push(make_pkt(3, false)), "Push #3 into full queue must evict one frame");
        ASSERT_TRUE(q.DroppedCount() == 1U && q.PendingCount() == 2U, "Drop count mismatch");

        QueuedVideoFrame<EncodedVideoPacket> f1, f2;
        ASSERT_TRUE(q.Pop(f1) && q.Pop(f2), "Pop failed");
        ASSERT_TRUE(f1.packet.pts_ns == 1U && f1.packet.is_keyframe && f2.packet.pts_ns == 3U,
                    "Queue eviction must drop non-IDR (#2) and preserve IDR (#1) + newest (#3)");

        q.Push(make_pkt(10, true));
        q.Push(make_pkt(11, true));
        ASSERT_TRUE(q.Push(make_pkt(12, false)), "Push into full all-IDR queue must evict oldest IDR");
        ASSERT_TRUE(q.Pop(f1) && q.Pop(f2) && f1.packet.pts_ns == 11U && f2.packet.pts_ns == 12U,
                    "All-IDR eviction must preserve freshest IDR (#11) and newest frame (#12)");

        bool popped_after_stop = true;
        std::thread waiter([&]() {
            QueuedVideoFrame<EncodedVideoPacket> tmp;
            popped_after_stop = q.Pop(tmp);
        });
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        q.Stop(true);
        waiter.join();
        ASSERT_TRUE(!popped_after_stop, "Stop(true) must wake blocked consumer and return false");

        // Verify AndroidEncodedVideoPacket instantiation works identically
        BoundedVideoDecodeQueue<AndroidEncodedVideoPacket> aq(2U);
        AndroidEncodedVideoPacket ap1;
        ap1.annexb_data = {0, 0, 0, 1, 0x65};
        ap1.is_keyframe = true;
        ap1.pts_ns = 100ULL;
        AndroidEncodedVideoPacket ap2;
        ap2.annexb_data = {0, 0, 0, 1, 0x41};
        ap2.is_keyframe = false;
        ap2.pts_ns = 200ULL;
        AndroidEncodedVideoPacket ap3;
        ap3.annexb_data = {0, 0, 0, 1, 0x41};
        ap3.is_keyframe = false;
        ap3.pts_ns = 300ULL;
        aq.Push(std::move(ap1));
        aq.Push(std::move(ap2));
        ASSERT_TRUE(aq.Push(std::move(ap3)), "Android decode queue must evict when full");
        QueuedVideoFrame<AndroidEncodedVideoPacket> af1, af2;
        ASSERT_TRUE(aq.Pop(af1) && aq.Pop(af2) && af1.packet.pts_ns == 100ULL && af2.packet.pts_ns == 300ULL,
                    "Android decode queue must preserve IDR and drop stale delta frame");
    }

    // 5. Audio ring buffer wraparound memcpy test across kAudioRingFrames (65536) + WaitForNewVideoFrame
    {
        const std::string shm_name = "IosUsbVcamTestBatch2_" + std::to_string(MonotonicMillisNow());
        SharedCaptureProducer prod;
        SharedCaptureConsumer cons;
        ASSERT_TRUE(prod.Open(shm_name) && cons.Open(shm_name), "Failed opening SHM for Batch 2 test");

        constexpr size_t kChunk = 4000;
        std::vector<int16_t> in_chunk(kChunk * 2);
        std::vector<int16_t> out_chunk(kChunk * 2);

        std::vector<int16_t> init_pcm(500 * 2, 0);
        prod.PushAudioPcmS16LE(init_pcm.data(), 500);
        cons.ReadAudioPcmS16LE(out_chunk.data(), 500);

        for (uint32_t c = 0; c < 18U; ++c) {
            for (size_t i = 0; i < kChunk; ++i) {
                int16_t lv = static_cast<int16_t>(((c * 131U + i * 7U) % 20000U) - 10000);
                int16_t rv = static_cast<int16_t>(((c * 257U + i * 11U) % 20000U) - 10000);
                in_chunk[i * 2] = lv;
                in_chunk[i * 2 + 1] = rv;
            }
            prod.PushAudioPcmS16LE(in_chunk.data(), kChunk);
            size_t got = cons.ReadAudioPcmS16LE(out_chunk.data(), kChunk);
            ASSERT_TRUE(got == kChunk, "Audio ring wraparound read count mismatch");
            ASSERT_TRUE(std::memcmp(in_chunk.data(), out_chunk.data(), kChunk * kAudioBytesPerFrame) == 0,
                        "Contiguous memcpy audio ring corrupted samples across 65536 wraparound boundary");
        }

        ASSERT_TRUE(!cons.WaitForNewVideoFrame(0ULL, 20U, FrameWaitChannel::DShow),
                    "WaitForNewVideoFrame must return false on timeout when no frames published");

        std::vector<uint8_t> frame(160U * 90U * 3U / 2U, 0x33U);
        auto t0 = std::chrono::steady_clock::now();
        std::thread pub([&]() {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            prod.PublishNV12Frame(frame.data(), 160U, 90U, 5000ULL);
        });
        bool woke = cons.WaitForNewVideoFrame(0ULL, 250U, FrameWaitChannel::DShow);
        auto dt_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - t0)
                         .count();
        pub.join();
        ASSERT_TRUE(woke && dt_ms < 180, "WaitForNewVideoFrame must wake promptly when producer publishes");
        ASSERT_TRUE(!cons.WaitForNewVideoFrame(1ULL, 20U, FrameWaitChannel::Preview),
                    "WaitForNewVideoFrame must time out when seq == last_seen_seq");

        // The reader has consumed the previous chunk. Queue 20 ms of audio
        // leading the latest frame by 120 ms; check both endpoints and stereo.
        for (int i = 0; i < 960; ++i) {
            in_chunk[2 * i] = static_cast<int16_t>(i);
            in_chunk[2 * i + 1] = static_cast<int16_t>(-i);
        }
        prod.PublishNV12Frame(frame.data(), 160U, 90U, 1000000000ULL);
        prod.PushAudioPcmS16LE(in_chunk.data(), 960, 1120000000ULL);
        ASSERT_TRUE(cons.ReadAudioPcmS16LE(out_chunk.data(), 480) == 480, "Slew output length");
        ASSERT_TRUE(out_chunk[958] == 477 && out_chunk[959] == -477, "Slew stereo endpoints");
        ASSERT_TRUE(cons.ReadAudioPcmS16LE(out_chunk.data(), 480) == 480 && out_chunk[0] == 478,
                    "Slew cursor continuity");
        cons.Close();
        prod.Close();
    }

    return true;
}

bool TestAudioSlewPolicy() {
    ASSERT_TRUE(AudioSlew(1100000000, 1000000000, 0, 960, 480) == -2, "Slow leading audio");
    ASSERT_TRUE(AudioSlew(1000000000, 1100000000, 0, 960, 480) == 2, "Catch up lagging audio");
    ASSERT_TRUE(AudioSlew(1000000000, 1100000000, 0, 480, 480) == 0, "Never read ahead");
    ASSERT_TRUE(AudioSlew(1000000000, 1000000000, 0, 960, 480) == 0, "Ignore small jitter");
    ASSERT_TRUE(AudioSlew(1000000000, 1000000000, 200, 960, 480) == 0, "Ignore stale frames");
    ASSERT_TRUE(AudioSlew(1000000000, 9000000000, 0, 960, 480) == 0, "Ignore unrelated epochs");
    return true;
}

bool TestAndroidAudioGuardLaunchArgs() {
    AdbSessionConfig default_cfg;
    ASSERT_TRUE(default_cfg.audio_mode == AdbAudioCaptureMode::MutePhoneSmartPlayback,
                "Default Android ADB audio mode must avoid communication overrides");

    {
        auto a = BuildAdbServerAudioArgs(true, 34, AdbAudioCaptureMode::MutePhoneDirectOutput);
        ASSERT_TRUE(a.audio_extra_args == " audio_source=output",
                    "Android 14+ MutePhoneDirectOutput must use audio_source=output (REMOTE_SUBMIX)");
        ASSERT_TRUE(a.guard_mode == "submix",
                    "Android 14+ MutePhoneDirectOutput must enable submix AudioRoutingGuard");
    }
    {
        auto a = BuildAdbServerAudioArgs(true, 34, AdbAudioCaptureMode::MutePhoneSmartPlayback);
        ASSERT_TRUE(a.audio_extra_args == " audio_source=playback audio_dup=false",
                    "Android 14+ MutePhoneSmartPlayback must use playback loopback");
        ASSERT_TRUE(a.guard_mode == "monitor",
                    "Android 14+ MutePhoneSmartPlayback must enable monitor AudioGuard");
    }
    {
        auto a = BuildAdbServerAudioArgs(true, 35, AdbAudioCaptureMode::PhoneAndPcDual);
        ASSERT_TRUE(a.audio_extra_args == " audio_source=playback audio_dup=true",
                    "Android 15+ PhoneAndPcDual must use playback audio_dup=true");
        ASSERT_TRUE(a.guard_mode == "monitor",
                    "Android 15+ PhoneAndPcDual must enable monitor AudioGuard");
    }
    {
        auto a = BuildAdbServerAudioArgs(true, 31, AdbAudioCaptureMode::MutePhoneSmartPlayback);
        ASSERT_TRUE(a.audio_extra_args == " audio_source=output",
                    "Android 12 (< API 33) must fall back to audio_source=output");
        ASSERT_TRUE(a.guard_mode == "off", "No unsupported routing overrides on Android 12");
    }
    {
        auto game = BuildAdbServerAudioArgs(true, 35, AdbAudioCaptureMode::MediaOnlyOutput);
        ASSERT_TRUE(game.guard_mode == "media", "Game mode should protect communication routes");
        auto a = BuildAdbServerAudioArgs(false, 35, AdbAudioCaptureMode::MutePhoneDirectOutput);
        ASSERT_TRUE(a.audio_extra_args.empty(), "Video-only mode must not pass audio_source");
        ASSERT_TRUE(a.guard_mode == "off", "Video-only mode must disable AudioGuard");
    }

    return true;
}

}  // namespace

int main() {
    std::cout << "[TJCap] Running unified iOS & Android protocol, USB gating, updater, preview, screenshot, telemetry, diagnostics, standalone pairing & language tests...\n";
    if (!TestExactQuickTimeHexVectors()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestExactQuickTimeHexVectors\n";
    if (!TestSpsResolutionAndAvccConversion()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestSpsResolutionAndAvccConversion\n";
    if (!TestFragmentedHandshakeAndMediaSession()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestFragmentedHandshakeAndMediaSession\n";
    if (!Test2KPlusAdaptiveAspectAndMultiReaderIpc()) return EXIT_FAILURE;
    std::cout << "  [PASS] Test2KPlusAdaptiveAspectAndMultiReaderIpc\n";
    if (!TestUsbSpeedResolutionGatingAndMaxClamp()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestUsbSpeedResolutionGatingAndMaxClamp\n";
    if (!TestGitHubReleasesJsonAndSemVerUpdater()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestGitHubReleasesJsonAndSemVerUpdater\n";
    if (!TestPreviewDownscaleAndFullResScreenshotPipeline()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestPreviewDownscaleAndFullResScreenshotPipeline\n";
    if (!TestStreamHealthTelemetryAndGrading()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestStreamHealthTelemetryAndGrading\n";
    if (!TestFaultDiagnosticsAndRedaction()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestFaultDiagnosticsAndRedaction\n";
    if (!TestLanguageSettingsAndEnglishLocalization()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestLanguageSettingsAndEnglishLocalization\n";
    if (!TestUsbDeviceFilterSafetyRules()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestUsbDeviceFilterSafetyRules\n";
    if (!TestStandaloneItunesFreePairingEngine()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestStandaloneItunesFreePairingEngine\n";
    if (!TestAndroidProtocolAdbAoaAndSafety()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestAndroidProtocolAdbAoaAndSafety\n";
    if (!TestPipelineStageTraceAndPinpoint()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestPipelineStageTraceAndPinpoint\n";
    if (!TestBatch1SmoothnessOptimizations()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestBatch1SmoothnessOptimizations\n";
    if (!TestBatch2PerformanceOptimizations()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestBatch2PerformanceOptimizations\n";
    if (!TestFrameTimeGraphClassificationAndShmRing()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestFrameTimeGraphClassificationAndShmRing\n";
    if (!TestAudioSlewPolicy()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestAudioSlewPolicy\n";
    if (!TestAndroidAudioGuardLaunchArgs()) return EXIT_FAILURE;
    std::cout << "  [PASS] TestAndroidAudioGuardLaunchArgs\n";
    std::cout << "[TJCap] All tests passed successfully!\n";
    return EXIT_SUCCESS;
}
