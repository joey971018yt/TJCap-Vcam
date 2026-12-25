//! High-throughput NV12 image scaling, letterboxing, and BT.709 color conversion kernels.
//!
//! Provides bit-exact x86-64 SSE2 vectorized kernels matching the integer BT.709
//! formulas pixel-for-pixel, backed by `thread_local` horizontal LUT caches to avoid
//! per-frame allocations and divisions in inner scanline loops.

use std::cell::RefCell;

#[cfg(all(target_arch = "x86_64", target_feature = "sse2"))]
use core::arch::x86_64::{
    __m128i, _mm_add_epi16, _mm_and_si128, _mm_loadl_epi64, _mm_loadu_si128, _mm_mullo_epi16,
    _mm_or_si128, _mm_packus_epi16, _mm_set1_epi16, _mm_set1_epi32, _mm_set1_epi8,
    _mm_setzero_si128, _mm_slli_epi16, _mm_slli_epi32, _mm_srai_epi16, _mm_srli_epi32,
    _mm_store_si128, _mm_storeu_si128, _mm_sub_epi16, _mm_subs_epu8, _mm_unpackhi_epi16,
    _mm_unpackhi_epi8, _mm_unpacklo_epi16, _mm_unpacklo_epi8,
};

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct LetterboxRect {
    pub x: u32,
    pub y: u32,
    pub width: u32,
    pub height: u32,
}

#[derive(Default)]
struct ScaleNv12LutCache {
    src_w: u32,
    fit_w: u32,
    sx0: Vec<u32>,
    sx1: Vec<u32>,
    wx: Vec<u16>,
    inv_wx: Vec<u16>,
    uv_sx_byte: Vec<u32>,
}

impl ScaleNv12LutCache {
    fn ensure(&mut self, sw: u32, fw: u32) {
        if self.src_w == sw && self.fit_w == fw && self.sx0.len() == fw as usize {
            return;
        }
        self.src_w = sw;
        self.fit_w = fw;
        let fw_usize = fw as usize;
        self.sx0.resize(fw_usize, 0);
        self.sx1.resize(fw_usize, 0);
        self.wx.resize(fw_usize, 0);
        self.inv_wx.resize(fw_usize, 0);

        let x_step_fp = (u64::from(sw.saturating_sub(1)) << 8) / u64::from(if fw > 1 { fw - 1 } else { 1 });
        let mut sx_fp: u64 = 0;
        let max_sx = sw.saturating_sub(1);
        for dx in 0..fw_usize {
            let s0 = ((sx_fp >> 8) as u32).min(max_sx);
            let s1 = (s0 + 1).min(max_sx);
            let w = (sx_fp & 0xFF) as u16;
            self.sx0[dx] = s0;
            self.sx1[dx] = s1;
            self.wx[dx] = w;
            self.inv_wx[dx] = 256u16 - w;
            sx_fp = sx_fp.wrapping_add(x_step_fp);
        }

        let src_uv_w = (sw / 2).max(1);
        let fit_uv_w = fw / 2;
        self.uv_sx_byte.resize(fit_uv_w as usize, 0);
        if fit_uv_w > 0 {
            for dx in 0..fit_uv_w {
                let sx = ((u64::from(dx) * u64::from(src_uv_w)) / u64::from(fit_uv_w)) as u32;
                let clamped = sx.min(src_uv_w - 1);
                self.uv_sx_byte[dx as usize] = clamped * 2;
            }
        }
    }
}

#[derive(Default)]
struct PreviewBilinearLutCache {
    src_w: u32,
    dst_w: u32,
    sx0: Vec<u32>,
    sx1: Vec<u32>,
    wx: Vec<u16>,
    inv_wx: Vec<u16>,
    uv_x: Vec<u32>,
    row_y: Vec<u8>,
    row_u: Vec<u8>,
    row_v: Vec<u8>,
}

impl PreviewBilinearLutCache {
    fn ensure(&mut self, sw: u32, dw: u32) {
        if self.src_w == sw && self.dst_w == dw && self.sx0.len() == dw as usize {
            return;
        }
        self.src_w = sw;
        self.dst_w = dw;
        let dw_usize = dw as usize;
        self.sx0.resize(dw_usize, 0);
        self.sx1.resize(dw_usize, 0);
        self.wx.resize(dw_usize, 0);
        self.inv_wx.resize(dw_usize, 0);
        self.uv_x.resize(dw_usize, 0);
        self.row_y.resize(dw_usize + 16, 0);
        self.row_u.resize(dw_usize + 16, 0);
        self.row_v.resize(dw_usize + 16, 0);

        let uv_max_x = if sw >= 2 { (sw - 2) & !1 } else { 0 };
        let x_step_fp = if dw > 1 {
            (u64::from(sw - 1) << 8) / u64::from(dw - 1)
        } else {
            0
        };
        let mut sx_fp: u64 = 0;
        let max_sx = sw.saturating_sub(1);
        for dx in 0..dw_usize {
            let s0 = ((sx_fp >> 8) as u32).min(max_sx);
            let s1 = (s0 + 1).min(max_sx);
            let w = (sx_fp & 0xFF) as u16;
            self.sx0[dx] = s0;
            self.sx1[dx] = s1;
            self.wx[dx] = w;
            self.inv_wx[dx] = 256u16 - w;
            self.uv_x[dx] = (s0 & !1).min(uv_max_x);
            sx_fp = sx_fp.wrapping_add(x_step_fp);
        }
    }
}

