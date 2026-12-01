#include "neonqr/simd.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(NEONQR_SIMD_NEON)
#include <arm_neon.h>
#elif defined(NEONQR_SIMD_AVX2)
#include <immintrin.h>
#elif defined(NEONQR_SIMD_SSE)
#include <tmmintrin.h>
#include <smmintrin.h>
#elif defined(NEONQR_SIMD_WASM128)
#include <wasm_simd128.h>
#endif

namespace neonqr::simd {

const char* backend_name() noexcept {
#if defined(NEONQR_SIMD_NEON)
    return "ARM_NEON";
#elif defined(NEONQR_SIMD_AVX2)
    return "X86_AVX2";
#elif defined(NEONQR_SIMD_SSE)
    return "X86_SSE41";
#elif defined(NEONQR_SIMD_WASM128)
    return "WASM_SIMD128";
#else
    return "SCALAR";
#endif
}

void to_grayscale(const ImageView& src, uint8_t* dst) {
    const int w = src.width;
    const int h = src.height;
    const int stride = src.effective_stride();

    if (src.format == PixelFormat::Gray8) {
        if (stride == w) {
            std::memcpy(dst, src.data, static_cast<size_t>(w) * h);
        } else {
            for (int y = 0; y < h; ++y) {
                std::memcpy(dst + static_cast<size_t>(y) * w,
                            src.data + static_cast<size_t>(y) * stride,
                            static_cast<size_t>(w));
            }
        }
        return;
    }

    const bool is_bgr = (src.format == PixelFormat::Bgr24 || src.format == PixelFormat::Bgra32);
    const int bpp = (src.format == PixelFormat::Rgb24 || src.format == PixelFormat::Bgr24) ? 3 : 4;
    const uint8_t wr = is_bgr ? 29 : 77;
    const uint8_t wg = 150;
    const uint8_t wb = is_bgr ? 77 : 29;

    for (int y = 0; y < h; ++y) {
        const uint8_t* srow = src.data + static_cast<size_t>(y) * stride;
        uint8_t* drow = dst + static_cast<size_t>(y) * w;
        int x = 0;

#if defined(NEONQR_SIMD_NEON)
        const uint8x8_t vwr = vdup_n_u8(wr);
        const uint8x8_t vwg = vdup_n_u8(wg);
        const uint8x8_t vwb = vdup_n_u8(wb);
        if (bpp == 3) {
            for (; x + 8 <= w; x += 8) {
                uint8x8x3_t rgb = vld3_u8(srow + x * 3);
                uint16x8_t acc = vmull_u8(rgb.val[0], vwr);
                acc = vmlal_u8(acc, rgb.val[1], vwg);
                acc = vmlal_u8(acc, rgb.val[2], vwb);
                vst1_u8(drow + x, vrshrn_n_u16(acc, 8));
            }
        } else {
            for (; x + 8 <= w; x += 8) {
                uint8x8x4_t rgba = vld4_u8(srow + x * 4);
                uint16x8_t acc = vmull_u8(rgba.val[0], vwr);
                acc = vmlal_u8(acc, rgba.val[1], vwg);
                acc = vmlal_u8(acc, rgba.val[2], vwb);
                vst1_u8(drow + x, vrshrn_n_u16(acc, 8));
            }
        }
#elif defined(NEONQR_SIMD_AVX2)
        if (bpp == 4) {
            // Weights for maddubs: unsigned bytes [c0, c1, c2, 0] * signed int8 weights.
            // Use half-weights (38, 75, 15, 0) summing to 128 so all fit in signed int8 (+127 max)!
            const int8_t c0 = is_bgr ? 15 : 38;
            const int8_t c1 = 75;
            const int8_t c2 = is_bgr ? 38 : 15;
            const __m256i vweights = _mm256_setr_epi8(
                c0, c1, c2, 0, c0, c1, c2, 0, c0, c1, c2, 0, c0, c1, c2, 0,
                c0, c1, c2, 0, c0, c1, c2, 0, c0, c1, c2, 0, c0, c1, c2, 0);
            const __m256i vones = _mm256_set1_epi16(1);
            const __m256i vround = _mm256_set1_epi32(64);
            for (; x + 8 <= w; x += 8) {
                __m256i px = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(srow + x * 4));
                __m256i pairs = _mm256_maddubs_epi16(px, vweights);
                __m256i sums = _mm256_madd_epi16(pairs, vones);
                sums = _mm256_srli_epi32(_mm256_add_epi32(sums, vround), 7);
                // Pack 8 int32 -> 8 uint8
                __m128i lo = _mm256_castsi256_si128(sums);
                __m128i hi = _mm256_extracti128_si256(sums, 1);
                __m128i p16 = _mm_packus_epi32(lo, hi);
                __m128i p8 = _mm_packus_epi16(p16, p16);
                _mm_storel_epi64(reinterpret_cast<__m128i*>(drow + x), p8);
            }
        }
#elif defined(NEONQR_SIMD_WASM128)
        if (bpp == 4) {
            const v128_t vwr = wasm_i16x8_splat(static_cast<int16_t>(wr));
            const v128_t vwg = wasm_i16x8_splat(static_cast<int16_t>(wg));
            const v128_t vwb = wasm_i16x8_splat(static_cast<int16_t>(wb));
            const v128_t v128 = wasm_i16x8_splat(128);
            for (; x + 8 <= w; x += 8) {
                v128_t p0 = wasm_v128_load(srow + x * 4);
                v128_t p1 = wasm_v128_load(srow + x * 4 + 16);
                v128_t r8 = wasm_i8x16_shuffle(p0, p1, 0, 4, 8, 12, 16, 20, 24, 28, 0, 0, 0, 0, 0, 0, 0, 0);
                v128_t g8 = wasm_i8x16_shuffle(p0, p1, 1, 5, 9, 13, 17, 21, 25, 29, 0, 0, 0, 0, 0, 0, 0, 0);
                v128_t b8 = wasm_i8x16_shuffle(p0, p1, 2, 6, 10, 14, 18, 22, 26, 30, 0, 0, 0, 0, 0, 0, 0, 0);
                v128_t acc = wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(r8), vwr);
                acc = wasm_i16x8_add(acc, wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(g8), vwg));
                acc = wasm_i16x8_add(acc, wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(b8), vwb));
                acc = wasm_u16x8_shr(wasm_i16x8_add(acc, v128), 8);
                v128_t out8 = wasm_u8x16_narrow_i16x8(acc, acc);
                wasm_v128_store64_lane(drow + x, out8, 0);
            }
        }
#endif
        for (; x < w; ++x) {
            const uint8_t* p = srow + x * bpp;
            drow[x] = static_cast<uint8_t>((wr * p[0] + wg * p[1] + wb * p[2] + 128) >> 8);
        }
    }
}

void compute_integral(const uint8_t* gray, int w, int h, int32_t* integral) {
    const int iw = w + 1;
    std::memset(integral, 0, static_cast<size_t>(iw) * sizeof(int32_t));

    for (int y = 0; y < h; ++y) {
        const uint8_t* grow = gray + static_cast<size_t>(y) * w;
        const int32_t* prev = integral + static_cast<size_t>(y) * iw;
        int32_t* curr = integral + static_cast<size_t>(y + 1) * iw;
        curr[0] = 0;
        int32_t row_sum = 0;
        int x = 0;
        // Fast unrolled prefix sum + vertical add
        for (; x + 4 <= w; x += 4) {
            row_sum += grow[x];
            curr[x + 1] = prev[x + 1] + row_sum;
            row_sum += grow[x + 1];
            curr[x + 2] = prev[x + 2] + row_sum;
            row_sum += grow[x + 2];
            curr[x + 3] = prev[x + 3] + row_sum;
            row_sum += grow[x + 3];
            curr[x + 4] = prev[x + 4] + row_sum;
        }
        for (; x < w; ++x) {
            row_sum += grow[x];
            curr[x + 1] = prev[x + 1] + row_sum;
        }
    }
}

namespace {

inline void simd_min_into(uint8_t* __restrict dst, const uint8_t* __restrict src, int n) noexcept {
    int x = 0;
#if defined(NEONQR_SIMD_AVX2)
    for (; x + 32 <= n; x += 32) {
        __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst + x));
        __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + x));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + x), _mm256_min_epu8(a, b));
    }
#elif defined(NEONQR_SIMD_NEON)
    for (; x + 16 <= n; x += 16) {
        uint8x16_t a = vld1q_u8(dst + x);
        uint8x16_t b = vld1q_u8(src + x);
        vst1q_u8(dst + x, vminq_u8(a, b));
    }
