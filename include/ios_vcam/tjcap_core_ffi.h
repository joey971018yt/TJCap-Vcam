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

/* ============================================================================
 * Phase 2: iOS CoreMedia / QuickTime Codec & Streaming Session FFI
 * ============================================================================ */

typedef struct TjCapRsCmAvcConfig TjCapRsCmAvcConfig;
typedef struct TjCapRsCmFormatDesc TjCapRsCmFormatDesc;
typedef struct TjCapRsCmDict TjCapRsCmDict;
typedef struct TjCapRsQtSession TjCapRsQtSession;

typedef struct TjCapRsCmTime {
    uint64_t value;
    uint32_t timescale;
    uint32_t flags;
    uint64_t epoch;
} TjCapRsCmTime;

typedef struct TjCapRsNsNumber {
    uint8_t kind;
    uint32_t u32_val;
    uint64_t u64_val;
    double f64_val;
} TjCapRsNsNumber;

typedef struct TjCapRsAsbd {
    double sample_rate;
    uint32_t format_id;
    uint32_t format_flags;
    uint32_t bytes_per_packet;
    uint32_t frames_per_packet;
    uint32_t bytes_per_frame;
    uint32_t channels_per_frame;
    uint32_t bits_per_channel;
    uint32_t reserved;
} TjCapRsAsbd;

typedef struct TjCapRsQtTelemetry {
    uint8_t ping_completed;
    uint8_t cwpa_completed;
    uint8_t afmt_completed;
    uint8_t cvrp_completed;
    uint64_t total_rx_bytes;
    uint64_t rx_packets_count;
    uint64_t resync_bytes_skipped;
    uint64_t tx_packets_count;
    uint64_t tx_bytes_count;
    uint64_t tx_fail_count;
    uint64_t feed_packets_count;
    uint64_t feed_parse_fail_count;
    uint64_t video_packets_count;
    uint64_t audio_packets_count;
    uint32_t last_rx_magic;
    uint32_t last_sync_subtype;
    uint32_t last_asyn_subtype;
    uint32_t negotiated_codec;
    uint32_t diag_width;
    uint32_t diag_height;
    uint32_t diag_sps_count;
    uint64_t device_audio_clock_ref;
    TjCapRsAsbd audio_format;
} TjCapRsQtTelemetry;

typedef void (*TjCapRsU32SliceSinkCb)(void* ctx, const uint32_t* data_ptr, size_t data_len);
typedef uint8_t (*TjCapRsQtSendPacketCb)(void* ctx, const uint8_t* pkt_ptr, size_t pkt_len);
typedef void (*TjCapRsQtVideoPacketCb)(
    void* ctx,
    const uint8_t* annexb_ptr,
    size_t annexb_len,
    uint32_t width,
    uint32_t height,
    uint64_t pts_ns,
    uint8_t is_keyframe,
    uint64_t video_packets_total);
typedef void (*TjCapRsQtAudioPacketCb)(
    void* ctx,
    const uint8_t* pcm_ptr,
    size_t pcm_len,
    uint32_t sample_rate,
    uint32_t channels,
    uint64_t pts_ns,
    uint64_t audio_packets_total);
typedef void (*TjCapRsQtStageLogCb)(
    void* ctx,
    uint8_t stage,
    uint8_t state,
    const uint8_t* msg_ptr,
    size_t msg_len);

