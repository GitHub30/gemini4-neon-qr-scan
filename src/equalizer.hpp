#pragma once

#include <cstdint>
#include <vector>

#include "geometry.hpp"

namespace neonqr::detail {

struct EqualizedGrid {
    int dim = 0;
    std::vector<float> soft_scores;  // dim * dim: > 0 means dark (1), < 0 means light (0)
    float func_accuracy = 0.0f;      // Fraction of known functional modules classified accurately
    float func_snr = 0.0f;           // Estimated SNR (mean margin / residual std) on known functional modules
};

// Sample raw continuous grayscale values on the D x D module grid with 2-module padding on each side
// (total (D+4) x (D+4)) so 3x3 and 5x5 equalizers can safely index border modules + quiet zone.
// Optionally subtracts smooth local background estimate to handle shadows / uneven lighting.
void sample_padded_module_grid(const uint8_t* gray, int w, int h,
                               const Homography& H, int version, bool local_illumination_norm,
                               std::vector<float>& padded_grid,
                               const ResidualField* rf = nullptr,
                               bool fast_single_sample = false);

// Fast direct (no deconvolution) soft-grid extraction from padded grid using known functional polarity
// (estimates black/white levels locally across 4 quadrants to handle uneven lighting).
EqualizedGrid extract_fast_soft_grid(const std::vector<float>& padded_grid,
                                     int version, bool inverted);

// Ridge-MMSE 2D Blur / ISI Deconvolution Equalizer:
// Trains a (patch_side x patch_side + bias) linear equalizer directly on the 200+ known functional
// modules (3 finders + separators + timing + alignment + quiet zone border) via Cholesky LDLT/LLT.
// Simultaneously cancels Gaussian defocus blur, directional motion blur (any angle!),
// slight subpixel misalignment, contrast scaling, and polarity inversion!
//   patch_side: 3 (10 params, ~12 us) or 5 (26 params, ~55 us)
EqualizedGrid equalize_ridge_mmse(const std::vector<float>& padded_grid,
                                  int version, int patch_side, double ridge_lambda);

// Oversampled 2x half-module Ridge-MMSE Equalizer (5x5 taps at 0.5-module stride = 2.5x2.5 module window).
// Especially lethal for sub-pixel shifted tiny QR codes and heavy Gaussian/motion blur!
EqualizedGrid equalize_ridge_mmse_halfmod(const uint8_t* gray, int w, int h,
                                          const Homography& H, int version,
                                          bool local_illumination_norm, double ridge_lambda);

// Forward 5x5 Anisotropic PSF + Box-Constrained FISTA + Binary MAP ICM Deconvolution:
// Exploits the known binary alphabet M in {-1, +1} and pinned functional modules to decode
// extreme directional motion blur (up to 3.5 modules smear!) with near-zero bit errors.
EqualizedGrid deconvolve_binary_map_5x5(const std::vector<float>& padded_grid,
                                        int version, bool inverted);

// 2x-Oversampled erf-Gaussian PSF + FISTA + 1-bit & 2-bit Pair-Swap Binary MAP ICM Deconvolution:
// Uses 4x overdetermined continuous image measurements (0.5-module spacing) to break through
// extreme optical defocus blur (sigma = 0.85 - 1.10+ modules where linear filters hit null-space).
EqualizedGrid deconvolve_oversampled_gaussian_map(const uint8_t* gray, int w, int h,
                                                  const Homography& H, int version, bool inverted);

}  // namespace neonqr::detail