#elif defined(NEONQR_SIMD_WASM128)
    for (; x + 16 <= n; x += 16) {
        v128_t a = wasm_v128_load(dst + x);
        v128_t b = wasm_v128_load(src + x);
        wasm_v128_store(dst + x, wasm_u8x16_min(a, b));
    }
#endif
    for (; x < n; ++x) {
        if (src[x] < dst[x]) dst[x] = src[x];
    }
}

inline void simd_max_into(uint8_t* __restrict dst, const uint8_t* __restrict src, int n) noexcept {
    int x = 0;
#if defined(NEONQR_SIMD_AVX2)
    for (; x + 32 <= n; x += 32) {
        __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst + x));
        __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + x));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + x), _mm256_max_epu8(a, b));
    }
#elif defined(NEONQR_SIMD_NEON)
    for (; x + 16 <= n; x += 16) {
        uint8x16_t a = vld1q_u8(dst + x);
        uint8x16_t b = vld1q_u8(src + x);
        vst1q_u8(dst + x, vmaxq_u8(a, b));
    }
#elif defined(NEONQR_SIMD_WASM128)
    for (; x + 16 <= n; x += 16) {
        v128_t a = wasm_v128_load(dst + x);
        v128_t b = wasm_v128_load(src + x);
        wasm_v128_store(dst + x, wasm_u8x16_max(a, b));
    }
#endif
    for (; x < n; ++x) {
        if (src[x] > dst[x]) dst[x] = src[x];
    }
}

inline void simd_minmax_init(uint8_t* __restrict dst_min, uint8_t* __restrict dst_max,
                             const uint8_t* __restrict r0, const uint8_t* __restrict r1, int n) noexcept {
    int x = 0;
#if defined(NEONQR_SIMD_AVX2)
    for (; x + 32 <= n; x += 32) {
        __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r0 + x));
        __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r1 + x));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst_min + x), _mm256_min_epu8(a, b));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst_max + x), _mm256_max_epu8(a, b));
    }
#elif defined(NEONQR_SIMD_NEON)
    for (; x + 16 <= n; x += 16) {
        uint8x16_t a = vld1q_u8(r0 + x);
        uint8x16_t b = vld1q_u8(r1 + x);
        vst1q_u8(dst_min + x, vminq_u8(a, b));
        vst1q_u8(dst_max + x, vmaxq_u8(a, b));
    }
#elif defined(NEONQR_SIMD_WASM128)
    for (; x + 16 <= n; x += 16) {
        v128_t a = wasm_v128_load(r0 + x);
        v128_t b = wasm_v128_load(r1 + x);
        wasm_v128_store(dst_min + x, wasm_u8x16_min(a, b));
        wasm_v128_store(dst_max + x, wasm_u8x16_max(a, b));
    }
#elif defined(NEONQR_SIMD_SSE)
    for (; x + 16 <= n; x += 16) {
        __m128i a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(r0 + x));
        __m128i b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(r1 + x));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst_min + x), _mm_min_epu8(a, b));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst_max + x), _mm_max_epu8(a, b));
    }
#endif
    for (; x < n; ++x) {
        uint8_t a = r0[x], b = r1[x];
        dst_min[x] = (a < b) ? a : b;
        dst_max[x] = (a > b) ? a : b;
    }
}

inline void simd_minmax_into(uint8_t* __restrict dst_min, uint8_t* __restrict dst_max,
                             const uint8_t* __restrict src, int n) noexcept {
    int x = 0;
#if defined(NEONQR_SIMD_AVX2)
    for (; x + 32 <= n; x += 32) {
        __m256i s = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + x));
        __m256i lo = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst_min + x));
        __m256i hi = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(dst_max + x));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst_min + x), _mm256_min_epu8(lo, s));
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst_max + x), _mm256_max_epu8(hi, s));
    }
#elif defined(NEONQR_SIMD_NEON)
    for (; x + 16 <= n; x += 16) {
        uint8x16_t s = vld1q_u8(src + x);
        uint8x16_t lo = vld1q_u8(dst_min + x);
        uint8x16_t hi = vld1q_u8(dst_max + x);
        vst1q_u8(dst_min + x, vminq_u8(lo, s));
        vst1q_u8(dst_max + x, vmaxq_u8(hi, s));
    }
#elif defined(NEONQR_SIMD_WASM128)
    for (; x + 16 <= n; x += 16) {
        v128_t s = wasm_v128_load(src + x);
        v128_t lo = wasm_v128_load(dst_min + x);
        v128_t hi = wasm_v128_load(dst_max + x);
        wasm_v128_store(dst_min + x, wasm_u8x16_min(lo, s));
        wasm_v128_store(dst_max + x, wasm_u8x16_max(hi, s));
    }
#elif defined(NEONQR_SIMD_SSE)
    for (; x + 16 <= n; x += 16) {
        __m128i s = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + x));
        __m128i lo = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst_min + x));
        __m128i hi = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst_max + x));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst_min + x), _mm_min_epu8(lo, s));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst_max + x), _mm_max_epu8(hi, s));
    }
#endif
    for (; x < n; ++x) {
        uint8_t s = src[x];
        if (s < dst_min[x]) dst_min[x] = s;
        if (s > dst_max[x]) dst_max[x] = s;
    }
}

}  // namespace

void binarize_apply_thresh(const uint8_t* gray, int w, int h, int block_size,
                           const uint8_t* thresh_grid, bool inverted, uint8_t* bin_out) {
    if (!thresh_grid) {
        std::memset(bin_out, 0, static_cast<size_t>(w) * h);
        return;
    }
    if (block_size < 2) block_size = 4;
    const int bw = (w + block_size - 1) / block_size;
    const int bh = (h + block_size - 1) / block_size;

    // Expand one block-row of thresholds into an L1-resident row buffer, then stream full rows linearly!
    thread_local std::vector<uint8_t> row_thresh;
    row_thresh.resize(static_cast<size_t>(w) + 32);
    uint8_t* const rth = row_thresh.data();

#if defined(NEONQR_SIMD_AVX2) || defined(NEONQR_SIMD_SSE)
    constexpr uint8_t XOR_BIAS = 0x80;
#else
    constexpr uint8_t XOR_BIAS = 0x00;
#endif

    for (int by = 0; by < bh; ++by) {
        const int y0 = by * block_size;
        const int y1 = std::min(y0 + block_size, h);
        const uint8_t* trow = thresh_grid + static_cast<size_t>(by) * bw;

        if (block_size == 8) {
            const int full_bw = w >> 3;
            for (int bx = 0; bx < full_bw; ++bx) {
                const uint64_t q = 0x0101010101010101ULL * static_cast<uint8_t>(trow[bx] ^ XOR_BIAS);
                std::memcpy(rth + bx * 8, &q, 8);
            }
            const int rem_x = full_bw * 8;
            if (rem_x < w) {
                std::memset(rth + rem_x, static_cast<uint8_t>(trow[full_bw] ^ XOR_BIAS),
                            static_cast<size_t>(w - rem_x));
            }
        } else if (block_size == 4) {
            const int full_bw = w >> 2;
            for (int bx = 0; bx < full_bw; ++bx) {
                const uint32_t d = 0x01010101U * static_cast<uint8_t>(trow[bx] ^ XOR_BIAS);
                std::memcpy(rth + bx * 4, &d, 4);
            }
            const int rem_x = full_bw * 4;
            if (rem_x < w) {
                std::memset(rth + rem_x, static_cast<uint8_t>(trow[full_bw] ^ XOR_BIAS),
                            static_cast<size_t>(w - rem_x));
            }
        } else {
            for (int bx = 0; bx < bw; ++bx) {
                const int x0 = bx * block_size;
                const int x1 = std::min(x0 + block_size, w);
                std::memset(rth + x0, static_cast<uint8_t>(trow[bx] ^ XOR_BIAS),
                            static_cast<size_t>(x1 - x0));
            }
        }

        if (!inverted) {
            for (int y = y0; y < y1; ++y) {
                const uint8_t* __restrict grow = gray + static_cast<size_t>(y) * w;
                uint8_t* __restrict brow = bin_out + static_cast<size_t>(y) * w;
                int x = 0;
#if defined(NEONQR_SIMD_AVX2)
                const __m256i vx = _mm256_set1_epi8(static_cast<char>(0x80));
                for (; x + 64 <= w; x += 64) {
                    __m256i v0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(grow + x));
                    __m256i t0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(rth + x));
                    __m256i v1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(grow + x + 32));
                    __m256i t1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(rth + x + 32));
                    _mm256_storeu_si256(reinterpret_cast<__m256i*>(brow + x),
                                        _mm256_cmpgt_epi8(t0, _mm256_xor_si256(v0, vx)));
                    _mm256_storeu_si256(reinterpret_cast<__m256i*>(brow + x + 32),
                                        _mm256_cmpgt_epi8(t1, _mm256_xor_si256(v1, vx)));
                }
                for (; x + 32 <= w; x += 32) {
                    __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(grow + x));
                    __m256i t = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(rth + x));
                    _mm256_storeu_si256(reinterpret_cast<__m256i*>(brow + x),
                                        _mm256_cmpgt_epi8(t, _mm256_xor_si256(v, vx)));
                }
