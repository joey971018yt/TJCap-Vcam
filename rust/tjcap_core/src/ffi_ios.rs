//! Panic-safe C ABI surface for iOS CoreMedia / QuickTime codec and streaming session.
//!
//! # Safety Contract
//! All `extern "C"` entry points require callers (`src/protocol/coremedia_codec.cpp` and
//! `src/protocol/qt_session.cpp`) to supply valid pointers matching their documented
//! lifetimes and lengths, or null where optional. Every call is wrapped in `catch_unwind`.

#![allow(clippy::missing_safety_doc, clippy::too_many_arguments)]

use std::ffi::c_void;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::slice;

use crate::coremedia::{
    build_asyn_dict_packet, build_asyn_hpa0_packet, build_asyn_hpd0_packet, build_asyn_need_packet,
    build_hpa1_device_info_dict, build_hpd1_device_info_dict, build_ping_packet,
    build_rply_afmt_ok, build_rply_clock_ref, build_rply_cmtime, build_rply_skew,
    build_rply_zero64, convert_avcc_to_annexb_into, parse_audio_stream_basic_description,
    parse_avcc, parse_cmtime, parse_format_description, parse_h264_sps_dimensions, parse_nsnumber,
    parse_sample_buffer, parse_sample_buffer_view, parse_string_dict,
    serialize_audio_stream_ranged_description, serialize_cmtime, serialize_nsnumber,
    serialize_string_dict, AudioStreamBasicDescription, AvcDecoderConfig, CmTime, DictValue,
    FormatDescription, NsNumber, StringDict, StringDictEntry,
};
use crate::ffi::BytesSinkCallback;
use crate::qt_session::{
    format_diag_summary, QtAudioPacketRef, QtSession, QtSessionCallbacks, QtSessionConfig,
    QtSessionTelemetry, QtVideoPacketRef,
};

pub type U32SliceSinkCallback =
    Option<unsafe extern "C" fn(ctx: *mut c_void, data_ptr: *const u32, data_len: usize)>;

pub type QtSendPacketCallback =
    Option<unsafe extern "C" fn(ctx: *mut c_void, pkt_ptr: *const u8, pkt_len: usize) -> u8>;

pub type QtVideoPacketCallback = Option<
    unsafe extern "C" fn(
        ctx: *mut c_void,
        annexb_ptr: *const u8,
        annexb_len: usize,
        width: u32,
        height: u32,
        pts_ns: u64,
        is_keyframe: u8,
        video_packets_total: u64,
    ),
>;

pub type QtAudioPacketCallback = Option<
    unsafe extern "C" fn(
        ctx: *mut c_void,
        pcm_ptr: *const u8,
        pcm_len: usize,
        sample_rate: u32,
        channels: u32,
        pts_ns: u64,
        audio_packets_total: u64,
    ),
>;

pub type QtStageLogCallback = Option<
    unsafe extern "C" fn(
        ctx: *mut c_void,
        stage: u8,
        state: u8,
        msg_ptr: *const u8,
        msg_len: usize,
    ),
>;

/// SAFETY: `ptr` must be valid for `len` readable bytes when `len > 0`.
unsafe fn slice_from_raw<'a>(ptr: *const u8, len: usize) -> &'a [u8] {
    if len == 0 || ptr.is_null() {
        &[]
    } else {
        // SAFETY: Upheld by caller contract.
        unsafe { slice::from_raw_parts(ptr, len) }
    }
}

