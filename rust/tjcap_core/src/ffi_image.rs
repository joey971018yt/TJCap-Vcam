//! Panic-safe C ABI surface for Phase 4 NV12 scaling and SSE2 color conversion kernels.
//!
//! # Safety Contract
//! Callers (`src/common/image_convert.cpp`) must pass valid non-overlapping input/output
//! frame buffers matching the documented dimensions and strides. Every entry point wraps
//! execution in `catch_unwind`.

#![allow(clippy::missing_safety_doc, clippy::too_many_arguments)]

use std::panic::{catch_unwind, AssertUnwindSafe};
use std::slice;

use crate::image_convert::{
    compute_aspect_fit_rect, convert_nv12_to_bgra32_top_down, convert_nv12_to_rgb24_bottom_up,
    convert_nv12_to_yuy2, generate_animated_color_bars_nv12, resize_nv12_fast,
    sample_nv12_to_bgra32_bilinear, scale_and_letterbox_nv12, LetterboxRect,
};

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_img_compute_aspect_fit_rect(
    src_w: u32,
    src_h: u32,
    box_w: u32,
    box_h: u32,
    out_rect: *mut LetterboxRect,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if out_rect.is_null() {
            return;
        }
        let r = compute_aspect_fit_rect(src_w, src_h, box_w, box_h);
        unsafe { *out_rect = r };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_img_scale_and_letterbox_nv12(
    src_y: *const u8,
    src_y_stride: u32,
    src_uv: *const u8,
    src_uv_stride: u32,
    src_w: u32,
    src_h: u32,
    dst_nv12: *mut u8,
    dst_w: u32,
    dst_h: u32,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if src_y.is_null()
            || src_uv.is_null()
            || dst_nv12.is_null()
            || src_w == 0
            || src_h == 0
            || dst_w < 2
            || dst_h < 2
        {
            return;
        }
        let dw = (dst_w & !1) as usize;
        let dh = (dst_h & !1) as usize;
        let Some(dst_y_bytes) = dw.checked_mul(dh) else {
            return;
        };
        let Some(dst_total) = dst_y_bytes.checked_add(dst_y_bytes / 2) else {
            return;
        };
        let Some(src_y_len) = ((src_h as usize) - 1)
            .checked_mul(src_y_stride as usize)
            .and_then(|v| v.checked_add(src_w as usize))
        else {
            return;
        };
        let src_uv_h = (src_h / 2).max(1) as usize;
        let src_uv_row_w = ((src_w / 2).max(1) * 2) as usize;
        let Some(src_uv_len) = (src_uv_h - 1)
            .checked_mul(src_uv_stride as usize)
            .and_then(|v| v.checked_add(src_uv_row_w))
        else {
            return;
        };

        let y_slice = unsafe { slice::from_raw_parts(src_y, src_y_len) };
        let uv_slice = unsafe { slice::from_raw_parts(src_uv, src_uv_len) };
        let dst_slice = unsafe { slice::from_raw_parts_mut(dst_nv12, dst_total) };

        scale_and_letterbox_nv12(
            y_slice,
            src_y_stride,
            uv_slice,
            src_uv_stride,
            src_w,
            src_h,
            dst_slice,
            dst_w,
            dst_h,
        );
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_img_resize_nv12_fast(
    src_nv12: *const u8,
    src_w: u32,
    src_h: u32,
    dst_nv12: *mut u8,
    dst_w: u32,
    dst_h: u32,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if src_nv12.is_null()
            || dst_nv12.is_null()
            || src_w == 0
            || src_h == 0
            || dst_w < 2
            || dst_h < 2
        {
            return;
        }
        let Some(src_y_bytes) = (src_w as usize).checked_mul(src_h as usize) else {
            return;
        };
        let Some(src_total) = src_y_bytes.checked_add(src_y_bytes / 2) else {
            return;
        };
        let dw = (dst_w & !1) as usize;
        let dh = (dst_h & !1) as usize;
        let Some(dst_y_bytes) = dw.checked_mul(dh) else {
            return;
        };
        let Some(dst_total) = dst_y_bytes.checked_add(dst_y_bytes / 2) else {
            return;
        };
        let src_slice = unsafe { slice::from_raw_parts(src_nv12, src_total) };
        let dst_slice = unsafe { slice::from_raw_parts_mut(dst_nv12, dst_total) };
        resize_nv12_fast(src_slice, src_w, src_h, dst_slice, dst_w, dst_h);
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_img_convert_nv12_to_yuy2(
    src_nv12: *const u8,
    width: u32,
    height: u32,
    dst_yuy2: *mut u8,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if src_nv12.is_null() || dst_yuy2.is_null() || width < 2 || height == 0 {
            return;
        }
        let w = width as usize;
        let h = height as usize;
        let Some(y_bytes) = w.checked_mul(h) else {
            return;
        };
        let Some(src_total) = y_bytes.checked_add(h.div_ceil(2) * w) else {
            return;
        };
        let Some(dst_total) = y_bytes.checked_mul(2) else {
            return;
        };
        let src_slice = unsafe { slice::from_raw_parts(src_nv12, src_total) };
        let dst_slice = unsafe { slice::from_raw_parts_mut(dst_yuy2, dst_total) };
        convert_nv12_to_yuy2(src_slice, width, height, dst_slice);
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_img_convert_nv12_to_rgb24_bottom_up(
    src_nv12: *const u8,
    width: u32,
    height: u32,
    dst_bgr24: *mut u8,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if src_nv12.is_null() || dst_bgr24.is_null() || width < 2 || height == 0 {
            return;
        }
        let w = width as usize;
        let h = height as usize;
        let Some(y_bytes) = w.checked_mul(h) else {
            return;
        };
        let Some(src_total) = y_bytes.checked_add(h.div_ceil(2) * w) else {
            return;
        };
        let Some(dst_total) = y_bytes.checked_mul(3) else {
            return;
        };
        let src_slice = unsafe { slice::from_raw_parts(src_nv12, src_total) };
        let dst_slice = unsafe { slice::from_raw_parts_mut(dst_bgr24, dst_total) };
        convert_nv12_to_rgb24_bottom_up(src_slice, width, height, dst_slice);
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_img_convert_nv12_to_bgra32_top_down(
    src_nv12: *const u8,
    width: u32,
    height: u32,
    dst_bgra: *mut u8,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if src_nv12.is_null() || dst_bgra.is_null() || width < 2 || height < 2 {
            return;
        }
        let w = width as usize;
        let h = height as usize;
        let Some(y_bytes) = w.checked_mul(h) else {
            return;
        };
        let Some(src_total) = y_bytes.checked_add(h.div_ceil(2) * w) else {
            return;
        };
        let Some(dst_total) = y_bytes.checked_mul(4) else {
            return;
        };
        let src_slice = unsafe { slice::from_raw_parts(src_nv12, src_total) };
        let dst_slice = unsafe { slice::from_raw_parts_mut(dst_bgra, dst_total) };
        convert_nv12_to_bgra32_top_down(src_slice, width, height, dst_slice);
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_img_sample_nv12_to_bgra32_bilinear(
    src_nv12: *const u8,
    src_w: u32,
    src_h: u32,
    dst_bgra: *mut u8,
    dst_w: u32,
    dst_h: u32,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if src_nv12.is_null()
            || dst_bgra.is_null()
            || src_w < 2
            || src_h < 2
            || dst_w == 0
            || dst_h == 0
        {
            return;
        }
        let sw = src_w as usize;
        let sh = src_h as usize;
        let Some(src_y_bytes) = sw.checked_mul(sh) else {
            return;
        };
        let Some(src_total) = src_y_bytes.checked_add(sh.div_ceil(2) * sw) else {
            return;
        };
        let Some(dst_total) = (dst_w as usize)
            .checked_mul(dst_h as usize)
            .and_then(|v| v.checked_mul(4))
        else {
            return;
        };
        let src_slice = unsafe { slice::from_raw_parts(src_nv12, src_total) };
        let dst_slice = unsafe { slice::from_raw_parts_mut(dst_bgra, dst_total) };
        sample_nv12_to_bgra32_bilinear(src_slice, src_w, src_h, dst_slice, dst_w, dst_h);
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_img_generate_animated_color_bars_nv12(
    dst_nv12: *mut u8,
    width: u32,
    height: u32,
    frame_index: u64,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if dst_nv12.is_null() || width < 2 || height < 2 {
            return;
        }
        let w = width as usize;
        let h = height as usize;
        let Some(y_bytes) = w.checked_mul(h) else {
            return;
        };
        let Some(dst_total) = y_bytes.checked_add((h / 2) * w) else {
            return;
        };
        let dst_slice = unsafe { slice::from_raw_parts_mut(dst_nv12, dst_total) };
        generate_animated_color_bars_nv12(dst_slice, width, height, frame_index);
    }));
}
