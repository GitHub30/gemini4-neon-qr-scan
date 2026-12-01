#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "finder_detector.hpp"
#include "neonqr/neonqr.hpp"

namespace neonqr::detail {

// 3x3 Projective Homography mapping QR module coords (u, v) -> image coords (x, y):
//   x = (h[0]*u + h[1]*v + h[2]) / (h[6]*u + h[7]*v + 1)
//   y = (h[3]*u + h[4]*v + h[5]) / (h[6]*u + h[7]*v + 1)
struct Homography {
    double h[8] = {1, 0, 0, 0, 1, 0, 0, 0};

    inline Point2f apply(double u, double v) const noexcept {
        double w = h[6] * u + h[7] * v + 1.0;
        if (std::fabs(w) < 1e-12) w = (w >= 0.0) ? 1e-12 : -1e-12;
        double inv_w = 1.0 / w;
        return {static_cast<float>((h[0] * u + h[1] * v + h[2]) * inv_w),
                static_cast<float>((h[3] * u + h[4] * v + h[5]) * inv_w)};
    }
};

struct FinderTriplet {
    FinderCandidate tl;
    FinderCandidate tr;
    FinderCandidate bl;
    float est_module_size = 0.0f;
    int est_version = 1;
    int alt_version = 0;  // Secondary version estimate (e.g., unrotated vs rotation-corrected)
    float score = 0.0f;
    bool inverted = false;
};

// Solve exact 4-point homography mapping src[i] (module coords) -> dst[i] (image coords).
bool solve_homography_4pt(const Point2f src[4], const Point2f dst[4], Homography& out) noexcept;

// Solve least-squares homography from N >= 4 point pairs (module -> image).
bool solve_homography_ls(const std::vector<Point2f>& src, const std::vector<Point2f>& dst,
                         Homography& out) noexcept;

// Match finder candidates into geometrically plausible (TL, TR, BL) triplets.
std::vector<FinderTriplet> find_finder_triplets(const std::vector<FinderCandidate>& finders,
                                                int img_w, int img_h, int max_triplets = 24);

// Locate a 5x5 alignment pattern in grayscale around predicted image position (px, py)
// sampling along the QR code's own rotated/skewed local module basis (ux, uy) and (vx, vy).
bool find_alignment_pattern(const uint8_t* gray, int w, int h,
                            float px, float py, float ux, float uy, float vx, float vy,
                            bool inverted, float search_radius_px, Point2f& out_pos) noexcept;

// Build initial homography for a triplet and candidate QR version (locating alignment patterns if V >= 2).
bool estimate_initial_homography(const uint8_t* gray, int w, int h,
                                 const FinderTriplet& triplet, int version,
                                 Homography& out_H) noexcept;

// Refine 8-DOF homography directly against grayscale intensities of all known functional patterns
// (3 finders + separators + timing patterns + alignment patterns + dark module) via damped Gauss-Newton.
// Returns normalized correlation score in [-1, 1] (higher = sharper lock).
float refine_homography_photometric(const uint8_t* gray, int w, int h,
                                    int version, bool inverted, Homography& H,
                                    int max_iters = 6) noexcept;

}  // namespace neonqr::detail
