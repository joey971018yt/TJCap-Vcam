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

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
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

    QtSessionConfig cfg;
    cfg.valeria_clean_status_bar = true;
    cfg.max_width = 3840;
    cfg.max_height = 3840;
    QtStreamSession session(
        cfg,
        [&](std::span<const uint8_t> pkt) {
            tx_packets.emplace_back(pkt.begin(), pkt.end());
            return true;
        },
        [&](const EncodedVideoPacket& v) { rx_videos.push_back(v); },
        [&](const DecodedPcmPacket& a) { rx_audios.push_back(a); });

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

    ASSERT_TRUE(session.IsStreaming(), "Session should enter streaming state after CVRP");
    ASSERT_TRUE(rx_videos.size() == 1 && rx_videos[0].is_keyframe, "Expected 1 decoded Annex-B keyframe");
    ASSERT_TRUE(rx_audios.size() == 1 && rx_audios[0].pcm_s16le.size() == 1920, "Expected 1920B PCM packet");
    ASSERT_TRUE(tx_packets.size() >= 10, "Expected handshake RPLY + HPD1/HPA1 + NEED packets");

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
      "url": "https://api.github.com/repos/joey971018yt/TJCap-for-iOS/releases/123456",
      "html_url": "https://github.com/joey971018yt/TJCap-for-iOS/releases/tag/v2.0.0",
      "tag_name": "v2.0.0",
      "name": "TJCap for iOS v2.0.0 \uD83D\uDE80",
      "draft": false,
      "prerelease": false,
      "published_at": "2026-11-27T02:00:00Z",
      "author": {
        "login": "joey971018yt",
        "html_url": "https://github.com/joey971018yt"
      },
      "body": "## What's New\r\n- Fast WinHTTP updater\n- SHA-256 verification",
      "assets": [
        {
          "name": "TJCap-for-iOS-Portable-v2.0.0.zip",
          "size": 1480000,
          "digest": "sha256:73e2b1258f14c2c9ccfae1b544ea0fd7412ef7060ca1c6ed5bed4b095eac48ec",
          "browser_download_url": "https://github.com/joey971018yt/TJCap-for-iOS/releases/download/v2.0.0/TJCap-for-iOS-Portable-v2.0.0.zip",
          "uploader": { "html_url": "https://github.com/actions-user" }
        },
        {
          "name": "TJCap-for-iOS-Setup-v2.0.0.exe",
          "size": 2850000,
          "digest": "SHA256:4321E761BB1FFE42930028BD96AFEA0067A089D22DE0A7DB04FB76F4F7F51F99",
          "browser_download_url": "https://github.com/joey971018yt/TJCap-for-iOS/releases/download/v2.0.0/TJCap-for-iOS-Setup-v2.0.0.exe"
        }
      ]
    })JSON";

    GitHubReleaseInfo info;
    std::string err;
    ASSERT_TRUE(ParseGitHubReleaseJson(sample_github_json, info, &err),
                ("Failed to parse GitHub release JSON: " + err).c_str());
    ASSERT_TRUE(info.tag_name == "v2.0.0", "Parsed tag_name mismatch");
    ASSERT_TRUE(info.html_url == "https://github.com/joey971018yt/TJCap-for-iOS/releases/tag/v2.0.0",
                "Top-level html_url must not collide with nested author.html_url");
    ASSERT_TRUE(info.title.find("\xF0\x9F\x9A\x80") != std::string::npos,
                "UTF-16 surrogate pair \\uD83D\\uDE80 should decode to UTF-8 rocket emoji");
    ASSERT_TRUE(!info.draft && !info.prerelease, "Draft/prerelease flags should be false");
    ASSERT_TRUE(info.assets.size() == 2, "Expected 2 parsed release assets");
    ASSERT_TRUE(info.setup_exe.name == "TJCap-for-iOS-Setup-v2.0.0.exe" && info.setup_exe.size_bytes == 2850000ULL,
                "Setup.exe asset selection mismatch");
    ASSERT_TRUE(info.setup_exe.sha256_hex == "4321e761bb1ffe42930028bd96afea0067a089d22de0a7db04fb76f4f7f51f99",
                "Expected normalized lowercase 64-char SHA-256 hex for Setup.exe");
    ASSERT_TRUE(info.portable_zip.name == "TJCap-for-iOS-Portable-v2.0.0.zip" &&
                    info.portable_zip.size_bytes == 1480000ULL,
                "Portable.zip asset selection mismatch");
    ASSERT_TRUE(IsRemoteVersionNewer("1.9.0", info.tag_name), "v2.0.0 should be detected as newer than 1.9.0");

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
        "TJCap-for-iOS",
        "2.0.0",
        DiagCode::E301_IosNotTrustedOrLocked,
        "User C:\\Users\\Alice\\Desktop Serial=00008130-0011223344556677");
    ASSERT_TRUE(
        gh_url.rfind("https://github.com/joey971018yt/TJCap-for-iOS/issues/new?title=", 0) == 0,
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
        "TJCap-for-iOS",
        "2.0.0",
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

#ifdef _WIN32
    // On Windows (MSVC CI & MinGW), also exercise real Windows CNG BCrypt 2048-bit RSA keygen + X.509 signing!
    IosPairRecord real_win_rec;
    std::string win_err;
    ASSERT_TRUE(
        GenerateIosPairRecordForDevice(
            pub_pem,
            "B0911AB5-84F7-436F-936E-DEA460F6EA3A",
            "5D9462DF-AB7D-486E-823F-B5C19BF3BF80",
            real_win_rec,
            &win_err),
        ("Windows BCrypt GenerateIosPairRecordForDevice failed: " + win_err).c_str());
    ASSERT_TRUE(real_win_rec.IsValidForSession() && !real_win_rec.root_private_key_pem.empty() &&
                    !real_win_rec.host_private_key_pem.empty(),
                "BCrypt generated PairRecord missing required PEM certificates/keys");
#endif

    // 3. Simulated iPhone usbmux v2 (0xFEEDFACE) + pseudo-TCP port 62078 + lockdownd interactive Trust flow!
    // Simulates:
    //   - MUX_PROTO_VERSION (v2.0) -> expects MUX_PROTO_SETUP (0x07)
    //   - TCP SYN -> replies SYN+ACK -> receives ACK
    //   - QueryType -> "com.apple.mobile.lockdown"
    //   - GetValue(DevicePublicKey) -> first returns PasswordProtected, then returns pub_pem!
    //   - GetValue(WiFiAddress) -> "aa:bb:cc:dd:ee:ff"
    //   - SetValue(UntrustedHostBUID) -> ok
    //   - Pair -> first returns PairingDialogResponsePending, second returns Success + EscrowBag!
    //   - StartSession -> returns SessionID!
    std::deque<std::vector<uint8_t>> dev_to_host_queue;
    uint16_t sim_mux_tx_seq = 0;
    uint16_t sim_mux_rx_seq = 0;
    uint32_t sim_dev_seq = 5000U;
    bool got_v2_setup = false;
    int get_pubkey_calls = 0;
    int pair_calls = 0;
    bool start_session_succeeded = false;
    std::vector<uint8_t> sim_rx_plist_buf;

    auto push_mux_v2_pkt = [&](uint32_t proto, const std::vector<uint8_t>& body, bool v1_framing = false) {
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
            p[8] = 0xFE; p[9] = 0xED; p[10] = 0xFA; p[11] = 0xCE;
            p[12] = static_cast<uint8_t>((sim_mux_tx_seq >> 8) & 0xFFU);
            p[13] = static_cast<uint8_t>(sim_mux_tx_seq & 0xFFU);
            p[14] = static_cast<uint8_t>((sim_mux_rx_seq >> 8) & 0xFFU);
            p[15] = static_cast<uint8_t>(sim_mux_rx_seq & 0xFFU);
            ++sim_mux_tx_seq;
        }
        std::memcpy(p.data() + hdr_sz, body.data(), body.size());
        dev_to_host_queue.push_back(std::move(p));
    };

    auto push_sim_tcp = [&](uint16_t sport, uint16_t dport, uint32_t ack, uint8_t flags,
                            const std::vector<uint8_t>& payload) {
        std::vector<uint8_t> body(20 + payload.size(), 0);
        body[0] = static_cast<uint8_t>((sport >> 8) & 0xFFU);
        body[1] = static_cast<uint8_t>(sport & 0xFFU);
        body[2] = static_cast<uint8_t>((dport >> 8) & 0xFFU);
        body[3] = static_cast<uint8_t>(dport & 0xFFU);
        body[4] = static_cast<uint8_t>((sim_dev_seq >> 24) & 0xFFU);
        body[5] = static_cast<uint8_t>((sim_dev_seq >> 16) & 0xFFU);
        body[6] = static_cast<uint8_t>((sim_dev_seq >> 8) & 0xFFU);
        body[7] = static_cast<uint8_t>(sim_dev_seq & 0xFFU);
        body[8] = static_cast<uint8_t>((ack >> 24) & 0xFFU);
        body[9] = static_cast<uint8_t>((ack >> 16) & 0xFFU);
        body[10] = static_cast<uint8_t>((ack >> 8) & 0xFFU);
        body[11] = static_cast<uint8_t>(ack & 0xFFU);
        body[12] = (5U << 4);
        body[13] = flags;
        body[14] = 0x02; body[15] = 0x00;  // Window
        if (!payload.empty()) {
            std::memcpy(body.data() + 20, payload.data(), payload.size());
            sim_dev_seq += static_cast<uint32_t>(payload.size());
        }
        if ((flags & 0x02U) != 0) {
            sim_dev_seq += 1U;
        }
        push_mux_v2_pkt(6U, body, false);
    };

    UsbmuxRawIoCallbacks mock_io;
    mock_io.bulk_write = [&](std::span<const uint8_t> pkt) -> bool {
        if (pkt.size() < 8U) return false;
        uint32_t proto = (static_cast<uint32_t>(pkt[0]) << 24) |
                         (static_cast<uint32_t>(pkt[1]) << 16) |
                         (static_cast<uint32_t>(pkt[2]) << 8) |
                         static_cast<uint32_t>(pkt[3]);
        if (proto == 0U) {
            // Reply with MUX_PROTO_VERSION v2.0 (8-byte v1 framing for initial version packet)
            std::vector<uint8_t> vh(12, 0);
            vh[3] = 2U;  // major = 2
            push_mux_v2_pkt(0U, vh, true);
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
                        if (k == "DevicePublicKey") {
                            if (++get_pubkey_calls == 1) {
                                reply["Error"] = LockdownPlistNode("PasswordProtected");
                            } else {
                                reply["Value"] = LockdownPlistNode(pub_pem);
                            }
                        } else if (k == "WiFiAddress") {
                            reply["Value"] = LockdownPlistNode("aa:bb:cc:dd:ee:ff");
                        }
                    } else if (req_type == "SetValue") {
                        // UntrustedHostBUID ok
                    } else if (req_type == "Pair") {
                        if (++pair_calls == 1) {
                            reply["Error"] = LockdownPlistNode("PairingDialogResponsePending");
                        } else {
                            reply["EscrowBag"] = LockdownPlistNode(std::vector<uint8_t>{0x01, 0x02, 0x03});
                        }
                    } else if (req_type == "StartSession") {
                        reply["SessionID"] = LockdownPlistNode("SESSION-OK-1234");
                        reply["EnableSessionSSL"] = LockdownPlistNode(true);
                        start_session_succeeded = true;
                    }
                    push_sim_tcp(host_dport, host_sport, ack_num, 0x18U /* PSH|ACK */, FrameLockdownPacket(reply));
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

    std::string test_udid = "00008130-UNITTESTPAIR9999";
    DeleteCachedPairRecordForUdid(test_udid);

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
        out_rec.system_buid = std::string(buid);
        out_rec.host_id = std::string(hid);
        out_rec.root_certificate_pem = pem;
        out_rec.host_certificate_pem = pem;
        out_rec.device_certificate_pem = pem;
        return true;
    };

    std::vector<std::string> pair_logs;
    StandalonePairOutcome outcome = RunLockdownTrustHandshake(
        mux_client,
        test_udid,
        nullptr,
        [&](std::string_view m) { pair_logs.emplace_back(m); },
        &mux_err,
        synth_cert_gen);

    ASSERT_TRUE(outcome == StandalonePairOutcome::PairedAndVerified,
                ("RunLockdownTrustHandshake failed: " + mux_err).c_str());
    ASSERT_TRUE(get_pubkey_calls == 2 && pair_calls == 2 && start_session_succeeded,
                "Expected unlock retry + Trust prompt retry + StartSession verification");
    ASSERT_TRUE(LoadCachedPairRecordForUdid(test_udid).has_value(),
                "PairRecord should be persisted for subsequent fast-path StartSession");

    // Second run on the same UDID must hit the fast-path StartSession without calling Pair again!
    int prev_pair_calls = pair_calls;
    StandalonePairOutcome fast_outcome = RunLockdownTrustHandshake(
        mux_client, test_udid, nullptr, nullptr, &mux_err, synth_cert_gen);
    ASSERT_TRUE(fast_outcome == StandalonePairOutcome::PairedAndVerified && pair_calls == prev_pair_calls,
                "Cached PairRecord must verify via fast-path StartSession without re-prompting Trust");

    DeleteCachedPairRecordForUdid(test_udid);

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
                "Default Android audio policy must be PC-only Smart Playback loopback");
    ASSERT_TRUE(std::string(IOS_VCAM_VER_DISPLAY_STR) == "3.0.0",
                "Unified TJCap version must be 3.0.0");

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
    std::cout << "[TJCap] All tests passed successfully!\n";
    return EXIT_SUCCESS;
}