// ============================================================================
// CoreMedia Primitives: CMTime, NSNumber, ASBD
// ============================================================================

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_serialize_cmtime(t: *const CmTime, out_24: *mut u8) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if t.is_null() || out_24.is_null() {
            return;
        }
        // SAFETY: Caller guarantees valid `t` and 24 writable bytes in `out_24`.
        let time = unsafe { &*t };
        let bytes = serialize_cmtime(time);
        unsafe {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), out_24, 24);
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_parse_cmtime(
    data_ptr: *const u8,
    data_len: usize,
    out_t: *mut CmTime,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        if out_t.is_null() {
            return 0;
        }
        let data = unsafe { slice_from_raw(data_ptr, data_len) };
        if let Some(t) = parse_cmtime(data) {
            unsafe {
                *out_t = t;
            }
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_serialize_nsnumber(
    num: *const NsNumber,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if num.is_null() {
            return;
        }
        let n = unsafe { &*num };
        let bytes = serialize_nsnumber(n);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, bytes.as_ptr(), bytes.len()) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_parse_nsnumber(
    data_ptr: *const u8,
    data_len: usize,
    out_num: *mut NsNumber,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        if out_num.is_null() {
            return 0;
        }
        let data = unsafe { slice_from_raw(data_ptr, data_len) };
        if let Some(n) = parse_nsnumber(data) {
            unsafe {
                *out_num = n;
            }
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_serialize_asbd_ranged(
    asbd: *const AudioStreamBasicDescription,
    out_56: *mut u8,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if asbd.is_null() || out_56.is_null() {
            return;
        }
        let a = unsafe { &*asbd };
        let bytes = serialize_audio_stream_ranged_description(a);
        unsafe {
            std::ptr::copy_nonoverlapping(bytes.as_ptr(), out_56, 56);
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_parse_asbd(
    data_ptr: *const u8,
    data_len: usize,
    out_asbd: *mut AudioStreamBasicDescription,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        if out_asbd.is_null() {
            return 0;
        }
        let data = unsafe { slice_from_raw(data_ptr, data_len) };
        if let Some(a) = parse_audio_stream_basic_description(data) {
            unsafe {
                *out_asbd = a;
            }
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

// ============================================================================
// H.264 SPS / avcC / AVCC-to-AnnexB
// ============================================================================

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_parse_h264_sps_dimensions(
    data_ptr: *const u8,
    data_len: usize,
    out_w: *mut u32,
    out_h: *mut u32,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        let data = unsafe { slice_from_raw(data_ptr, data_len) };
        if let Some((w, h)) = parse_h264_sps_dimensions(data) {
            if !out_w.is_null() {
                unsafe { *out_w = w };
            }
            if !out_h.is_null() {
                unsafe { *out_h = h };
            }
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_parse_avcc(
    data_ptr: *const u8,
    data_len: usize,
) -> *mut AvcDecoderConfig {
    catch_unwind(AssertUnwindSafe(|| {
        let data = unsafe { slice_from_raw(data_ptr, data_len) };
        match parse_avcc(data) {
            Some(cfg) => Box::into_raw(Box::new(cfg)),
            None => std::ptr::null_mut(),
        }
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_avcc_free(ptr: *mut AvcDecoderConfig) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if !ptr.is_null() {
            unsafe {
                drop(Box::from_raw(ptr));
            }
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_avcc_get_info(
    ptr: *const AvcDecoderConfig,
    out_nal_len_size: *mut u8,
    out_w: *mut u32,
    out_h: *mut u32,
    out_sps_count: *mut usize,
    out_pps_count: *mut usize,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if ptr.is_null() {
            return;
        }
        let cfg = unsafe { &*ptr };
        if !out_nal_len_size.is_null() {
            unsafe { *out_nal_len_size = cfg.nal_length_size };
        }
        if !out_w.is_null() {
            unsafe { *out_w = cfg.width };
        }
        if !out_h.is_null() {
            unsafe { *out_h = cfg.height };
        }
        if !out_sps_count.is_null() {
            unsafe { *out_sps_count = cfg.sps_list.len() };
        }
        if !out_pps_count.is_null() {
            unsafe { *out_pps_count = cfg.pps_list.len() };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_avcc_get_sps(
    ptr: *const AvcDecoderConfig,
    idx: usize,
    out_ptr: *mut *const u8,
    out_len: *mut usize,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        if ptr.is_null() {
            return 0;
        }
        let cfg = unsafe { &*ptr };
        if let Some(sps) = cfg.sps_list.get(idx) {
            if !out_ptr.is_null() {
                unsafe { *out_ptr = sps.as_ptr() };
            }
            if !out_len.is_null() {
                unsafe { *out_len = sps.len() };
            }
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_avcc_get_pps(
    ptr: *const AvcDecoderConfig,
    idx: usize,
    out_ptr: *mut *const u8,
    out_len: *mut usize,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        if ptr.is_null() {
            return 0;
        }
        let cfg = unsafe { &*ptr };
        if let Some(pps) = cfg.pps_list.get(idx) {
            if !out_ptr.is_null() {
                unsafe { *out_ptr = pps.as_ptr() };
            }
            if !out_len.is_null() {
                unsafe { *out_len = pps.len() };
            }
            1
        } else {
            0
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_convert_avcc_to_annexb(
    sample_ptr: *const u8,
    sample_len: usize,
    nal_length_size: u8,
    sps_ptrs: *const *const u8,
    sps_lens: *const usize,
    sps_count: usize,
    pps_ptrs: *const *const u8,
    pps_lens: *const usize,
    pps_count: usize,
    only_prepend_on_idr: u8,
    out_is_keyframe: *mut u8,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let sample = unsafe { slice_from_raw(sample_ptr, sample_len) };
        let mut sps_slices: Vec<&[u8]> = Vec::with_capacity(sps_count);
        if sps_count > 0 && !sps_ptrs.is_null() && !sps_lens.is_null() {
            let ptrs = unsafe { slice::from_raw_parts(sps_ptrs, sps_count) };
            let lens = unsafe { slice::from_raw_parts(sps_lens, sps_count) };
            for i in 0..sps_count {
                sps_slices.push(unsafe { slice_from_raw(ptrs[i], lens[i]) });
            }
        }
        let mut pps_slices: Vec<&[u8]> = Vec::with_capacity(pps_count);
        if pps_count > 0 && !pps_ptrs.is_null() && !pps_lens.is_null() {
            let ptrs = unsafe { slice::from_raw_parts(pps_ptrs, pps_count) };
            let lens = unsafe { slice::from_raw_parts(pps_lens, pps_count) };
            for i in 0..pps_count {
                pps_slices.push(unsafe { slice_from_raw(ptrs[i], lens[i]) });
            }
        }

        let mut out = Vec::new();
        let is_idr = convert_avcc_to_annexb_into(
            sample,
            nal_length_size,
            &sps_slices,
            &pps_slices,
            only_prepend_on_idr != 0,
            &mut out,
        );
        if !out_is_keyframe.is_null() {
            unsafe { *out_is_keyframe = u8::from(is_idr) };
        }
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, out.as_ptr(), out.len()) };
        }
    }));
}

// ============================================================================
// FormatDescription & SampleBuffer
// ============================================================================

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_parse_format_description(
    data_ptr: *const u8,
    data_len: usize,
) -> *mut FormatDescription {
    catch_unwind(AssertUnwindSafe(|| {
        let data = unsafe { slice_from_raw(data_ptr, data_len) };
        match parse_format_description(data) {
            Some(fd) => Box::into_raw(Box::new(fd)),
            None => std::ptr::null_mut(),
        }
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_format_desc_free(ptr: *mut FormatDescription) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if !ptr.is_null() {
            unsafe {
                drop(Box::from_raw(ptr));
            }
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_format_desc_get_info(
    ptr: *const FormatDescription,
    out_media_type: *mut u32,
    out_width: *mut u32,
    out_height: *mut u32,
    out_codec: *mut u32,
    out_asbd: *mut AudioStreamBasicDescription,
    out_avcc_ref: *mut *const AvcDecoderConfig,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if ptr.is_null() {
            return;
        }
        let fd = unsafe { &*ptr };
        if !out_media_type.is_null() {
            unsafe { *out_media_type = fd.media_type };
        }
        if !out_width.is_null() {
            unsafe { *out_width = fd.width };
        }
        if !out_height.is_null() {
            unsafe { *out_height = fd.height };
        }
        if !out_codec.is_null() {
            unsafe { *out_codec = fd.codec };
        }
        if !out_asbd.is_null() {
            unsafe { *out_asbd = fd.asbd };
        }
        if !out_avcc_ref.is_null() {
            unsafe { *out_avcc_ref = &fd.avc_config as *const AvcDecoderConfig };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_parse_sample_buffer_view(
    data_ptr: *const u8,
    data_len: usize,
    out_pts: *mut CmTime,
    out_num_samples: *mut u32,
    out_sdat_offset: *mut usize,
    out_sdat_len: *mut usize,
    out_fd_owned: *mut *mut FormatDescription,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        let data = unsafe { slice_from_raw(data_ptr, data_len) };
        let Some(sb) = parse_sample_buffer_view(data) else {
            return 0;
        };
        if !out_pts.is_null() {
            unsafe { *out_pts = sb.pts };
        }
        if !out_num_samples.is_null() {
            unsafe { *out_num_samples = sb.num_samples };
        }
        if !out_sdat_offset.is_null() {
            unsafe { *out_sdat_offset = sb.sample_data_offset };
        }
        if !out_sdat_len.is_null() {
            unsafe { *out_sdat_len = sb.sample_data_len };
        }
        if !out_fd_owned.is_null() {
            let fd_ptr = match sb.format_description {
                Some(fd) => Box::into_raw(Box::new(fd)),
                None => std::ptr::null_mut(),
            };
            unsafe { *out_fd_owned = fd_ptr };
        }
        1
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_parse_sample_buffer(
    data_ptr: *const u8,
    data_len: usize,
    out_pts: *mut CmTime,
    out_num_samples: *mut u32,
    out_sdat_offset: *mut usize,
    out_sdat_len: *mut usize,
    out_fd_owned: *mut *mut FormatDescription,
    cb_ctx: *mut c_void,
    sizes_sink: U32SliceSinkCallback,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        let data = unsafe { slice_from_raw(data_ptr, data_len) };
        let Some(sb) = parse_sample_buffer(data) else {
            return 0;
        };
        if !out_pts.is_null() {
            unsafe { *out_pts = sb.pts };
        }
        if !out_num_samples.is_null() {
            unsafe { *out_num_samples = sb.num_samples };
        }
        if !out_sdat_offset.is_null() {
            unsafe { *out_sdat_offset = sb.sample_data_offset };
        }
        if !out_sdat_len.is_null() {
            unsafe { *out_sdat_len = sb.sample_data_len };
        }
        if !out_fd_owned.is_null() {
            let fd_ptr = match sb.format_description {
                Some(fd) => Box::into_raw(Box::new(fd)),
                None => std::ptr::null_mut(),
            };
            unsafe { *out_fd_owned = fd_ptr };
        }
        if let Some(cb) = sizes_sink {
            if !sb.sample_sizes.is_empty() {
                unsafe { cb(cb_ctx, sb.sample_sizes.as_ptr(), sb.sample_sizes.len()) };
            }
        }
        1
    }))
    .unwrap_or(0)
}

// ============================================================================
// StringDict Builder / Serializer / Parser
// ============================================================================

#[no_mangle]
pub extern "C" fn tjcap_rs_cm_dict_new() -> *mut StringDict {
    catch_unwind(AssertUnwindSafe(|| Box::into_raw(Box::new(StringDict::default()))))
        .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_dict_free(ptr: *mut StringDict) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if !ptr.is_null() {
            unsafe {
                drop(Box::from_raw(ptr));
            }
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_dict_push_bool(
    dict: *mut StringDict,
    key_ptr: *const u8,
    key_len: usize,
    val: u8,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if dict.is_null() {
            return;
        }
        let d = unsafe { &mut *dict };
        let key = unsafe { slice_from_raw(key_ptr, key_len) }.to_vec();
        d.entries.push(StringDictEntry {
            key,
            value: DictValue::Bool(val != 0),
        });
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_dict_push_nsnumber(
    dict: *mut StringDict,
    key_ptr: *const u8,
    key_len: usize,
    num: *const NsNumber,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if dict.is_null() || num.is_null() {
            return;
        }
        let d = unsafe { &mut *dict };
        let key = unsafe { slice_from_raw(key_ptr, key_len) }.to_vec();
        let n = unsafe { *num };
        d.entries.push(StringDictEntry {
            key,
            value: DictValue::Number(n),
        });
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_dict_push_string(
    dict: *mut StringDict,
    key_ptr: *const u8,
    key_len: usize,
    val_ptr: *const u8,
    val_len: usize,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if dict.is_null() {
            return;
        }
        let d = unsafe { &mut *dict };
        let key = unsafe { slice_from_raw(key_ptr, key_len) }.to_vec();
        let val = unsafe { slice_from_raw(val_ptr, val_len) }.to_vec();
        d.entries.push(StringDictEntry {
            key,
            value: DictValue::String(val),
        });
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_dict_push_data(
    dict: *mut StringDict,
    key_ptr: *const u8,
    key_len: usize,
    val_ptr: *const u8,
    val_len: usize,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if dict.is_null() {
            return;
        }
        let d = unsafe { &mut *dict };
        let key = unsafe { slice_from_raw(key_ptr, key_len) }.to_vec();
        let val = unsafe { slice_from_raw(val_ptr, val_len) }.to_vec();
        d.entries.push(StringDictEntry {
            key,
            value: DictValue::Data(val),
        });
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_dict_push_dict(
    dict: *mut StringDict,
    key_ptr: *const u8,
    key_len: usize,
    child_owned: *mut StringDict,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if child_owned.is_null() {
            return;
        }
        let child = unsafe { *Box::from_raw(child_owned) };
        if dict.is_null() {
            return;
        }
        let d = unsafe { &mut *dict };
        let key = unsafe { slice_from_raw(key_ptr, key_len) }.to_vec();
        d.entries.push(StringDictEntry {
            key,
            value: DictValue::Dict(child),
        });
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_dict_serialize(
    dict: *const StringDict,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if dict.is_null() {
            return;
        }
        let d = unsafe { &*dict };
        let bytes = serialize_string_dict(d);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, bytes.as_ptr(), bytes.len()) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_dict_parse(
    data_ptr: *const u8,
    data_len: usize,
) -> *mut StringDict {
    catch_unwind(AssertUnwindSafe(|| {
        let data = unsafe { slice_from_raw(data_ptr, data_len) };
        match parse_string_dict(data) {
            Some(d) => Box::into_raw(Box::new(d)),
            None => std::ptr::null_mut(),
        }
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_dict_entry_count(dict: *const StringDict) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        if dict.is_null() {
            return 0;
        }
        unsafe { (&*dict).entries.len() }
    }))
    .unwrap_or(0)
}

/// Entry kinds: 0 = Bool, 1 = NSNumber, 2 = String, 3 = Data, 4 = Dict, 5 = FormatDesc.
#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_dict_entry_get(
    dict: *const StringDict,
    idx: usize,
    out_key_ptr: *mut *const u8,
    out_key_len: *mut usize,
    out_kind: *mut u8,
    out_bool: *mut u8,
    out_num: *mut NsNumber,
    out_bytes_ptr: *mut *const u8,
    out_bytes_len: *mut usize,
    out_sub_dict: *mut *const StringDict,
    out_format_desc: *mut *const FormatDescription,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        if dict.is_null() {
            return 0;
        }
        let d = unsafe { &*dict };
        let Some(entry) = d.entries.get(idx) else {
            return 0;
        };
        if !out_key_ptr.is_null() {
            unsafe { *out_key_ptr = entry.key.as_ptr() };
        }
        if !out_key_len.is_null() {
            unsafe { *out_key_len = entry.key.len() };
        }
        match &entry.value {
            DictValue::Bool(b) => {
                if !out_kind.is_null() {
                    unsafe { *out_kind = 0 };
                }
                if !out_bool.is_null() {
                    unsafe { *out_bool = u8::from(*b) };
                }
            }
            DictValue::Number(n) => {
                if !out_kind.is_null() {
                    unsafe { *out_kind = 1 };
                }
                if !out_num.is_null() {
                    unsafe { *out_num = *n };
                }
            }
            DictValue::String(s) => {
                if !out_kind.is_null() {
                    unsafe { *out_kind = 2 };
                }
                if !out_bytes_ptr.is_null() {
                    unsafe { *out_bytes_ptr = s.as_ptr() };
                }
                if !out_bytes_len.is_null() {
                    unsafe { *out_bytes_len = s.len() };
                }
            }
            DictValue::Data(b) => {
                if !out_kind.is_null() {
                    unsafe { *out_kind = 3 };
                }
                if !out_bytes_ptr.is_null() {
                    unsafe { *out_bytes_ptr = b.as_ptr() };
                }
                if !out_bytes_len.is_null() {
                    unsafe { *out_bytes_len = b.len() };
                }
            }
            DictValue::Dict(sub) => {
                if !out_kind.is_null() {
                    unsafe { *out_kind = 4 };
                }
                if !out_sub_dict.is_null() {
                    unsafe { *out_sub_dict = sub as *const StringDict };
                }
            }
            DictValue::FormatDesc(fd) => {
                if !out_kind.is_null() {
                    unsafe { *out_kind = 5 };
                }
                if !out_format_desc.is_null() {
                    unsafe { *out_format_desc = fd.as_ref() as *const FormatDescription };
                }
            }
        }
        1
    }))
    .unwrap_or(0)
}

// ============================================================================
// QuickTime Control Packet Builders
// ============================================================================

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_build_ping_packet(out_16: *mut u8) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if out_16.is_null() {
            return;
        }
        let pkt = build_ping_packet();
        unsafe { std::ptr::copy_nonoverlapping(pkt.as_ptr(), out_16, 16) };
    }));
}

#[no_mangle]
pub extern "C" fn tjcap_rs_cm_build_hpd1_dict(
    valeria_clean_bar: u8,
    max_w: u32,
    max_h: u32,
) -> *mut StringDict {
    catch_unwind(AssertUnwindSafe(|| {
        Box::into_raw(Box::new(build_hpd1_device_info_dict(
            valeria_clean_bar != 0,
            max_w,
            max_h,
        )))
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub extern "C" fn tjcap_rs_cm_build_hpa1_dict() -> *mut StringDict {
    catch_unwind(AssertUnwindSafe(|| {
        Box::into_raw(Box::new(build_hpa1_device_info_dict()))
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_build_asyn_dict_packet(
    subtype: u32,
    clock_ref: u64,
    dict: *const StringDict,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if dict.is_null() {
            return;
        }
        let d = unsafe { &*dict };
        let pkt = build_asyn_dict_packet(subtype, clock_ref, d);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, pkt.as_ptr(), pkt.len()) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_build_asyn_need_packet(
    video_device_clock_ref: u64,
    out_20: *mut u8,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if out_20.is_null() {
            return;
        }
        let pkt = build_asyn_need_packet(video_device_clock_ref);
        unsafe { std::ptr::copy_nonoverlapping(pkt.as_ptr(), out_20, 20) };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_build_asyn_hpd0_packet(out_20: *mut u8) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if out_20.is_null() {
            return;
        }
        let pkt = build_asyn_hpd0_packet();
        unsafe { std::ptr::copy_nonoverlapping(pkt.as_ptr(), out_20, 20) };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_build_asyn_hpa0_packet(
    audio_device_clock_ref: u64,
    out_20: *mut u8,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if out_20.is_null() {
            return;
        }
        let pkt = build_asyn_hpa0_packet(audio_device_clock_ref);
        unsafe { std::ptr::copy_nonoverlapping(pkt.as_ptr(), out_20, 20) };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_build_rply_clock_ref(
    correlation_id: u64,
    local_clock_ref: u64,
    out_28: *mut u8,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if out_28.is_null() {
            return;
        }
        let pkt = build_rply_clock_ref(correlation_id, local_clock_ref);
        unsafe { std::ptr::copy_nonoverlapping(pkt.as_ptr(), out_28, 28) };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_build_rply_afmt_ok(
    correlation_id: u64,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let pkt = build_rply_afmt_ok(correlation_id);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, pkt.as_ptr(), pkt.len()) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_build_rply_cmtime(
    correlation_id: u64,
    time: *const CmTime,
    out_44: *mut u8,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if time.is_null() || out_44.is_null() {
            return;
        }
        let t = unsafe { &*time };
        let pkt = build_rply_cmtime(correlation_id, t);
        unsafe { std::ptr::copy_nonoverlapping(pkt.as_ptr(), out_44, 44) };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_build_rply_skew(
    correlation_id: u64,
    skew_hz: f64,
    out_28: *mut u8,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if out_28.is_null() {
            return;
        }
        let pkt = build_rply_skew(correlation_id, skew_hz);
        unsafe { std::ptr::copy_nonoverlapping(pkt.as_ptr(), out_28, 28) };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_cm_build_rply_zero64(correlation_id: u64, out_24: *mut u8) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if out_24.is_null() {
            return;
        }
        let pkt = build_rply_zero64(correlation_id);
        unsafe { std::ptr::copy_nonoverlapping(pkt.as_ptr(), out_24, 24) };
    }));
}

// ============================================================================
// QtSession FFI
// ============================================================================

struct FfiQtCallbacks {
    ctx: *mut c_void,
    has_send_fn: bool,
    on_send: QtSendPacketCallback,
    on_video: QtVideoPacketCallback,
    on_audio: QtAudioPacketCallback,
    on_stage_log: QtStageLogCallback,
}

impl QtSessionCallbacks for FfiQtCallbacks {
    fn send_packet(&mut self, pkt: &[u8]) -> Option<bool> {
        if !self.has_send_fn {
            return None;
        }
        let cb = self.on_send?;
        let ok = unsafe { cb(self.ctx, pkt.as_ptr(), pkt.len()) };
        Some(ok != 0)
    }

    fn on_video(&mut self, pkt: QtVideoPacketRef<'_>) {
        if let Some(cb) = self.on_video {
            unsafe {
                cb(
                    self.ctx,
                    pkt.annexb_data.as_ptr(),
                    pkt.annexb_data.len(),
                    pkt.width,
                    pkt.height,
                    pkt.pts_ns,
                    u8::from(pkt.is_keyframe),
                    pkt.video_packets_total,
                );
            }
        }
    }

    fn on_audio(&mut self, pkt: QtAudioPacketRef<'_>) {
        if let Some(cb) = self.on_audio {
            unsafe {
                cb(
                    self.ctx,
                    pkt.pcm_s16le.as_ptr(),
                    pkt.pcm_s16le.len(),
                    pkt.sample_rate,
                    pkt.channels,
                    pkt.pts_ns,
                    pkt.audio_packets_total,
                );
            }
        }
    }

    fn on_stage_log(&mut self, stage: u8, state: u8, msg: &str) {
        if let Some(cb) = self.on_stage_log {
            unsafe {
                cb(self.ctx, stage, state, msg.as_ptr(), msg.len());
            }
        }
    }
}

#[no_mangle]
pub extern "C" fn tjcap_rs_qt_session_new(
    valeria_clean_status_bar: u8,
    max_width: u32,
    max_height: u32,
) -> *mut QtSession {
    catch_unwind(AssertUnwindSafe(|| {
        let cfg = QtSessionConfig {
            valeria_clean_status_bar: valeria_clean_status_bar != 0,
            max_width,
            max_height,
        };
        Box::into_raw(Box::new(QtSession::new(cfg)))
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_qt_session_free(session: *mut QtSession) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if !session.is_null() {
            unsafe {
                drop(Box::from_raw(session));
            }
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_qt_session_reset(session: *mut QtSession) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if !session.is_null() {
            unsafe { (&mut *session).reset() };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_qt_session_feed(
    session: *mut QtSession,
    data_ptr: *const u8,
    data_len: usize,
    cb_ctx: *mut c_void,
    has_send_fn: u8,
    on_send: QtSendPacketCallback,
    on_video: QtVideoPacketCallback,
    on_audio: QtAudioPacketCallback,
    on_stage_log: QtStageLogCallback,
    out_telemetry: *mut QtSessionTelemetry,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        if session.is_null() {
            return 0;
        }
        let s = unsafe { &mut *session };
        let chunk = unsafe { slice_from_raw(data_ptr, data_len) };
        let mut cb = FfiQtCallbacks {
            ctx: cb_ctx,
            has_send_fn: has_send_fn != 0,
            on_send,
            on_video,
            on_audio,
            on_stage_log,
        };
        let ok = s.feed_usb_bytes(chunk, &mut cb);
        if !out_telemetry.is_null() {
            unsafe { *out_telemetry = s.telemetry() };
        }
        u8::from(ok)
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_qt_session_get_telemetry(
    session: *const QtSession,
    out_telemetry: *mut QtSessionTelemetry,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if session.is_null() || out_telemetry.is_null() {
            return;
        }
        let s = unsafe { &*session };
        unsafe { *out_telemetry = s.telemetry() };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_qt_session_build_stop_packets(
    session: *const QtSession,
    cb_ctx: *mut c_void,
    on_packet: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if session.is_null() {
            return;
        }
        let s = unsafe { &*session };
        let pkts = s.build_stop_packets();
        if let Some(cb) = on_packet {
            for pkt in &pkts {
                unsafe { cb(cb_ctx, pkt.as_ptr(), pkt.len()) };
            }
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_qt_format_diag_summary(
    telemetry: *const QtSessionTelemetry,
    cb_ctx: *mut c_void,
    on_str: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if telemetry.is_null() {
            return;
        }
        let t = unsafe { &*telemetry };
        let summary = format_diag_summary(t);
        if let Some(cb) = on_str {
            unsafe { cb(cb_ctx, summary.as_ptr(), summary.len()) };
        }
    }));
}
