#pragma once

#include <cstdint>
#include <vector>

namespace neonqr::detail {

struct FinderCandidate {
    float x = 0.0f;
    float y = 0.0f;
    float module_size = 0.0f;
    float score = 0.0f;
    int count = 1;
    bool inverted = false;  // true if light-on-dark QR
};

// Fast bilinear grayscale sampling with border clamping.
inline float sample_gray_bilinear(const uint8_t* gray, int w, int h, float x, float y) noexcept {
    if (x < 0.0f) x = 0.0f;
    if (y < 0.0f) y = 0.0f;
    if (x > static_cast<float>(w - 1)) x = static_cast<float>(w - 1);
    if (y > static_cast<float>(h - 1)) y = static_cast<float>(h - 1);
    int x0 = static_cast<int>(x);
    int y0 = static_cast<int>(y);
    int x1 = (x0 + 1 < w) ? (x0 + 1) : x0;
    int y1 = (y0 + 1 < h) ? (y0 + 1) : y0;
    float fx = x - static_cast<float>(x0);
    float fy = y - static_cast<float>(y0);
    const uint8_t* r0 = gray + static_cast<size_t>(y0) * w;
    const uint8_t* r1 = gray + static_cast<size_t>(y1) * w;
    float v0 = static_cast<float>(r0[x0]) * (1.0f - fx) + static_cast<float>(r0[x1]) * fx;
    float v1 = static_cast<float>(r1[x0]) * (1.0f - fx) + static_cast<float>(r1[x1]) * fx;
    return v0 * (1.0f - fy) + v1 * fy;
}

// Compute 2D concentric finder ring score in continuous grayscale (360-deg rotation tolerant).
// Positive for normal dark-on-light finder; negative for light-on-dark finder.
float eval_finder_ring_score(const uint8_t* gray, int w, int h,
                             float cx, float cy, float m, bool inverted) noexcept;

// Subpixel center refinement for a finder candidate directly in grayscale.
void refine_finder_subpixel(const uint8_t* gray, int w, int h, FinderCandidate& fc) noexcept;

// Tier A: Ultra-fast SIMD binary run-length 1:1:3:1:1 finder detector.
// If weak_seeds_out is non-null, captures sub-2.6px partial 1:1:3:1:1 seeds for ROI super-resolution.
std::vector<FinderCandidate> detect_finders_binary(
    const uint8_t* bin, const uint8_t* gray, int w, int h,
    int row_step, bool relaxed_tiny, bool inverted,
    std::vector<FinderCandidate>* weak_seeds_out = nullptr,
    bool invert_bin = false);

// Tier B: Continuous grayscale extrema + half-height edge-crossing 1:1:3:1:1 finder detector.
// Binarization-free: excels on tiny (1.2-2.5 px/mod), heavily blurred, and low-contrast QR codes.
std::vector<FinderCandidate> detect_finders_grayscale_extrema(
    const uint8_t* gray, int w, int h, int row_step,
    float min_prominence, bool try_inverted);

// Tier C: Multi-scale O(1) integral-image concentric box-ring matched filter.
// Massive 2D noise averaging: excels on extreme AWGN, salt-and-pepper, and severe blur.
std::vector<FinderCandidate> detect_finders_integral_ring(
    const uint8_t* gray, const int32_t* integral, int w, int h,
    bool try_inverted, bool relaxed_ring = false);

// Tier D: Multi-scale O(1) integral-image dark-core blob detector for extreme defocus blur
// (sigma >= 0.90 modules, where the quiet zone swallows the outer dark ring of finder patterns).
std::vector<FinderCandidate> detect_finders_blur_blobs(
    const uint8_t* gray, const int32_t* integral, int w, int h, bool try_inverted);

// Merge and cluster finder candidates from multiple detectors.
void cluster_and_sort_finders(std::vector<FinderCandidate>& candidates, int max_keep = 72);

}  // namespace neonqr::detail