#elif defined(NEONQR_SIMD_NEON)
                for (; x + 16 <= w; x += 16) {
                    vst1q_u8(brow + x, vcltq_u8(vld1q_u8(grow + x), vld1q_u8(rth + x)));
                }
#elif defined(NEONQR_SIMD_WASM128)
                for (; x + 16 <= w; x += 16) {
                    wasm_v128_store(brow + x, wasm_u8x16_lt(wasm_v128_load(grow + x), wasm_v128_load(rth + x)));
                }
#elif defined(NEONQR_SIMD_SSE)
                const __m128i vx = _mm_set1_epi8(static_cast<char>(0x80));
                for (; x + 16 <= w; x += 16) {
                    __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(grow + x));
                    __m128i t = _mm_loadu_si128(reinterpret_cast<const __m128i*>(rth + x));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(brow + x),
                                     _mm_cmpgt_epi8(t, _mm_xor_si128(v, vx)));
                }
#endif
                for (; x < w; ++x) {
                    brow[x] = (grow[x] < static_cast<uint8_t>(rth[x] ^ XOR_BIAS)) ? 255 : 0;
                }
            }
        } else {
            for (int y = y0; y < y1; ++y) {
                const uint8_t* __restrict grow = gray + static_cast<size_t>(y) * w;
                uint8_t* __restrict brow = bin_out + static_cast<size_t>(y) * w;
                int x = 0;
#if defined(NEONQR_SIMD_AVX2)
                const __m256i vx = _mm256_set1_epi8(static_cast<char>(0x80));
                for (; x + 64 <= w; x += 64) {
                    __m256i v0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(grow + x));
                    __m256i t0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(rth + x));
                    __m256i v1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(grow + x + 32));
                    __m256i t1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(rth + x + 32));
                    _mm256_storeu_si256(reinterpret_cast<__m256i*>(brow + x),
                                        _mm256_cmpgt_epi8(_mm256_xor_si256(v0, vx), t0));
                    _mm256_storeu_si256(reinterpret_cast<__m256i*>(brow + x + 32),
                                        _mm256_cmpgt_epi8(_mm256_xor_si256(v1, vx), t1));
                }
                for (; x + 32 <= w; x += 32) {
                    __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(grow + x));
                    __m256i t = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(rth + x));
                    _mm256_storeu_si256(reinterpret_cast<__m256i*>(brow + x),
                                        _mm256_cmpgt_epi8(_mm256_xor_si256(v, vx), t));
                }
#elif defined(NEONQR_SIMD_NEON)
                for (; x + 16 <= w; x += 16) {
                    vst1q_u8(brow + x, vcgtq_u8(vld1q_u8(grow + x), vld1q_u8(rth + x)));
                }
#elif defined(NEONQR_SIMD_WASM128)
                for (; x + 16 <= w; x += 16) {
                    wasm_v128_store(brow + x, wasm_u8x16_gt(wasm_v128_load(grow + x), wasm_v128_load(rth + x)));
                }
#elif defined(NEONQR_SIMD_SSE)
                const __m128i vx = _mm_set1_epi8(static_cast<char>(0x80));
                for (; x + 16 <= w; x += 16) {
                    __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(grow + x));
                    __m128i t = _mm_loadu_si128(reinterpret_cast<const __m128i*>(rth + x));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(brow + x),
                                     _mm_cmpgt_epi8(_mm_xor_si128(v, vx), t));
                }
#endif
                for (; x < w; ++x) {
                    brow[x] = (grow[x] > static_cast<uint8_t>(rth[x] ^ XOR_BIAS)) ? 255 : 0;
                }
            }
        }
    }
}

void binarize_block_minmax_cached(const uint8_t* gray, int w, int h, int block_size,
                                  int min_contrast, bool inverted, uint8_t* bin_out,
                                  std::vector<uint8_t>& scratch_min,
                                  std::vector<uint8_t>& scratch_max,
                                  std::vector<uint8_t>& thresh_out) {
    if (block_size < 2) block_size = 4;
    const int bw = (w + block_size - 1) / block_size;
    const int bh = (h + block_size - 1) / block_size;
    const size_t nb = static_cast<size_t>(bw) * bh;
    scratch_min.resize(nb);
    scratch_max.resize(nb);

    // Pass 1: Single-load sequential-row SIMD vertical min/max into cmin[w]/cmax[w], then horizontal fold
    thread_local std::vector<uint8_t> cmin, cmax;
    cmin.resize(static_cast<size_t>(w));
    cmax.resize(static_cast<size_t>(w));

    for (int by = 0; by < bh; ++by) {
        const int y0 = by * block_size;
        const int y1 = std::min(y0 + block_size, h);
        const uint8_t* r0 = gray + static_cast<size_t>(y0) * w;
        if (y0 + 1 < y1) {
            const uint8_t* r1 = gray + static_cast<size_t>(y0 + 1) * w;
            simd_minmax_init(cmin.data(), cmax.data(), r0, r1, w);
            for (int y = y0 + 2; y < y1; ++y) {
                simd_minmax_into(cmin.data(), cmax.data(), gray + static_cast<size_t>(y) * w, w);
            }
        } else {
            std::memcpy(cmin.data(), r0, static_cast<size_t>(w));
            std::memcpy(cmax.data(), r0, static_cast<size_t>(w));
        }

        uint8_t* mn_row = scratch_min.data() + static_cast<size_t>(by) * bw;
        uint8_t* mx_row = scratch_max.data() + static_cast<size_t>(by) * bw;
        int bx = 0;

        if (block_size == 8) {
            const int full_bw = w >> 3;
#if defined(NEONQR_SIMD_AVX2)
            for (; bx + 4 <= full_bw; bx += 4) {
                __m256i vmin = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(cmin.data() + bx * 8));
                __m256i vmax = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(cmax.data() + bx * 8));
                vmin = _mm256_min_epu8(vmin, _mm256_srli_epi64(vmin, 32));
                vmin = _mm256_min_epu8(vmin, _mm256_srli_epi64(vmin, 16));
                vmin = _mm256_min_epu8(vmin, _mm256_srli_epi64(vmin, 8));
                vmax = _mm256_max_epu8(vmax, _mm256_srli_epi64(vmax, 32));
                vmax = _mm256_max_epu8(vmax, _mm256_srli_epi64(vmax, 16));
                vmax = _mm256_max_epu8(vmax, _mm256_srli_epi64(vmax, 8));
                alignas(32) uint64_t tmn[4], tmx[4];
                _mm256_store_si256(reinterpret_cast<__m256i*>(tmn), vmin);
                _mm256_store_si256(reinterpret_cast<__m256i*>(tmx), vmax);
                mn_row[bx]     = static_cast<uint8_t>(tmn[0]);
                mn_row[bx + 1] = static_cast<uint8_t>(tmn[1]);
                mn_row[bx + 2] = static_cast<uint8_t>(tmn[2]);
                mn_row[bx + 3] = static_cast<uint8_t>(tmn[3]);
                mx_row[bx]     = static_cast<uint8_t>(tmx[0]);
                mx_row[bx + 1] = static_cast<uint8_t>(tmx[1]);
                mx_row[bx + 2] = static_cast<uint8_t>(tmx[2]);
                mx_row[bx + 3] = static_cast<uint8_t>(tmx[3]);
            }
#elif defined(NEONQR_SIMD_NEON)
            for (; bx + 2 <= full_bw; bx += 2) {
                uint8x16_t vmin = vld1q_u8(cmin.data() + bx * 8);
                uint8x16_t vmax = vld1q_u8(cmax.data() + bx * 8);
                uint8x8_t lo_mn = vpmin_u8(vget_low_u8(vmin), vget_high_u8(vmin));
                lo_mn = vpmin_u8(lo_mn, lo_mn);
                lo_mn = vpmin_u8(lo_mn, lo_mn);
                uint8x8_t lo_mx = vpmax_u8(vget_low_u8(vmax), vget_high_u8(vmax));
                lo_mx = vpmax_u8(lo_mx, lo_mx);
                lo_mx = vpmax_u8(lo_mx, lo_mx);
                mn_row[bx]     = vget_lane_u8(lo_mn, 0);
                mn_row[bx + 1] = vget_lane_u8(lo_mn, 1);
                mx_row[bx]     = vget_lane_u8(lo_mx, 0);
                mx_row[bx + 1] = vget_lane_u8(lo_mx, 1);
            }
#elif defined(NEONQR_SIMD_WASM128)
            for (; bx + 2 <= full_bw; bx += 2) {
                v128_t vmin = wasm_v128_load(cmin.data() + bx * 8);
                v128_t vmax = wasm_v128_load(cmax.data() + bx * 8);
                vmin = wasm_u8x16_min(vmin, wasm_u64x2_shr(vmin, 32));
                vmin = wasm_u8x16_min(vmin, wasm_u64x2_shr(vmin, 16));
                vmin = wasm_u8x16_min(vmin, wasm_u64x2_shr(vmin, 8));
                vmax = wasm_u8x16_max(vmax, wasm_u64x2_shr(vmax, 32));
                vmax = wasm_u8x16_max(vmax, wasm_u64x2_shr(vmax, 16));
                vmax = wasm_u8x16_max(vmax, wasm_u64x2_shr(vmax, 8));
                mn_row[bx]     = static_cast<uint8_t>(wasm_u8x16_extract_lane(vmin, 0));
                mn_row[bx + 1] = static_cast<uint8_t>(wasm_u8x16_extract_lane(vmin, 8));
                mx_row[bx]     = static_cast<uint8_t>(wasm_u8x16_extract_lane(vmax, 0));
                mx_row[bx + 1] = static_cast<uint8_t>(wasm_u8x16_extract_lane(vmax, 8));
            }
#endif
        } else if (block_size == 4) {
            const int full_bw = w >> 2;
#if defined(NEONQR_SIMD_AVX2)
            for (; bx + 8 <= full_bw; bx += 8) {
                __m256i vmin = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(cmin.data() + bx * 4));
                __m256i vmax = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(cmax.data() + bx * 4));
                vmin = _mm256_min_epu8(vmin, _mm256_srli_epi32(vmin, 16));
                vmin = _mm256_min_epu8(vmin, _mm256_srli_epi32(vmin, 8));
                vmax = _mm256_max_epu8(vmax, _mm256_srli_epi32(vmax, 16));
                vmax = _mm256_max_epu8(vmax, _mm256_srli_epi32(vmax, 8));
                alignas(32) uint32_t tmn[8], tmx[8];
                _mm256_store_si256(reinterpret_cast<__m256i*>(tmn), vmin);
                _mm256_store_si256(reinterpret_cast<__m256i*>(tmx), vmax);
                for (int k = 0; k < 8; ++k) {
                    mn_row[bx + k] = static_cast<uint8_t>(tmn[k]);
                    mx_row[bx + k] = static_cast<uint8_t>(tmx[k]);
                }
            }