thread_local! {
    static SCALE_LUT: RefCell<ScaleNv12LutCache> = RefCell::new(ScaleNv12LutCache::default());
    static PREVIEW_LUT: RefCell<PreviewBilinearLutCache> = RefCell::new(PreviewBilinearLutCache::default());
}

#[inline]
fn clamp_u8(v: i32) -> u8 {
    v.clamp(0, 255) as u8
}

#[cfg(all(target_arch = "x86_64", target_feature = "sse2"))]
#[inline]
#[allow(unused_unsafe)]
unsafe fn convert_8_yuv_to_bgra_sse2(
    y8_lo: __m128i,
    u16_signed: __m128i,
    v16_signed: __m128i,
) -> (__m128i, __m128i) {
    unsafe {
        let zero = _mm_setzero_si128();
        let k16 = _mm_set1_epi8(16);
        let k42 = _mm_set1_epi16(42);
        let k128 = _mm_set1_epi16(128);
        let k203 = _mm_set1_epi16(203);
        let k55 = _mm_set1_epi16(55);
        let k136 = _mm_set1_epi16(136);
        let k29 = _mm_set1_epi16(29);
        let alpha = _mm_set1_epi8(-1);

        let c8 = _mm_subs_epu8(y8_lo, k16);
        let c16 = _mm_unpacklo_epi8(c8, zero);
        let y_scaled = _mm_add_epi16(
            c16,
            _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(c16, k42), k128), 8),
        );

        let r_add = _mm_add_epi16(
            v16_signed,
            _mm_srai_epi16(_mm_mullo_epi16(v16_signed, k203), 8),
        );
        let g_sub = _mm_srai_epi16(
            _mm_add_epi16(
                _mm_mullo_epi16(u16_signed, k55),
                _mm_mullo_epi16(v16_signed, k136),
            ),
            8,
        );
        let b_add = _mm_add_epi16(
            _mm_slli_epi16(u16_signed, 1),
            _mm_srai_epi16(_mm_mullo_epi16(u16_signed, k29), 8),
        );

        let b16 = _mm_add_epi16(y_scaled, b_add);
        let g16 = _mm_sub_epi16(y_scaled, g_sub);
        let r16 = _mm_add_epi16(y_scaled, r_add);

        let b8 = _mm_packus_epi16(b16, b16);
        let g8 = _mm_packus_epi16(g16, g16);
        let r8 = _mm_packus_epi16(r16, r16);

        let bg = _mm_unpacklo_epi8(b8, g8);
        let ra = _mm_unpacklo_epi8(r8, alpha);
        let out_px03 = _mm_unpacklo_epi16(bg, ra);
        let out_px47 = _mm_unpackhi_epi16(bg, ra);
        (out_px03, out_px47)
    }
}

#[cfg(all(target_arch = "x86_64", target_feature = "sse2"))]
#[inline]
#[allow(unused_unsafe)]
unsafe fn unpack_nv12_uv8_sse2(uv_ptr: *const u8) -> (__m128i, __m128i) {
    unsafe {
        let zero = _mm_setzero_si128();
        let k128 = _mm_set1_epi16(128);
        let mask_u = _mm_set1_epi32(0x0000_FFFF);

        let uv8 = _mm_loadl_epi64(uv_ptr.cast::<__m128i>());
        let uv16 = _mm_unpacklo_epi8(uv8, zero);

        let u_lo = _mm_and_si128(uv16, mask_u);
        let u_dup = _mm_or_si128(u_lo, _mm_slli_epi32(u_lo, 16));

        let v_lo = _mm_srli_epi32(uv16, 16);
        let v_dup = _mm_or_si128(v_lo, _mm_slli_epi32(v_lo, 16));

        let u16_signed = _mm_sub_epi16(u_dup, k128);
        let v16_signed = _mm_sub_epi16(v_dup, k128);
        (u16_signed, v16_signed)
    }
}

#[repr(align(16))]
#[cfg(all(target_arch = "x86_64", target_feature = "sse2"))]
struct Aligned32([u8; 32]);

/// Computes aspect-ratio preserving centered rectangle of `(src_w x src_h)` inside `(box_w x box_h)`.
pub fn compute_aspect_fit_rect(src_w: u32, src_h: u32, box_w: u32, box_h: u32) -> LetterboxRect {
    if src_w == 0 || src_h == 0 || box_w == 0 || box_h == 0 {
        return LetterboxRect::default();
    }
    let lhs = u64::from(src_w) * u64::from(box_h);
    let rhs = u64::from(box_w) * u64::from(src_h);
    let mut fit_w = box_w;
    let mut fit_h = box_h;
    if lhs > rhs {
        fit_w = box_w;
        fit_h = ((u64::from(box_w) * u64::from(src_h) + u64::from(src_w / 2)) / u64::from(src_w))
            as u32;
    } else if lhs < rhs {
        fit_h = box_h;
        fit_w = ((u64::from(box_h) * u64::from(src_w) + u64::from(src_h / 2)) / u64::from(src_h))
            as u32;
    }
    let width = fit_w.clamp(1, box_w);
    let height = fit_h.clamp(1, box_h);
    LetterboxRect {
        x: (box_w - width) / 2,
        y: (box_h - height) / 2,
        width,
        height,
    }
}

