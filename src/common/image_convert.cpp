#include "ios_vcam/image_convert.h"

#ifdef TJCAP_USE_RUST_CORE

#include "ios_vcam/tjcap_core_ffi.h"

namespace ios_vcam {

LetterboxRect ComputeAspectFitRect(uint32_t src_w, uint32_t src_h, uint32_t box_w, uint32_t box_h) {
    TjCapRsLetterboxRect r{};
    tjcap_rs_img_compute_aspect_fit_rect(src_w, src_h, box_w, box_h, &r);
    return LetterboxRect{r.x, r.y, r.width, r.height};
}

void ScaleAndLetterboxNV12(
    const uint8_t* src_y,
    uint32_t src_y_stride,
    const uint8_t* src_uv,
    uint32_t src_uv_stride,
    uint32_t src_w,
    uint32_t src_h,
    uint8_t* dst_nv12,
    uint32_t dst_w,
    uint32_t dst_h) {
    tjcap_rs_img_scale_and_letterbox_nv12(
        src_y, src_y_stride, src_uv, src_uv_stride, src_w, src_h, dst_nv12, dst_w, dst_h);
}

void ResizeNV12Fast(
    const uint8_t* src_nv12,
    uint32_t src_w,
    uint32_t src_h,
    uint8_t* dst_nv12,
    uint32_t dst_w,
    uint32_t dst_h) {
    tjcap_rs_img_resize_nv12_fast(src_nv12, src_w, src_h, dst_nv12, dst_w, dst_h);
}

void ConvertNV12ToYUY2(
    const uint8_t* src_nv12,
    uint32_t width,
    uint32_t height,
    uint8_t* dst_yuy2) {
    tjcap_rs_img_convert_nv12_to_yuy2(src_nv12, width, height, dst_yuy2);
}

void ConvertNV12ToRGB24BottomUp(
    const uint8_t* src_nv12,
    uint32_t width,
    uint32_t height,
    uint8_t* dst_bgr24) {
    tjcap_rs_img_convert_nv12_to_rgb24_bottom_up(src_nv12, width, height, dst_bgr24);
}

void ConvertNV12ToBGRA32TopDown(
    const uint8_t* src_nv12,
    uint32_t width,
    uint32_t height,
    uint8_t* dst_bgra) {
    tjcap_rs_img_convert_nv12_to_bgra32_top_down(src_nv12, width, height, dst_bgra);
}

void SampleNV12ToBGRA32Bilinear(
    const uint8_t* src_nv12,
    uint32_t src_w,
    uint32_t src_h,
    uint8_t* dst_bgra,
    uint32_t dst_w,
    uint32_t dst_h) {
    tjcap_rs_img_sample_nv12_to_bgra32_bilinear(src_nv12, src_w, src_h, dst_bgra, dst_w, dst_h);
}

void GenerateAnimatedColorBarsNV12(
    uint8_t* dst_nv12,
    uint32_t width,
    uint32_t height,
    uint64_t frame_index) {
    tjcap_rs_img_generate_animated_color_bars_nv12(dst_nv12, width, height, frame_index);
}

}  // namespace ios_vcam

#else  // !TJCAP_USE_RUST_CORE (fallback for cross-compilers without Rust std target)

#include <algorithm>
#include <cstring>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define IOS_VCAM_HAS_SSE2 1
#include <emmintrin.h>
#else
#define IOS_VCAM_HAS_SSE2 0
#endif

namespace ios_vcam {

namespace {

struct ScaleNv12LutCache {
    uint32_t src_w = 0;
    uint32_t fit_w = 0;
    std::vector<uint32_t> sx0;
    std::vector<uint32_t> sx1;
    std::vector<uint16_t> wx;
    std::vector<uint16_t> inv_wx;
    std::vector<uint32_t> uv_sx_byte;