#endif
        }
        for (; bx < bw; ++bx) {
            const int x0 = bx * block_size;
            const int x1 = std::min(x0 + block_size, w);
            uint8_t lo = 255, hi = 0;
            for (int x = x0; x < x1; ++x) {
                if (cmin[x] < lo) lo = cmin[x];
                if (cmax[x] > hi) hi = cmax[x];
            }
            mn_row[bx] = lo;
            mx_row[bx] = hi;
        }
    }

    // Pass 2: Separable horizontal + vertical 3x3 (r=1) and 5x5 (r=2) neighborhood min/max
    // + block-range edge evidence + 2-pass low-contrast threshold propagation!
    thread_local std::vector<uint8_t> h1min, h1max, h2min, h2max, pmin, pmax, rng, hr, edge;
    thread_local std::vector<uint8_t> v1min, v1max, v2min, v2max;
    thread_local std::vector<int16_t> thr16;

    h1min.resize(nb);
    h1max.resize(nb);
    h2min.resize(nb);
    h2max.resize(nb);
    rng.resize(nb);
    hr.resize(nb);
    edge.resize(nb);
    pmin.resize(static_cast<size_t>(bw) + 4);
    pmax.resize(static_cast<size_t>(bw) + 4);
    v1min.resize(static_cast<size_t>(bw));
    v1max.resize(static_cast<size_t>(bw));
    v2min.resize(static_cast<size_t>(bw));
    v2max.resize(static_cast<size_t>(bw));
    thr16.assign(nb, -1);

    for (size_t i = 0; i < nb; ++i) {
        rng[i] = static_cast<uint8_t>(scratch_max[i] - scratch_min[i]);
    }

    for (int by = 0; by < bh; ++by) {
        const size_t off = static_cast<size_t>(by) * bw;
        pmin[0] = pmin[1] = 255;
        pmin[bw + 2] = pmin[bw + 3] = 255;
        std::memcpy(pmin.data() + 2, scratch_min.data() + off, static_cast<size_t>(bw));

        pmax[0] = pmax[1] = 0;
        pmax[bw + 2] = pmax[bw + 3] = 0;
        std::memcpy(pmax.data() + 2, scratch_max.data() + off, static_cast<size_t>(bw));

        uint8_t* o1mn = h1min.data() + off;
        uint8_t* o1mx = h1max.data() + off;
        std::memcpy(o1mn, pmin.data() + 1, static_cast<size_t>(bw));
        simd_min_into(o1mn, pmin.data() + 2, bw);
        simd_min_into(o1mn, pmin.data() + 3, bw);
        std::memcpy(o1mx, pmax.data() + 1, static_cast<size_t>(bw));
        simd_max_into(o1mx, pmax.data() + 2, bw);
        simd_max_into(o1mx, pmax.data() + 3, bw);

        uint8_t* o2mn = h2min.data() + off;
        uint8_t* o2mx = h2max.data() + off;
        std::memcpy(o2mn, o1mn, static_cast<size_t>(bw));
        simd_min_into(o2mn, pmin.data(), bw);
        simd_min_into(o2mn, pmin.data() + 4, bw);
        std::memcpy(o2mx, o1mx, static_cast<size_t>(bw));
        simd_max_into(o2mx, pmax.data(), bw);
        simd_max_into(o2mx, pmax.data() + 4, bw);

        // Horizontal max of per-block range (radius 2)
        pmax[0] = pmax[1] = 0;
        pmax[bw + 2] = pmax[bw + 3] = 0;
        std::memcpy(pmax.data() + 2, rng.data() + off, static_cast<size_t>(bw));
        uint8_t* ohr = hr.data() + off;
        std::memcpy(ohr, pmax.data(), static_cast<size_t>(bw));
        for (int k = 1; k <= 4; ++k) simd_max_into(ohr, pmax.data() + k, bw);
    }

    bool any_valid = false;
    bool any_invalid = false;
    const int pref_min_c = std::max(min_contrast, 20);

    for (int by = 0; by < bh; ++by) {
        std::fill(v1min.begin(), v1min.end(), 255);
        std::fill(v1max.begin(), v1max.end(), 0);
        for (int ny = std::max(0, by - 1); ny <= std::min(bh - 1, by + 1); ++ny) {
            simd_min_into(v1min.data(), h1min.data() + static_cast<size_t>(ny) * bw, bw);
            simd_max_into(v1max.data(), h1max.data() + static_cast<size_t>(ny) * bw, bw);
        }

        std::fill(v2min.begin(), v2min.end(), 255);
        std::fill(v2max.begin(), v2max.end(), 0);
        uint8_t* ed_row = edge.data() + static_cast<size_t>(by) * bw;
        std::memset(ed_row, 0, static_cast<size_t>(bw));
        for (int ny = std::max(0, by - 2); ny <= std::min(bh - 1, by + 2); ++ny) {
            simd_min_into(v2min.data(), h2min.data() + static_cast<size_t>(ny) * bw, bw);
            simd_max_into(v2max.data(), h2max.data() + static_cast<size_t>(ny) * bw, bw);
            simd_max_into(ed_row, hr.data() + static_cast<size_t>(ny) * bw, bw);
        }

        int16_t* t_row = thr16.data() + static_cast<size_t>(by) * bw;
        for (int bx = 0; bx < bw; ++bx) {
            int mn = v2min[bx], mx = v2max[bx];
            const int c1 = static_cast<int>(v1max[bx]) - static_cast<int>(v1min[bx]);
            const int c2 = mx - mn;
            // Prefer tighter 3x3 window when it has strong contrast (immune to nearby shadows/glare)
            if (c1 >= pref_min_c && c1 * 20 >= c2 * 7) {
                mn = v1min[bx];
                mx = v1max[bx];
            }
            if (mx - mn >= min_contrast && ed_row[bx] >= std::max(3, min_contrast - 2)) {
                t_row[bx] = static_cast<int16_t>((mn + mx + 1) >> 1);
                any_valid = true;
            } else {
                any_invalid = true;
            }
        }
    }

    if (!any_valid) {
        thresh_out.clear();
        std::memset(bin_out, 0, static_cast<size_t>(w) * h);
        return;
    }

    if (any_invalid) {
        thread_local std::vector<uint8_t> is_src;
        is_src.resize(nb);
        for (size_t i = 0; i < nb; ++i) is_src[i] = (thr16[i] >= 0) ? 1 : 0;
        for (int pass = 0; pass < 2; ++pass) {
            const bool fwd = (pass == 0);
            for (int yy = 0; yy < bh; ++yy) {
                const int by = fwd ? yy : (bh - 1 - yy);
                for (int xx = 0; xx < bw; ++xx) {
                    const int bx = fwd ? xx : (bw - 1 - xx);
                    const size_t idx = static_cast<size_t>(by) * bw + bx;
                    if (is_src[idx]) continue;
                    const int nx = fwd ? (bx - 1) : (bx + 1);
                    const int ny = fwd ? (by - 1) : (by + 1);
                    int sum = 0, cnt = 0;
                    if (nx >= 0 && nx < bw && thr16[static_cast<size_t>(by) * bw + nx] >= 0) {
                        sum += thr16[static_cast<size_t>(by) * bw + nx];
                        ++cnt;
                    }
                    if (ny >= 0 && ny < bh && thr16[static_cast<size_t>(ny) * bw + bx] >= 0) {
                        sum += thr16[static_cast<size_t>(ny) * bw + bx];
                        ++cnt;
                    }
                    if (cnt > 0) {
                        int v = (sum + (cnt >> 1)) / cnt;
                        thr16[idx] = static_cast<int16_t>((thr16[idx] >= 0 && pass == 1) ? ((thr16[idx] + v + 1) >> 1) : v);
                    }
                }
            }
        }
    }

    thresh_out.resize(nb);
    for (size_t i = 0; i < nb; ++i) {
        thresh_out[i] = static_cast<uint8_t>(std::clamp<int>(thr16[i], 1, 254));
    }
    binarize_apply_thresh(gray, w, h, block_size, thresh_out.data(), inverted, bin_out);
}