/// Scales an NV12 frame (`src_y`, `src_uv`) into a fixed NV12 canvas (`dst_nv12`, `dst_w x dst_h`)
/// while preserving aspect ratio and filling letterbox/pillarbox margins with BT.709 black (`Y=16, UV=128`).
#[allow(clippy::too_many_arguments)]
pub fn scale_and_letterbox_nv12(
    src_y: &[u8],
    src_y_stride: u32,
    src_uv: &[u8],
    src_uv_stride: u32,
    src_w: u32,
    src_h: u32,
    dst_nv12: &mut [u8],
    dst_w: u32,
    dst_h: u32,
) {
    if src_w == 0 || src_h == 0 || dst_w < 2 || dst_h < 2 {
        return;
    }
    let dst_w = dst_w & !1;
    let dst_h = dst_h & !1;
    let dst_w_us = dst_w as usize;
    let dst_h_us = dst_h as usize;
    let dst_y_bytes = match dst_w_us.checked_mul(dst_h_us) {
        Some(v) => v,
        None => return,
    };
    let dst_uv_bytes = dst_y_bytes / 2;
    if dst_nv12.len() < dst_y_bytes + dst_uv_bytes {
        return;
    }

    let src_w_us = src_w as usize;
    let src_h_us = src_h as usize;
    let src_y_stride_us = src_y_stride as usize;
    let src_uv_stride_us = src_uv_stride as usize;
    let src_uv_h = (src_h / 2).max(1) as usize;
    let src_uv_row_w = ((src_w / 2).max(1) * 2) as usize;

    let min_src_y = (src_h_us - 1)
        .checked_mul(src_y_stride_us)
        .and_then(|v| v.checked_add(src_w_us));
    let min_src_uv = (src_uv_h - 1)
        .checked_mul(src_uv_stride_us)
        .and_then(|v| v.checked_add(src_uv_row_w));
    if min_src_y.is_none_or(|m| src_y.len() < m) || min_src_uv.is_none_or(|m| src_uv.len() < m) {
        return;
    }

    let (dst_y, dst_uv) = dst_nv12.split_at_mut(dst_y_bytes);
    let dst_uv = &mut dst_uv[..dst_uv_bytes];

    // Fast path: exact 1:1 dimensions
    if src_w == dst_w && src_h == dst_h {
        if src_y_stride == dst_w {
            dst_y.copy_from_slice(&src_y[..dst_y_bytes]);
        } else {
            for y in 0..dst_h_us {
                let s_off = y * src_y_stride_us;
                let d_off = y * dst_w_us;
                dst_y[d_off..d_off + dst_w_us].copy_from_slice(&src_y[s_off..s_off + dst_w_us]);
            }
        }
        let uv_h = dst_h_us / 2;
        if src_uv_stride == dst_w {
            dst_uv.copy_from_slice(&src_uv[..dst_uv_bytes]);
        } else {
            for y in 0..uv_h {
                let s_off = y * src_uv_stride_us;
                let d_off = y * dst_w_us;
                dst_uv[d_off..d_off + dst_w_us].copy_from_slice(&src_uv[s_off..s_off + dst_w_us]);
            }
        }
        return;
    }

    // Aspect-preserving even-aligned target rectangle
    let lhs = u64::from(src_w) * u64::from(dst_h);
    let rhs = u64::from(dst_w) * u64::from(src_h);
    let mut fit_w = dst_w;
    let mut fit_h = dst_h;
    if lhs > rhs {
        fit_w = dst_w;
        fit_h = ((u64::from(dst_w) * u64::from(src_h)) / u64::from(src_w)) as u32;
    } else if lhs < rhs {
        fit_h = dst_h;
        fit_w = ((u64::from(dst_h) * u64::from(src_w)) / u64::from(src_h)) as u32;
    }
    fit_w = (fit_w & !1).clamp(2, dst_w);
    fit_h = (fit_h & !1).clamp(2, dst_h);

    let off_x = ((dst_w - fit_w) / 2) & !1;
    let off_y = ((dst_h - fit_h) / 2) & !1;
    let off_x_us = off_x as usize;
    let off_y_us = off_y as usize;
    let fit_w_us = fit_w as usize;
    let fit_h_us = fit_h as usize;

    // Fill ONLY the letterbox/pillarbox margins with BT.709 studio black (Y=16, UV=128)
    if off_y > 0 {
        dst_y[..off_y_us * dst_w_us].fill(16);
        dst_uv[..(off_y_us / 2) * dst_w_us].fill(128);
    }
    let bot_y_us = off_y_us + fit_h_us;
    if bot_y_us < dst_h_us {
        dst_y[bot_y_us * dst_w_us..dst_h_us * dst_w_us].fill(16);
        dst_uv[(bot_y_us / 2) * dst_w_us..(dst_h_us / 2) * dst_w_us].fill(128);
    }
    if fit_w < dst_w {
        let right_x = off_x_us + fit_w_us;
        for y in off_y_us..bot_y_us {
            let y_line = &mut dst_y[y * dst_w_us..(y + 1) * dst_w_us];
            if off_x_us > 0 {
                y_line[..off_x_us].fill(16);
            }
            if right_x < dst_w_us {
                y_line[right_x..].fill(16);
            }
        }
        for y in (off_y_us / 2)..(bot_y_us / 2) {
            let uv_line = &mut dst_uv[y * dst_w_us..(y + 1) * dst_w_us];
            if off_x_us > 0 {
                uv_line[..off_x_us].fill(128);
            }
            if right_x < dst_w_us {
                uv_line[right_x..].fill(128);
            }
        }
    }

    SCALE_LUT.with(|cell| {
        let mut lut = cell.borrow_mut();
        lut.ensure(src_w, fit_w);
        let sx0_arr = &lut.sx0[..fit_w_us];
        let sx1_arr = &lut.sx1[..fit_w_us];
        let wx_arr = &lut.wx[..fit_w_us];
        let inv_wx_arr = &lut.inv_wx[..fit_w_us];

        let y_num = u64::from(src_h.saturating_sub(1)) << 8;
        let y_den = u64::from(if fit_h > 1 { fit_h - 1 } else { 1 });
        let max_sy = src_h - 1;

        for dy in 0..fit_h_us {
            let sy_fp = (dy as u64 * y_num) / y_den;
            let sy0 = ((sy_fp >> 8) as u32).min(max_sy);
            let sy1 = (sy0 + 1).min(max_sy);
            let wy = (sy_fp & 0xFF) as u32;

            let row0_off = (sy0 as usize) * src_y_stride_us;
            let row0 = &src_y[row0_off..row0_off + src_w_us];
            let drow_off = (off_y_us + dy) * dst_w_us + off_x_us;
            let drow = &mut dst_y[drow_off..drow_off + fit_w_us];

            if wy == 0 || sy0 == sy1 {
                for dx in 0..fit_w_us {
                    let top = u32::from(row0[sx0_arr[dx] as usize]) * u32::from(inv_wx_arr[dx])
                        + u32::from(row0[sx1_arr[dx] as usize]) * u32::from(wx_arr[dx]);
                    drow[dx] = ((top + 128) >> 8) as u8;
                }
            } else {
                let row1_off = (sy1 as usize) * src_y_stride_us;
                let row1 = &src_y[row1_off..row1_off + src_w_us];
                let inv_wy = 256u32 - wy;
                for dx in 0..fit_w_us {
                    let s0 = sx0_arr[dx] as usize;
                    let s1 = sx1_arr[dx] as usize;
                    let w0 = u32::from(inv_wx_arr[dx]);
                    let w1 = u32::from(wx_arr[dx]);
                    let top = u32::from(row0[s0]) * w0 + u32::from(row0[s1]) * w1;
                    let bot = u32::from(row1[s0]) * w0 + u32::from(row1[s1]) * w1;
                    drow[dx] = ((top * inv_wy + bot * wy + 32768) >> 16) as u8;
                }
            }
        }

        let fit_uv_w = fit_w_us / 2;
        let fit_uv_h = fit_h_us / 2;
        let uv_map = &lut.uv_sx_byte[..fit_uv_w];

        for dy in 0..fit_uv_h {
            let sy = (((dy as u64) * (src_uv_h as u64)) / (fit_uv_h as u64)) as usize;
            let sy = sy.min(src_uv_h - 1);
            let srow_off = sy * src_uv_stride_us;
            let srow = &src_uv[srow_off..srow_off + src_uv_row_w];
            let drow_off = ((off_y_us / 2) + dy) * dst_w_us + off_x_us;
            let drow = &mut dst_uv[drow_off..drow_off + fit_w_us];

            for (dx, &sb) in uv_map.iter().enumerate() {
                let sb_us = sb as usize;
                drow[dx * 2] = srow[sb_us];
                drow[dx * 2 + 1] = srow[sb_us + 1];
            }
        }
    });
}

