//! Shared-memory IPC pure algorithms:
//! - Audio SPMC ring buffer wraparound math & copy (65,536 stereo frames, 48kHz S16LE)
//! - Adaptive 4x2 dimension alignment & long-edge clamping
//! - Stream health EMA & grading
//! - RivaTuner-style Frame-Time Graph 3-way drop classification + P99 / 1% Low statistics

pub const DEFAULT_CANVAS_WIDTH: u32 = 1920;
pub const DEFAULT_CANVAS_HEIGHT: u32 = 1080;
pub const MAX_FRAME_DIMENSION: u32 = 3840;
pub const MAX_VIDEO_PIXELS: u64 = 3840 * 2560;

pub const AUDIO_CHANNELS: usize = 2;
pub const AUDIO_RING_FRAMES: usize = 65536;
pub const AUDIO_RING_MASK: u64 = (AUDIO_RING_FRAMES as u64) - 1;

pub const STREAM_FLAG_HW_ACCELERATED: u32 = 1 << 0;
pub const STREAM_FLAG_MOCK_SOURCE: u32 = 1 << 1;
pub const STREAM_FLAG_ADAPTIVE_RES: u32 = 1 << 2;
pub const STREAM_FLAG_HIGH_REFRESH: u32 = 1 << 3;

pub const FRAME_TIME_SAMPLE_FLAG_DECODE_DROP: u8 = 1 << 0;

// StreamHealthGrade values matching `ios_vcam::StreamHealthGrade`
pub const HEALTH_IDLE: u8 = 0;
pub const HEALTH_WAITING_STREAM: u8 = 1;
pub const HEALTH_EXCELLENT: u8 = 2;
pub const HEALTH_STATIC_VFR: u8 = 3;
pub const HEALTH_WARNING: u8 = 4;

// FrameDropCause values matching `ios_vcam::FrameDropCause`
pub const DROP_CAUSE_SMOOTH: u8 = 0;
pub const DROP_CAUSE_PHONE_VFR: u8 = 1;
pub const DROP_CAUSE_USB_JITTER: u8 = 2;
pub const DROP_CAUSE_PC_DECODE_LOAD: u8 = 3;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct FrameTimeSample {
    pub frame_seq: u64,
    pub frame_interval_us: u32,
    pub pts_delta_us: u32,
    pub decode_us: u32,
    pub pipeline_us: u32,
    pub stream_flags: u16,
    pub cause: u8,
    pub flags: u8,
    pub reserved: u32,
}