void binarize_block_minmax(const uint8_t* gray, int w, int h, int block_size,
                           int min_contrast, bool inverted, uint8_t* bin_out,
                           std::vector<uint8_t>& scratch_min,
                           std::vector<uint8_t>& scratch_max) {
    thread_local std::vector<uint8_t> tmp_thresh;
    binarize_block_minmax_cached(gray, w, h, block_size, min_contrast, inverted, bin_out,
                                 scratch_min, scratch_max, tmp_thresh);
}

void binarize_adaptive_mean(const uint8_t* gray, const int32_t* integral, int w, int h,
                            int radius, int offset, bool inverted, uint8_t* bin_out) {
    const int iw = w + 1;
    for (int y = 0; y < h; ++y) {
        const int y0 = std::max(0, y - radius);
        const int y1 = std::min(h, y + radius + 1);
        const int dy = y1 - y0;
        const int32_t* top = integral + static_cast<size_t>(y0) * iw;
        const int32_t* bot = integral + static_cast<size_t>(y1) * iw;
        const uint8_t* grow = gray + static_cast<size_t>(y) * w;
        uint8_t* brow = bin_out + static_cast<size_t>(y) * w;

        // Left border
        const int x_mid_start = std::min(w, radius);
        const int x_mid_end = std::max(x_mid_start, w - radius - 1);

        for (int x = 0; x < x_mid_start; ++x) {
            const int x0 = 0;
            const int x1 = std::min(w, x + radius + 1);
            const int area = dy * (x1 - x0);
            const int32_t sum = bot[x1] - bot[x0] - top[x1] + top[x0];
            const int32_t lhs = static_cast<int32_t>(grow[x]) * area;
            if (!inverted) {
                brow[x] = (lhs < sum - offset * area) ? 255 : 0;
            } else {
                brow[x] = (lhs > sum + offset * area) ? 255 : 0;
            }
        }

        // Fast SIMD interior where window width is constant (2*radius + 1)
        const int dx = 2 * radius + 1;
        const int area = dy * dx;
        const int32_t bias = offset * area;
        int x = x_mid_start;

#if defined(NEONQR_SIMD_AVX2)
        const __m256i varea = _mm256_set1_epi32(area);
        const __m256i vbias = _mm256_set1_epi32(bias);
        for (; x + 8 <= x_mid_end; x += 8) {
            const int x0 = x - radius;
            const int x1 = x + radius + 1;
            __m256i b1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(bot + x1));
            __m256i b0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(bot + x0));
            __m256i t1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(top + x1));
            __m256i t0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(top + x0));
            __m256i sum = _mm256_add_epi32(_mm256_sub_epi32(b1, b0), _mm256_sub_epi32(t0, t1));

            __m128i g8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(grow + x));
            __m256i g32 = _mm256_cvtepu8_epi32(g8);
            __m256i lhs = _mm256_mullo_epi32(g32, varea);

            __m256i cmp;
            if (!inverted) {
                __m256i rhs = _mm256_sub_epi32(sum, vbias);
                cmp = _mm256_cmpgt_epi32(rhs, lhs);  // rhs > lhs  <=>  lhs < sum - bias
            } else {
                __m256i rhs = _mm256_add_epi32(sum, vbias);
                cmp = _mm256_cmpgt_epi32(lhs, rhs);  // lhs > sum + bias
            }
            __m128i lo = _mm256_castsi256_si128(cmp);
            __m128i hi = _mm256_extracti128_si256(cmp, 1);
            __m128i p16 = _mm_packs_epi32(lo, hi);
            __m128i p8 = _mm_packs_epi16(p16, p16);  // -1 -> 0xFF (255), 0 -> 0x00
            _mm_storel_epi64(reinterpret_cast<__m128i*>(brow + x), p8);
        }
#elif defined(NEONQR_SIMD_NEON)
        const int32x4_t varea = vdupq_n_s32(area);
        const int32x4_t vbias = vdupq_n_s32(bias);
        for (; x + 4 <= x_mid_end; x += 4) {
            const int x0 = x - radius;
            const int x1 = x + radius + 1;
            int32x4_t sum = vaddq_s32(
                vsubq_s32(vld1q_s32(bot + x1), vld1q_s32(bot + x0)),
                vsubq_s32(vld1q_s32(top + x0), vld1q_s32(top + x1)));
            int32x4_t g32 = {grow[x], grow[x + 1], grow[x + 2], grow[x + 3]};
            int32x4_t lhs = vmulq_s32(g32, varea);
            uint32x4_t cmp = !inverted ? vcltq_s32(lhs, vsubq_s32(sum, vbias))
                                       : vcgtq_s32(lhs, vaddq_s32(sum, vbias));
            brow[x] = vgetq_lane_u32(cmp, 0) ? 255 : 0;
            brow[x + 1] = vgetq_lane_u32(cmp, 1) ? 255 : 0;
            brow[x + 2] = vgetq_lane_u32(cmp, 2) ? 255 : 0;
            brow[x + 3] = vgetq_lane_u32(cmp, 3) ? 255 : 0;
        }
#endif
        for (; x < x_mid_end; ++x) {
            const int x0 = x - radius;
            const int x1 = x + radius + 1;
            const int32_t sum = bot[x1] - bot[x0] - top[x1] + top[x0];
            const int32_t lhs = static_cast<int32_t>(grow[x]) * area;
            if (!inverted) {
                brow[x] = (lhs < sum - bias) ? 255 : 0;
            } else {
                brow[x] = (lhs > sum + bias) ? 255 : 0;
            }
        }

        // Right border
        for (; x < w; ++x) {
            const int x0 = std::max(0, x - radius);
            const int x1 = std::min(w, x + radius + 1);
            const int a = dy * (x1 - x0);
            const int32_t sum = bot[x1] - bot[x0] - top[x1] + top[x0];
            const int32_t lhs = static_cast<int32_t>(grow[x]) * a;
            if (!inverted) {
                brow[x] = (lhs < sum - offset * a) ? 255 : 0;
            } else {
                brow[x] = (lhs > sum + offset * a) ? 255 : 0;
            }
        }
    }
}