/// Downscales or copies a contiguous NV12 frame to `dst_w x dst_h` NV12.
pub fn resize_nv12_fast(
    src_nv12: &[u8],
    src_w: u32,
    src_h: u32,
    dst_nv12: &mut [u8],
    dst_w: u32,
    dst_h: u32,
) {
    let src_y_bytes = match (src_w as usize).checked_mul(src_h as usize) {
        Some(v) => v,
        None => return,
    };
    let src_total = src_y_bytes + src_y_bytes / 2;
    if src_nv12.len() < src_total {
        return;
    }
    if src_w == dst_w && src_h == dst_h {
        if dst_nv12.len() >= src_total {
            dst_nv12[..src_total].copy_from_slice(&src_nv12[..src_total]);
        }
        return;
    }
    let (src_y, src_uv) = src_nv12.split_at(src_y_bytes);
    scale_and_letterbox_nv12(src_y, src_w, src_uv, src_w, src_w, src_h, dst_nv12, dst_w, dst_h);
}

/// Converts contiguous NV12 (`width x height`) to packed YUY2 (`width * height * 2` bytes).
#[allow(unused_unsafe)]
pub fn convert_nv12_to_yuy2(src_nv12: &[u8], width: u32, height: u32, dst_yuy2: &mut [u8]) {
    if width < 2 || height == 0 {
        return;
    }
    let w = width as usize;
    let h = height as usize;
    let y_bytes = match w.checked_mul(h) {
        Some(v) => v,
        None => return,
    };
    let uv_h = h.div_ceil(2);
    if src_nv12.len() < y_bytes + uv_h * w || dst_yuy2.len() < y_bytes * 2 {
        return;
    }
    let (src_y, src_uv) = src_nv12.split_at(y_bytes);

    for y in 0..h {
        let y_row = &src_y[y * w..(y + 1) * w];
        let uv_row = &src_uv[(y / 2) * w..((y / 2) + 1) * w];
        let out_row = &mut dst_yuy2[y * w * 2..(y + 1) * w * 2];

        let mut x = 0usize;
        #[cfg(all(target_arch = "x86_64", target_feature = "sse2"))]
        {
            while x + 16 <= w {
                unsafe {
                    let yv = _mm_loadu_si128(y_row.as_ptr().add(x).cast::<__m128i>());
                    let uvv = _mm_loadu_si128(uv_row.as_ptr().add(x).cast::<__m128i>());
                    let lo = _mm_unpacklo_epi8(yv, uvv);
                    let hi = _mm_unpackhi_epi8(yv, uvv);
                    let dst_ptr = out_row.as_mut_ptr().add(x * 2);
                    _mm_storeu_si128(dst_ptr.cast::<__m128i>(), lo);
                    _mm_storeu_si128(dst_ptr.add(16).cast::<__m128i>(), hi);
                }
                x += 16;
            }
        }
        while x + 1 < w {
            let o = x * 2;
            out_row[o] = y_row[x];
            out_row[o + 1] = uv_row[x];
            out_row[o + 2] = y_row[x + 1];
            out_row[o + 3] = uv_row[x + 1];
            x += 2;
        }
    }
}

