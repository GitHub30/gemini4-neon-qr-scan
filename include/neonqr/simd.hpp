#pragma once

#include <cstdint>
#include <vector>

#include "neonqr/neonqr.hpp"

#if defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(__aarch64__)
#define NEONQR_SIMD_NEON 1
#elif defined(__AVX2__)
#define NEONQR_SIMD_AVX2 1
#elif defined(__SSE4_1__) || defined(__SSSE3__)
#define NEONQR_SIMD_SSE 1
#elif defined(__wasm_simd128__)
#define NEONQR_SIMD_WASM128 1
#else
#define NEONQR_SIMD_SCALAR 1
#endif

namespace neonqr::simd {

const char* backend_name() noexcept;

// Fast SIMD pixel format -> Gray8 conversion into preallocated dst (width * height bytes).
void to_grayscale(const ImageView& src, uint8_t* dst);

// Fast SIMD 2D integral image (padded (w+1) x (h+1) int32_t).
void compute_integral(const uint8_t* gray, int w, int h, int32_t* integral);

// Fast SIMD local block min-max binarization (0 = light, 255 = dark; inverted flips polarity).
// Uses block_size (4 or 8) with separable 3x3/5x5 neighborhood smoothing and threshold propagation.
void binarize_block_minmax(const uint8_t* gray, int w, int h, int block_size,
                           int min_contrast, bool inverted, uint8_t* bin_out,
                           std::vector<uint8_t>& scratch_min,
                           std::vector<uint8_t>& scratch_max);

// Same as binarize_block_minmax, also caching the (bw * bh) threshold grid into thresh_out
// so opposite-polarity binarization can reuse it in ~30 us via binarize_apply_thresh().
void binarize_block_minmax_cached(const uint8_t* gray, int w, int h, int block_size,
                                  int min_contrast, bool inverted, uint8_t* bin_out,
                                  std::vector<uint8_t>& scratch_min,
                                  std::vector<uint8_t>& scratch_max,
                                  std::vector<uint8_t>& thresh_out);

// Apply a precomputed (bw * bh) block threshold grid using 32-wide AVX2 / 16-wide NEON/WASM128.
void binarize_apply_thresh(const uint8_t* gray, int w, int h, int block_size,
                           const uint8_t* thresh_grid, bool inverted, uint8_t* bin_out);

// Fast SIMD integral-image adaptive mean binarization (window = 2*radius + 1).
// Pixel is dark (255) if gray < local_mean - offset (or > local_mean + offset when inverted).
void binarize_adaptive_mean(const uint8_t* gray, const int32_t* integral, int w, int h,
                            int radius, int offset, bool inverted, uint8_t* bin_out);

// Fast SIMD separable 3x3 Gaussian blur [1, 2, 1]/4.
void gaussian_blur_3x3(const uint8_t* src, int w, int h, uint8_t* dst,
                       std::vector<uint16_t>& scratch);

// Fast SIMD separable 5x5 Gaussian blur [1, 4, 6, 4, 1]/16.
void gaussian_blur_5x5(const uint8_t* src, int w, int h, uint8_t* dst,
                       std::vector<uint16_t>& scratch);

// Fast SIMD 3x3 median filter (eliminates salt-and-pepper impulse noise while keeping sharp edges).
void median_filter_3x3(const uint8_t* src, int w, int h, uint8_t* dst);

// Fast SIMD unsharp mask: clamp(src + strength * (src - blur3x3(src))).
void unsharp_mask_3x3(const uint8_t* src, int w, int h, float strength, uint8_t* dst,
                      std::vector<uint8_t>& blur_buf, std::vector<uint16_t>& scratch);

// Fast SIMD 5x5 unsharp mask for heavy optical defocus blur recovery.
void unsharp_mask_5x5(const uint8_t* src, int w, int h, float strength, uint8_t* dst,
                      std::vector<uint8_t>& blur_buf, std::vector<uint16_t>& scratch);

// Fast SIMD 2x bilinear upsampling (dst size = (2*w) * (2*h)).
void upsample_2x_bilinear(const uint8_t* src, int w, int h, uint8_t* dst);

// Fast SIMD 2x box downsampling (dst size = (w/2) * (h/2)).
void downsample_2x_box(const uint8_t* src, int w, int h, uint8_t* dst);

// Fast SIMD Sum of Absolute Differences (SAD) for patch registration across frames.
uint64_t patch_sad(const uint8_t* a, int stride_a, const uint8_t* b, int stride_b,
                   int patch_w, int patch_h);

}  // namespace neonqr::simd
