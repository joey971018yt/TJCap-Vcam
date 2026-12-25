//! Panic-safe C ABI surface for linking `tjcap_core` into C++ targets.
//!
//! # Safety Contract
//! All `extern "C"` functions taking raw pointers require callers (our C++ facade in
//! `src/protocol/android_stream_protocol.cpp`) to pass either null or valid pointers matching
//! the documented lifetime and byte length. Every entry point wraps execution in `catch_unwind`.

#![allow(clippy::missing_safety_doc, clippy::too_many_arguments)]

use crate::android_protocol::{
    build_scrcpy_frame_packet, build_scrcpy_session_meta_record, build_scrcpy_video_wire_header,
    build_tjcap_aoa_control_frame, build_tjcap_aoa_stream_packet, contains_h264_sps_nalu,
    ScrcpyAudioParser, ScrcpyVideoParser, TjCapAoaParser, TJCAP_AOA_CTRL_FRAME_BYTES,
};
use crate::TJCAP_RS_CORE_ABI_VERSION;

use std::ffi::c_void;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::slice;

pub type DeviceMetaCallback =
    Option<unsafe extern "C" fn(ctx: *mut c_void, name_ptr: *const u8, name_len: usize)>;

pub type VideoPacketCallback = Option<
    unsafe extern "C" fn(
        ctx: *mut c_void,
        data_ptr: *const u8,
        data_len: usize,
        pts_ns: u64,
        width: u32,
        height: u32,
        is_config: u8,
        is_keyframe: u8,
    ),
>;

pub type AudioDisabledCallback = Option<unsafe extern "C" fn(ctx: *mut c_void, is_error: u8)>;

pub type AudioPacketCallback =
    Option<unsafe extern "C" fn(ctx: *mut c_void, pcm_ptr: *const u8, pcm_len: usize, pts_ns: u64)>;

pub type AoaHelloCallback = Option<
    unsafe extern "C" fn(
        ctx: *mut c_void,
        model_ptr: *const u8,
        model_len: usize,
        sdk_int: i32,
        width: u32,
        height: u32,
    ),
>;

pub type AoaAudioDisabledCallback = Option<unsafe extern "C" fn(ctx: *mut c_void, sdk_int: i32)>;

pub type BytesSinkCallback =
    Option<unsafe extern "C" fn(ctx: *mut c_void, data_ptr: *const u8, data_len: usize)>;

fn write_error_buf(err_buf: *mut u8, err_buf_cap: usize, msg: &str) {
    if err_buf.is_null() || err_buf_cap == 0 {
        return;
    }
    let bytes = msg.as_bytes();
    let copy_len = bytes.len().min(err_buf_cap - 1);
    // SAFETY: Caller guarantees `err_buf` is valid for `err_buf_cap` writable bytes.
    unsafe {
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), err_buf, copy_len);
        *err_buf.add(copy_len) = 0;
    }
}

/// SAFETY: `ptr` must be valid for `len` readable bytes when `len > 0`.
unsafe fn slice_from_raw<'a>(ptr: *const u8, len: usize) -> &'a [u8] {
    if len == 0 || ptr.is_null() {
        &[]
    } else {
        // SAFETY: Upheld by caller contract.
        unsafe { slice::from_raw_parts(ptr, len) }
    }
}

#[no_mangle]
pub extern "C" fn tjcap_rs_core_abi_version() -> u32 {
    TJCAP_RS_CORE_ABI_VERSION
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_contains_h264_sps_nalu(ptr: *const u8, len: usize) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        let data = unsafe { slice_from_raw(ptr, len) };
        u8::from(contains_h264_sps_nalu(data))
    }))
    .unwrap_or(0)
}

// ============================================================================
// ScrcpyVideoParser FFI
// ============================================================================