/// Converts contiguous NV12 (`width x height`) to Windows DirectShow bottom-up BGR24 (`width * height * 3` bytes).
#[allow(unused_unsafe)]
pub fn convert_nv12_to_rgb24_bottom_up(
    src_nv12: &[u8],
    width: u32,
    height: u32,
    dst_bgr24: &mut [u8],
) {
    if width < 2 || height == 0 {
        return;
    }
    let w = width as usize;
    let h = height as usize;
    let y_bytes = match w.checked_mul(h) {
        Some(v) => v,
        None => return,
    };
    let dst_stride = w * 3;
    let uv_h = h.div_ceil(2);
    if src_nv12.len() < y_bytes + uv_h * w || dst_bgr24.len() < dst_stride * h {
        return;
    }
    let (src_y, src_uv) = src_nv12.split_at(y_bytes);

    for y in 0..h {
        let y_row = &src_y[y * w..(y + 1) * w];
        let uv_row = &src_uv[(y / 2) * w..((y / 2) + 1) * w];
        let out_row = &mut dst_bgr24[(h - 1 - y) * dst_stride..(h - y) * dst_stride];

        let mut x = 0usize;
        #[cfg(all(target_arch = "x86_64", target_feature = "sse2"))]
        {
            let mut bgra_tmp = Aligned32([0u8; 32]);
            while x + 8 <= w {
                unsafe {
                    let y8 = _mm_loadl_epi64(y_row.as_ptr().add(x).cast::<__m128i>());
                    let (u16, v16) = unpack_nv12_uv8_sse2(uv_row.as_ptr().add(x));
                    let (px03, px47) = convert_8_yuv_to_bgra_sse2(y8, u16, v16);
                    _mm_store_si128(bgra_tmp.0.as_mut_ptr().cast::<__m128i>(), px03);
                    _mm_store_si128(bgra_tmp.0.as_mut_ptr().add(16).cast::<__m128i>(), px47);
                }
                let mut o = x * 3;
                for i in 0..8 {
                    out_row[o] = bgra_tmp.0[i * 4];
                    out_row[o + 1] = bgra_tmp.0[i * 4 + 1];
                    out_row[o + 2] = bgra_tmp.0[i * 4 + 2];
                    o += 3;
                }
                x += 8;
            }
        }
        while x + 1 < w {
            let u = i32::from(uv_row[x]) - 128;
            let v = i32::from(uv_row[x + 1]) - 128;
            let r_add = (459 * v) >> 8;
            let g_sub = (55 * u + 136 * v) >> 8;
            let b_add = (541 * u) >> 8;

            for k in 0..2 {
                let c = (i32::from(y_row[x + k]) - 16).max(0);
                let y_scaled = (298 * c + 128) >> 8;
                let o = (x + k) * 3;
                out_row[o] = clamp_u8(y_scaled + b_add);
                out_row[o + 1] = clamp_u8(y_scaled - g_sub);
                out_row[o + 2] = clamp_u8(y_scaled + r_add);
            }
            x += 2;
        }
    }
}