void gaussian_blur_3x3(const uint8_t* src, int w, int h, uint8_t* dst,
                       std::vector<uint16_t>& scratch) {
    if (w < 3 || h < 3) {
        std::memcpy(dst, src, static_cast<size_t>(w) * h);
        return;
    }
    scratch.resize(static_cast<size_t>(w) * h);

    // Horizontal pass: [1, 2, 1]
    for (int y = 0; y < h; ++y) {
        const uint8_t* s = src + static_cast<size_t>(y) * w;
        uint16_t* t = scratch.data() + static_cast<size_t>(y) * w;
        t[0] = static_cast<uint16_t>(3 * s[0] + s[1]);
        int x = 1;
#if defined(NEONQR_SIMD_AVX2)
        for (; x + 16 <= w - 1; x += 16) {
            __m256i l = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s + x - 1)));
            __m256i c = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s + x)));
            __m256i r = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s + x + 1)));
            __m256i sum = _mm256_add_epi16(_mm256_add_epi16(l, r), _mm256_slli_epi16(c, 1));
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(t + x), sum);
        }
#elif defined(NEONQR_SIMD_NEON)
        for (; x + 8 <= w - 1; x += 8) {
            uint16x8_t l = vmovl_u8(vld1_u8(s + x - 1));
            uint16x8_t c = vmovl_u8(vld1_u8(s + x));
            uint16x8_t r = vmovl_u8(vld1_u8(s + x + 1));
            uint16x8_t sum = vaddq_u16(vaddq_u16(l, r), vshlq_n_u16(c, 1));
            vst1q_u16(t + x, sum);
        }
#endif
        for (; x < w - 1; ++x) {
            t[x] = static_cast<uint16_t>(s[x - 1] + 2 * s[x] + s[x + 1]);
        }
        t[w - 1] = static_cast<uint16_t>(s[w - 2] + 3 * s[w - 1]);
    }

    // Vertical pass: [1, 2, 1] + 8 >> 4
    for (int y = 0; y < h; ++y) {
        const uint16_t* r0 = scratch.data() + static_cast<size_t>(std::max(0, y - 1)) * w;
        const uint16_t* r1 = scratch.data() + static_cast<size_t>(y) * w;
        const uint16_t* r2 = scratch.data() + static_cast<size_t>(std::min(h - 1, y + 1)) * w;
        uint8_t* d = dst + static_cast<size_t>(y) * w;
        int x = 0;
#if defined(NEONQR_SIMD_AVX2)
        const __m256i v8 = _mm256_set1_epi16(8);
        for (; x + 16 <= w; x += 16) {
            __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r0 + x));
            __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r1 + x));
            __m256i c = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r2 + x));
            __m256i sum = _mm256_add_epi16(_mm256_add_epi16(a, c), _mm256_slli_epi16(b, 1));
            __m256i res = _mm256_srli_epi16(_mm256_add_epi16(sum, v8), 4);
            __m128i lo = _mm256_castsi256_si128(res);
            __m128i hi = _mm256_extracti128_si256(res, 1);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(d + x), _mm_packus_epi16(lo, hi));
        }
#elif defined(NEONQR_SIMD_NEON)
        for (; x + 8 <= w; x += 8) {
            uint16x8_t a = vld1q_u16(r0 + x);
            uint16x8_t b = vld1q_u16(r1 + x);
            uint16x8_t c = vld1q_u16(r2 + x);
            uint16x8_t sum = vaddq_u16(vaddq_u16(a, c), vshlq_n_u16(b, 1));
            vst1_u8(d + x, vrshrn_n_u16(sum, 4));
        }
#endif
        for (; x < w; ++x) {
            d[x] = static_cast<uint8_t>((r0[x] + 2 * r1[x] + r2[x] + 8) >> 4);
        }
    }
}

void gaussian_blur_5x5(const uint8_t* src, int w, int h, uint8_t* dst,
                       std::vector<uint16_t>& scratch) {
    if (w < 5 || h < 5) {
        gaussian_blur_3x3(src, w, h, dst, scratch);
        return;
    }
    scratch.resize(static_cast<size_t>(w) * h);

    // Horizontal pass: [1, 4, 6, 4, 1]
    for (int y = 0; y < h; ++y) {
        const uint8_t* s = src + static_cast<size_t>(y) * w;
        uint16_t* t = scratch.data() + static_cast<size_t>(y) * w;
        auto at = [&](int idx) -> uint16_t {
            if (idx < 0) return s[0];
            if (idx >= w) return s[w - 1];
            return s[idx];
        };
        t[0] = at(-2) + 4 * at(-1) + 6 * at(0) + 4 * at(1) + at(2);
        t[1] = at(-1) + 4 * at(0) + 6 * at(1) + 4 * at(2) + at(3);
        int x = 2;
#if defined(NEONQR_SIMD_AVX2)
        const __m256i v6 = _mm256_set1_epi16(6);
        for (; x + 16 <= w - 2; x += 16) {
            __m256i p0 = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s + x - 2)));
            __m256i p1 = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s + x - 1)));
            __m256i p2 = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s + x)));
            __m256i p3 = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s + x + 1)));
            __m256i p4 = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(s + x + 2)));
            __m256i s04 = _mm256_add_epi16(p0, p4);
            __m256i s13 = _mm256_slli_epi16(_mm256_add_epi16(p1, p3), 2);
            __m256i s2 = _mm256_mullo_epi16(p2, v6);
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(t + x), _mm256_add_epi16(_mm256_add_epi16(s04, s13), s2));
        }
#elif defined(NEONQR_SIMD_NEON)
        const uint16x8_t v6 = vdupq_n_u16(6);
        for (; x + 8 <= w - 2; x += 8) {
            uint16x8_t p0 = vmovl_u8(vld1_u8(s + x - 2));
            uint16x8_t p1 = vmovl_u8(vld1_u8(s + x - 1));
            uint16x8_t p2 = vmovl_u8(vld1_u8(s + x));
            uint16x8_t p3 = vmovl_u8(vld1_u8(s + x + 1));
            uint16x8_t p4 = vmovl_u8(vld1_u8(s + x + 2));
            uint16x8_t sum = vaddq_u16(vaddq_u16(p0, p4), vshlq_n_u16(vaddq_u16(p1, p3), 2));
            sum = vmlaq_u16(sum, p2, v6);
            vst1q_u16(t + x, sum);
        }
#endif
        for (; x < w - 2; ++x) {
            t[x] = static_cast<uint16_t>(s[x - 2] + 4 * s[x - 1] + 6 * s[x] + 4 * s[x + 1] + s[x + 2]);
        }
        t[w - 2] = at(w - 4) + 4 * at(w - 3) + 6 * at(w - 2) + 4 * at(w - 1) + at(w);
        t[w - 1] = at(w - 3) + 4 * at(w - 2) + 6 * at(w - 1) + 4 * at(w) + at(w + 1);
    }

    // Vertical pass: [1, 4, 6, 4, 1] + 128 >> 8
    for (int y = 0; y < h; ++y) {
        const uint16_t* r0 = scratch.data() + static_cast<size_t>(std::max(0, y - 2)) * w;
        const uint16_t* r1 = scratch.data() + static_cast<size_t>(std::max(0, y - 1)) * w;
        const uint16_t* r2 = scratch.data() + static_cast<size_t>(y) * w;
        const uint16_t* r3 = scratch.data() + static_cast<size_t>(std::min(h - 1, y + 1)) * w;
        const uint16_t* r4 = scratch.data() + static_cast<size_t>(std::min(h - 1, y + 2)) * w;
        uint8_t* d = dst + static_cast<size_t>(y) * w;
        int x = 0;
#if defined(NEONQR_SIMD_AVX2)
        const __m256i v6 = _mm256_set1_epi16(6);
        const __m256i v128 = _mm256_set1_epi16(128);
        for (; x + 16 <= w; x += 16) {
            __m256i a0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r0 + x));
            __m256i a1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r1 + x));
            __m256i a2 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r2 + x));
            __m256i a3 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r3 + x));
            __m256i a4 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r4 + x));
            __m256i sum = _mm256_add_epi16(_mm256_add_epi16(a0, a4),
                                           _mm256_slli_epi16(_mm256_add_epi16(a1, a3), 2));
            sum = _mm256_add_epi16(sum, _mm256_mullo_epi16(a2, v6));
            __m256i res = _mm256_srli_epi16(_mm256_add_epi16(sum, v128), 8);
            __m128i lo = _mm256_castsi256_si128(res);
            __m128i hi = _mm256_extracti128_si256(res, 1);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(d + x), _mm_packus_epi16(lo, hi));
        }
