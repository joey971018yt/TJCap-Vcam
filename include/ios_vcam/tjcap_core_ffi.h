#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct TjCapRsScrcpyVideoParser TjCapRsScrcpyVideoParser;
typedef struct TjCapRsScrcpyAudioParser TjCapRsScrcpyAudioParser;
typedef struct TjCapRsAoaParser TjCapRsAoaParser;

typedef void (*TjCapRsDeviceMetaCb)(void* ctx, const uint8_t* name_ptr, size_t name_len);
typedef void (*TjCapRsVideoPacketCb)(
    void* ctx,
    const uint8_t* data_ptr,
    size_t data_len,
    uint64_t pts_ns,
    uint32_t width,
    uint32_t height,
    uint8_t is_config,
    uint8_t is_keyframe);
typedef void (*TjCapRsAudioDisabledCb)(void* ctx, uint8_t is_error);
typedef void (*TjCapRsAudioPacketCb)(
    void* ctx,
    const uint8_t* pcm_ptr,
    size_t pcm_len,
    uint64_t pts_ns);
typedef void (*TjCapRsAoaHelloCb)(
    void* ctx,
    const uint8_t* model_ptr,
    size_t model_len,
    int32_t sdk_int,
    uint32_t width,
    uint32_t height);
typedef void (*TjCapRsAoaAudioDisabledCb)(void* ctx, int32_t sdk_int);
typedef void (*TjCapRsBytesSinkCb)(void* ctx, const uint8_t* data_ptr, size_t data_len);

uint32_t tjcap_rs_core_abi_version(void);
uint8_t tjcap_rs_contains_h264_sps_nalu(const uint8_t* ptr, size_t len);

TjCapRsScrcpyVideoParser* tjcap_rs_scrcpy_video_new(uint8_t expect_dummy_byte);
void tjcap_rs_scrcpy_video_free(TjCapRsScrcpyVideoParser* parser);
void tjcap_rs_scrcpy_video_reset(TjCapRsScrcpyVideoParser* parser, uint8_t expect_dummy_byte);
uint8_t tjcap_rs_scrcpy_video_feed(
    TjCapRsScrcpyVideoParser* parser,
    const uint8_t* data_ptr,
    size_t data_len,
    void* cb_ctx,
    TjCapRsDeviceMetaCb on_device_meta,
    TjCapRsVideoPacketCb on_video_packet,
    uint8_t* err_buf,
    size_t err_buf_cap);
void tjcap_rs_scrcpy_video_get_state(
    const TjCapRsScrcpyVideoParser* parser,
    uint32_t* out_codec_id,
    uint32_t* out_width,
    uint32_t* out_height,
    uint64_t* out_frames,
    const uint8_t** out_name_ptr,
    size_t* out_name_len);

TjCapRsScrcpyAudioParser* tjcap_rs_scrcpy_audio_new(void);
void tjcap_rs_scrcpy_audio_free(TjCapRsScrcpyAudioParser* parser);
void tjcap_rs_scrcpy_audio_reset(TjCapRsScrcpyAudioParser* parser);
uint8_t tjcap_rs_scrcpy_audio_feed(
    TjCapRsScrcpyAudioParser* parser,
    const uint8_t* data_ptr,
    size_t data_len,
    void* cb_ctx,
    TjCapRsAudioDisabledCb on_disabled,
    TjCapRsAudioPacketCb on_audio_packet,
    uint8_t* err_buf,
    size_t err_buf_cap);
void tjcap_rs_scrcpy_audio_get_state(
    const TjCapRsScrcpyAudioParser* parser,
    uint8_t* out_disabled,
    uint32_t* out_codec_id,
    uint64_t* out_packets);

TjCapRsAoaParser* tjcap_rs_aoa_new(void);
void tjcap_rs_aoa_free(TjCapRsAoaParser* parser);
void tjcap_rs_aoa_reset(TjCapRsAoaParser* parser);
uint8_t tjcap_rs_aoa_feed(
    TjCapRsAoaParser* parser,
    const uint8_t* data_ptr,
    size_t data_len,
    void* cb_ctx,
    TjCapRsAoaHelloCb on_hello,
    TjCapRsVideoPacketCb on_video,
    TjCapRsAudioPacketCb on_audio,
    TjCapRsAoaAudioDisabledCb on_audio_disabled,
    uint8_t* err_buf,
    size_t err_buf_cap);
void tjcap_rs_aoa_get_state(
    const TjCapRsAoaParser* parser,
    int32_t* out_sdk,
    uint32_t* out_width,
    uint32_t* out_height,
    uint64_t* out_video_frames,
    uint64_t* out_audio_packets,
    const uint8_t** out_model_ptr,
    size_t* out_model_len);

void tjcap_rs_build_scrcpy_video_wire_header(
    const uint8_t* name_ptr,
    size_t name_len,
    uint8_t include_dummy_byte,
    uint32_t codec_id,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
void tjcap_rs_build_scrcpy_session_meta_record(
    uint32_t width,
    uint32_t height,
    uint8_t is_client_resize,
    uint8_t* out_12);
void tjcap_rs_build_scrcpy_frame_packet(
    const uint8_t* payload_ptr,
    size_t payload_len,
    uint64_t pts_us,
    uint8_t is_config,
    uint8_t is_keyframe,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
void tjcap_rs_build_tjcap_aoa_control_frame(
    uint8_t cmd,
    uint16_t max_fps,
    uint32_t max_dim,
    uint32_t video_bitrate_bps,
    uint8_t enable_audio,
    uint8_t lock_orientation,
    uint8_t* out_24);
void tjcap_rs_build_tjcap_aoa_stream_packet(
    uint8_t pkt_type,
    uint64_t pts_us_or_meta,
    const uint8_t* payload_ptr,
    size_t payload_len,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);

#ifdef __cplusplus
}
#endif