/// Converts full-resolution contiguous NV12 (`width x height`) to top-down BGRA32 (`A=255`).
#[allow(unused_unsafe)]
pub fn convert_nv12_to_bgra32_top_down(
    src_nv12: &[u8],
    width: u32,
    height: u32,
    dst_bgra: &mut [u8],
) {
    if width < 2 || height < 2 {
        return;
    }
    let w = width as usize;
    let h = height as usize;
    let y_bytes = match w.checked_mul(h) {
        Some(v) => v,
        None => return,
    };
    let dst_stride = w * 4;
    let uv_h = h.div_ceil(2);
    if src_nv12.len() < y_bytes + uv_h * w || dst_bgra.len() < dst_stride * h {
        return;
    }
    let (src_y, src_uv) = src_nv12.split_at(y_bytes);

    for y in 0..h {
        let y_row = &src_y[y * w..(y + 1) * w];
        let uv_row = &src_uv[(y / 2) * w..((y / 2) + 1) * w];
        let out_row = &mut dst_bgra[y * dst_stride..(y + 1) * dst_stride];

        let mut x = 0usize;
        #[cfg(all(target_arch = "x86_64", target_feature = "sse2"))]
        {
            while x + 8 <= w {
                unsafe {
                    let y8 = _mm_loadl_epi64(y_row.as_ptr().add(x).cast::<__m128i>());
                    let (u16, v16) = unpack_nv12_uv8_sse2(uv_row.as_ptr().add(x));
                    let (px03, px47) = convert_8_yuv_to_bgra_sse2(y8, u16, v16);
                    let dst_ptr = out_row.as_mut_ptr().add(x * 4);
                    _mm_storeu_si128(dst_ptr.cast::<__m128i>(), px03);
                    _mm_storeu_si128(dst_ptr.add(16).cast::<__m128i>(), px47);
                }
                x += 8;
            }
        }
        while x + 1 < w {
            let u = i32::from(uv_row[x]) - 128;
            let v = i32::from(uv_row[x + 1]) - 128;
            let r_add = (459 * v) >> 8;
            let g_sub = (55 * u + 136 * v) >> 8;
            let b_add = (541 * u) >> 8;

            for k in 0..2 {
                let c = (i32::from(y_row[x + k]) - 16).max(0);
                let y_scaled = (298 * c + 128) >> 8;
                let o = (x + k) * 4;
                out_row[o] = clamp_u8(y_scaled + b_add);
                out_row[o + 1] = clamp_u8(y_scaled - g_sub);
                out_row[o + 2] = clamp_u8(y_scaled + r_add);
                out_row[o + 3] = 255;
            }
            x += 2;
        }
        if (w & 1) != 0 {
            let last_x = w - 1;
            let uv_x = (last_x & !1).min(w.saturating_sub(2));
            let u = i32::from(uv_row[uv_x]) - 128;
            let v = i32::from(uv_row[uv_x + 1]) - 128;
            let c = (i32::from(y_row[last_x]) - 16).max(0);
            let y_scaled = (298 * c + 128) >> 8;
            let o = last_x * 4;
            out_row[o] = clamp_u8(y_scaled + ((541 * u) >> 8));
            out_row[o + 1] = clamp_u8(y_scaled - ((55 * u + 136 * v) >> 8));
            out_row[o + 2] = clamp_u8(y_scaled + ((459 * v) >> 8));
            out_row[o + 3] = 255;
        }
    }
}