#elif defined(NEONQR_SIMD_NEON)
        const uint16x8_t v6 = vdupq_n_u16(6);
        for (; x + 8 <= w; x += 8) {
            uint16x8_t a0 = vld1q_u16(r0 + x);
            uint16x8_t a1 = vld1q_u16(r1 + x);
            uint16x8_t a2 = vld1q_u16(r2 + x);
            uint16x8_t a3 = vld1q_u16(r3 + x);
            uint16x8_t a4 = vld1q_u16(r4 + x);
            uint16x8_t sum = vaddq_u16(vaddq_u16(a0, a4), vshlq_n_u16(vaddq_u16(a1, a3), 2));
            sum = vmlaq_u16(sum, a2, v6);
            vst1_u8(d + x, vrshrn_n_u16(sum, 8));
        }
#endif
        for (; x < w; ++x) {
            uint32_t v = r0[x] + 4U * r1[x] + 6U * r2[x] + 4U * r3[x] + r4[x];
            d[x] = static_cast<uint8_t>((v + 128U) >> 8);
        }
    }
}

namespace {
inline void sort2_u8(uint8_t& a, uint8_t& b) noexcept {
    uint8_t mn = (a < b) ? a : b;
    uint8_t mx = (a < b) ? b : a;
    a = mn;
    b = mx;
}
inline uint8_t median9_scalar(uint8_t p0, uint8_t p1, uint8_t p2, uint8_t p3, uint8_t p4,
                              uint8_t p5, uint8_t p6, uint8_t p7, uint8_t p8) noexcept {
    sort2_u8(p1, p2); sort2_u8(p4, p5); sort2_u8(p7, p8);
    sort2_u8(p0, p1); sort2_u8(p3, p4); sort2_u8(p6, p7);
    sort2_u8(p1, p2); sort2_u8(p4, p5); sort2_u8(p7, p8);
    sort2_u8(p0, p3); sort2_u8(p5, p8); sort2_u8(p4, p7);
    sort2_u8(p3, p6); sort2_u8(p1, p4); sort2_u8(p2, p5);
    sort2_u8(p4, p7); sort2_u8(p4, p2); sort2_u8(p6, p4);
    sort2_u8(p4, p2);
    return p4;
}
}  // namespace

void median_filter_3x3(const uint8_t* src, int w, int h, uint8_t* dst) {
    if (w < 3 || h < 3) {
        std::memcpy(dst, src, static_cast<size_t>(w) * h);
        return;
    }
    // Copy borders
    std::memcpy(dst, src, static_cast<size_t>(w));
    std::memcpy(dst + static_cast<size_t>(h - 1) * w, src + static_cast<size_t>(h - 1) * w,
                static_cast<size_t>(w));

    for (int y = 1; y < h - 1; ++y) {
        const uint8_t* r0 = src + static_cast<size_t>(y - 1) * w;
        const uint8_t* r1 = src + static_cast<size_t>(y) * w;
        const uint8_t* r2 = src + static_cast<size_t>(y + 1) * w;
        uint8_t* d = dst + static_cast<size_t>(y) * w;
        d[0] = r1[0];
        d[w - 1] = r1[w - 1];
        int x = 1;

#if defined(NEONQR_SIMD_AVX2)
        auto sort2_v = [](__m256i& a, __m256i& b) {
            __m256i mn = _mm256_min_epu8(a, b);
            __m256i mx = _mm256_max_epu8(a, b);
            a = mn;
            b = mx;
        };
        for (; x + 32 <= w - 1; x += 32) {
            __m256i p0 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r0 + x - 1));
            __m256i p1 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r0 + x));
            __m256i p2 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r0 + x + 1));
            __m256i p3 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r1 + x - 1));
            __m256i p4 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r1 + x));
            __m256i p5 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r1 + x + 1));
            __m256i p6 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r2 + x - 1));
            __m256i p7 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r2 + x));
            __m256i p8 = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(r2 + x + 1));

            sort2_v(p1, p2); sort2_v(p4, p5); sort2_v(p7, p8);
            sort2_v(p0, p1); sort2_v(p3, p4); sort2_v(p6, p7);
            sort2_v(p1, p2); sort2_v(p4, p5); sort2_v(p7, p8);
            sort2_v(p0, p3); sort2_v(p5, p8); sort2_v(p4, p7);
            sort2_v(p3, p6); sort2_v(p1, p4); sort2_v(p2, p5);
            sort2_v(p4, p7); sort2_v(p4, p2); sort2_v(p6, p4);
            sort2_v(p4, p2);
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(d + x), p4);
        }
#elif defined(NEONQR_SIMD_NEON)
        auto sort2_v = [](uint8x16_t& a, uint8x16_t& b) {
            uint8x16_t mn = vminq_u8(a, b);
            uint8x16_t mx = vmaxq_u8(a, b);
            a = mn;
            b = mx;
        };
        for (; x + 16 <= w - 1; x += 16) {
            uint8x16_t p0 = vld1q_u8(r0 + x - 1);
            uint8x16_t p1 = vld1q_u8(r0 + x);
            uint8x16_t p2 = vld1q_u8(r0 + x + 1);
            uint8x16_t p3 = vld1q_u8(r1 + x - 1);
            uint8x16_t p4 = vld1q_u8(r1 + x);
            uint8x16_t p5 = vld1q_u8(r1 + x + 1);
            uint8x16_t p6 = vld1q_u8(r2 + x - 1);
            uint8x16_t p7 = vld1q_u8(r2 + x);
            uint8x16_t p8 = vld1q_u8(r2 + x + 1);

            sort2_v(p1, p2); sort2_v(p4, p5); sort2_v(p7, p8);
            sort2_v(p0, p1); sort2_v(p3, p4); sort2_v(p6, p7);
            sort2_v(p1, p2); sort2_v(p4, p5); sort2_v(p7, p8);
            sort2_v(p0, p3); sort2_v(p5, p8); sort2_v(p4, p7);
            sort2_v(p3, p6); sort2_v(p1, p4); sort2_v(p2, p5);
            sort2_v(p4, p7); sort2_v(p4, p2); sort2_v(p6, p4);
            sort2_v(p4, p2);
            vst1q_u8(d + x, p4);
        }
#elif defined(NEONQR_SIMD_WASM128)
        auto sort2_v = [](v128_t& a, v128_t& b) {
            v128_t mn = wasm_u8x16_min(a, b);
            v128_t mx = wasm_u8x16_max(a, b);
            a = mn;
            b = mx;
        };
        for (; x + 16 <= w - 1; x += 16) {
            v128_t p0 = wasm_v128_load(r0 + x - 1);
            v128_t p1 = wasm_v128_load(r0 + x);
            v128_t p2 = wasm_v128_load(r0 + x + 1);
            v128_t p3 = wasm_v128_load(r1 + x - 1);
            v128_t p4 = wasm_v128_load(r1 + x);
            v128_t p5 = wasm_v128_load(r1 + x + 1);
            v128_t p6 = wasm_v128_load(r2 + x - 1);
            v128_t p7 = wasm_v128_load(r2 + x);
            v128_t p8 = wasm_v128_load(r2 + x + 1);

            sort2_v(p1, p2); sort2_v(p4, p5); sort2_v(p7, p8);
            sort2_v(p0, p1); sort2_v(p3, p4); sort2_v(p6, p7);
            sort2_v(p1, p2); sort2_v(p4, p5); sort2_v(p7, p8);
            sort2_v(p0, p3); sort2_v(p5, p8); sort2_v(p4, p7);
            sort2_v(p3, p6); sort2_v(p1, p4); sort2_v(p2, p5);
            sort2_v(p4, p7); sort2_v(p4, p2); sort2_v(p6, p4);
            sort2_v(p4, p2);
            wasm_v128_store(d + x, p4);
        }
#endif
        for (; x < w - 1; ++x) {
            d[x] = median9_scalar(r0[x - 1], r0[x], r0[x + 1], r1[x - 1], r1[x], r1[x + 1],
                                  r2[x - 1], r2[x], r2[x + 1]);
        }
    }
}