void tjcap_rs_cm_serialize_cmtime(const TjCapRsCmTime* t, uint8_t* out_24);
uint8_t tjcap_rs_cm_parse_cmtime(const uint8_t* data_ptr, size_t data_len, TjCapRsCmTime* out_t);
void tjcap_rs_cm_serialize_nsnumber(
    const TjCapRsNsNumber* num,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
uint8_t tjcap_rs_cm_parse_nsnumber(const uint8_t* data_ptr, size_t data_len, TjCapRsNsNumber* out_num);
void tjcap_rs_cm_serialize_asbd_ranged(const TjCapRsAsbd* asbd, uint8_t* out_56);
uint8_t tjcap_rs_cm_parse_asbd(const uint8_t* data_ptr, size_t data_len, TjCapRsAsbd* out_asbd);

uint8_t tjcap_rs_cm_parse_h264_sps_dimensions(
    const uint8_t* data_ptr,
    size_t data_len,
    uint32_t* out_w,
    uint32_t* out_h);
TjCapRsCmAvcConfig* tjcap_rs_cm_parse_avcc(const uint8_t* data_ptr, size_t data_len);
void tjcap_rs_cm_avcc_free(TjCapRsCmAvcConfig* ptr);
void tjcap_rs_cm_avcc_get_info(
    const TjCapRsCmAvcConfig* ptr,
    uint8_t* out_nal_len_size,
    uint32_t* out_w,
    uint32_t* out_h,
    size_t* out_sps_count,
    size_t* out_pps_count);
uint8_t tjcap_rs_cm_avcc_get_sps(
    const TjCapRsCmAvcConfig* ptr,
    size_t idx,
    const uint8_t** out_ptr,
    size_t* out_len);
uint8_t tjcap_rs_cm_avcc_get_pps(
    const TjCapRsCmAvcConfig* ptr,
    size_t idx,
    const uint8_t** out_ptr,
    size_t* out_len);
void tjcap_rs_cm_convert_avcc_to_annexb(
    const uint8_t* sample_ptr,
    size_t sample_len,
    uint8_t nal_length_size,
    const uint8_t* const* sps_ptrs,
    const size_t* sps_lens,
    size_t sps_count,
    const uint8_t* const* pps_ptrs,
    const size_t* pps_lens,
    size_t pps_count,
    uint8_t only_prepend_on_idr,
    uint8_t* out_is_keyframe,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);

TjCapRsCmFormatDesc* tjcap_rs_cm_parse_format_description(const uint8_t* data_ptr, size_t data_len);
void tjcap_rs_cm_format_desc_free(TjCapRsCmFormatDesc* ptr);
void tjcap_rs_cm_format_desc_get_info(
    const TjCapRsCmFormatDesc* ptr,
    uint32_t* out_media_type,
    uint32_t* out_width,
    uint32_t* out_height,
    uint32_t* out_codec,
    TjCapRsAsbd* out_asbd,
    const TjCapRsCmAvcConfig** out_avcc_ref);

uint8_t tjcap_rs_cm_parse_sample_buffer_view(
    const uint8_t* data_ptr,
    size_t data_len,
    TjCapRsCmTime* out_pts,
    uint32_t* out_num_samples,
    size_t* out_sdat_offset,
    size_t* out_sdat_len,
    TjCapRsCmFormatDesc** out_fd_owned);
uint8_t tjcap_rs_cm_parse_sample_buffer(
    const uint8_t* data_ptr,
    size_t data_len,
    TjCapRsCmTime* out_pts,
    uint32_t* out_num_samples,
    size_t* out_sdat_offset,
    size_t* out_sdat_len,
    TjCapRsCmFormatDesc** out_fd_owned,
    void* cb_ctx,
    TjCapRsU32SliceSinkCb sizes_sink);

TjCapRsCmDict* tjcap_rs_cm_dict_new(void);
void tjcap_rs_cm_dict_free(TjCapRsCmDict* ptr);
void tjcap_rs_cm_dict_push_bool(
    TjCapRsCmDict* dict,
    const uint8_t* key_ptr,
    size_t key_len,
    uint8_t val);
void tjcap_rs_cm_dict_push_nsnumber(
    TjCapRsCmDict* dict,
    const uint8_t* key_ptr,
    size_t key_len,
    const TjCapRsNsNumber* num);
void tjcap_rs_cm_dict_push_string(
    TjCapRsCmDict* dict,
    const uint8_t* key_ptr,
    size_t key_len,
    const uint8_t* val_ptr,
    size_t val_len);
void tjcap_rs_cm_dict_push_data(
    TjCapRsCmDict* dict,
    const uint8_t* key_ptr,
    size_t key_len,
    const uint8_t* val_ptr,
    size_t val_len);
void tjcap_rs_cm_dict_push_dict(
    TjCapRsCmDict* dict,
    const uint8_t* key_ptr,
    size_t key_len,
    TjCapRsCmDict* child_owned);
void tjcap_rs_cm_dict_serialize(
    const TjCapRsCmDict* dict,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
TjCapRsCmDict* tjcap_rs_cm_dict_parse(const uint8_t* data_ptr, size_t data_len);
size_t tjcap_rs_cm_dict_entry_count(const TjCapRsCmDict* dict);
uint8_t tjcap_rs_cm_dict_entry_get(
    const TjCapRsCmDict* dict,
    size_t idx,
    const uint8_t** out_key_ptr,
    size_t* out_key_len,
    uint8_t* out_kind,
    uint8_t* out_bool,
    TjCapRsNsNumber* out_num,
    const uint8_t** out_bytes_ptr,
    size_t* out_bytes_len,
    const TjCapRsCmDict** out_sub_dict,
    const TjCapRsCmFormatDesc** out_format_desc);

void tjcap_rs_cm_build_ping_packet(uint8_t* out_16);
TjCapRsCmDict* tjcap_rs_cm_build_hpd1_dict(uint8_t valeria_clean_bar, uint32_t max_w, uint32_t max_h);
TjCapRsCmDict* tjcap_rs_cm_build_hpa1_dict(void);
void tjcap_rs_cm_build_asyn_dict_packet(
    uint32_t subtype,
    uint64_t clock_ref,
    const TjCapRsCmDict* dict,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
void tjcap_rs_cm_build_asyn_need_packet(uint64_t video_device_clock_ref, uint8_t* out_20);
void tjcap_rs_cm_build_asyn_hpd0_packet(uint8_t* out_20);
void tjcap_rs_cm_build_asyn_hpa0_packet(uint64_t audio_device_clock_ref, uint8_t* out_20);
void tjcap_rs_cm_build_rply_clock_ref(
    uint64_t correlation_id,
    uint64_t local_clock_ref,
    uint8_t* out_28);
void tjcap_rs_cm_build_rply_afmt_ok(
    uint64_t correlation_id,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
void tjcap_rs_cm_build_rply_cmtime(
    uint64_t correlation_id,
    const TjCapRsCmTime* time,
    uint8_t* out_44);
void tjcap_rs_cm_build_rply_skew(uint64_t correlation_id, double skew_hz, uint8_t* out_28);
void tjcap_rs_cm_build_rply_zero64(uint64_t correlation_id, uint8_t* out_24);

TjCapRsQtSession* tjcap_rs_qt_session_new(
    uint8_t valeria_clean_status_bar,
    uint32_t max_width,
    uint32_t max_height);
void tjcap_rs_qt_session_free(TjCapRsQtSession* session);
void tjcap_rs_qt_session_reset(TjCapRsQtSession* session);
uint8_t tjcap_rs_qt_session_feed(
    TjCapRsQtSession* session,
    const uint8_t* data_ptr,
    size_t data_len,
    void* cb_ctx,
    uint8_t has_send_fn,
    TjCapRsQtSendPacketCb on_send,
    TjCapRsQtVideoPacketCb on_video,
    TjCapRsQtAudioPacketCb on_audio,
    TjCapRsQtStageLogCb on_stage_log,
    TjCapRsQtTelemetry* out_telemetry);
void tjcap_rs_qt_session_get_telemetry(
    const TjCapRsQtSession* session,
    TjCapRsQtTelemetry* out_telemetry);
void tjcap_rs_qt_session_build_stop_packets(
    const TjCapRsQtSession* session,
    void* cb_ctx,
    TjCapRsBytesSinkCb on_packet);
void tjcap_rs_qt_format_diag_summary(
    const TjCapRsQtTelemetry* telemetry,
    void* cb_ctx,
    TjCapRsBytesSinkCb on_str);

#ifdef __cplusplus
}
#endif
