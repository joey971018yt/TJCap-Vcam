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

/* ============================================================================
 * Phase 3: Lockdown XML Plist, SemVer/GitHub JSON Updater & Diagnostics FFI
 * ============================================================================ */

typedef struct TjCapRsPlistNode TjCapRsPlistNode;
typedef struct TjCapRsReleaseInfo TjCapRsReleaseInfo;
typedef struct TjCapRsPipelineTrace TjCapRsPipelineTrace;

typedef struct TjCapRsSemVer {
    int32_t major;
    int32_t minor;
    int32_t patch;
    int32_t build;
    uint8_t is_prerelease;
    uint8_t valid;
} TjCapRsSemVer;

void tjcap_rs_base64_encode(
    const uint8_t* data_ptr,
    size_t data_len,
    uint8_t wrap_64,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
uint8_t tjcap_rs_base64_decode(
    const uint8_t* b64_ptr,
    size_t b64_len,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);

TjCapRsPlistNode* tjcap_rs_plist_node_new_none(void);
TjCapRsPlistNode* tjcap_rs_plist_node_new_bool(uint8_t v);
TjCapRsPlistNode* tjcap_rs_plist_node_new_int(int64_t v);
TjCapRsPlistNode* tjcap_rs_plist_node_new_string(const uint8_t* ptr, size_t len);
TjCapRsPlistNode* tjcap_rs_plist_node_new_data(const uint8_t* ptr, size_t len);
TjCapRsPlistNode* tjcap_rs_plist_node_new_dict(void);
TjCapRsPlistNode* tjcap_rs_plist_node_new_array(void);
void tjcap_rs_plist_node_free(TjCapRsPlistNode* node);
void tjcap_rs_plist_dict_insert(
    TjCapRsPlistNode* dict_node,
    const uint8_t* key_ptr,
    size_t key_len,
    TjCapRsPlistNode* val_owned);
void tjcap_rs_plist_array_push(TjCapRsPlistNode* arr_node, TjCapRsPlistNode* elem_owned);
void tjcap_rs_plist_serialize_xml(
    const TjCapRsPlistNode* root_dict_node,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
void tjcap_rs_plist_frame_packet(
    const TjCapRsPlistNode* root_dict_node,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
TjCapRsPlistNode* tjcap_rs_plist_parse_xml(
    const uint8_t* xml_ptr,
    size_t xml_len,
    uint8_t* err_buf,
    size_t err_buf_cap);
TjCapRsPlistNode* tjcap_rs_plist_try_pop_packet(
    const uint8_t* rx_ptr,
    size_t rx_len,
    size_t* out_consumed,
    uint8_t* out_clear_all,
    uint8_t* err_buf,
    size_t err_buf_cap);
uint8_t tjcap_rs_plist_node_kind(const TjCapRsPlistNode* node);
uint8_t tjcap_rs_plist_node_as_bool(const TjCapRsPlistNode* node);
int64_t tjcap_rs_plist_node_as_int(const TjCapRsPlistNode* node);
void tjcap_rs_plist_node_as_bytes(
    const TjCapRsPlistNode* node,
    const uint8_t** out_ptr,
    size_t* out_len);
size_t tjcap_rs_plist_dict_len(const TjCapRsPlistNode* node);
uint8_t tjcap_rs_plist_dict_entry_at(
    const TjCapRsPlistNode* node,
    size_t idx,
    const uint8_t** out_key_ptr,
    size_t* out_key_len,
    const TjCapRsPlistNode** out_val_ref);
size_t tjcap_rs_plist_array_len(const TjCapRsPlistNode* node);
const TjCapRsPlistNode* tjcap_rs_plist_array_elem_at(const TjCapRsPlistNode* node, size_t idx);

void tjcap_rs_upd_parse_semver(const uint8_t* str_ptr, size_t str_len, TjCapRsSemVer* out_sv);
int32_t tjcap_rs_upd_compare_semver(const TjCapRsSemVer* a, const TjCapRsSemVer* b);
uint8_t tjcap_rs_upd_is_remote_newer(
    const uint8_t* cur_ptr,
    size_t cur_len,
    const uint8_t* rem_ptr,
    size_t rem_len);
TjCapRsReleaseInfo* tjcap_rs_upd_parse_release_json(
    const uint8_t* json_ptr,
    size_t json_len,
    uint8_t* err_buf,
    size_t err_buf_cap);
void tjcap_rs_upd_release_free(TjCapRsReleaseInfo* ptr);
void tjcap_rs_upd_release_get_meta(
    const TjCapRsReleaseInfo* ptr,
    const uint8_t** out_tag_ptr,
    size_t* out_tag_len,
    const uint8_t** out_title_ptr,
    size_t* out_title_len,
    const uint8_t** out_html_ptr,
    size_t* out_html_len,
    const uint8_t** out_pub_ptr,
    size_t* out_pub_len,
    const uint8_t** out_body_ptr,
    size_t* out_body_len,
    uint8_t* out_draft,
    uint8_t* out_prerelease,
    size_t* out_asset_count);
uint8_t tjcap_rs_upd_release_get_asset(
    const TjCapRsReleaseInfo* ptr,
    int32_t selector,
    const uint8_t** out_name_ptr,
    size_t* out_name_len,
    const uint8_t** out_url_ptr,
    size_t* out_url_len,
    uint64_t* out_size,
    const uint8_t** out_sha_ptr,
    size_t* out_sha_len);

uint16_t tjcap_rs_diag_parse_code_token(const uint8_t* tok_ptr, size_t tok_len);
uint16_t tjcap_rs_diag_classify_error(const uint8_t* err_ptr, size_t err_len);
void tjcap_rs_diag_format_host_line(
    uint16_t code,
    uint8_t sev,
    const uint8_t* detail_ptr,
    size_t detail_len,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
uint8_t tjcap_rs_diag_parse_host_line(
    const uint8_t* line_ptr,
    size_t line_len,
    uint16_t* out_code,
    uint8_t* out_sev,
    void* cb_ctx,
    TjCapRsBytesSinkCb detail_sink);
void tjcap_rs_diag_format_stage_line(
    uint8_t stage_num,
    uint8_t state,
    const uint8_t* detail_ptr,
    size_t detail_len,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
TjCapRsPipelineTrace* tjcap_rs_diag_trace_new(void);
TjCapRsPipelineTrace* tjcap_rs_diag_analyze_trace(const uint8_t* log_ptr, size_t log_len);
void tjcap_rs_diag_trace_free(TjCapRsPipelineTrace* ptr);
void tjcap_rs_diag_trace_get_summary(
    const TjCapRsPipelineTrace* ptr,
    uint8_t* out_has_session,
    int32_t* out_failed,
    int32_t* out_waiting,
    int32_t* out_last_passed,
    int32_t* out_attempts,
    int32_t* out_prior_failed,
    int32_t* out_prior_furthest,
    const uint8_t** out_prior_detail_ptr,
    size_t* out_prior_detail_len);
uint8_t tjcap_rs_diag_trace_get_stage(
    const TjCapRsPipelineTrace* ptr,
    size_t idx,
    uint8_t* out_stage_num,
    uint8_t* out_state,
    const uint8_t** out_detail_ptr,
    size_t* out_detail_len);
void tjcap_rs_diag_trace_set_summary(
    TjCapRsPipelineTrace* ptr,
    uint8_t has_session,
    int32_t failed,
    int32_t waiting,
    int32_t last_passed,
    int32_t attempts,
    int32_t prior_failed,
    int32_t prior_furthest,
    const uint8_t* prior_detail_ptr,
    size_t prior_detail_len);
void tjcap_rs_diag_trace_set_stage(
    TjCapRsPipelineTrace* ptr,
    size_t idx,
    uint8_t stage_num,
    uint8_t state,
    const uint8_t* detail_ptr,
    size_t detail_len);
void tjcap_rs_diag_format_trace_report(
    const TjCapRsPipelineTrace* ptr,
    uint8_t is_en,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
void tjcap_rs_diag_describe_exit_code(
    uint32_t exit_code,
    uint8_t is_en,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
void tjcap_rs_diag_redact_text(
    const uint8_t* raw_ptr,
    size_t raw_len,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);
void tjcap_rs_diag_build_issue_url(
    const uint8_t* owner_ptr,
    size_t owner_len,
    const uint8_t* repo_ptr,
    size_t repo_len,
    const uint8_t* ver_ptr,
    size_t ver_len,
    uint16_t primary_code,
    const uint8_t* code_str_ptr,
    size_t code_str_len,
    const uint8_t* title_ptr,
    size_t title_len,
    const uint8_t* summary_ptr,
    size_t summary_len,
    uint8_t is_en,
    void* cb_ctx,
    TjCapRsBytesSinkCb sink);

/* ============================================================================
 * Phase 4: NV12 Scaling, Letterboxing & Bit-Exact SSE2 Color Conversion FFI
 * ============================================================================ */

typedef struct TjCapRsLetterboxRect {
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
} TjCapRsLetterboxRect;

void tjcap_rs_img_compute_aspect_fit_rect(
    uint32_t src_w,
    uint32_t src_h,
    uint32_t box_w,
    uint32_t box_h,
    TjCapRsLetterboxRect* out_rect);
void tjcap_rs_img_scale_and_letterbox_nv12(
    const uint8_t* src_y,
    uint32_t src_y_stride,
    const uint8_t* src_uv,
    uint32_t src_uv_stride,
    uint32_t src_w,
    uint32_t src_h,
    uint8_t* dst_nv12,
    uint32_t dst_w,
    uint32_t dst_h);
void tjcap_rs_img_resize_nv12_fast(
    const uint8_t* src_nv12,
    uint32_t src_w,
    uint32_t src_h,
    uint8_t* dst_nv12,
    uint32_t dst_w,
    uint32_t dst_h);
void tjcap_rs_img_convert_nv12_to_yuy2(
    const uint8_t* src_nv12,
    uint32_t width,
    uint32_t height,
    uint8_t* dst_yuy2);
void tjcap_rs_img_convert_nv12_to_rgb24_bottom_up(
    const uint8_t* src_nv12,
    uint32_t width,
    uint32_t height,
    uint8_t* dst_bgr24);
void tjcap_rs_img_convert_nv12_to_bgra32_top_down(
    const uint8_t* src_nv12,
    uint32_t width,
    uint32_t height,
    uint8_t* dst_bgra);
void tjcap_rs_img_sample_nv12_to_bgra32_bilinear(
    const uint8_t* src_nv12,
    uint32_t src_w,
    uint32_t src_h,
    uint8_t* dst_bgra,
    uint32_t dst_w,
    uint32_t dst_h);
void tjcap_rs_img_generate_animated_color_bars_nv12(
    uint8_t* dst_nv12,
    uint32_t width,
    uint32_t height,
    uint64_t frame_index);

/* ============================================================================
 * Phase 5: Shared IPC Ring Buffer & Frame-Time Graph Statistics FFI
 * ============================================================================ */

typedef struct TjCapRsFrameTimeSample {
    uint64_t frame_seq;
    uint32_t frame_interval_us;
    uint32_t pts_delta_us;
    uint32_t decode_us;
    uint32_t pipeline_us;
    uint16_t stream_flags;
    uint8_t cause;
    uint8_t flags;
    uint32_t reserved;
} TjCapRsFrameTimeSample;

typedef struct TjCapRsFrameTimeWindowStats {
    size_t sample_count;
    double avg_frame_ms;
    double p99_frame_ms;
    double low_1pct_fps;
    double max_frame_ms;
    double avg_pipeline_ms;
    double max_pipeline_ms;
    double avg_usb_jitter_ms;
    double max_usb_jitter_ms;
    uint32_t smooth_count;
    uint32_t vfr_count;
    uint32_t usb_jitter_count;
    uint32_t pc_load_count;
    uint8_t dominant_cause;
} TjCapRsFrameTimeWindowStats;

typedef struct TjCapRsStreamHealthEmaState {
    uint64_t prev_mono_ms;
    uint64_t prev_frames;
    uint64_t prev_bytes;
    double ema_fps;
    double ema_mbps;
    double peak_mbps;
} TjCapRsStreamHealthEmaState;

typedef struct TjCapRsFramePublishTrackerState {
    uint64_t prev_publish_us;
    uint64_t prev_pts_ns;
    uint32_t prev_dropped_frames;
    uint32_t prev_stream_flags;
} TjCapRsFramePublishTrackerState;

void tjcap_rs_ipc_align_adaptive_dimensions(
    uint32_t in_w,
    uint32_t in_h,
    uint32_t* out_w,
    uint32_t* out_h);
void tjcap_rs_ipc_clamp_adaptive_dimensions(
    uint32_t in_w,
    uint32_t in_h,
    uint32_t max_long_edge,
    uint32_t* out_w,
    uint32_t* out_h);
uint8_t tjcap_rs_ipc_evaluate_stream_health_grade(
    uint8_t active,
    uint8_t waiting_first_frame,
    uint8_t mock_source,
    double fps,
    double bitrate_mbps,
    double decode_latency_ms,
    double pipeline_latency_ms,
    uint64_t last_frame_age_ms);
void tjcap_rs_ipc_update_stream_health_ema(
    TjCapRsStreamHealthEmaState* state,
    uint64_t now_ms,
    uint64_t cur_frames,
    uint64_t cur_bytes,
    uint64_t age_ms,
    double host_fps,
    double host_mbps);
uint8_t tjcap_rs_ipc_classify_frame_time_sample(
    uint32_t frame_interval_us,
    uint32_t pts_delta_us,
    uint32_t decode_us,
    uint32_t pipeline_us,
    uint32_t stream_flags,
    uint8_t decode_drop_occurred);
void tjcap_rs_ipc_build_frame_time_sample(
    TjCapRsFramePublishTrackerState* tracker,
    uint64_t seq,
    uint64_t now_us,
    uint64_t pts_ns,
    uint32_t decode_latency_us,
    uint32_t pipeline_latency_us,
    uint32_t inst_decode_latency_us,
    uint32_t inst_pipeline_latency_us,
    uint32_t stream_flags,
    uint32_t dropped_frames,
    TjCapRsFrameTimeSample* out_sample);
void tjcap_rs_ipc_analyze_frame_time_window(
    const TjCapRsFrameTimeSample* samples_ptr,
    size_t sample_count,
    uint8_t high_refresh,
    uint8_t mock_source,
    uint64_t last_frame_age_ms,
    TjCapRsFrameTimeWindowStats* out_stats);
uint64_t tjcap_rs_ipc_audio_ring_write(
    int16_t* ring_samples,
    uint64_t wpos,
    const int16_t* src_samples,
    size_t stereo_frame_count);
size_t tjcap_rs_ipc_audio_ring_read(
    const int16_t* ring_samples,
    uint64_t wpos,
    uint64_t* io_read_cursor,
    uint8_t* io_initialized,
    int16_t* out_samples,
    size_t requested_stereo_frames);

#ifdef __cplusplus
}
#endif