void unsharp_mask_3x3(const uint8_t* src, int w, int h, float strength, uint8_t* dst,
                      std::vector<uint8_t>& blur_buf, std::vector<uint16_t>& scratch) {
    const size_t n = static_cast<size_t>(w) * h;
    blur_buf.resize(n);
    gaussian_blur_3x3(src, w, h, blur_buf.data(), scratch);
    const int k = static_cast<int>(std::lround(strength * 64.0f));
    size_t i = 0;

#if defined(NEONQR_SIMD_AVX2)
    const __m256i vk = _mm256_set1_epi16(static_cast<int16_t>(k));
    const __m256i v32 = _mm256_set1_epi16(32);
    for (; i + 16 <= n; i += 16) {
        __m256i s = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i)));
        __m256i b = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(blur_buf.data() + i)));
        __m256i diff = _mm256_sub_epi16(s, b);
        __m256i delta = _mm256_srai_epi16(_mm256_add_epi16(_mm256_mullo_epi16(diff, vk), v32), 6);
        __m256i out = _mm256_add_epi16(s, delta);
        __m128i lo = _mm256_castsi256_si128(out);
        __m128i hi = _mm256_extracti128_si256(out, 1);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm_packus_epi16(lo, hi));
    }
#elif defined(NEONQR_SIMD_NEON)
    const int16x8_t vk = vdupq_n_s16(static_cast<int16_t>(k));
    for (; i + 8 <= n; i += 8) {
        int16x8_t s = vreinterpretq_s16_u16(vmovl_u8(vld1_u8(src + i)));
        int16x8_t b = vreinterpretq_s16_u16(vmovl_u8(vld1_u8(blur_buf.data() + i)));
        int16x8_t delta = vrshrq_n_s16(vmulq_s16(vsubq_s16(s, b), vk), 6);
        vst1_u8(dst + i, vqmovun_s16(vaddq_s16(s, delta)));
    }
#endif
    for (; i < n; ++i) {
        int v = static_cast<int>(src[i]) + ((k * (static_cast<int>(src[i]) - static_cast<int>(blur_buf[i])) + 32) >> 6);
        dst[i] = static_cast<uint8_t>(std::clamp(v, 0, 255));
    }
}

void unsharp_mask_5x5(const uint8_t* src, int w, int h, float strength, uint8_t* dst,
                      std::vector<uint8_t>& blur_buf, std::vector<uint16_t>& scratch) {
    const size_t n = static_cast<size_t>(w) * h;
    blur_buf.resize(n);
    gaussian_blur_5x5(src, w, h, blur_buf.data(), scratch);
    const int k = static_cast<int>(std::lround(strength * 64.0f));
    size_t i = 0;

#if defined(NEONQR_SIMD_AVX2)
    const __m256i vk = _mm256_set1_epi16(static_cast<int16_t>(k));
    const __m256i v32 = _mm256_set1_epi16(32);
    for (; i + 16 <= n; i += 16) {
        __m256i s = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i)));
        __m256i b = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(blur_buf.data() + i)));
        __m256i diff = _mm256_sub_epi16(s, b);
        __m256i delta = _mm256_srai_epi16(_mm256_add_epi16(_mm256_mullo_epi16(diff, vk), v32), 6);
        __m256i out = _mm256_add_epi16(s, delta);
        __m128i lo = _mm256_castsi256_si128(out);
        __m128i hi = _mm256_extracti128_si256(out, 1);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm_packus_epi16(lo, hi));
    }
#elif defined(NEONQR_SIMD_NEON)
    const int16x8_t vk = vdupq_n_s16(static_cast<int16_t>(k));
    for (; i + 8 <= n; i += 8) {
        int16x8_t s = vreinterpretq_s16_u16(vmovl_u8(vld1_u8(src + i)));
        int16x8_t b = vreinterpretq_s16_u16(vmovl_u8(vld1_u8(blur_buf.data() + i)));
        int16x8_t delta = vrshrq_n_s16(vmulq_s16(vsubq_s16(s, b), vk), 6);
        vst1_u8(dst + i, vqmovun_s16(vaddq_s16(s, delta)));
    }
#endif
    for (; i < n; ++i) {
        int v = static_cast<int>(src[i]) + ((k * (static_cast<int>(src[i]) - static_cast<int>(blur_buf[i])) + 32) >> 6);
        dst[i] = static_cast<uint8_t>(std::clamp(v, 0, 255));
    }
}

void upsample_2x_bilinear(const uint8_t* src, int w, int h, uint8_t* dst) {
    const int dw = w * 2;
    for (int y = 0; y < h; ++y) {
        const uint8_t* r0 = src + static_cast<size_t>(y) * w;
        const uint8_t* r1 = src + static_cast<size_t>(std::min(y + 1, h - 1)) * w;
        uint8_t* d0 = dst + static_cast<size_t>(2 * y) * dw;
        uint8_t* d1 = dst + static_cast<size_t>(2 * y + 1) * dw;

        for (int x = 0; x < w; ++x) {
            const int x1 = (x + 1 < w) ? (x + 1) : x;
            const int a = r0[x];
            const int b = r0[x1];
            const int c = r1[x];
            const int d = r1[x1];
            d0[2 * x] = static_cast<uint8_t>(a);
            d0[2 * x + 1] = static_cast<uint8_t>((a + b + 1) >> 1);
            d1[2 * x] = static_cast<uint8_t>((a + c + 1) >> 1);
            d1[2 * x + 1] = static_cast<uint8_t>((a + b + c + d + 2) >> 2);
        }
    }
}

void downsample_2x_box(const uint8_t* src, int w, int h, uint8_t* dst) {
    const int dw = w / 2;
    const int dh = h / 2;
    for (int y = 0; y < dh; ++y) {
        const uint8_t* r0 = src + static_cast<size_t>(2 * y) * w;
        const uint8_t* r1 = src + static_cast<size_t>(2 * y + 1) * w;
        uint8_t* d = dst + static_cast<size_t>(y) * dw;
        int x = 0;
#if defined(NEONQR_SIMD_NEON)
        for (; x + 8 <= dw; x += 8) {
            uint8x8x2_t a = vld2_u8(r0 + 2 * x);
            uint8x8x2_t b = vld2_u8(r1 + 2 * x);
            uint8x8_t h0 = vrhadd_u8(a.val[0], a.val[1]);
            uint8x8_t h1 = vrhadd_u8(b.val[0], b.val[1]);
            vst1_u8(d + x, vrhadd_u8(h0, h1));
        }
#endif
        for (; x < dw; ++x) {
            int s = r0[2 * x] + r0[2 * x + 1] + r1[2 * x] + r1[2 * x + 1];
            d[x] = static_cast<uint8_t>((s + 2) >> 2);
        }
    }
}

uint64_t patch_sad(const uint8_t* a, int stride_a, const uint8_t* b, int stride_b,
                   int patch_w, int patch_h) {
    uint64_t total = 0;
    for (int y = 0; y < patch_h; ++y) {
        const uint8_t* ra = a + static_cast<size_t>(y) * stride_a;
        const uint8_t* rb = b + static_cast<size_t>(y) * stride_b;
        int x = 0;
#if defined(NEONQR_SIMD_AVX2)
        __m256i acc = _mm256_setzero_si256();
        for (; x + 32 <= patch_w; x += 32) {
            __m256i va = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(ra + x));
            __m256i vb = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(rb + x));
            acc = _mm256_add_epi64(acc, _mm256_sad_epu8(va, vb));
        }
        alignas(32) uint64_t tmp[4];
        _mm256_store_si256(reinterpret_cast<__m256i*>(tmp), acc);
        total += tmp[0] + tmp[1] + tmp[2] + tmp[3];
#elif defined(NEONQR_SIMD_NEON)
        uint32x4_t acc = vdupq_n_u32(0);
        for (; x + 16 <= patch_w; x += 16) {
            uint8x16_t diff = vabdq_u8(vld1q_u8(ra + x), vld1q_u8(rb + x));
            acc = vpadalq_u16(acc, vpaddlq_u8(diff));
        }
        total += vgetq_lane_u32(acc, 0) + vgetq_lane_u32(acc, 1) +
                 vgetq_lane_u32(acc, 2) + vgetq_lane_u32(acc, 3);
#endif
        for (; x < patch_w; ++x) {
            int d = static_cast<int>(ra[x]) - static_cast<int>(rb[x]);
            total += static_cast<uint64_t>(d < 0 ? -d : d);
        }
    }
    return total;
}

}  // namespace neonqr::simd