    void Ensure(uint32_t sw, uint32_t fw) {
        if (src_w == sw && fit_w == fw && sx0.size() == fw) {
            return;
        }
        src_w = sw;
        fit_w = fw;
        sx0.resize(fw);
        sx1.resize(fw);
        wx.resize(fw);
        inv_wx.resize(fw);

        const uint64_t x_step_fp =
            (static_cast<uint64_t>(sw > 1 ? (sw - 1U) : 0U) << 8) / (fw > 1 ? (fw - 1U) : 1U);
        uint64_t sx_fp = 0;
        for (uint32_t dx = 0; dx < fw; ++dx, sx_fp += x_step_fp) {
            uint32_t s0 = std::min(static_cast<uint32_t>(sx_fp >> 8), sw - 1U);
            uint32_t s1 = std::min(s0 + 1U, sw - 1U);
            uint16_t w = static_cast<uint16_t>(sx_fp & 0xFFU);
            sx0[dx] = s0;
            sx1[dx] = s1;
            wx[dx] = w;
            inv_wx[dx] = static_cast<uint16_t>(256U - w);
        }

        const uint32_t src_uv_w = std::max(1U, sw / 2U);
        const uint32_t fit_uv_w = fw / 2U;
        uv_sx_byte.resize(fit_uv_w);
        for (uint32_t dx = 0; dx < fit_uv_w; ++dx) {
            uint32_t sx = static_cast<uint32_t>((static_cast<uint64_t>(dx) * src_uv_w) / fit_uv_w);
            sx = std::min(sx, src_uv_w - 1U);
            uv_sx_byte[dx] = sx * 2U;
        }
    }
};

struct PreviewBilinearLutCache {
    uint32_t src_w = 0;
    uint32_t dst_w = 0;
    std::vector<uint32_t> sx0;
    std::vector<uint32_t> sx1;
    std::vector<uint16_t> wx;
    std::vector<uint16_t> inv_wx;
    std::vector<uint32_t> uv_x;
    std::vector<uint8_t> row_y;
    std::vector<uint8_t> row_u;
    std::vector<uint8_t> row_v;

    void Ensure(uint32_t sw, uint32_t dw) {
        if (src_w == sw && dst_w == dw && sx0.size() == dw) {
            return;
        }
        src_w = sw;
        dst_w = dw;
        sx0.resize(dw);
        sx1.resize(dw);
        wx.resize(dw);
        inv_wx.resize(dw);
        uv_x.resize(dw);
        row_y.resize(static_cast<size_t>(dw) + 16U);
        row_u.resize(static_cast<size_t>(dw) + 16U);
        row_v.resize(static_cast<size_t>(dw) + 16U);

        const uint32_t uv_max_x = (sw >= 2U) ? ((sw - 2U) & ~1U) : 0U;
        const uint64_t x_step_fp =
            (dw > 1U) ? ((static_cast<uint64_t>(sw - 1U) << 8) / (dw - 1U)) : 0ULL;
        uint64_t sx_fp = 0;
        for (uint32_t dx = 0; dx < dw; ++dx, sx_fp += x_step_fp) {
            uint32_t s0 = std::min(static_cast<uint32_t>(sx_fp >> 8), sw - 1U);
            uint32_t s1 = std::min(s0 + 1U, sw - 1U);
            uint16_t w = static_cast<uint16_t>(sx_fp & 0xFFU);
            sx0[dx] = s0;
            sx1[dx] = s1;
            wx[dx] = w;
            inv_wx[dx] = static_cast<uint16_t>(256U - w);
            uv_x[dx] = std::min(s0 & ~1U, uv_max_x);
        }
    }
};

#if IOS_VCAM_HAS_SSE2
// Bit-exact BT.709 YUV -> BGRA32 kernel for 8 pixels using pure baseline x86-64 SSE2.
// Algebraic identities prevent any int16 overflow while matching the scalar integer formula bit-for-bit:
//   (298 * c + 128) >> 8 == c + ((42 * c + 128) >> 8)   [max 42*239+128 = 10,166 <= 32,767]
//   (459 * v) >> 8       == v + ((203 * v) >> 8)        [max |203*-128| = 25,984 <= 32,767]
//   (55 * u + 136 * v)   [max |55*-128 + 136*-128| = 24,448 <= 32,767]
//   (541 * u) >> 8       == (u << 1) + ((29 * u) >> 8)  [max |29*-128|  =  3,712 <= 32,767]
inline void Convert8YuvToBgraSse2(
    __m128i y8_lo,
    __m128i u16_signed,
    __m128i v16_signed,
    __m128i& out_px03,
    __m128i& out_px47) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i k16 = _mm_set1_epi8(16);
    const __m128i k42 = _mm_set1_epi16(42);
    const __m128i k128 = _mm_set1_epi16(128);
    const __m128i k203 = _mm_set1_epi16(203);
    const __m128i k55 = _mm_set1_epi16(55);
    const __m128i k136 = _mm_set1_epi16(136);
    const __m128i k29 = _mm_set1_epi16(29);
    const __m128i alpha = _mm_set1_epi8(static_cast<char>(0xFF));