const _: () = assert!(std::mem::size_of::<FrameTimeSample>() == 32);

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct FrameTimeWindowStats {
    pub sample_count: usize,
    pub avg_frame_ms: f64,
    pub p99_frame_ms: f64,
    pub low_1pct_fps: f64,
    pub max_frame_ms: f64,
    pub avg_pipeline_ms: f64,
    pub max_pipeline_ms: f64,
    pub avg_usb_jitter_ms: f64,
    pub max_usb_jitter_ms: f64,
    pub smooth_count: u32,
    pub vfr_count: u32,
    pub usb_jitter_count: u32,
    pub pc_load_count: u32,
    pub dominant_cause: u8,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct StreamHealthEmaState {
    pub prev_mono_ms: u64,
    pub prev_frames: u64,
    pub prev_bytes: u64,
    pub ema_fps: f64,
    pub ema_mbps: f64,
    pub peak_mbps: f64,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct FramePublishTrackerState {
    pub prev_publish_us: u64,
    pub prev_pts_ns: u64,
    pub prev_dropped_frames: u32,
    pub prev_stream_flags: u32,
}

/// Aligns arbitrary device dimensions to 4-pixel width & 2-pixel height for DirectShow NV12/YUY2/RGB24 compatibility.
pub fn align_adaptive_dimensions(in_w: u32, in_h: u32) -> (u32, u32) {
    if in_w < 64 || in_h < 64 {
        return (DEFAULT_CANVAS_WIDTH, DEFAULT_CANVAS_HEIGHT);
    }
    let mut w = in_w.min(MAX_FRAME_DIMENSION);
    let mut h = in_h.min(MAX_FRAME_DIMENSION);
    if u64::from(w) * u64::from(h) > MAX_VIDEO_PIXELS {
        let mut scale = 0.999_f64;
        while ((f64::from(w) * scale) as u64) * ((f64::from(h) * scale) as u64) > MAX_VIDEO_PIXELS {
            scale *= 0.95;
        }
        w = (f64::from(w) * scale) as u32;
        h = (f64::from(h) * scale) as u32;
    }
    let out_w = ((w + 2) & !3).max(64);
    let out_h = (h & !1).max(64);
    (out_w, out_h)
}

/// Clamps source dimensions proportionally so neither width nor height exceeds `max_long_edge`, then 4x2-aligns.
pub fn clamp_adaptive_dimensions_to_max(in_w: u32, in_h: u32, max_long_edge: u32) -> (u32, u32) {
    if in_w < 64 || in_h < 64 {
        return (DEFAULT_CANVAS_WIDTH, DEFAULT_CANVAS_HEIGHT);
    }
    let cap = max_long_edge.clamp(320, MAX_FRAME_DIMENSION);
    let cur_max = in_w.max(in_h);
    let (scaled_w, scaled_h) = if cur_max > cap {
        let sw = ((u64::from(in_w) * u64::from(cap) + u64::from(cur_max / 2)) / u64::from(cur_max))
            as u32;
        let sh = ((u64::from(in_h) * u64::from(cap) + u64::from(cur_max / 2)) / u64::from(cur_max))
            as u32;
        (sw, sh)
    } else {
        (in_w, in_h)
    };
    align_adaptive_dimensions(scaled_w, scaled_h)
}

#[allow(clippy::too_many_arguments)]
pub fn evaluate_stream_health_grade(
    active: bool,
    waiting_first_frame: bool,
    mock_source: bool,
    fps: f64,
    bitrate_mbps: f64,
    decode_latency_ms: f64,
    pipeline_latency_ms: f64,
    last_frame_age_ms: u64,
) -> u8 {
    if !active {
        return HEALTH_IDLE;
    }
    if waiting_first_frame {
        return HEALTH_WAITING_STREAM;
    }
    if pipeline_latency_ms > 14.0 || decode_latency_ms > 12.0 {
        return HEALTH_WARNING;
    }
    if !mock_source && (last_frame_age_ms > 450 || (fps < 18.0 && bitrate_mbps < 3.5)) {
        return HEALTH_STATIC_VFR;
    }
    if fps < 22.0 && bitrate_mbps >= 3.5 {
        return HEALTH_WARNING;
    }
    HEALTH_EXCELLENT
}

pub fn update_stream_health_ema(
    state: &mut StreamHealthEmaState,
    now_ms: u64,
    cur_frames: u64,
    cur_bytes: u64,
    age_ms: u64,
    host_fps: f64,
    host_mbps: f64,
) {
    if state.prev_mono_ms == 0 || cur_frames < state.prev_frames || cur_bytes < state.prev_bytes {
        state.prev_mono_ms = now_ms;
        state.prev_frames = cur_frames;
        state.prev_bytes = cur_bytes;
        state.ema_fps = if age_ms > 800 { 0.0 } else { host_fps };
        state.ema_mbps = if age_ms > 800 { 0.0 } else { host_mbps };
    } else if now_ms > state.prev_mono_ms {
        let dt_sec = ((now_ms - state.prev_mono_ms) as f64) / 1000.0;
        if dt_sec >= 0.20 {
            let df = cur_frames - state.prev_frames;
            let db = cur_bytes - state.prev_bytes;
            let inst_fps = (df as f64) / dt_sec;
            let inst_mbps = ((db as f64) * 8.0) / (dt_sec * 1e6);

            if df == 0 && age_ms > 500 {
                state.ema_fps = if state.ema_fps < 0.4 {
                    0.0
                } else {
                    state.ema_fps * 0.35
                };
                state.ema_mbps = if state.ema_mbps < 0.08 {
                    0.0
                } else {
                    state.ema_mbps * 0.35
                };
            } else {
                state.ema_fps = if state.ema_fps <= 0.1 {
                    inst_fps
                } else {
                    state.ema_fps * 0.50 + inst_fps * 0.50
                };
                state.ema_mbps = if state.ema_mbps <= 0.05 {
                    inst_mbps
                } else {
                    state.ema_mbps * 0.50 + inst_mbps * 0.50
                };
            }
            state.prev_mono_ms = now_ms;
            state.prev_frames = cur_frames;
            state.prev_bytes = cur_bytes;
        } else {
            if host_fps > 0.0 && state.ema_fps <= 0.01 && age_ms <= 500 {
                state.ema_fps = host_fps;
            }
            if host_mbps > 0.0 && state.ema_mbps <= 0.01 && age_ms <= 500 {
                state.ema_mbps = host_mbps;
            }
        }
    }

    state.peak_mbps = state.peak_mbps.max(state.ema_mbps).max(host_mbps);
}

pub fn classify_frame_time_sample(
    frame_interval_us: u32,
    pts_delta_us: u32,
    decode_us: u32,
    pipeline_us: u32,
    stream_flags: u32,
    decode_drop_occurred: bool,
) -> u8 {
    let high_refresh = (stream_flags & STREAM_FLAG_HIGH_REFRESH) != 0;
    let mock_source = (stream_flags & STREAM_FLAG_MOCK_SOURCE) != 0;

    let target_us: u32 = if high_refresh { 8333 } else { 16667 };
    let smooth_cap_us: u32 = if high_refresh { 12500 } else { 22500 };
    let pc_load_us: u32 = if high_refresh { 7000 } else { 13000 };
    let usb_jitter_us: u32 = if high_refresh { 5000 } else { 8000 };

    // 1. PC decode / NV12 pipeline bottleneck
    if decode_drop_occurred
        || pipeline_us >= pc_load_us
        || decode_us >= (pc_load_us * 90 / 100)
        || (frame_interval_us > smooth_cap_us && pipeline_us >= (frame_interval_us * 55 / 100))
    {
        return DROP_CAUSE_PC_DECODE_LOAD;
    }

    // 2. USB cable / transport jitter
    let valid_pts = (2000..=2_000_000).contains(&pts_delta_us);
    if valid_pts {
        let drift_us = frame_interval_us.abs_diff(pts_delta_us);

        // Delayed arrival: USB stalled / retransmitted beyond device PTS pacing
        if frame_interval_us > smooth_cap_us
            && frame_interval_us > pts_delta_us.saturating_add(usb_jitter_us)
            && u64::from(drift_us) * 100 >= u64::from(pts_delta_us) * 22
        {
            return DROP_CAUSE_USB_JITTER;
        }

        // Burst bunching: frames arrived back-to-back right after a USB stall release
        if pts_delta_us >= (target_us * 75 / 100)
            && frame_interval_us <= (target_us * 45 / 100)
            && pts_delta_us >= frame_interval_us.saturating_add(usb_jitter_us)
        {
            return DROP_CAUSE_USB_JITTER;
        }
    } else if !mock_source && frame_interval_us > 0 && frame_interval_us <= (target_us * 40 / 100) {
        return DROP_CAUSE_USB_JITTER;
    }

    // 3. Phone-side VFR / 30fps / ProMotion / static screen pacing
    if frame_interval_us > smooth_cap_us {
        if valid_pts && pts_delta_us > smooth_cap_us {
            return DROP_CAUSE_PHONE_VFR;
        }
        if !mock_source {
            return DROP_CAUSE_PHONE_VFR;
        }
    }

    DROP_CAUSE_SMOOTH
}

#[allow(clippy::too_many_arguments)]
pub fn build_frame_time_sample(
    tracker: &mut FramePublishTrackerState,
    seq: u64,
    now_us: u64,
    pts_ns: u64,
    decode_latency_us: u32,
    pipeline_latency_us: u32,
    inst_decode_latency_us: u32,
    inst_pipeline_latency_us: u32,
    stream_flags: u32,
    dropped_frames: u32,
) -> FrameTimeSample {
    let target_us: u32 = if (stream_flags & STREAM_FLAG_HIGH_REFRESH) != 0 {
        8333
    } else {
        16667
    };
    let mode_mask = STREAM_FLAG_MOCK_SOURCE | STREAM_FLAG_HIGH_REFRESH;
    let session_reset = tracker.prev_publish_us == 0
        || now_us < tracker.prev_publish_us
        || dropped_frames < tracker.prev_dropped_frames
        || (stream_flags & mode_mask) != (tracker.prev_stream_flags & mode_mask)
        || (tracker.prev_pts_ns > 0 && pts_ns > 0 && pts_ns < tracker.prev_pts_ns);

    let mut frame_interval_us = target_us;
    let mut pts_delta_us: u32 = 0;
    let mut decode_drop_delta = false;

    if !session_reset {
        let raw_interval_us = now_us.saturating_sub(tracker.prev_publish_us);
        if tracker.prev_pts_ns > 0 && pts_ns > tracker.prev_pts_ns {
            let raw_pts_us = (pts_ns - tracker.prev_pts_ns) / 1000;
            if raw_pts_us <= 2_000_000 {
                pts_delta_us = raw_pts_us.min(500_000) as u32;
            }
        }
        if raw_interval_us > 2_500_000 && pts_delta_us == 0 {
            frame_interval_us = target_us;
        } else {
            frame_interval_us = raw_interval_us.clamp(500, 500_000) as u32;
        }
        decode_drop_delta = dropped_frames > tracker.prev_dropped_frames;
    }

    let inst_dec_us = if inst_decode_latency_us > 0 {
        inst_decode_latency_us
    } else {
        decode_latency_us
    };
    let inst_pipe_us = if inst_pipeline_latency_us > 0 {
        inst_pipeline_latency_us
    } else {
        pipeline_latency_us
    };

    let cause = classify_frame_time_sample(
        frame_interval_us,
        pts_delta_us,
        inst_dec_us,
        inst_pipe_us,
        stream_flags,
        decode_drop_delta,
    );

    tracker.prev_publish_us = now_us;
    tracker.prev_pts_ns = pts_ns;
    tracker.prev_dropped_frames = dropped_frames;
    tracker.prev_stream_flags = stream_flags;

    FrameTimeSample {
        frame_seq: seq,
        frame_interval_us,
        pts_delta_us,
        decode_us: inst_dec_us,
        pipeline_us: inst_pipe_us,
        stream_flags: (stream_flags & 0xFFFF) as u16,
        cause,
        flags: if decode_drop_delta {
            FRAME_TIME_SAMPLE_FLAG_DECODE_DROP
        } else {
            0
        },
        reserved: 0,
    }
}

pub fn analyze_frame_time_window(
    samples: &[FrameTimeSample],
    high_refresh: bool,
    mock_source: bool,
    last_frame_age_ms: u64,
) -> FrameTimeWindowStats {
    let mut out = FrameTimeWindowStats::default();
    if samples.is_empty() {
        if !mock_source && last_frame_age_ms > 250 {
            out.dominant_cause = DROP_CAUSE_PHONE_VFR;
        }
        return out;
    }

    out.sample_count = samples.len();
    let mut sorted_ms = Vec::with_capacity(samples.len());
    let mut sum_ft_ms = 0.0_f64;
    let mut sum_pipe_ms = 0.0_f64;
    let mut sum_jitter_ms = 0.0_f64;
    let mut jitter_samples = 0usize;

    for s in samples {
        let ft_ms = f64::from(s.frame_interval_us) / 1000.0;
        let pipe_ms = f64::from(s.pipeline_us) / 1000.0;
        sorted_ms.push(ft_ms);
        sum_ft_ms += ft_ms;
        sum_pipe_ms += pipe_ms;
        if ft_ms > out.max_frame_ms {
            out.max_frame_ms = ft_ms;
        }
        if pipe_ms > out.max_pipeline_ms {
            out.max_pipeline_ms = pipe_ms;
        }

        if (2000..=2_000_000).contains(&s.pts_delta_us) {
            let d = s.frame_interval_us.abs_diff(s.pts_delta_us);
            let j_ms = f64::from(d) / 1000.0;
            sum_jitter_ms += j_ms;
            jitter_samples += 1;
            if j_ms > out.max_usb_jitter_ms {
                out.max_usb_jitter_ms = j_ms;
            }
        }

        match s.cause {
            DROP_CAUSE_PHONE_VFR => out.vfr_count += 1,
            DROP_CAUSE_USB_JITTER => out.usb_jitter_count += 1,
            DROP_CAUSE_PC_DECODE_LOAD => out.pc_load_count += 1,
            _ => out.smooth_count += 1,
        }
    }

    out.avg_frame_ms = sum_ft_ms / (samples.len() as f64);
    out.avg_pipeline_ms = sum_pipe_ms / (samples.len() as f64);
    if jitter_samples > 0 {
        out.avg_usb_jitter_ms = sum_jitter_ms / (jitter_samples as f64);
    }

    sorted_ms.sort_by(f64::total_cmp);
    let p99_idx = ((samples.len() * 99) / 100).min(samples.len() - 1);
    out.p99_frame_ms = sorted_ms[p99_idx];
    if out.p99_frame_ms > 0.1 {
        out.low_1pct_fps = 1000.0 / out.p99_frame_ms;
    }

    let pc_spike_ms = if high_refresh { 9.0 } else { 16.7 };
    if out.pc_load_count >= 2 || (out.pc_load_count >= 1 && out.max_pipeline_ms >= pc_spike_ms) {
        out.dominant_cause = DROP_CAUSE_PC_DECODE_LOAD;
    } else if out.usb_jitter_count >= 2
        || (out.usb_jitter_count >= 1 && out.max_usb_jitter_ms >= 16.0)
    {
        out.dominant_cause = DROP_CAUSE_USB_JITTER;
    } else if out.vfr_count >= 2 || (!mock_source && last_frame_age_ms > 250) {
        out.dominant_cause = DROP_CAUSE_PHONE_VFR;
    } else {
        out.dominant_cause = DROP_CAUSE_SMOOTH;
    }

    out
}

/// Writes stereo S16LE frames into the 65,536-frame power-of-2 ring buffer with two-segment wraparound copy.
/// Returns the updated monotonic write cursor `wpos + frames_written`.
pub fn audio_ring_write_stereo(
    ring_samples: &mut [i16],
    wpos: u64,
    mut src_samples: &[i16],
) -> u64 {
    if ring_samples.len() < AUDIO_RING_FRAMES * AUDIO_CHANNELS {
        return wpos;
    }
    let mut frame_count = src_samples.len() / AUDIO_CHANNELS;
    if frame_count == 0 {
        return wpos;
    }
    let max_chunk = AUDIO_RING_FRAMES / 2;
    if frame_count > max_chunk {
        let skip_samples = (frame_count - max_chunk) * AUDIO_CHANNELS;
        src_samples = &src_samples[skip_samples..];
        frame_count = max_chunk;
    }

    let start_frame = (wpos & AUDIO_RING_MASK) as usize;
    let first_part = frame_count.min(AUDIO_RING_FRAMES - start_frame);
    let first_samples = first_part * AUDIO_CHANNELS;
    let dst_off = start_frame * AUDIO_CHANNELS;
    ring_samples[dst_off..dst_off + first_samples].copy_from_slice(&src_samples[..first_samples]);

    let second_part = frame_count - first_part;
    if second_part > 0 {
        let second_samples = second_part * AUDIO_CHANNELS;
        ring_samples[..second_samples]
            .copy_from_slice(&src_samples[first_samples..first_samples + second_samples]);
    }
    wpos.wrapping_add(frame_count as u64)
}

/// Reads stereo S16LE frames from the 65,536-frame power-of-2 ring buffer with wraparound copy,
/// 10ms initial cushion, 150ms lag resync, and trailing silence fill on underrun.
pub fn audio_ring_read_stereo(
    ring_samples: &[i16],
    wpos: u64,
    read_cursor: &mut u64,
    cursor_initialized: &mut bool,
    out_samples: &mut [i16],
) -> usize {
    let requested_frames = out_samples.len() / AUDIO_CHANNELS;
    if requested_frames == 0 || ring_samples.len() < AUDIO_RING_FRAMES * AUDIO_CHANNELS {
        return 0;
    }
    if !*cursor_initialized {
        *read_cursor = if wpos > 480 { wpos - 480 } else { wpos };
        *cursor_initialized = true;
    }
    if wpos > read_cursor.saturating_add(7200) || *read_cursor > wpos {
        *read_cursor = if wpos > 480 { wpos - 480 } else { wpos };
    }

    let avail = wpos - *read_cursor;
    let to_copy = (avail as usize).min(requested_frames);

    if to_copy > 0 {
        let start_frame = (*read_cursor & AUDIO_RING_MASK) as usize;
        let first_part = to_copy.min(AUDIO_RING_FRAMES - start_frame);
        let first_samples = first_part * AUDIO_CHANNELS;
        let src_off = start_frame * AUDIO_CHANNELS;
        out_samples[..first_samples].copy_from_slice(&ring_samples[src_off..src_off + first_samples]);

        let second_part = to_copy - first_part;
        if second_part > 0 {
            let second_samples = second_part * AUDIO_CHANNELS;
            out_samples[first_samples..first_samples + second_samples]
                .copy_from_slice(&ring_samples[..second_samples]);
        }
        *read_cursor = read_cursor.wrapping_add(to_copy as u64);
    }

    if to_copy < requested_frames {
        out_samples[to_copy * AUDIO_CHANNELS..requested_frames * AUDIO_CHANNELS].fill(0);
    }
    to_copy
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn frame_time_classification_and_p99_window() {
        assert_eq!(
            classify_frame_time_sample(16667, 16667, 2500, 3500, 0, false),
            DROP_CAUSE_SMOOTH
        );
        assert_eq!(
            classify_frame_time_sample(16667, 16667, 14000, 15000, 0, false),
            DROP_CAUSE_PC_DECODE_LOAD
        );
        assert_eq!(
            classify_frame_time_sample(33333, 16667, 2000, 3000, 0, false),
            DROP_CAUSE_USB_JITTER
        );
        assert_eq!(
            classify_frame_time_sample(33333, 33333, 2000, 3000, 0, false),
            DROP_CAUSE_PHONE_VFR
        );

        let mut samples = Vec::new();
        for i in 0..100u64 {
            let interval = if i >= 98 { 33333 } else { 16667 };
            let cause = classify_frame_time_sample(interval, 16667, 2000, 3000, 0, false);
            samples.push(FrameTimeSample {
                frame_seq: i + 1,
                frame_interval_us: interval,
                pts_delta_us: 16667,
                decode_us: 2000,
                pipeline_us: 3000,
                stream_flags: 0,
                cause,
                flags: 0,
                reserved: 0,
            });
        }
        let stats = analyze_frame_time_window(&samples, false, false, 16);
        assert_eq!(stats.sample_count, 100);
        assert_eq!(stats.usb_jitter_count, 2);
        assert_eq!(stats.dominant_cause, DROP_CAUSE_USB_JITTER);
        assert!((stats.p99_frame_ms - 33.333).abs() < 0.01);
        assert!((stats.low_1pct_fps - 30.0).abs() < 0.2);
    }

    #[test]
    fn audio_ring_wraparound_exact() {
        let mut ring = vec![0i16; AUDIO_RING_FRAMES * AUDIO_CHANNELS];
        let mut wpos = 0u64;
        let mut rpos = 0u64;
        let mut init = false;

        let init_pcm = vec![0i16; 500 * AUDIO_CHANNELS];
        wpos = audio_ring_write_stereo(&mut ring, wpos, &init_pcm);
        let mut out = vec![0i16; 4000 * AUDIO_CHANNELS];
        audio_ring_read_stereo(&ring, wpos, &mut rpos, &mut init, &mut out[..500 * 2]);

        for c in 0..18u32 {
            let mut chunk = vec![0i16; 4000 * AUDIO_CHANNELS];
            for i in 0..4000usize {
                chunk[i * 2] = (((c as usize * 131 + i * 7) % 20000) as i32 - 10000) as i16;
                chunk[i * 2 + 1] = (((c as usize * 257 + i * 11) % 20000) as i32 - 10000) as i16;
            }
            wpos = audio_ring_write_stereo(&mut ring, wpos, &chunk);
            let got = audio_ring_read_stereo(&ring, wpos, &mut rpos, &mut init, &mut out);
            assert_eq!(got, 4000);
            assert_eq!(out, chunk);
        }
    }

    #[test]
    fn adaptive_dimensions_4x2_alignment() {
        assert_eq!(align_adaptive_dimensions(2622, 1206), (2624, 1206));
        assert_eq!(clamp_adaptive_dimensions_to_max(3840, 2160, 1920), (1920, 1080));
    }
}
