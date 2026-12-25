//! Panic-safe C ABI surface for Phase 5 shared-IPC pure algorithms.
//!
//! # Safety Contract
//! Callers (`src/common/shared_ipc.cpp`) pass valid pointers matching documented
//! array lengths (`AUDIO_RING_FRAMES * AUDIO_CHANNELS` for ring buffers, `sample_count`
//! for frame-time windows). Every entry point is wrapped in `catch_unwind`.

#![allow(clippy::missing_safety_doc, clippy::too_many_arguments)]

use std::panic::{catch_unwind, AssertUnwindSafe};
use std::slice;

use crate::shared_ipc_algo::{
    align_adaptive_dimensions, analyze_frame_time_window, audio_ring_read_stereo,
    audio_ring_write_stereo, build_frame_time_sample, clamp_adaptive_dimensions_to_max,
    classify_frame_time_sample, evaluate_stream_health_grade, update_stream_health_ema,
    FramePublishTrackerState, FrameTimeSample, FrameTimeWindowStats, StreamHealthEmaState,
    AUDIO_CHANNELS, AUDIO_RING_FRAMES,
};

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_ipc_align_adaptive_dimensions(
    in_w: u32,
    in_h: u32,
    out_w: *mut u32,
    out_h: *mut u32,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let (w, h) = align_adaptive_dimensions(in_w, in_h);
        if !out_w.is_null() {
            unsafe { *out_w = w };
        }
        if !out_h.is_null() {
            unsafe { *out_h = h };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_ipc_clamp_adaptive_dimensions(
    in_w: u32,
    in_h: u32,
    max_long_edge: u32,
    out_w: *mut u32,
    out_h: *mut u32,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let (w, h) = clamp_adaptive_dimensions_to_max(in_w, in_h, max_long_edge);
        if !out_w.is_null() {
            unsafe { *out_w = w };
        }
        if !out_h.is_null() {
            unsafe { *out_h = h };
        }
    }));
}

#[no_mangle]
pub extern "C" fn tjcap_rs_ipc_evaluate_stream_health_grade(
    active: u8,
    waiting_first_frame: u8,
    mock_source: u8,
    fps: f64,
    bitrate_mbps: f64,
    decode_latency_ms: f64,
    pipeline_latency_ms: f64,
    last_frame_age_ms: u64,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        evaluate_stream_health_grade(
            active != 0,
            waiting_first_frame != 0,
            mock_source != 0,
            fps,
            bitrate_mbps,
            decode_latency_ms,
            pipeline_latency_ms,
            last_frame_age_ms,
        )
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_ipc_update_stream_health_ema(
    state: *mut StreamHealthEmaState,
    now_ms: u64,
    cur_frames: u64,
    cur_bytes: u64,
    age_ms: u64,
    host_fps: f64,
    host_mbps: f64,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if state.is_null() {
            return;
        }
        update_stream_health_ema(
            unsafe { &mut *state },
            now_ms,
            cur_frames,
            cur_bytes,
            age_ms,
            host_fps,
            host_mbps,
        );
    }));
}

#[no_mangle]
pub extern "C" fn tjcap_rs_ipc_classify_frame_time_sample(
    frame_interval_us: u32,
    pts_delta_us: u32,
    decode_us: u32,
    pipeline_us: u32,
    stream_flags: u32,
    decode_drop_occurred: u8,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        classify_frame_time_sample(
            frame_interval_us,
            pts_delta_us,
            decode_us,
            pipeline_us,
            stream_flags,
            decode_drop_occurred != 0,
        )
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_ipc_build_frame_time_sample(
    tracker: *mut FramePublishTrackerState,
    seq: u64,
    now_us: u64,
    pts_ns: u64,
    decode_latency_us: u32,
    pipeline_latency_us: u32,
    inst_decode_latency_us: u32,
    inst_pipeline_latency_us: u32,
    stream_flags: u32,
    dropped_frames: u32,
    out_sample: *mut FrameTimeSample,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if tracker.is_null() || out_sample.is_null() {
            return;
        }
        let s = build_frame_time_sample(
            unsafe { &mut *tracker },
            seq,
            now_us,
            pts_ns,
            decode_latency_us,
            pipeline_latency_us,
            inst_decode_latency_us,
            inst_pipeline_latency_us,
            stream_flags,
            dropped_frames,
        );
        unsafe { *out_sample = s };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_ipc_analyze_frame_time_window(
    samples_ptr: *const FrameTimeSample,
    sample_count: usize,
    high_refresh: u8,
    mock_source: u8,
    last_frame_age_ms: u64,
    out_stats: *mut FrameTimeWindowStats,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if out_stats.is_null() {
            return;
        }
        let samples = if samples_ptr.is_null() || sample_count == 0 {
            &[]
        } else {
            unsafe { slice::from_raw_parts(samples_ptr, sample_count) }
        };
        let stats = analyze_frame_time_window(
            samples,
            high_refresh != 0,
            mock_source != 0,
            last_frame_age_ms,
        );
        unsafe { *out_stats = stats };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_ipc_audio_ring_write(
    ring_samples: *mut i16,
    wpos: u64,
    src_samples: *const i16,
    stereo_frame_count: usize,
) -> u64 {
    catch_unwind(AssertUnwindSafe(|| {
        if ring_samples.is_null() || src_samples.is_null() || stereo_frame_count == 0 {
            return wpos;
        }
        let Some(src_len) = stereo_frame_count.checked_mul(AUDIO_CHANNELS) else {
            return wpos;
        };
        let ring = unsafe { slice::from_raw_parts_mut(ring_samples, AUDIO_RING_FRAMES * AUDIO_CHANNELS) };
        let src = unsafe { slice::from_raw_parts(src_samples, src_len) };
        audio_ring_write_stereo(ring, wpos, src)
    }))
    .unwrap_or(wpos)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_ipc_audio_ring_read(
    ring_samples: *const i16,
    wpos: u64,
    io_read_cursor: *mut u64,
    io_initialized: *mut u8,
    out_samples: *mut i16,
    requested_stereo_frames: usize,
) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        if ring_samples.is_null()
            || io_read_cursor.is_null()
            || io_initialized.is_null()
            || out_samples.is_null()
            || requested_stereo_frames == 0
        {
            return 0;
        }
        let Some(out_len) = requested_stereo_frames.checked_mul(AUDIO_CHANNELS) else {
            return 0;
        };
        let ring = unsafe { slice::from_raw_parts(ring_samples, AUDIO_RING_FRAMES * AUDIO_CHANNELS) };
        let out = unsafe { slice::from_raw_parts_mut(out_samples, out_len) };
        let mut cursor = unsafe { *io_read_cursor };
        let mut init = unsafe { *io_initialized != 0 };
        let copied = audio_ring_read_stereo(ring, wpos, &mut cursor, &mut init, out);
        unsafe {
            *io_read_cursor = cursor;
            *io_initialized = u8::from(init);
        }
        copied
    }))
    .unwrap_or(0)
}