    __m128i c8 = _mm_subs_epu8(y8_lo, k16);
    __m128i c16 = _mm_unpacklo_epi8(c8, zero);
    __m128i y_scaled = _mm_add_epi16(
        c16, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(c16, k42), k128), 8));

    __m128i r_add = _mm_add_epi16(v16_signed, _mm_srai_epi16(_mm_mullo_epi16(v16_signed, k203), 8));
    __m128i g_sub = _mm_srai_epi16(
        _mm_add_epi16(_mm_mullo_epi16(u16_signed, k55), _mm_mullo_epi16(v16_signed, k136)), 8);
    __m128i b_add = _mm_add_epi16(
        _mm_slli_epi16(u16_signed, 1), _mm_srai_epi16(_mm_mullo_epi16(u16_signed, k29), 8));

    __m128i b16 = _mm_add_epi16(y_scaled, b_add);
    __m128i g16 = _mm_sub_epi16(y_scaled, g_sub);
    __m128i r16 = _mm_add_epi16(y_scaled, r_add);

    __m128i b8 = _mm_packus_epi16(b16, b16);
    __m128i g8 = _mm_packus_epi16(g16, g16);
    __m128i r8 = _mm_packus_epi16(r16, r16);

    __m128i bg = _mm_unpacklo_epi8(b8, g8);
    __m128i ra = _mm_unpacklo_epi8(r8, alpha);
    out_px03 = _mm_unpacklo_epi16(bg, ra);
    out_px47 = _mm_unpackhi_epi16(bg, ra);
}

// Expands 8 bytes of interleaved NV12 UV ([U0, V0, U1, V1, U2, V2, U3, V3]) into
// 8 signed int16 U lanes ([U0, U0, U1, U1, U2, U2, U3, U3] - 128) and V lanes.
inline void UnpackNv12Uv8Sse2(const uint8_t* uv_ptr, __m128i& u16_signed, __m128i& v16_signed) {
    const __m128i zero = _mm_setzero_si128();
    const __m128i k128 = _mm_set1_epi16(128);
    const __m128i mask_u = _mm_set1_epi32(0x0000FFFF);

    __m128i uv8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(uv_ptr));
    __m128i uv16 = _mm_unpacklo_epi8(uv8, zero);

    __m128i u_lo = _mm_and_si128(uv16, mask_u);
    __m128i u_dup = _mm_or_si128(u_lo, _mm_slli_epi32(u_lo, 16));

    __m128i v_lo = _mm_srli_epi32(uv16, 16);
    __m128i v_dup = _mm_or_si128(v_lo, _mm_slli_epi32(v_lo, 16));

    u16_signed = _mm_sub_epi16(u_dup, k128);
    v16_signed = _mm_sub_epi16(v_dup, k128);
}
#endif  // IOS_VCAM_HAS_SSE2

}  // namespace

LetterboxRect ComputeAspectFitRect(uint32_t src_w, uint32_t src_h, uint32_t box_w, uint32_t box_h) {
    LetterboxRect r{};
    if (src_w == 0 || src_h == 0 || box_w == 0 || box_h == 0) {
        return r;
    }
    uint64_t lhs = static_cast<uint64_t>(src_w) * box_h;
    uint64_t rhs = static_cast<uint64_t>(box_w) * src_h;
    uint32_t fit_w = box_w;
    uint32_t fit_h = box_h;
    if (lhs > rhs) {
        fit_w = box_w;
        fit_h = static_cast<uint32_t>((static_cast<uint64_t>(box_w) * src_h + src_w / 2U) / src_w);
    } else if (lhs < rhs) {
        fit_h = box_h;
        fit_w = static_cast<uint32_t>((static_cast<uint64_t>(box_h) * src_w + src_h / 2U) / src_h);
    }
    r.width = std::clamp(fit_w, 1U, box_w);
    r.height = std::clamp(fit_h, 1U, box_h);
    r.x = (box_w - r.width) / 2U;
    r.y = (box_h - r.height) / 2U;
    return r;
}