/// Scales & converts contiguous NV12 (`src_w x src_h`) to top-down BGRA32 (`dst_w x dst_h`)
/// with bilinear luma filtering and SSE2 BT.709 color conversion.
#[allow(unused_unsafe)]
pub fn sample_nv12_to_bgra32_bilinear(
    src_nv12: &[u8],
    src_w: u32,
    src_h: u32,
    dst_bgra: &mut [u8],
    dst_w: u32,
    dst_h: u32,
) {
    if src_w < 2 || src_h < 2 || dst_w == 0 || dst_h == 0 {
        return;
    }
    if src_w == dst_w && src_h == dst_h {
        convert_nv12_to_bgra32_top_down(src_nv12, src_w, src_h, dst_bgra);
        return;
    }

    let sw = src_w as usize;
    let sh = src_h as usize;
    let dw = dst_w as usize;
    let dh = dst_h as usize;
    let src_y_bytes = match sw.checked_mul(sh) {
        Some(v) => v,
        None => return,
    };
    let uv_rows = sh / 2;
    let dst_bytes = match dw.checked_mul(dh).and_then(|v| v.checked_mul(4)) {
        Some(v) => v,
        None => return,
    };
    if src_nv12.len() < src_y_bytes + uv_rows * sw || dst_bgra.len() < dst_bytes {
        return;
    }
    let (src_y, src_uv) = src_nv12.split_at(src_y_bytes);
    let uv_max_y = uv_rows.saturating_sub(1);
    let y_step_fp = if dst_h > 1 {
        (u64::from(src_h - 1) << 8) / u64::from(dst_h - 1)
    } else {
        0
    };

    PREVIEW_LUT.with(|cell| {
        let mut lut_guard = cell.borrow_mut();
        lut_guard.ensure(src_w, dst_w);
        let PreviewBilinearLutCache {
            sx0,
            sx1,
            wx,
            inv_wx,
            uv_x,
            row_y,
            row_u,
            row_v,
            ..
        } = &mut *lut_guard;

        let mut sy_fp: u64 = 0;
        let max_sy = src_h - 1;
        for dy in 0..dh {
            let sy0 = ((sy_fp >> 8) as u32).min(max_sy);
            let sy1 = (sy0 + 1).min(max_sy);
            let wy = (sy_fp & 0xFF) as u32;
            sy_fp = sy_fp.wrapping_add(y_step_fp);

            let y_row0 = &src_y[(sy0 as usize) * sw..((sy0 as usize) + 1) * sw];
            let uv_y = ((sy0 as usize) >> 1).min(uv_max_y);
            let uv_row = &src_uv[uv_y * sw..(uv_y + 1) * sw];
            let out_row = &mut dst_bgra[dy * dw * 4..(dy + 1) * dw * 4];

            if wy == 0 || sy0 == sy1 {
                for dx in 0..dw {
                    let top = u32::from(y_row0[sx0[dx] as usize]) * u32::from(inv_wx[dx])
                        + u32::from(y_row0[sx1[dx] as usize]) * u32::from(wx[dx]);
                    row_y[dx] = ((top + 128) >> 8) as u8;
                    let ux = uv_x[dx] as usize;
                    row_u[dx] = uv_row[ux];
                    row_v[dx] = uv_row[ux + 1];
                }
            } else {
                let y_row1 = &src_y[(sy1 as usize) * sw..((sy1 as usize) + 1) * sw];
                let inv_wy = 256u32 - wy;
                for dx in 0..dw {
                    let s0 = sx0[dx] as usize;
                    let s1 = sx1[dx] as usize;
                    let w0 = u32::from(inv_wx[dx]);
                    let w1 = u32::from(wx[dx]);
                    let top = u32::from(y_row0[s0]) * w0 + u32::from(y_row0[s1]) * w1;
                    let bot = u32::from(y_row1[s0]) * w0 + u32::from(y_row1[s1]) * w1;
                    row_y[dx] = ((top * inv_wy + bot * wy + 32768) >> 16) as u8;
                    let ux = uv_x[dx] as usize;
                    row_u[dx] = uv_row[ux];
                    row_v[dx] = uv_row[ux + 1];
                }
            }

            let mut dx = 0usize;
            #[cfg(all(target_arch = "x86_64", target_feature = "sse2"))]
            {
                unsafe {
                    let zero = _mm_setzero_si128();
                    let k128 = _mm_set1_epi16(128);
                    while dx + 8 <= dw {
                        let y8 = _mm_loadl_epi64(row_y.as_ptr().add(dx).cast::<__m128i>());
                        let u8_v = _mm_loadl_epi64(row_u.as_ptr().add(dx).cast::<__m128i>());
                        let v8_v = _mm_loadl_epi64(row_v.as_ptr().add(dx).cast::<__m128i>());
                        let u16 = _mm_sub_epi16(_mm_unpacklo_epi8(u8_v, zero), k128);
                        let v16 = _mm_sub_epi16(_mm_unpacklo_epi8(v8_v, zero), k128);
                        let (px03, px47) = convert_8_yuv_to_bgra_sse2(y8, u16, v16);
                        let dst_ptr = out_row.as_mut_ptr().add(dx * 4);
                        _mm_storeu_si128(dst_ptr.cast::<__m128i>(), px03);
                        _mm_storeu_si128(dst_ptr.add(16).cast::<__m128i>(), px47);
                        dx += 8;
                    }
                }
            }
            while dx < dw {
                let u = i32::from(row_u[dx]) - 128;
                let v = i32::from(row_v[dx]) - 128;
                let c = (i32::from(row_y[dx]) - 16).max(0);
                let y_scaled = (298 * c + 128) >> 8;
                let o = dx * 4;
                out_row[o] = clamp_u8(y_scaled + ((541 * u) >> 8));
                out_row[o + 1] = clamp_u8(y_scaled - ((55 * u + 136 * v) >> 8));
                out_row[o + 2] = clamp_u8(y_scaled + ((459 * v) >> 8));
                out_row[o + 3] = 255;
                dx += 1;
            }
        }
    });
}

