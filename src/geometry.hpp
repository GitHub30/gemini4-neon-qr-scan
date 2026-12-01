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

// Non-planar surface displacement field (handles cylindrical / curved QR surfaces):
// - V7-V40: bilinear interpolation over detected alignment-pattern residual grid
// - V1-V6: smooth quadratic cylindrical/spherical surface bow fitted to functional patterns
struct ResidualField {
    std::vector<double> nodes;
    std::vector<Point2f> residuals;
    bool has_bow = false;
    double dim = 21.0;
    Point2f bow_u{0.0f, 0.0f};
    Point2f bow_v{0.0f, 0.0f};
    Point2f bow_uv{0.0f, 0.0f};

    inline bool empty() const noexcept { return nodes.empty() && !has_bow; }

    inline Point2f at(double u, double v) const noexcept {
        if (!nodes.empty()) {
            const int n = static_cast<int>(nodes.size());
            auto locate = [&](double x, int& idx, double& frac) {
                if (x <= nodes[0]) {
                    idx = 0;
                    frac = 0.0;
                    return;
                }
                if (x >= nodes[static_cast<size_t>(n - 1)]) {
                    idx = n - 2;
                    frac = 1.0;
                    return;
                }
                idx = 0;
                while (idx < n - 2 && x > nodes[static_cast<size_t>(idx + 1)]) ++idx;
                frac = (x - nodes[static_cast<size_t>(idx)]) /
                       (nodes[static_cast<size_t>(idx + 1)] - nodes[static_cast<size_t>(idx)]);
            };
            int i = 0, j = 0;
            double fu = 0.0, fv = 0.0;
            locate(u, i, fu);
            locate(v, j, fv);
            const Point2f& r00 = residuals[static_cast<size_t>(j) * n + i];
            const Point2f& r10 = residuals[static_cast<size_t>(j) * n + i + 1];
            const Point2f& r01 = residuals[static_cast<size_t>(j + 1) * n + i];
            const Point2f& r11 = residuals[static_cast<size_t>(j + 1) * n + i + 1];
            double w00 = (1.0 - fu) * (1.0 - fv);
            double w10 = fu * (1.0 - fv);
            double w01 = (1.0 - fu) * fv;
            double w11 = fu * fv;
            return {static_cast<float>(w00 * r00.x + w10 * r10.x + w01 * r01.x + w11 * r11.x),
                    static_cast<float>(w00 * r00.y + w10 * r10.y + w01 * r01.y + w11 * r11.y)};
        }
        if (has_bow) {
            double un = u / dim;
            double vn = v / dim;
            double bu = 4.0 * un * (1.0 - un);
            double bv = 4.0 * vn * (1.0 - vn);
            double buv = bu * bv;
            return {static_cast<float>(bu * bow_u.x + bv * bow_v.x + buv * bow_uv.x),
                    static_cast<float>(bu * bow_u.y + bv * bow_v.y + buv * bow_uv.y)};
        }
        return {0.0f, 0.0f};
    }
};

struct FinderTriplet {
    FinderCandidate tl;
    FinderCandidate tr;
    FinderCandidate bl;
    int idx_tl = -1;
    int idx_tr = -1;
    int idx_bl = -1;
    float est_module_size = 0.0f;
    int est_version = 1;
    int alt_version = 0;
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

// Ultra-fast 3-finder affine homography (0.2 us, no image probing).
bool estimate_affine_homography(const FinderTriplet& triplet, int version,
                                Homography& out_H) noexcept;

// Ultra-fast (~3 us) contrast check on the 3 finder patterns to reject bogus texture triplets early.
float quick_triplet_finder_contrast(const uint8_t* gray, int w, int h,
                                    const Homography& H, int version, bool inverted) noexcept;

// Locate a 5x5 alignment pattern in grayscale around predicted image position (px, py)
// sampling along the QR code's own rotated/skewed local module basis (ux, uy) and (vx, vy).
bool find_alignment_pattern(const uint8_t* gray, int w, int h,
                            float px, float py, float ux, float uy, float vx, float vy,
                            bool inverted, float search_radius_px, Point2f& out_pos) noexcept;

// Build initial homography for a triplet and candidate QR version.
// When fast_only=true, tries only a tiny local alignment probe (+/-2.2m) around affine prediction.
bool estimate_initial_homography(const uint8_t* gray, int w, int h,
                                 const FinderTriplet& triplet, int version,
                                 Homography& out_H, bool fast_only = false) noexcept;

// Refine 8-DOF homography directly against grayscale intensities of all known functional patterns
// (3 finders + separators + timing patterns + alignment patterns + dark module) via damped Gauss-Newton.
// Returns normalized correlation score in [-1, 1] (higher = sharper lock).
float refine_homography_photometric(const uint8_t* gray, int w, int h,
                                    int version, bool inverted, Homography& H,
                                    int max_iters = 6, bool finders_only = false) noexcept;

// Fit curved/non-planar surface displacement field (alignment-grid residuals for V>=7,
// quadratic cylindrical bow warp for V1-V6). Returns true if a meaningful warp was found.
bool fit_curved_residual_field(const uint8_t* gray, int w, int h,
                               int version, bool inverted, Homography& H,
                               ResidualField& rf_out) noexcept;

}  // namespace neonqr::detail