void ScaleAndLetterboxNV12(
    const uint8_t* src_y,
    uint32_t src_y_stride,
    const uint8_t* src_uv,
    uint32_t src_uv_stride,
    uint32_t src_w,
    uint32_t src_h,
    uint8_t* dst_nv12,
    uint32_t dst_w,
    uint32_t dst_h) {
    if (!src_y || !src_uv || !dst_nv12 || src_w == 0 || src_h == 0 || dst_w < 2 || dst_h < 2) {
        return;
    }

    dst_w &= ~1U;
    dst_h &= ~1U;
    uint8_t* dst_y = dst_nv12;
    uint8_t* dst_uv = dst_nv12 + static_cast<size_t>(dst_w) * dst_h;

    // Fast path: exact 1:1 dimensions
    if (src_w == dst_w && src_h == dst_h) {
        if (src_y_stride == dst_w) {
            std::memcpy(dst_y, src_y, static_cast<size_t>(dst_w) * dst_h);
        } else {
            for (uint32_t y = 0; y < dst_h; ++y) {
                std::memcpy(dst_y + static_cast<size_t>(y) * dst_w,
                            src_y + static_cast<size_t>(y) * src_y_stride,
                            dst_w);
            }
        }
        uint32_t uv_h = dst_h / 2U;
        if (src_uv_stride == dst_w) {
            std::memcpy(dst_uv, src_uv, static_cast<size_t>(dst_w) * uv_h);
        } else {
            for (uint32_t y = 0; y < uv_h; ++y) {
                std::memcpy(dst_uv + static_cast<size_t>(y) * dst_w,
                            src_uv + static_cast<size_t>(y) * src_uv_stride,
                            dst_w);
            }
        }
        return;
    }

    // Compute aspect-preserving target rectangle (even-aligned for 4:2:0 chroma)
    uint64_t lhs = static_cast<uint64_t>(src_w) * dst_h;
    uint64_t rhs = static_cast<uint64_t>(dst_w) * src_h;
    uint32_t fit_w = dst_w;
    uint32_t fit_h = dst_h;
    if (lhs > rhs) {
        fit_w = dst_w;
        fit_h = static_cast<uint32_t>((static_cast<uint64_t>(dst_w) * src_h) / src_w);
    } else if (lhs < rhs) {
        fit_h = dst_h;
        fit_w = static_cast<uint32_t>((static_cast<uint64_t>(dst_h) * src_w) / src_h);
    }
    fit_w = std::max(2U, fit_w & ~1U);
    fit_h = std::max(2U, fit_h & ~1U);

    uint32_t off_x = ((dst_w - fit_w) / 2U) & ~1U;
    uint32_t off_y = ((dst_h - fit_h) / 2U) & ~1U;

    // Fill ONLY the letterbox/pillarbox margins with BT.709 studio black (Y=16, U=128, V=128).
    // When fit_w == dst_w && fit_h == dst_h (aspect-matched scaling), skips 100% of wasted memset bandwidth.
    if (off_y > 0) {
        std::memset(dst_y, 16, static_cast<size_t>(off_y) * dst_w);
        std::memset(dst_uv, 128, static_cast<size_t>(off_y / 2U) * dst_w);
    }
    const uint32_t bot_y = off_y + fit_h;
    if (bot_y < dst_h) {
        std::memset(dst_y + static_cast<size_t>(bot_y) * dst_w, 16, static_cast<size_t>(dst_h - bot_y) * dst_w);
        std::memset(
            dst_uv + static_cast<size_t>(bot_y / 2U) * dst_w,
            128,
            static_cast<size_t>((dst_h - bot_y) / 2U) * dst_w);
    }
    if (fit_w < dst_w) {
        const uint32_t right_x = off_x + fit_w;
        const uint32_t right_w = dst_w - right_x;
        for (uint32_t y = off_y; y < bot_y; ++y) {
            uint8_t* y_line = dst_y + static_cast<size_t>(y) * dst_w;
            if (off_x > 0) std::memset(y_line, 16, off_x);
            if (right_w > 0) std::memset(y_line + right_x, 16, right_w);
        }
        for (uint32_t y = off_y / 2U; y < bot_y / 2U; ++y) {
            uint8_t* uv_line = dst_uv + static_cast<size_t>(y) * dst_w;
            if (off_x > 0) std::memset(uv_line, 128, off_x);
            if (right_w > 0) std::memset(uv_line + right_x, 128, right_w);
        }
    }

    thread_local ScaleNv12LutCache lut;
    lut.Ensure(src_w, fit_w);
    const uint32_t* sx0_arr = lut.sx0.data();
    const uint32_t* sx1_arr = lut.sx1.data();
    const uint16_t* wx_arr = lut.wx.data();
    const uint16_t* inv_wx_arr = lut.inv_wx.data();

    // Bilinear Luma scaling into (off_x, off_y, fit_w, fit_h) using precomputed horizontal LUT
    const uint64_t y_num = static_cast<uint64_t>(src_h > 1U ? (src_h - 1U) : 0U) << 8;
    const uint64_t y_den = static_cast<uint64_t>(fit_h > 1U ? (fit_h - 1U) : 1U);
    for (uint32_t dy = 0; dy < fit_h; ++dy) {
        uint64_t sy_fp = (static_cast<uint64_t>(dy) * y_num) / y_den;
        uint32_t sy0 = std::min(static_cast<uint32_t>(sy_fp >> 8), src_h - 1U);
        uint32_t sy1 = std::min(sy0 + 1U, src_h - 1U);
        uint32_t wy = static_cast<uint32_t>(sy_fp & 0xFFU);

        const uint8_t* row0 = src_y + static_cast<size_t>(sy0) * src_y_stride;
        uint8_t* drow = dst_y + static_cast<size_t>(off_y + dy) * dst_w + off_x;

        if (wy == 0U || sy0 == sy1) {
            for (uint32_t dx = 0; dx < fit_w; ++dx) {
                uint32_t top = static_cast<uint32_t>(row0[sx0_arr[dx]]) * inv_wx_arr[dx] +
                               static_cast<uint32_t>(row0[sx1_arr[dx]]) * wx_arr[dx];
                drow[dx] = static_cast<uint8_t>((top + 128U) >> 8);
            }
        } else {
            const uint8_t* row1 = src_y + static_cast<size_t>(sy1) * src_y_stride;
            const uint32_t inv_wy = 256U - wy;
            for (uint32_t dx = 0; dx < fit_w; ++dx) {
                const uint32_t s0 = sx0_arr[dx];
                const uint32_t s1 = sx1_arr[dx];
                const uint32_t w0 = inv_wx_arr[dx];
                const uint32_t w1 = wx_arr[dx];
                uint32_t top = static_cast<uint32_t>(row0[s0]) * w0 + static_cast<uint32_t>(row0[s1]) * w1;
                uint32_t bot = static_cast<uint32_t>(row1[s0]) * w0 + static_cast<uint32_t>(row1[s1]) * w1;
                drow[dx] = static_cast<uint8_t>((top * inv_wy + bot * wy + 32768U) >> 16);
            }
        }
    }

    // Interleaved UV plane scaling using precomputed byte-offset LUT (zero divisions in inner loop)
    const uint32_t src_uv_h = std::max(1U, src_h / 2U);
    const uint32_t fit_uv_w = fit_w / 2U;
    const uint32_t fit_uv_h = fit_h / 2U;
    const uint32_t* uv_map = lut.uv_sx_byte.data();

    for (uint32_t dy = 0; dy < fit_uv_h; ++dy) {
        uint32_t sy = static_cast<uint32_t>((static_cast<uint64_t>(dy) * src_uv_h) / fit_uv_h);
        sy = std::min(sy, src_uv_h - 1U);
        const uint8_t* srow = src_uv + static_cast<size_t>(sy) * src_uv_stride;
        uint8_t* drow = dst_uv + static_cast<size_t>((off_y / 2U) + dy) * dst_w + off_x;

        for (uint32_t dx = 0; dx < fit_uv_w; ++dx) {
            const uint32_t sb = uv_map[dx];
            drow[dx * 2U] = srow[sb];
            drow[dx * 2U + 1U] = srow[sb + 1U];
        }
    }
}

