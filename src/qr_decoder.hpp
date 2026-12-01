#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "equalizer.hpp"
#include "geometry.hpp"
#include "neonqr/neonqr.hpp"

namespace neonqr::detail {

struct FormatHypothesis {
    int data5 = 0;
    EcLevel ec_level = EcLevel::L;
    int mask = 0;
    float score = 0.0f;  // Soft correlation score (higher = stronger match)
    int hard_hamming = 30;
};

// Optional cross-frame cache for multi-block RS stitching (used by MultiFrameScanner).
struct PartialRsBlockCache {
    int version = 0;
    int format_data5 = -1;
    std::vector<bool> block_valid;
    std::vector<std::vector<uint8_t>> block_data;
    int frames_contributed = 0;

    void reset(int ver, int fmt5, int num_blocks) {
        version = ver;
        format_data5 = fmt5;
        block_valid.assign(static_cast<size_t>(num_blocks), false);
        block_data.assign(static_cast<size_t>(num_blocks), {});
        frames_contributed = 0;
    }
};

// Soft ML decoding of both redundant 15-bit format info copies -> top-K hypotheses sorted by score.
std::vector<FormatHypothesis> decode_format_soft(const EqualizedGrid& eg, int top_k = 3);

// Soft ML decoding of both redundant 18-bit version info copies (for V >= 7).
// Returns version in [7, 40] or 0 if not confident.
int decode_version_soft(const EqualizedGrid& eg, int hint_version);

// Decode a QR code from an EqualizedGrid (soft module scores).
// Supports hard RS, GMD+Chase soft RS, and optional PartialRsBlockCache for multi-frame assembly.
bool decode_from_soft_grid(const EqualizedGrid& eg, int version,
                           const Homography& H, float module_size_px,
                           bool enable_soft_rs, bool enable_chase,
                           const std::string& stage_name,
                           QrResult& out_result,
                           PartialRsBlockCache* block_cache = nullptr);

// Full decode pipeline for a single FinderTriplet against a grayscale image:
//   1. Fast initial homography + fast planar-threshold sampling + hard RS (early exit!).
//   2. Photometric Gauss-Newton homography refinement (locks subpixel grid!).
//   3. Ridge-MMSE 3x3 / 5x5 / half-module deconvolution equalizers (with & without illumination norm).
//   4. GMD + Chase-II soft-decision RS decoding.
// Optionally outputs the best refined Homography, version, and EqualizedGrid for multi-frame LLR fusion!
struct TripletDecodeTrace {
    bool decoded = false;
    bool has_refined_grid = false;
    int best_version = 0;
    Homography best_H{};
    EqualizedGrid best_grid{};
    float best_quality = 0.0f;
};

enum class TripletStageMode {
    All = 0,
    FastOnly = 1,
    HeavyOnly = 2,
};

bool decode_triplet(const uint8_t* gray, int w, int h,
                    const FinderTriplet& triplet, const ScanOptions& options,
                    QrResult& out_result,
                    TripletDecodeTrace* trace_out = nullptr,
                    PartialRsBlockCache* block_cache = nullptr,
                    TripletStageMode stage_mode = TripletStageMode::All);

}  // namespace neonqr::detail