#[no_mangle]
pub extern "C" fn tjcap_rs_scrcpy_video_new(expect_dummy_byte: u8) -> *mut ScrcpyVideoParser {
    catch_unwind(AssertUnwindSafe(|| {
        Box::into_raw(Box::new(ScrcpyVideoParser::new(expect_dummy_byte != 0)))
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_scrcpy_video_free(parser: *mut ScrcpyVideoParser) {
    if !parser.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            // SAFETY: `parser` was created by `tjcap_rs_scrcpy_video_new`.
            drop(unsafe { Box::from_raw(parser) });
        }));
    }
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_scrcpy_video_reset(
    parser: *mut ScrcpyVideoParser,
    expect_dummy_byte: u8,
) {
    if parser.is_null() {
        return;
    }
    let _ = catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: Valid mutable pointer from `tjcap_rs_scrcpy_video_new`.
        unsafe { &mut *parser }.reset(expect_dummy_byte != 0);
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_scrcpy_video_feed(
    parser: *mut ScrcpyVideoParser,
    data_ptr: *const u8,
    data_len: usize,
    cb_ctx: *mut c_void,
    on_device_meta: DeviceMetaCallback,
    on_video_packet: VideoPacketCallback,
    err_buf: *mut u8,
    err_buf_cap: usize,
) -> u8 {
    if parser.is_null() {
        write_error_buf(err_buf, err_buf_cap, "Null ScrcpyVideoParser handle.");
        return 0;
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: Caller guarantees valid parser pointer and readable input slice.
        let p = unsafe { &mut *parser };
        let chunk = unsafe { slice_from_raw(data_ptr, data_len) };
        p.feed_bytes(
            chunk,
            |name| {
                if let Some(cb) = on_device_meta {
                    let b = name.as_bytes();
                    // SAFETY: Callback provided by C++ facade.
                    unsafe { cb(cb_ctx, b.as_ptr(), b.len()) };
                }
            },
            |pkt| {
                if let Some(cb) = on_video_packet {
                    // SAFETY: Callback provided by C++ facade; slice valid for duration of call.
                    unsafe {
                        cb(
                            cb_ctx,
                            pkt.annexb_data.as_ptr(),
                            pkt.annexb_data.len(),
                            pkt.pts_ns,
                            pkt.width,
                            pkt.height,
                            u8::from(pkt.is_config),
                            u8::from(pkt.is_keyframe),
                        );
                    }
                }
            },
        )
    }));

    match result {
        Ok(Ok(())) => 1,
        Ok(Err(msg)) => {
            write_error_buf(err_buf, err_buf_cap, &msg);
            0
        }
        Err(_) => {
            write_error_buf(err_buf, err_buf_cap, "Internal panic in Rust ScrcpyVideoParser.");
            0
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_scrcpy_video_get_state(
    parser: *const ScrcpyVideoParser,
    out_codec_id: *mut u32,
    out_width: *mut u32,
    out_height: *mut u32,
    out_frames: *mut u64,
    out_name_ptr: *mut *const u8,
    out_name_len: *mut usize,
) {
    if parser.is_null() {
        return;
    }
    let _ = catch_unwind(AssertUnwindSafe(|| {
        // SAFETY: Caller guarantees valid const parser pointer and optional writable out pointers.
        let p = unsafe { &*parser };
        if !out_codec_id.is_null() {
            unsafe { *out_codec_id = p.codec_id() };
        }
        if !out_width.is_null() {
            unsafe { *out_width = p.session_width() };
        }
        if !out_height.is_null() {
            unsafe { *out_height = p.session_height() };
        }
        if !out_frames.is_null() {
            unsafe { *out_frames = p.frames_parsed() };
        }
        if !out_name_ptr.is_null() && !out_name_len.is_null() {
            let b = p.device_name().as_bytes();
            unsafe {
                *out_name_ptr = b.as_ptr();
                *out_name_len = b.len();
            }
        }
    }));
}

// ============================================================================
// ScrcpyAudioParser FFI
// ============================================================================

#[no_mangle]
pub extern "C" fn tjcap_rs_scrcpy_audio_new() -> *mut ScrcpyAudioParser {
    catch_unwind(AssertUnwindSafe(|| Box::into_raw(Box::new(ScrcpyAudioParser::new()))))
        .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_scrcpy_audio_free(parser: *mut ScrcpyAudioParser) {
    if !parser.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            // SAFETY: `parser` was created by `tjcap_rs_scrcpy_audio_new`.
            drop(unsafe { Box::from_raw(parser) });
        }));
    }
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_scrcpy_audio_reset(parser: *mut ScrcpyAudioParser) {
    if parser.is_null() {
        return;
    }
    let _ = catch_unwind(AssertUnwindSafe(|| {
        unsafe { &mut *parser }.reset();
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_scrcpy_audio_feed(
    parser: *mut ScrcpyAudioParser,
    data_ptr: *const u8,
    data_len: usize,
    cb_ctx: *mut c_void,
    on_disabled: AudioDisabledCallback,
    on_audio_packet: AudioPacketCallback,
    err_buf: *mut u8,
    err_buf_cap: usize,
) -> u8 {
    if parser.is_null() {
        write_error_buf(err_buf, err_buf_cap, "Null ScrcpyAudioParser handle.");
        return 0;
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let p = unsafe { &mut *parser };
        let chunk = unsafe { slice_from_raw(data_ptr, data_len) };
        p.feed_bytes(
            chunk,
            |is_err| {
                if let Some(cb) = on_disabled {
                    unsafe { cb(cb_ctx, u8::from(is_err)) };
                }
            },
            |pkt| {
                if let Some(cb) = on_audio_packet {
                    unsafe { cb(cb_ctx, pkt.pcm_s16le.as_ptr(), pkt.pcm_s16le.len(), pkt.pts_ns) };
                }
            },
        )
    }));

    match result {
        Ok(Ok(())) => 1,
        Ok(Err(msg)) => {
            write_error_buf(err_buf, err_buf_cap, &msg);
            0
        }
        Err(_) => {
            write_error_buf(err_buf, err_buf_cap, "Internal panic in Rust ScrcpyAudioParser.");
            0
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_scrcpy_audio_get_state(
    parser: *const ScrcpyAudioParser,
    out_disabled: *mut u8,
    out_codec_id: *mut u32,
    out_packets: *mut u64,
) {
    if parser.is_null() {
        return;
    }
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let p = unsafe { &*parser };
        if !out_disabled.is_null() {
            unsafe { *out_disabled = u8::from(p.is_disabled_by_device()) };
        }
        if !out_codec_id.is_null() {
            unsafe { *out_codec_id = p.codec_id() };
        }
        if !out_packets.is_null() {
            unsafe { *out_packets = p.packets_parsed() };
        }
    }));
}

// ============================================================================
// TjCapAoaParser FFI
// ============================================================================

#[no_mangle]
pub extern "C" fn tjcap_rs_aoa_new() -> *mut TjCapAoaParser {
    catch_unwind(AssertUnwindSafe(|| Box::into_raw(Box::new(TjCapAoaParser::new()))))
        .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_aoa_free(parser: *mut TjCapAoaParser) {
    if !parser.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| {
            drop(unsafe { Box::from_raw(parser) });
        }));
    }
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_aoa_reset(parser: *mut TjCapAoaParser) {
    if parser.is_null() {
        return;
    }
    let _ = catch_unwind(AssertUnwindSafe(|| {
        unsafe { &mut *parser }.reset();
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_aoa_feed(
    parser: *mut TjCapAoaParser,
    data_ptr: *const u8,
    data_len: usize,
    cb_ctx: *mut c_void,
    on_hello: AoaHelloCallback,
    on_video: VideoPacketCallback,
    on_audio: AudioPacketCallback,
    on_audio_disabled: AoaAudioDisabledCallback,
    err_buf: *mut u8,
    err_buf_cap: usize,
) -> u8 {
    if parser.is_null() {
        write_error_buf(err_buf, err_buf_cap, "Null TjCapAoaParser handle.");
        return 0;
    }
    let result = catch_unwind(AssertUnwindSafe(|| {
        let p = unsafe { &mut *parser };
        let chunk = unsafe { slice_from_raw(data_ptr, data_len) };
        p.feed_usb_bulk_bytes(
            chunk,
            |model, sdk, w, h| {
                if let Some(cb) = on_hello {
                    let b = model.as_bytes();
                    unsafe { cb(cb_ctx, b.as_ptr(), b.len(), sdk, w, h) };
                }
            },
            |pkt| {
                if let Some(cb) = on_video {
                    unsafe {
                        cb(
                            cb_ctx,
                            pkt.annexb_data.as_ptr(),
                            pkt.annexb_data.len(),
                            pkt.pts_ns,
                            pkt.width,
                            pkt.height,
                            u8::from(pkt.is_config),
                            u8::from(pkt.is_keyframe),
                        );
                    }
                }
            },
            |pkt| {
                if let Some(cb) = on_audio {
                    unsafe { cb(cb_ctx, pkt.pcm_s16le.as_ptr(), pkt.pcm_s16le.len(), pkt.pts_ns) };
                }
            },
            |sdk| {
                if let Some(cb) = on_audio_disabled {
                    unsafe { cb(cb_ctx, sdk) };
                }
            },
        )
    }));

    match result {
        Ok(Ok(())) => 1,
        Ok(Err(msg)) => {
            write_error_buf(err_buf, err_buf_cap, &msg);
            0
        }
        Err(_) => {
            write_error_buf(err_buf, err_buf_cap, "Internal panic in Rust TjCapAoaParser.");
            0
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_aoa_get_state(
    parser: *const TjCapAoaParser,
    out_sdk: *mut i32,
    out_width: *mut u32,
    out_height: *mut u32,
    out_video_frames: *mut u64,
    out_audio_packets: *mut u64,
    out_model_ptr: *mut *const u8,
    out_model_len: *mut usize,
) {
    if parser.is_null() {
        return;
    }
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let p = unsafe { &*parser };
        if !out_sdk.is_null() {
            unsafe { *out_sdk = p.android_sdk() };
        }
        if !out_width.is_null() {
            unsafe { *out_width = p.session_width() };
        }
        if !out_height.is_null() {
            unsafe { *out_height = p.session_height() };
        }
        if !out_video_frames.is_null() {
            unsafe { *out_video_frames = p.video_frames_parsed() };
        }
        if !out_audio_packets.is_null() {
            unsafe { *out_audio_packets = p.audio_packets_parsed() };
        }
        if !out_model_ptr.is_null() && !out_model_len.is_null() {
            let b = p.device_model().as_bytes();
            unsafe {
                *out_model_ptr = b.as_ptr();
                *out_model_len = b.len();
            }
        }
    }));
}

// ============================================================================
// Wire Builder FFI
// ============================================================================

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_build_scrcpy_video_wire_header(
    name_ptr: *const u8,
    name_len: usize,
    include_dummy_byte: u8,
    codec_id: u32,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let name = unsafe { slice_from_raw(name_ptr, name_len) };
        let out = build_scrcpy_video_wire_header(name, include_dummy_byte != 0, codec_id);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, out.as_ptr(), out.len()) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_build_scrcpy_session_meta_record(
    width: u32,
    height: u32,
    is_client_resize: u8,
    out_12: *mut u8,
) {
    if out_12.is_null() {
        return;
    }
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let rec = build_scrcpy_session_meta_record(width, height, is_client_resize != 0);
        unsafe { std::ptr::copy_nonoverlapping(rec.as_ptr(), out_12, rec.len()) };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_build_scrcpy_frame_packet(
    payload_ptr: *const u8,
    payload_len: usize,
    pts_us: u64,
    is_config: u8,
    is_keyframe: u8,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let payload = unsafe { slice_from_raw(payload_ptr, payload_len) };
        let out = build_scrcpy_frame_packet(payload, pts_us, is_config != 0, is_keyframe != 0);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, out.as_ptr(), out.len()) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_build_tjcap_aoa_control_frame(
    cmd: u8,
    max_fps: u16,
    max_dim: u32,
    video_bitrate_bps: u32,
    enable_audio: u8,
    lock_orientation: u8,
    out_24: *mut u8,
) {
    if out_24.is_null() {
        return;
    }
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let frame = build_tjcap_aoa_control_frame(
            cmd,
            max_fps,
            max_dim,
            video_bitrate_bps,
            enable_audio != 0,
            lock_orientation != 0,
        );
        unsafe { std::ptr::copy_nonoverlapping(frame.as_ptr(), out_24, TJCAP_AOA_CTRL_FRAME_BYTES) };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_build_tjcap_aoa_stream_packet(
    pkt_type: u8,
    pts_us_or_meta: u64,
    payload_ptr: *const u8,
    payload_len: usize,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let payload = unsafe { slice_from_raw(payload_ptr, payload_len) };
        let out = build_tjcap_aoa_stream_packet(pkt_type, pts_us_or_meta, payload);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, out.as_ptr(), out.len()) };
        }
    }));
}