void ResizeNV12Fast(
    const uint8_t* src_nv12,
    uint32_t src_w,
    uint32_t src_h,
    uint8_t* dst_nv12,
    uint32_t dst_w,
    uint32_t dst_h) {
    if (src_w == dst_w && src_h == dst_h) {
        std::memcpy(dst_nv12, src_nv12, static_cast<size_t>(src_w) * src_h * 3 / 2);
        return;
    }
    const uint8_t* src_y = src_nv12;
    const uint8_t* src_uv = src_nv12 + static_cast<size_t>(src_w) * src_h;
    ScaleAndLetterboxNV12(src_y, src_w, src_uv, src_w, src_w, src_h, dst_nv12, dst_w, dst_h);
}

void ConvertNV12ToYUY2(
    const uint8_t* src_nv12,
    uint32_t width,
    uint32_t height,
    uint8_t* dst_yuy2) {
    const uint8_t* src_y = src_nv12;
    const uint8_t* src_uv = src_nv12 + static_cast<size_t>(width) * height;

    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* y_row = src_y + static_cast<size_t>(y) * width;
        const uint8_t* uv_row = src_uv + static_cast<size_t>(y / 2U) * width;
        uint8_t* out = dst_yuy2 + static_cast<size_t>(y) * width * 2U;

        uint32_t x = 0;
#if IOS_VCAM_HAS_SSE2
        for (; x + 16U <= width; x += 16U) {
            __m128i yv = _mm_loadu_si128(reinterpret_cast<const __m128i*>(y_row + x));
            __m128i uvv = _mm_loadu_si128(reinterpret_cast<const __m128i*>(uv_row + x));
            __m128i lo = _mm_unpacklo_epi8(yv, uvv);
            __m128i hi = _mm_unpackhi_epi8(yv, uvv);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out), lo);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 16), hi);
            out += 32;
        }
#endif
        for (; x + 1U < width; x += 2U) {
            out[0] = y_row[x];
            out[1] = uv_row[x];
            out[2] = y_row[x + 1U];
            out[3] = uv_row[x + 1U];
            out += 4;
        }
    }
}