/// Generates animated BT.709 HD color bars in contiguous NV12 format.
pub fn generate_animated_color_bars_nv12(
    dst_nv12: &mut [u8],
    width: u32,
    height: u32,
    frame_index: u64,
) {
    const BARS_YUV: [[u8; 3]; 8] = [
        [180, 128, 128], // White
        [168, 44, 136],  // Yellow
        [145, 147, 44],  // Cyan
        [133, 63, 52],   // Green
        [63, 193, 204],  // Magenta
        [51, 109, 212],  // Red
        [28, 212, 120],  // Blue
        [16, 128, 128],  // Black
    ];

    if width < 2 || height < 2 {
        return;
    }
    let w = width as usize;
    let h = height as usize;
    let y_bytes = match w.checked_mul(h) {
        Some(v) => v,
        None => return,
    };
    let uv_h = h / 2;
    let uv_bytes = uv_h * w;
    if dst_nv12.len() < y_bytes + uv_bytes {
        return;
    }

    let (dst_y, dst_uv) = dst_nv12.split_at_mut(y_bytes);
    let dst_uv = &mut dst_uv[..uv_bytes];

    for x in 0..w {
        let bar = ((x * 8) / w).min(7);
        dst_y[x] = BARS_YUV[bar][0];
        if (x & 1) == 0 && x + 1 < w {
            dst_uv[x] = BARS_YUV[bar][1];
            dst_uv[x + 1] = BARS_YUV[bar][2];
        }
    }

    for y in 1..h {
        let (first, rest) = dst_y.split_at_mut(y * w);
        rest[..w].copy_from_slice(&first[..w]);
    }
    for y in 1..uv_h {
        let (first, rest) = dst_uv.split_at_mut(y * w);
        rest[..w].copy_from_slice(&first[..w]);
    }

    let band_top = ((height * 82) / 100) & !1;
    let band_bot = ((height * 90) / 100) & !1;
    let marker_w = ((width / 12) & !1).max(32);
    if width <= marker_w || band_bot <= band_top {
        return;
    }
    let marker_x = (((frame_index.wrapping_mul(12)) % u64::from(width - marker_w)) as u32) & !1;
    let mx = marker_x as usize;
    let mw = marker_w as usize;

    for y in (band_top as usize)..(band_bot as usize).min(h) {
        let row = &mut dst_y[y * w..(y + 1) * w];
        row.fill(28);
        row[mx..mx + mw].fill(235);
    }
    for y in ((band_top / 2) as usize)..((band_bot / 2) as usize).min(uv_h) {
        let row = &mut dst_uv[y * w..(y + 1) * w];
        row.fill(128);
        let m_uv = &mut row[mx..mx + mw];
        let mut x = 0usize;
        while x + 1 < mw {
            m_uv[x] = 90;
            m_uv[x + 1] = 160;
            x += 2;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn scalar_bt709_bgra(y: u8, u: u8, v: u8) -> [u8; 4] {
        let uu = i32::from(u) - 128;
        let vv = i32::from(v) - 128;
        let c = (i32::from(y) - 16).max(0);
        let ys = (298 * c + 128) >> 8;
        [
            clamp_u8(ys + ((541 * uu) >> 8)),
            clamp_u8(ys - ((55 * uu + 136 * vv) >> 8)),
            clamp_u8(ys + ((459 * vv) >> 8)),
            255,
        ]
    }

    #[test]
    fn sse2_kernels_match_scalar_bit_for_bit() {
        let w = 38u32;
        let h = 10u32;
        let mut nv12 = vec![0u8; (w * h * 3 / 2) as usize];
        for y in 0..h {
            for x in 0..w {
                nv12[(y * w + x) as usize] = ((x * 17 + y * 31) & 0xFF) as u8;
            }
        }
        let uv_off = (w * h) as usize;
        for y in 0..(h / 2) {
            for x in (0..w).step_by(2) {
                nv12[uv_off + (y * w + x) as usize] = ((x * 13 + y * 53) & 0xFF) as u8;
                nv12[uv_off + (y * w + x + 1) as usize] = ((255 - x * 7 + y * 41) & 0xFF) as u8;
            }
        }
        nv12[0] = 0;
        nv12[1] = 16;
        nv12[2] = 128;
        nv12[3] = 235;
        nv12[4] = 255;
        nv12[5] = 255;
        nv12[uv_off] = 0;
        nv12[uv_off + 1] = 0;
        nv12[uv_off + 2] = 255;
        nv12[uv_off + 3] = 255;

        let mut yuy2 = vec![0u8; (w * h * 2) as usize];
        convert_nv12_to_yuy2(&nv12, w, h, &mut yuy2);
        for y in 0..h {
            for x in (0..w).step_by(2) {
                let o = ((y * w + x) * 2) as usize;
                assert_eq!(yuy2[o], nv12[(y * w + x) as usize]);
                assert_eq!(yuy2[o + 1], nv12[uv_off + ((y / 2) * w + x) as usize]);
                assert_eq!(yuy2[o + 2], nv12[(y * w + x + 1) as usize]);
                assert_eq!(yuy2[o + 3], nv12[uv_off + ((y / 2) * w + x + 1) as usize]);
            }
        }

        let mut bgra = vec![0u8; (w * h * 4) as usize];
        convert_nv12_to_bgra32_top_down(&nv12, w, h, &mut bgra);
        let mut rgb24 = vec![0u8; (w * h * 3) as usize];
        convert_nv12_to_rgb24_bottom_up(&nv12, w, h, &mut rgb24);

        for y in 0..h {
            for x in 0..w {
                let ux = x & !1;
                let ref_px = scalar_bt709_bgra(
                    nv12[(y * w + x) as usize],
                    nv12[uv_off + ((y / 2) * w + ux) as usize],
                    nv12[uv_off + ((y / 2) * w + ux + 1) as usize],
                );
                let o4 = ((y * w + x) * 4) as usize;
                assert_eq!(&bgra[o4..o4 + 4], &ref_px);
                let o3 = (((h - 1 - y) * w + x) * 3) as usize;
                assert_eq!(&rgb24[o3..o3 + 3], &ref_px[..3]);
            }
        }
    }

    #[test]
    fn aspect_fit_and_letterbox_margins() {
        let r = compute_aspect_fit_rect(1920, 1080, 1000, 1000);
        assert_eq!(r.width, 1000);
        assert_eq!(r.height, 563);
        assert_eq!(r.x, 0);
        assert_eq!(r.y, 218);

        let mut src = vec![200u8; 64 * 36 * 3 / 2];
        src[64 * 36..].fill(90);
        let mut dst = vec![0x77u8; 100 * 100 * 3 / 2];
        resize_nv12_fast(&src, 64, 36, &mut dst, 100, 100);
        assert_eq!(dst[0], 16);
        assert_eq!(dst[50 * 100 + 50], 200);
        assert_eq!(dst[100 * 100], 128);
        assert_eq!(dst[100 * 100 + 25 * 100 + 50], 90);
    }
}