void ConvertNV12ToRGB24BottomUp(
    const uint8_t* src_nv12,
    uint32_t width,
    uint32_t height,
    uint8_t* dst_bgr24) {
    const uint8_t* src_y = src_nv12;
    const uint8_t* src_uv = src_nv12 + static_cast<size_t>(width) * height;
    size_t dst_stride = static_cast<size_t>(width) * 3U;

    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* y_row = src_y + static_cast<size_t>(y) * width;
        const uint8_t* uv_row = src_uv + static_cast<size_t>(y / 2U) * width;
        // Bottom-up DIB row order for DirectShow MEDIASUBTYPE_RGB24
        uint8_t* out = dst_bgr24 + static_cast<size_t>(height - 1U - y) * dst_stride;

        uint32_t x = 0;
#if IOS_VCAM_HAS_SSE2
        alignas(16) uint8_t bgra_tmp[32];
        for (; x + 8U <= width; x += 8U) {
            __m128i y8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(y_row + x));
            __m128i u16{}, v16{};
            UnpackNv12Uv8Sse2(uv_row + x, u16, v16);
            __m128i px03{}, px47{};
            Convert8YuvToBgraSse2(y8, u16, v16, px03, px47);
            _mm_store_si128(reinterpret_cast<__m128i*>(bgra_tmp), px03);
            _mm_store_si128(reinterpret_cast<__m128i*>(bgra_tmp + 16), px47);
            for (int i = 0; i < 8; ++i) {
                out[0] = bgra_tmp[i * 4 + 0];
                out[1] = bgra_tmp[i * 4 + 1];
                out[2] = bgra_tmp[i * 4 + 2];
                out += 3;
            }
        }
#endif
        for (; x + 1U < width; x += 2U) {
            int u = static_cast<int>(uv_row[x]) - 128;
            int v = static_cast<int>(uv_row[x + 1U]) - 128;

            // BT.709 integer approximation
            int r_add = (459 * v) >> 8;
            int g_sub = (55 * u + 136 * v) >> 8;
            int b_add = (541 * u) >> 8;

            for (int k = 0; k < 2; ++k) {
                int c = std::max(0, static_cast<int>(y_row[x + k]) - 16);
                int y_scaled = (298 * c + 128) >> 8;
                int r = std::clamp(y_scaled + r_add, 0, 255);
                int g = std::clamp(y_scaled - g_sub, 0, 255);
                int b = std::clamp(y_scaled + b_add, 0, 255);
                out[0] = static_cast<uint8_t>(b);
                out[1] = static_cast<uint8_t>(g);
                out[2] = static_cast<uint8_t>(r);
                out += 3;
            }
        }
    }
}

void ConvertNV12ToBGRA32TopDown(
    const uint8_t* src_nv12,
    uint32_t width,
    uint32_t height,
    uint8_t* dst_bgra) {
    if (!src_nv12 || !dst_bgra || width < 2 || height < 2) {
        return;
    }
    const uint8_t* src_y = src_nv12;
    const uint8_t* src_uv = src_nv12 + static_cast<size_t>(width) * height;
    size_t dst_stride = static_cast<size_t>(width) * 4U;

    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* y_row = src_y + static_cast<size_t>(y) * width;
        const uint8_t* uv_row = src_uv + static_cast<size_t>(y / 2U) * width;
        uint8_t* out = dst_bgra + static_cast<size_t>(y) * dst_stride;

        uint32_t x = 0;
#if IOS_VCAM_HAS_SSE2
        for (; x + 8U <= width; x += 8U) {
            __m128i y8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(y_row + x));
            __m128i u16{}, v16{};
            UnpackNv12Uv8Sse2(uv_row + x, u16, v16);
            __m128i px03{}, px47{};
            Convert8YuvToBgraSse2(y8, u16, v16, px03, px47);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out), px03);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 16), px47);
            out += 32;
        }
#endif
        for (; x + 1U < width; x += 2U) {
            int u = static_cast<int>(uv_row[x]) - 128;
            int v = static_cast<int>(uv_row[x + 1U]) - 128;

            int r_add = (459 * v) >> 8;
            int g_sub = (55 * u + 136 * v) >> 8;
            int b_add = (541 * u) >> 8;

            for (int k = 0; k < 2; ++k) {
                int c = std::max(0, static_cast<int>(y_row[x + k]) - 16);
                int y_scaled = (298 * c + 128) >> 8;
                out[0] = static_cast<uint8_t>(std::clamp(y_scaled + b_add, 0, 255));
                out[1] = static_cast<uint8_t>(std::clamp(y_scaled - g_sub, 0, 255));
                out[2] = static_cast<uint8_t>(std::clamp(y_scaled + r_add, 0, 255));
                out[3] = 255U;
                out += 4;
            }
        }
        if ((width & 1U) != 0) {
            uint32_t last_x = width - 1U;
            uint32_t uv_x = last_x & ~1U;
            int u = static_cast<int>(uv_row[uv_x]) - 128;
            int v = static_cast<int>(uv_row[uv_x + 1U]) - 128;
            int c = std::max(0, static_cast<int>(y_row[last_x]) - 16);
            int y_scaled = (298 * c + 128) >> 8;
            out[0] = static_cast<uint8_t>(std::clamp(y_scaled + ((541 * u) >> 8), 0, 255));
            out[1] = static_cast<uint8_t>(std::clamp(y_scaled - ((55 * u + 136 * v) >> 8), 0, 255));
            out[2] = static_cast<uint8_t>(std::clamp(y_scaled + ((459 * v) >> 8), 0, 255));
            out[3] = 255U;
        }
    }
}

void SampleNV12ToBGRA32Bilinear(
    const uint8_t* src_nv12,
    uint32_t src_w,
    uint32_t src_h,
    uint8_t* dst_bgra,
    uint32_t dst_w,
    uint32_t dst_h) {
    if (!src_nv12 || !dst_bgra || src_w < 2 || src_h < 2 || dst_w == 0 || dst_h == 0) {
        return;
    }
    if (src_w == dst_w && src_h == dst_h) {
        ConvertNV12ToBGRA32TopDown(src_nv12, src_w, src_h, dst_bgra);
        return;
    }

    const uint8_t* src_y = src_nv12;
    const uint8_t* src_uv = src_nv12 + static_cast<size_t>(src_w) * src_h;
    const uint32_t uv_max_y = (src_h / 2U) > 0 ? ((src_h / 2U) - 1U) : 0U;

    const uint64_t y_step_fp =
        (dst_h > 1U) ? ((static_cast<uint64_t>(src_h - 1U) << 8) / (dst_h - 1U)) : 0ULL;

    thread_local PreviewBilinearLutCache lut;
    lut.Ensure(src_w, dst_w);
    const uint32_t* sx0_arr = lut.sx0.data();
    const uint32_t* sx1_arr = lut.sx1.data();
    const uint16_t* wx_arr = lut.wx.data();
    const uint16_t* inv_wx_arr = lut.inv_wx.data();
    const uint32_t* uv_x_arr = lut.uv_x.data();
    uint8_t* row_y = lut.row_y.data();
    uint8_t* row_u = lut.row_u.data();
    uint8_t* row_v = lut.row_v.data();

    uint64_t sy_fp = 0;
    for (uint32_t dy = 0; dy < dst_h; ++dy, sy_fp += y_step_fp) {
        uint32_t sy0 = std::min(static_cast<uint32_t>(sy_fp >> 8), src_h - 1U);
        uint32_t sy1 = std::min(sy0 + 1U, src_h - 1U);
        uint32_t wy = static_cast<uint32_t>(sy_fp & 0xFFU);

        const uint8_t* y_row0 = src_y + static_cast<size_t>(sy0) * src_w;
        const uint8_t* uv_row = src_uv + static_cast<size_t>(std::min(sy0 >> 1, uv_max_y)) * src_w;
        uint8_t* out = dst_bgra + static_cast<size_t>(dy) * dst_w * 4U;

        if (wy == 0U || sy0 == sy1) {
            for (uint32_t dx = 0; dx < dst_w; ++dx) {
                uint32_t top = static_cast<uint32_t>(y_row0[sx0_arr[dx]]) * inv_wx_arr[dx] +
                               static_cast<uint32_t>(y_row0[sx1_arr[dx]]) * wx_arr[dx];
                row_y[dx] = static_cast<uint8_t>((top + 128U) >> 8);
                const uint32_t ux = uv_x_arr[dx];
                row_u[dx] = uv_row[ux];
                row_v[dx] = uv_row[ux + 1U];
            }
        } else {
            const uint8_t* y_row1 = src_y + static_cast<size_t>(sy1) * src_w;
            const uint32_t inv_wy = 256U - wy;
            for (uint32_t dx = 0; dx < dst_w; ++dx) {
                const uint32_t s0 = sx0_arr[dx];
                const uint32_t s1 = sx1_arr[dx];
                const uint32_t w0 = inv_wx_arr[dx];
                const uint32_t w1 = wx_arr[dx];
                uint32_t top = static_cast<uint32_t>(y_row0[s0]) * w0 + static_cast<uint32_t>(y_row0[s1]) * w1;
                uint32_t bot = static_cast<uint32_t>(y_row1[s0]) * w0 + static_cast<uint32_t>(y_row1[s1]) * w1;
                row_y[dx] = static_cast<uint8_t>((top * inv_wy + bot * wy + 32768U) >> 16);
                const uint32_t ux = uv_x_arr[dx];
                row_u[dx] = uv_row[ux];
                row_v[dx] = uv_row[ux + 1U];
            }
        }

        uint32_t dx = 0;
#if IOS_VCAM_HAS_SSE2
        const __m128i zero = _mm_setzero_si128();
        const __m128i k128 = _mm_set1_epi16(128);
        for (; dx + 8U <= dst_w; dx += 8U) {
            __m128i y8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(row_y + dx));
            __m128i u8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(row_u + dx));
            __m128i v8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(row_v + dx));
            __m128i u16 = _mm_sub_epi16(_mm_unpacklo_epi8(u8, zero), k128);
            __m128i v16 = _mm_sub_epi16(_mm_unpacklo_epi8(v8, zero), k128);
            __m128i px03{}, px47{};
            Convert8YuvToBgraSse2(y8, u16, v16, px03, px47);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out), px03);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 16), px47);
            out += 32;
        }
#endif
        for (; dx < dst_w; ++dx) {
            int u = static_cast<int>(row_u[dx]) - 128;
            int v = static_cast<int>(row_v[dx]) - 128;
            int c = std::max(0, static_cast<int>(row_y[dx]) - 16);
            int y_scaled = (298 * c + 128) >> 8;
            out[0] = static_cast<uint8_t>(std::clamp(y_scaled + ((541 * u) >> 8), 0, 255));
            out[1] = static_cast<uint8_t>(std::clamp(y_scaled - ((55 * u + 136 * v) >> 8), 0, 255));
            out[2] = static_cast<uint8_t>(std::clamp(y_scaled + ((459 * v) >> 8), 0, 255));
            out[3] = 255U;
            out += 4;
        }
    }
}

void GenerateAnimatedColorBarsNV12(
    uint8_t* dst_nv12,
    uint32_t width,
    uint32_t height,
    uint64_t frame_index) {
    // 8 standard BT.709 75% HD color bars (White, Yellow, Cyan, Green, Magenta, Red, Blue, Black)
    static constexpr uint8_t kBarsYUV[8][3] = {
        {180, 128, 128},  // White
        {168, 44, 136},   // Yellow
        {145, 147, 44},   // Cyan
        {133, 63, 52},    // Green
        {63, 193, 204},   // Magenta
        {51, 109, 212},   // Red
        {28, 212, 120},   // Blue
        {16, 128, 128},   // Black
    };

    uint8_t* dst_y = dst_nv12;
    uint8_t* dst_uv = dst_nv12 + static_cast<size_t>(width) * height;

    // Prebuild one luma scanline & one UV scanline then replicate for speed
    for (uint32_t x = 0; x < width; ++x) {
        uint32_t bar = std::min(7U, (x * 8U) / width);
        dst_y[x] = kBarsYUV[bar][0];
        if ((x & 1U) == 0 && x + 1 < width) {
            dst_uv[x] = kBarsYUV[bar][1];
            dst_uv[x + 1] = kBarsYUV[bar][2];
        }
    }

    for (uint32_t y = 1; y < height; ++y) {
        std::memcpy(dst_y + static_cast<size_t>(y) * width, dst_y, width);
    }
    uint32_t uv_h = height / 2U;
    for (uint32_t y = 1; y < uv_h; ++y) {
        std::memcpy(dst_uv + static_cast<size_t>(y) * width, dst_uv, width);
    }

    // Draw smooth horizontal animated progress pulse bar in bottom 12% region
    uint32_t band_top = (height * 82U / 100U) & ~1U;
    uint32_t band_bot = (height * 90U / 100U) & ~1U;
    uint32_t marker_w = std::max(32U, (width / 12U) & ~1U);
    uint32_t marker_x = static_cast<uint32_t>((frame_index * 12ULL) % (width - marker_w)) & ~1U;

    for (uint32_t y = band_top; y < band_bot; ++y) {
        std::memset(dst_y + static_cast<size_t>(y) * width, 28, width);
        std::memset(dst_y + static_cast<size_t>(y) * width + marker_x, 235, marker_w);
    }
    for (uint32_t y = band_top / 2U; y < band_bot / 2U; ++y) {
        std::memset(dst_uv + static_cast<size_t>(y) * width, 128, width);
        uint8_t* m_uv = dst_uv + static_cast<size_t>(y) * width + marker_x;
        for (uint32_t x = 0; x + 1 < marker_w; x += 2) {
            m_uv[x] = 90;       // Warm cyan/gold pulse
            m_uv[x + 1] = 160;
        }
    }
}

}  // namespace ios_vcam

#endif  // TJCAP_USE_RUST_CORE
