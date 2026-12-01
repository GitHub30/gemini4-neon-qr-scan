#include "geometry.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "qr_tables.hpp"

namespace neonqr::detail {

namespace {

// Solve N x N linear system A * x = b using Gaussian elimination with partial pivoting.
bool solve_linear_system(double* A, double* b, int n, double* x) noexcept {
    for (int col = 0; col < n; ++col) {
        int pivot = col;
        double max_val = std::fabs(A[col * n + col]);
        for (int row = col + 1; row < n; ++row) {
            double v = std::fabs(A[row * n + col]);
            if (v > max_val) {
                max_val = v;
                pivot = row;
            }
        }
        if (max_val < 1e-12) return false;
        if (pivot != col) {
            for (int j = col; j < n; ++j) {
                std::swap(A[col * n + j], A[pivot * n + j]);
            }
            std::swap(b[col], b[pivot]);
        }
        double inv_diag = 1.0 / A[col * n + col];
        for (int row = col + 1; row < n; ++row) {
            double factor = A[row * n + col] * inv_diag;
            if (factor == 0.0) continue;
            for (int j = col + 1; j < n; ++j) {
                A[row * n + j] -= factor * A[col * n + j];
            }
            b[row] -= factor * b[col];
        }
    }
    for (int row = n - 1; row >= 0; --row) {
        double sum = b[row];
        for (int j = row + 1; j < n; ++j) {
            sum -= A[row * n + j] * x[j];
        }
        x[row] = sum / A[row * n + row];
    }
    return true;
}

inline float dist2f(float x1, float y1, float x2, float y2) noexcept {
    float dx = x1 - x2;
    float dy = y1 - y2;
    return std::sqrt(dx * dx + dy * dy);
}

// Evaluate 5x5 alignment pattern ring contrast at (cx, cy) along QR's rotated/skewed basis (ux, uy), (vx, vy):
// Center (0,0) = dark, 3x3 ring (+/-u, +/-v) = light, 5x5 outer ring (+/-2u, +/-2v) = dark.
inline float eval_alignment_score(const uint8_t* gray, int w, int h,
                                  float cx, float cy, float ux, float uy, float vx, float vy,
                                  bool inverted) noexcept {
    float max_r = 2.2f * std::max(std::hypot(ux, uy), std::hypot(vx, vy));
    if (cx < max_r || cx > w - 1 - max_r || cy < max_r || cy > h - 1 - max_r) {
        return -1e9f;
    }
    float c0 = sample_gray_bilinear(gray, w, h, cx, cy);
    float w_ring = 0.25f * (sample_gray_bilinear(gray, w, h, cx + ux, cy + uy) +
                            sample_gray_bilinear(gray, w, h, cx - ux, cy - uy) +
                            sample_gray_bilinear(gray, w, h, cx + vx, cy + vy) +
                            sample_gray_bilinear(gray, w, h, cx - vx, cy - vy));
    float d_ring = 0.25f * (sample_gray_bilinear(gray, w, h, cx + 2.0f * ux, cy + 2.0f * uy) +
                            sample_gray_bilinear(gray, w, h, cx - 2.0f * ux, cy - 2.0f * uy) +
                            sample_gray_bilinear(gray, w, h, cx + 2.0f * vx, cy + 2.0f * vy) +
                            sample_gray_bilinear(gray, w, h, cx - 2.0f * vx, cy - 2.0f * vy));
    float sign = inverted ? -1.0f : 1.0f;
    float c_in = sign * (w_ring - c0);
    float c_out = sign * (w_ring - d_ring);
    if (c_in < 2.0f || c_out < 2.0f) return std::min(c_in, c_out);
    return std::min(c_in, c_out) + 0.35f * (c_in + c_out);
}

}  // namespace

bool solve_homography_4pt(const Point2f src[4], const Point2f dst[4], Homography& out) noexcept {
    double A[64]{};
    double b[8]{};
    for (int i = 0; i < 4; ++i) {
        double u = src[i].x;
        double v = src[i].y;
        double x = dst[i].x;
        double y = dst[i].y;

        int r0 = 2 * i;
        A[r0 * 8 + 0] = u;
        A[r0 * 8 + 1] = v;
        A[r0 * 8 + 2] = 1.0;
        A[r0 * 8 + 6] = -u * x;
        A[r0 * 8 + 7] = -v * x;
        b[r0] = x;

        int r1 = 2 * i + 1;
        A[r1 * 8 + 3] = u;
        A[r1 * 8 + 4] = v;
        A[r1 * 8 + 5] = 1.0;
        A[r1 * 8 + 6] = -u * y;
        A[r1 * 8 + 7] = -v * y;
        b[r1] = y;
    }
    return solve_linear_system(A, b, 8, out.h);
}

bool solve_homography_ls(const std::vector<Point2f>& src, const std::vector<Point2f>& dst,
                         Homography& out) noexcept {
    if (src.size() < 4 || src.size() != dst.size()) return false;
    if (src.size() == 4) {
        return solve_homography_4pt(src.data(), dst.data(), out);
    }

    double AtA[64]{};
    double Atb[8]{};
    for (size_t i = 0; i < src.size(); ++i) {
        double u = src[i].x;
        double v = src[i].y;
        double x = dst[i].x;
        double y = dst[i].y;

        double row0[8] = {u, v, 1.0, 0, 0, 0, -u * x, -v * x};
        double row1[8] = {0, 0, 0, u, v, 1.0, -u * y, -v * y};
        for (int r = 0; r < 8; ++r) {
            Atb[r] += row0[r] * x + row1[r] * y;
            for (int c = 0; c < 8; ++c) {
                AtA[r * 8 + c] += row0[r] * row0[c] + row1[r] * row1[c];
            }
        }
    }
    return solve_linear_system(AtA, Atb, 8, out.h);
}

std::vector<FinderTriplet> find_finder_triplets(const std::vector<FinderCandidate>& finders,
                                                int img_w, int img_h, int max_triplets) {
    std::vector<FinderTriplet> triplets;
    size_t n = std::min<size_t>(finders.size(), 48);
    if (n > 24) {
        // Keep all strong finders (supports up to 16 simultaneous QRs!), cap weak texture specks at 24
        size_t strong_end = 24;
        while (strong_end < n && finders[strong_end].score >= 18.0f) ++strong_end;
        n = strong_end;
    }
    if (n < 3) return triplets;

    for (size_t i = 0; i < n; ++i) {
        for (size_t j = i + 1; j < n; ++j) {
            if (finders[i].inverted != finders[j].inverted) continue;
            float mij_ratio = std::max(finders[i].module_size, finders[j].module_size) /
                              std::max(0.5f, std::min(finders[i].module_size, finders[j].module_size));
            if (mij_ratio > 2.9f) continue;

            for (size_t k = j + 1; k < n; ++k) {
                if (finders[i].inverted != finders[k].inverted) continue;
                float m_min = std::min({finders[i].module_size, finders[j].module_size, finders[k].module_size});
                float m_max = std::max({finders[i].module_size, finders[j].module_size, finders[k].module_size});
                if (m_max / std::max(0.5f, m_min) > 2.9f) continue;

                const FinderCandidate* pts[3] = {&finders[i], &finders[j], &finders[k]};
                const int ids[3] = {static_cast<int>(i), static_cast<int>(j), static_cast<int>(k)};
                float d01 = dist2f(pts[0]->x, pts[0]->y, pts[1]->x, pts[1]->y);
                float d12 = dist2f(pts[1]->x, pts[1]->y, pts[2]->x, pts[2]->y);
                float d20 = dist2f(pts[2]->x, pts[2]->y, pts[0]->x, pts[0]->y);

                int tl_idx = 0, a_idx = 1, b_idx = 2;
                float hyp = d12, leg1 = d01, leg2 = d20;
                if (d20 >= d12 && d20 >= d01) {
                    tl_idx = 1; a_idx = 0; b_idx = 2;
                    hyp = d20; leg1 = d01; leg2 = d12;
                } else if (d01 >= d12 && d01 >= d20) {
                    tl_idx = 2; a_idx = 0; b_idx = 1;
                    hyp = d01; leg1 = d20; leg2 = d12;
                }

                float m_avg = (pts[0]->module_size + pts[1]->module_size + pts[2]->module_size) / 3.0f;
                if (leg1 < 8.5f * m_avg || leg2 < 8.5f * m_avg) continue;
                if (leg1 > 225.0f * m_avg || leg2 > 225.0f * m_avg) continue;

                float leg_ratio = std::max(leg1, leg2) / std::max(1e-3f, std::min(leg1, leg2));
                if (leg_ratio > 2.6f) continue;

                float cos_t = (leg1 * leg1 + leg2 * leg2 - hyp * hyp) / (2.0f * leg1 * leg2);
                if (std::fabs(cos_t) > 0.74f) continue;

                const FinderCandidate* tl = pts[tl_idx];
                const FinderCandidate* pa = pts[a_idx];
                const FinderCandidate* pb = pts[b_idx];
                float cross = (pa->x - tl->x) * (pb->y - tl->y) - (pa->y - tl->y) * (pb->x - tl->x);
                const bool pa_is_tr = (cross > 0.0f);
                const FinderCandidate* tr = pa_is_tr ? pa : pb;
                const FinderCandidate* bl = pa_is_tr ? pb : pa;
                const int id_tl = ids[tl_idx];
                const int id_tr = pa_is_tr ? ids[a_idx] : ids[b_idx];
                const int id_bl = pa_is_tr ? ids[b_idx] : ids[a_idx];

                float br_x = tr->x + bl->x - tl->x;
                float br_y = tr->y + bl->y - tl->y;
                float margin = 6.0f * m_avg;
                if (br_x < -margin || br_x > img_w + margin || br_y < -margin || br_y > img_h + margin) {
                    continue;
                }

                float theta = std::atan2(tr->y - tl->y, tr->x - tl->x);
                float rot_factor = std::max(std::fabs(std::cos(theta)), std::fabs(std::sin(theta)));
                float m_rot = m_avg * rot_factor;

                float avg_leg = 0.5f * (leg1 + leg2);
                float est_dim_rot = avg_leg / std::max(0.5f, m_rot) + 7.0f;
                float est_dim_raw = avg_leg / std::max(0.5f, m_avg) + 7.0f;
                if (est_dim_rot > 195.0f && est_dim_raw > 195.0f) continue;
                int ver_rot = std::clamp(static_cast<int>(std::lround((est_dim_rot - 17.0f) / 4.0f)), 1, 40);
                int ver_raw = std::clamp(static_cast<int>(std::lround((est_dim_raw - 17.0f) / 4.0f)), 1, 40);
                int ver_alt = (ver_raw != ver_rot) ? ver_raw : 0;

                // Under perspective foreshortening, exact projective module count along a leg is L / sqrt(m0 * m1)!
                if (m_max / std::max(0.5f, m_min) > 1.15f) {
                    float d_tr = dist2f(tl->x, tl->y, tr->x, tr->y);
                    float d_bl = dist2f(tl->x, tl->y, bl->x, bl->y);
                    float m_tr_gm = std::sqrt(std::max(0.25f, tl->module_size * tr->module_size)) * rot_factor;
                    float m_bl_gm = std::sqrt(std::max(0.25f, tl->module_size * bl->module_size)) * rot_factor;
                    float est_dim_gm = 0.5f * (d_tr / std::max(0.5f, m_tr_gm) + d_bl / std::max(0.5f, m_bl_gm)) + 7.0f;
                    int ver_gm = std::clamp(static_cast<int>(std::lround((est_dim_gm - 17.0f) / 4.0f)), 1, 40);
                    if (ver_gm != ver_rot) ver_alt = ver_gm;
                }

                // Prefer geometrically tight, compact triplets (stops cross-QR triplets in multi-QR grids!)
                float dim_pen = (n >= 6) ? (1.0f / (1.0f + 0.018f * std::max(0.0f, est_dim_rot - 33.0f))) : 1.0f;
                float geom_pen = dim_pen / (1.0f + 3.2f * std::fabs(cos_t) +
                                            2.0f * (leg_ratio - 1.0f) +
                                            1.5f * (m_max / std::max(0.5f, m_min) - 1.0f));
                float finder_strength = (tl->score + tr->score + bl->score) *
                                        (1.0f + 0.08f * std::min(tl->count + tr->count + bl->count, 24));

                FinderTriplet ft{};
                ft.tl = *tl;
                ft.tr = *tr;
                ft.bl = *bl;
                ft.idx_tl = id_tl;
                ft.idx_tr = id_tr;
                ft.idx_bl = id_bl;
                ft.est_module_size = m_rot;
                ft.est_version = ver_rot;
                ft.alt_version = ver_alt;
                ft.score = finder_strength * geom_pen;
                ft.inverted = tl->inverted;
                triplets.push_back(ft);
            }
        }
    }

    std::sort(triplets.begin(), triplets.end(),
              [](const FinderTriplet& a, const FinderTriplet& b) { return a.score > b.score; });
    if (static_cast<int>(triplets.size()) > max_triplets) {
        triplets.resize(static_cast<size_t>(max_triplets));
    }
    return triplets;
}

bool estimate_affine_homography(const FinderTriplet& triplet, int version,
                                Homography& out_H) noexcept {
    if (version < 1 || version > 40) return false;
    const float d = static_cast<float>(qr_dimension(version));
    Point2f src4[4] = {
        {3.5f, 3.5f},
        {d - 3.5f, 3.5f},
        {3.5f, d - 3.5f},
        {d - 3.5f, d - 3.5f},
    };
    Point2f dst4[4] = {
        {triplet.tl.x, triplet.tl.y},
        {triplet.tr.x, triplet.tr.y},
        {triplet.bl.x, triplet.bl.y},
        {triplet.tr.x + triplet.bl.x - triplet.tl.x,
         triplet.tr.y + triplet.bl.y - triplet.tl.y},
    };
    return solve_homography_4pt(src4, dst4, out_H);
}

float quick_triplet_finder_contrast(const uint8_t* gray, int w, int h,
                                    const Homography& H, int version, bool inverted) noexcept {
    const double d = static_cast<double>(qr_dimension(version));
    const double centers[3][2] = {{3.5, 3.5}, {d - 3.5, 3.5}, {3.5, d - 3.5}};
    const float sign = inverted ? -1.0f : 1.0f;
    float min_c = 1e9f;
    for (int f = 0; f < 3; ++f) {
        double u = centers[f][0], v = centers[f][1];
        Point2f pc = H.apply(u, v);
        if (pc.x < 1.0f || pc.x > w - 2.0f || pc.y < 1.0f || pc.y > h - 2.0f) return -1e9f;
        float core = sample_gray_bilinear(gray, w, h, pc.x, pc.y);
        Point2f w0 = H.apply(u + 2.0, v), w1 = H.apply(u - 2.0, v);
        Point2f w2 = H.apply(u, v + 2.0), w3 = H.apply(u, v - 2.0);
        float wring = 0.25f * (sample_gray_bilinear(gray, w, h, w0.x, w0.y) +
                               sample_gray_bilinear(gray, w, h, w1.x, w1.y) +
                               sample_gray_bilinear(gray, w, h, w2.x, w2.y) +
                               sample_gray_bilinear(gray, w, h, w3.x, w3.y));
        Point2f o0 = H.apply(u + 3.0, v), o1 = H.apply(u - 3.0, v);
        Point2f o2 = H.apply(u, v + 3.0), o3 = H.apply(u, v - 3.0);
        float oring = 0.25f * (sample_gray_bilinear(gray, w, h, o0.x, o0.y) +
                               sample_gray_bilinear(gray, w, h, o1.x, o1.y) +
                               sample_gray_bilinear(gray, w, h, o2.x, o2.y) +
                               sample_gray_bilinear(gray, w, h, o3.x, o3.y));
        float c_in = sign * (wring - core);
        float c_out = sign * (wring - oring);
        // Under heavy defocus blur, outer ring fades into quiet zone while c_in remains positive
        float c = std::max(std::min(c_in, c_out), 0.45f * c_in);
        if (c < min_c) min_c = c;
    }
    return min_c;
}

bool find_alignment_pattern(const uint8_t* gray, int w, int h,
                            float px, float py, float ux, float uy, float vx, float vy,
                            bool inverted, float search_radius_px, Point2f& out_pos) noexcept {
    float mod_px = 0.5f * (std::hypot(ux, uy) + std::hypot(vx, vy));
    float base_step = std::max(0.6f, std::min(1.6f, mod_px * 0.45f));
    float step = std::max(base_step, search_radius_px / 10.0f);
    float best_score = 4.0f;
    float best_x = px;
    float best_y = py;
    bool found = false;

    for (float dy = -search_radius_px; dy <= search_radius_px + 1e-3f; dy += step) {
        float y = py + dy;
        if (y < 2.2f * mod_px || y > h - 1 - 2.2f * mod_px) continue;
        for (float dx = -search_radius_px; dx <= search_radius_px + 1e-3f; dx += step) {
            float x = px + dx;
            if (x < 2.2f * mod_px || x > w - 1 - 2.2f * mod_px) continue;
            float s = eval_alignment_score(gray, w, h, x, y, ux, uy, vx, vy, inverted);
            float dist_frac = std::sqrt(dx * dx + dy * dy) / std::max(1.0f, search_radius_px);
            float adj = s * (1.0f - 0.10f * dist_frac);
            if (adj > best_score) {
                best_score = adj;
                best_x = x;
                best_y = y;
                found = true;
            }
        }
    }
    if (!found) return false;

    float fine_step = step * 0.35f;
    float raw_best = eval_alignment_score(gray, w, h, best_x, best_y, ux, uy, vx, vy, inverted);
    float fx_best = best_x, fy_best = best_y;
    for (int iy = -2; iy <= 2; ++iy) {
        for (int ix = -2; ix <= 2; ++ix) {
            float tx = best_x + ix * fine_step;
            float ty = best_y + iy * fine_step;
            float s = eval_alignment_score(gray, w, h, tx, ty, ux, uy, vx, vy, inverted);
            if (s > raw_best) {
                raw_best = s;
                fx_best = tx;
                fy_best = ty;
            }
        }
    }

    out_pos = {fx_best, fy_best};
    return raw_best > 4.0f;
}

bool estimate_initial_homography(const uint8_t* gray, int w, int h,
                                 const FinderTriplet& triplet, int version,
                                 Homography& out_H, bool fast_only) noexcept {
    if (version < 1 || version > 40) return false;
    const float d = static_cast<float>(qr_dimension(version));
    const float span = d - 7.0f;

    const float ux = (triplet.tr.x - triplet.tl.x) / span;
    const float uy = (triplet.tr.y - triplet.tl.y) / span;
    const float vx = (triplet.bl.x - triplet.tl.x) / span;
    const float vy = (triplet.bl.y - triplet.tl.y) / span;

    const Point2f src4[4] = {
        {3.5f, 3.5f},
        {d - 3.5f, 3.5f},
        {3.5f, d - 3.5f},
        {d - 3.5f, d - 3.5f},
    };
    const Point2f br_affine = {
        triplet.tr.x + triplet.bl.x - triplet.tl.x,
        triplet.tr.y + triplet.bl.y - triplet.tl.y,
    };
    Point2f dst4[4] = {
        {triplet.tl.x, triplet.tl.y},
        {triplet.tr.x, triplet.tr.y},
        {triplet.bl.x, triplet.bl.y},
        br_affine,
    };

    Homography H_affine{};
    if (!solve_homography_4pt(src4, dst4, H_affine)) {
        return false;
    }
    out_H = H_affine;

    // Fast timing-only scorer (no noisy single-pixel alignment bonus when unaligned!)
    auto quick_timing_only = [&](const Homography& cand) -> float {
        const float sign = triplet.inverted ? 1.0f : -1.0f;
        float sc = 0.0f;
        const int di = static_cast<int>(d);
        const int step_t = (di > 65) ? 2 : 1;
        for (int i = 8; i < di - 8; i += step_t) {
            const float t = ((i & 1) == 0) ? 1.0f : -1.0f;
            Point2f p1 = cand.apply(i + 0.5, 6.5);
            Point2f p2 = cand.apply(6.5, i + 0.5);
            sc += sign * t * (sample_gray_bilinear(gray, w, h, p1.x, p1.y) +
                              sample_gray_bilinear(gray, w, h, p2.x, p2.y));
        }
        return sc;
    };

    auto quick_timing_score = [&](const Homography& cand) -> float {
        float sc = quick_timing_only(cand);
        if (version >= 2) {
            const float sign = triplet.inverted ? 1.0f : -1.0f;
            Point2f ac = cand.apply(d - 6.5, d - 6.5);
            float c0 = sample_gray_bilinear(gray, w, h, ac.x, ac.y);
            Point2f a1 = cand.apply(d - 5.5, d - 6.5);
            Point2f a2 = cand.apply(d - 7.5, d - 6.5);
            Point2f a3 = cand.apply(d - 6.5, d - 5.5);
            Point2f a4 = cand.apply(d - 6.5, d - 7.5);
            float wr = 0.25f * (sample_gray_bilinear(gray, w, h, a1.x, a1.y) +
                                sample_gray_bilinear(gray, w, h, a2.x, a2.y) +
                                sample_gray_bilinear(gray, w, h, a3.x, a3.y) +
                                sample_gray_bilinear(gray, w, h, a4.x, a4.y));
            sc += 4.0f * sign * (c0 - wr);
        }
        return sc;
    };

    // Exact projective seed from the 3 finder module sizes: w_i = 1 / m_i => P_BR = (w_TR*TR + w_BL*BL - w_TL*TL) / w_BR!
    bool has_proj = false;
    bool strong_persp = false;
    Homography H_proj = H_affine;
    Point2f br_proj = br_affine;
    {
        const float m_tl = std::max(0.8f, triplet.tl.module_size);
        const float m_tr = std::max(0.8f, triplet.tr.module_size);
        const float m_bl = std::max(0.8f, triplet.bl.module_size);
        const float m_min = std::min({m_tl, m_tr, m_bl});
        const float m_max = std::max({m_tl, m_tr, m_bl});
        if (m_max > 1.12f * m_min) {
            strong_persp = (m_max > 1.18f * m_min);
            const float w_tl = 1.0f / m_tl;
            const float w_tr = 1.0f / m_tr;
            const float w_bl = 1.0f / m_bl;
            const float w_br = w_tr + w_bl - w_tl;
            const float w_min = std::min({w_tl, w_tr, w_bl});
            if (w_br > 0.22f * w_min && w_br < 4.5f * std::max({w_tl, w_tr, w_bl})) {
                br_proj = {
                    (w_tr * triplet.tr.x + w_bl * triplet.bl.x - w_tl * triplet.tl.x) / w_br,
                    (w_tr * triplet.tr.y + w_bl * triplet.bl.y - w_tl * triplet.tl.y) / w_br,
                };
                Point2f dst_p[4] = {dst4[0], dst4[1], dst4[2], br_proj};
                if (solve_homography_4pt(src4, dst_p, H_proj)) {
                    has_proj = true;
                }
            }
        }
    }

    float best_sc = quick_timing_score(out_H);
    bool picked_proj = false;
    if (has_proj) {
        float t_aff = quick_timing_only(H_affine);
        float t_prj = quick_timing_only(H_proj);
        float p_sc = quick_timing_score(H_proj);
        if (t_prj > t_aff + 35.0f && p_sc > best_sc + 20.0f) {
            out_H = H_proj;
            best_sc = p_sc;
            picked_proj = true;
        }
    }

    auto try_set_align = [&](const Point2f& align_img) -> bool {
        Point2f src_a[4] = {src4[0], src4[1], src4[2], {d - 6.5f, d - 6.5f}};
        Point2f dst_a[4] = {dst4[0], dst4[1], dst4[2], align_img};
        Homography H_align{};
        if (!solve_homography_4pt(src_a, dst_a, H_align)) return false;
        float sc = quick_timing_score(H_align);
        if (sc >= best_sc - 12.0f) {
            out_H = H_align;
            best_sc = sc;
            return true;
        }
        return false;
    };

    auto probe_align_from_H = [&](const Homography& H_seed, float rad_mod) -> bool {
        Point2f p_al = H_seed.apply(d - 6.5, d - 6.5);
        Point2f p_u = H_seed.apply(d - 5.5, d - 6.5);
        Point2f p_v = H_seed.apply(d - 6.5, d - 5.5);
        float mod_al = 0.5f * (std::hypot(p_u.x - p_al.x, p_u.y - p_al.y) +
                               std::hypot(p_v.x - p_al.x, p_v.y - p_al.y));
        if (mod_al < 0.65f || mod_al > 90.0f) return false;
        Point2f align_img{};
        if (find_alignment_pattern(gray, w, h, p_al.x, p_al.y,
                                   p_u.x - p_al.x, p_u.y - p_al.y,
                                   p_v.x - p_al.x, p_v.y - p_al.y,
                                   triplet.inverted, rad_mod * mod_al, align_img)) {
            return try_set_align(align_img);
        }
        return false;
    };

    if (version >= 2) {
        // Step 1: Ultra-fast local alignment probe around best H (and alternate affine/proj seed if distinct!)
        bool align_ok = probe_align_from_H(out_H, 2.6f);
        if (!align_ok && has_proj) {
            Point2f pa = H_affine.apply(d - 6.5, d - 6.5);
            Point2f pp = H_proj.apply(d - 6.5, d - 6.5);
            if (dist2f(pa.x, pa.y, pp.x, pp.y) > 1.8f * triplet.est_module_size) {
                align_ok = probe_align_from_H(picked_proj ? H_affine : H_proj, 3.2f);
            }
        }

        if (fast_only) {
            return true;
        }

        // Step 2: Perspective-guided search (ONLY when timing contrast indicates a sharp, non-blurred QR!)
        if (!align_ok) {
            // Try slightly wider alignment search around BOTH H_proj and H_affine first!
            if (has_proj) {
                align_ok = probe_align_from_H(H_proj, 5.2f);
            }
            if (!align_ok) {
                align_ok = probe_align_from_H(H_affine, 5.5f);
            }
        }

        if (!align_ok && strong_persp) {
            const float t_cur = quick_timing_only(out_H);
            const float leg = 0.5f * (dist2f(triplet.tl.x, triplet.tl.y, triplet.tr.x, triplet.tr.y) +
                                      dist2f(triplet.tl.x, triplet.tl.y, triplet.bl.x, triplet.bl.y));
            const Point2f br_center = has_proj ? br_proj : br_affine;
            const float step_br = 0.12f * leg;
            Homography H_grid_best = out_H;
            float t_best = t_cur;
            for (int gy = -2; gy <= 2; ++gy) {
                for (int gx = -2; gx <= 2; ++gx) {
                    if (gx == 0 && gy == 0) continue;
                    Point2f dst_g[4] = {
                        dst4[0], dst4[1], dst4[2],
                        {br_center.x + gx * step_br, br_center.y + gy * step_br}
                    };
                    Homography Hg{};
                    if (!solve_homography_4pt(src4, dst_g, Hg)) continue;
                    float ts = quick_timing_only(Hg);
                    if (ts > t_best) {
                        t_best = ts;
                        H_grid_best = Hg;
                    }
                }
            }
            // Only accept shifted BR on genuinely sharp timing improvement (never on blurred QRs!)
            if (t_best > t_cur + 140.0f && t_best > t_cur * 1.25f) {
                out_H = H_grid_best;
                best_sc = quick_timing_score(out_H);
                align_ok = probe_align_from_H(out_H, 4.5f);
            }
        }

        if (!align_ok) {
            Homography H_persp = out_H;
            float fcorr = refine_homography_photometric(gray, w, h, version, triplet.inverted, H_persp, 6, true);
            if (fcorr > 0.40f) {
                align_ok = probe_align_from_H(H_persp, 5.0f);
                if (!align_ok && quick_timing_only(H_persp) > quick_timing_only(out_H) + 80.0f) {
                    out_H = H_persp;
                    best_sc = quick_timing_score(out_H);
                }
            }
        }

        // Step 3: Bounded fallback search around current best prediction (<= 9.5m radius)
        if (!align_ok) {
            probe_align_from_H(out_H, 9.5f);
        }
    } else if (!fast_only && strong_persp) {
        const float t_cur = quick_timing_only(out_H);
        const float leg = 0.5f * (dist2f(triplet.tl.x, triplet.tl.y, triplet.tr.x, triplet.tr.y) +
                                  dist2f(triplet.tl.x, triplet.tl.y, triplet.bl.x, triplet.bl.y));
        const Point2f br_center = has_proj ? br_proj : br_affine;
        const float step_br = 0.12f * leg;
        Homography H_grid_best = out_H;
        float t_best = t_cur;
        for (int gy = -2; gy <= 2; ++gy) {
            for (int gx = -2; gx <= 2; ++gx) {
                if (gx == 0 && gy == 0) continue;
                Point2f dst_g[4] = {
                    dst4[0], dst4[1], dst4[2],
                    {br_center.x + gx * step_br, br_center.y + gy * step_br}
                };
                Homography Hg{};
                if (!solve_homography_4pt(src4, dst_g, Hg)) continue;
                float ts = quick_timing_only(Hg);
                if (ts > t_best) {
                    t_best = ts;
                    H_grid_best = Hg;
                }
            }
        }
        if (t_best > t_cur + 120.0f && t_best > t_cur * 1.25f) {
            out_H = H_grid_best;
        }
    }
    (void)ux; (void)uy; (void)vx; (void)vy;

    if (version >= 7 && !fast_only) {
        const int cnt = alignment_center_count(version);
        const auto& coords = ALIGNMENT_CENTERS[version - 1];
        std::vector<Point2f> pts_src = {src4[0], src4[1], src4[2], src4[0], src4[1], src4[2]};
        std::vector<Point2f> pts_dst = {dst4[0], dst4[1], dst4[2], dst4[0], dst4[1], dst4[2]};

        auto try_align_ij = [&](int i, int j) -> bool {
            float au = static_cast<float>(coords[j]) + 0.5f;
            float av = static_cast<float>(coords[i]) + 0.5f;
            Point2f pred = out_H.apply(au, av);
            Point2f pu = out_H.apply(au + 1.0f, av);
            Point2f pv = out_H.apply(au, av + 1.0f);
            Point2f found{};
            if (find_alignment_pattern(gray, w, h, pred.x, pred.y,
                                       pu.x - pred.x, pu.y - pred.y,
                                       pv.x - pred.x, pv.y - pred.y,
                                       triplet.inverted, 2.5f * triplet.est_module_size, found)) {
                pts_src.push_back({au, av});
                pts_dst.push_back(found);
                return true;
            }
            return false;
        };

        int anchor_hits = 0;
        if (cnt >= 3) {
            anchor_hits += try_align_ij(0, 1) ? 1 : 0;
            anchor_hits += try_align_ij(1, 0) ? 1 : 0;
            anchor_hits += try_align_ij(cnt - 1, cnt - 1) ? 1 : 0;
        }
        if (anchor_hits > 0 || cnt < 3) {
            const int mid = cnt / 2;
            const int extra[][2] = {
                {mid, mid}, {0, mid}, {mid, 0}, {cnt - 1, mid}, {mid, cnt - 1},
                {1, 1}, {cnt - 1, 1}, {1, cnt - 1}
            };
            int searched = 0;
            for (const auto& ij : extra) {
                int i = ij[0], j = ij[1];
                if (i < 0 || i >= cnt || j < 0 || j >= cnt) continue;
                if ((i == 0 && j == 0) || (i == 0 && j == cnt - 1) || (i == cnt - 1 && j == 0)) continue;
                if (cnt >= 3 && ((i == 0 && j == 1) || (i == 1 && j == 0) ||
                                 (i == cnt - 1 && j == cnt - 1))) continue;
                bool seen = false;
                for (const auto& prev : extra) {
                    if (&prev == &ij) break;
                    if (prev[0] == i && prev[1] == j) { seen = true; break; }
                }
                if (seen) continue;
                try_align_ij(i, j);
                if (++searched >= 5) break;
            }
        }
        if (pts_src.size() >= 7) {
            Homography h_ls{};
            if (solve_homography_ls(pts_src, pts_dst, h_ls)) {
                out_H = h_ls;
            }
        }
    }
    return true;
}

float refine_homography_photometric(const uint8_t* gray, int w, int h,
                                    int version, bool inverted, Homography& H,
                                    int max_iters, bool finders_only) noexcept {
    const int d = qr_dimension(version);
    const std::vector<uint8_t>& fmap = get_function_map(version);

    const double sign = inverted ? 1.0 : -1.0;
    double core_sum = 0.0, ring_sum = 0.0, qz_sum = 0.0;
    const double fcenters[3][2] = {{3.5, 3.5}, {d - 3.5, 3.5}, {3.5, d - 3.5}};
    for (int f = 0; f < 3; ++f) {
        Point2f pc = H.apply(fcenters[f][0], fcenters[f][1]);
        core_sum += sample_gray_bilinear(gray, w, h, pc.x, pc.y);
        Point2f pr0 = H.apply(fcenters[f][0] + 2.0, fcenters[f][1]);
        Point2f pr1 = H.apply(fcenters[f][0] - 2.0, fcenters[f][1]);
        Point2f pr2 = H.apply(fcenters[f][0], fcenters[f][1] + 2.0);
        Point2f pr3 = H.apply(fcenters[f][0], fcenters[f][1] - 2.0);
        ring_sum += 0.25 * (sample_gray_bilinear(gray, w, h, pr0.x, pr0.y) +
                            sample_gray_bilinear(gray, w, h, pr1.x, pr1.y) +
                            sample_gray_bilinear(gray, w, h, pr2.x, pr2.y) +
                            sample_gray_bilinear(gray, w, h, pr3.x, pr3.y));
    }
    Point2f pq0 = H.apply(-1.5, 3.5);
    Point2f pq1 = H.apply(d + 1.5, 3.5);
    Point2f pq2 = H.apply(3.5, d + 1.5);
    qz_sum = (sample_gray_bilinear(gray, w, h, pq0.x, pq0.y) +
              sample_gray_bilinear(gray, w, h, pq1.x, pq1.y) +
              sample_gray_bilinear(gray, w, h, pq2.x, pq2.y)) / 3.0;
    double full_span = std::fabs(qz_sum - core_sum / 3.0);
    double ring_span = (-sign) * (ring_sum / 3.0 - core_sum / 3.0);
    const bool is_heavily_blurred = (!finders_only && full_span > 20.0 && ring_span < 0.62 * full_span);

    struct FuncPt {
        double u;
        double v;
        double target;
        double weight;
    };
    thread_local std::vector<FuncPt> pts;
    pts.clear();
    pts.reserve(768);

    if (is_heavily_blurred) {
        const int pad = 3;
        const int pw = d + 2 * pad;
        std::vector<float> M(static_cast<size_t>(pw) * pw, -1.0f);
        std::vector<uint8_t> known(static_cast<size_t>(pw) * pw, 0);
        for (int pr = 0; pr < pw; ++pr) {
            for (int pc = 0; pc < pw; ++pc) {
                int r = pr - pad, c = pc - pad;
                if (r < 0 || r >= d || c < 0 || c >= d) {
                    M[static_cast<size_t>(pr) * pw + pc] = -1.0f;
                    known[static_cast<size_t>(pr) * pw + pc] = 1;
                } else if (fmap[static_cast<size_t>(r) * d + c] == 1 ||
                           fmap[static_cast<size_t>(r) * d + c] == 2) {
                    M[static_cast<size_t>(pr) * pw + pc] = (fmap[static_cast<size_t>(r) * d + c] == 2) ? 1.0f : -1.0f;
                    known[static_cast<size_t>(pr) * pw + pc] = 1;
                }
            }
        }
        double ratio = std::clamp(ring_span / std::max(1.0, full_span), 0.1, 0.7);
        double sig = std::clamp(1.30 - 1.15 * ratio, 0.55, 1.25);
        float k1d[7];
        float inv_s = static_cast<float>(1.0 / (std::sqrt(2.0) * sig));
        float ssum = 0.0f;
        for (int i = -3; i <= 3; ++i) {
            k1d[i + 3] = 0.5f * (std::erf((i + 0.5f) * inv_s) - std::erf((i - 0.5f) * inv_s));
            ssum += k1d[i + 3];
        }
        for (int i = 0; i < 7; ++i) k1d[i] /= ssum;

        for (int r = -1; r <= d; ++r) {
            for (int c = -1; c <= d; ++c) {
                int pr = r + pad, pc = c + pad;
                bool sup_ok = true;
                for (int dr = -2; dr <= 2 && sup_ok; ++dr) {
                    for (int dc = -2; dc <= 2; ++dc) {
                        int rr = pr + dr, cc = pc + dc;
                        if (rr >= 0 && rr < pw && cc >= 0 && cc < pw &&
                            !known[static_cast<size_t>(rr) * pw + cc]) {
                            sup_ok = false;
                            break;
                        }
                    }
                }
                if (!sup_ok) continue;
                float conv = 0.0f;
                for (int dr = -3; dr <= 3; ++dr) {
                    int rr = std::clamp(pr + dr, 0, pw - 1);
                    float rs = 0.0f;
                    for (int dc = -3; dc <= 3; ++dc) {
                        int cc = std::clamp(pc + dc, 0, pw - 1);
                        rs += k1d[dc + 3] * M[static_cast<size_t>(rr) * pw + cc];
                    }
                    conv += k1d[dr + 3] * rs;
                }
                pts.push_back({c + 0.5, r + 0.5, static_cast<double>(conv), 1.0});
            }
        }
    } else {
        auto in_finder_zone = [&](int r, int c) noexcept {
            return (r < 8 && c < 8) || (r < 8 && c >= d - 8) || (r >= d - 8 && c < 8);
        };
        for (int r = 0; r < d; ++r) {
            for (int c = 0; c < d; ++c) {
                if (finders_only && !in_finder_zone(r, c)) continue;
                uint8_t f = fmap[static_cast<size_t>(r) * d + c];
                if (f == 1 || f == 2) {
                    double t = (f == 2) ? 1.0 : -1.0;
                    double wt = 1.0;
                    if ((r == 6 && c >= 8 && c < d - 8) || (c == 6 && r >= 8 && r < d - 8)) {
                        wt = 1.4;
                    } else if (r >= 9 && c >= 9) {
                        wt = 1.8;
                    }
                    pts.push_back({c + 0.5, r + 0.5, t, wt});
                }
            }
        }
        // High-gradient finder pattern boundary edges (target = 0.0) lock all 8 DOF even for V1 & perspective!
        const int f_orig[3][2] = {{0, 0}, {0, d - 7}, {d - 7, 0}};
        for (int fi = 0; fi < 3; ++fi) {
            int r0 = f_orig[fi][0], c0 = f_orig[fi][1];
            for (int i = 0; i < 7; ++i) {
                pts.push_back({c0 + i + 0.5, static_cast<double>(r0), 0.0, 2.2});
                pts.push_back({c0 + i + 0.5, static_cast<double>(r0 + 7), 0.0, 2.2});
                pts.push_back({static_cast<double>(c0), r0 + i + 0.5, 0.0, 2.2});
                pts.push_back({static_cast<double>(c0 + 7), r0 + i + 0.5, 0.0, 2.2});
            }
            for (int i = 1; i < 6; ++i) {
                pts.push_back({c0 + i + 0.5, static_cast<double>(r0 + 1), 0.0, 1.5});
                pts.push_back({c0 + i + 0.5, static_cast<double>(r0 + 6), 0.0, 1.5});
                pts.push_back({static_cast<double>(c0 + 1), r0 + i + 0.5, 0.0, 1.5});
                pts.push_back({static_cast<double>(c0 + 6), r0 + i + 0.5, 0.0, 1.5});
            }
            for (int i = 2; i < 5; ++i) {
                pts.push_back({c0 + i + 0.5, static_cast<double>(r0 + 2), 0.0, 1.8});
                pts.push_back({c0 + i + 0.5, static_cast<double>(r0 + 5), 0.0, 1.8});
                pts.push_back({static_cast<double>(c0 + 2), r0 + i + 0.5, 0.0, 1.8});
                pts.push_back({static_cast<double>(c0 + 5), r0 + i + 0.5, 0.0, 1.8});
            }
        }
        for (int i = 0; i < 7; ++i) {
            pts.push_back({i + 0.5, -0.5, -1.0, 0.8});
            pts.push_back({-0.5, i + 0.5, -1.0, 0.8});
            pts.push_back({(d - 7 + i) + 0.5, -0.5, -1.0, 0.8});
            pts.push_back({d + 0.5, i + 0.5, -1.0, 0.8});
            pts.push_back({-0.5, (d - 7 + i) + 0.5, -1.0, 0.8});
            pts.push_back({i + 0.5, d + 0.5, -1.0, 0.8});
        }
    }

    auto eval_correlation = [&](const Homography& cand, double& out_mu, double& out_a, double& out_mse) -> double {
        double sum_w = 0.0, sum_i = 0.0, sum_t = 0.0, sum_it = 0.0, sum_tt = 0.0, sum_ii = 0.0;
        for (const auto& p : pts) {
            Point2f xy = cand.apply(p.u, p.v);
            if (xy.x < 1.0f || xy.x > w - 2.0f || xy.y < 1.0f || xy.y > h - 2.0f) continue;
            double val = sample_gray_bilinear(gray, w, h, xy.x, xy.y);
            double wt = p.weight;
            double t = sign * p.target;
            sum_w += wt;
            sum_i += wt * val;
            sum_t += wt * t;
            sum_it += wt * val * t;
            sum_tt += wt * t * t;
            sum_ii += wt * val * val;
        }
        if (sum_w < 30.0) {
            out_mu = 128.0; out_a = 1.0; out_mse = 1e12;
            return -1.0;
        }
        double inv_w = 1.0 / sum_w;
        double mu_i = sum_i * inv_w;
        double mu_t = sum_t * inv_w;
        double var_t = sum_tt * inv_w - mu_t * mu_t;
        double var_i = sum_ii * inv_w - mu_i * mu_i;
        double cov = sum_it * inv_w - mu_i * mu_t;
        if (var_t < 1e-6 || var_i < 1e-4) {
            out_mu = mu_i; out_a = 0.0; out_mse = 1e12;
            return 0.0;
        }
        double a = cov / var_t;
        double mu = mu_i - a * mu_t;
        out_mu = mu;
        out_a = a;
        double corr = cov / std::sqrt(var_t * var_i);
        out_mse = std::max(0.0, var_i - (cov * cov) / var_t);
        return corr;
    };

    double mu = 128.0, a = 1.0, cur_mse = 1e12;
    double cur_corr = eval_correlation(H, mu, a, cur_mse);
    if (cur_corr < 0.12 || a <= 1.0) return static_cast<float>(cur_corr);

    Point2f p0 = H.apply(0.5, 0.5);
    Point2f p1 = H.apply(1.5, 0.5);
    double mod_px = std::hypot(p1.x - p0.x, p1.y - p0.y);
    float eps = static_cast<float>(std::clamp(mod_px * 0.22, 0.35, 1.0));

    double lambda = 1e-2;
    for (int iter = 0; iter < max_iters; ++iter) {
        double JtJ[64]{};
        double Jtr[8]{};
        int used = 0;

        for (const auto& p : pts) {
            double denom = H.h[6] * p.u + H.h[7] * p.v + 1.0;
            if (std::fabs(denom) < 1e-6) continue;
            double inv_d = 1.0 / denom;
            double x = (H.h[0] * p.u + H.h[1] * p.v + H.h[2]) * inv_d;
            double y = (H.h[3] * p.u + H.h[4] * p.v + H.h[5]) * inv_d;
            if (x < eps + 1.0 || x > w - 2.0 - eps || y < eps + 1.0 || y > h - 2.0 - eps) {
                continue;
            }

            double val = sample_gray_bilinear(gray, w, h, static_cast<float>(x), static_cast<float>(y));
            double ix = (sample_gray_bilinear(gray, w, h, static_cast<float>(x) + eps, static_cast<float>(y)) -
                         sample_gray_bilinear(gray, w, h, static_cast<float>(x) - eps, static_cast<float>(y))) /
                        (2.0 * eps);
            double iy = (sample_gray_bilinear(gray, w, h, static_cast<float>(x), static_cast<float>(y) + eps) -
                         sample_gray_bilinear(gray, w, h, static_cast<float>(x), static_cast<float>(y) - eps)) /
                        (2.0 * eps);

            double pred = mu + a * sign * p.target;
            double res = val - pred;

            double huber_delta = std::max(15.0, 1.15 * a);
            double wt = p.weight;
            if (std::fabs(res) > huber_delta) {
                wt *= huber_delta / std::fabs(res);
            }

            double J[8] = {
                ix * p.u * inv_d,
                ix * p.v * inv_d,
                ix * inv_d,
                iy * p.u * inv_d,
                iy * p.v * inv_d,
                iy * inv_d,
                -(ix * x + iy * y) * p.u * inv_d,
                -(ix * x + iy * y) * p.v * inv_d,
            };

            for (int r = 0; r < 8; ++r) {
                Jtr[r] -= wt * J[r] * res;
                for (int c = r; c < 8; ++c) {
                    JtJ[r * 8 + c] += wt * J[r] * J[c];
                }
            }
            ++used;
        }
        if (used < 30) break;

        for (int r = 0; r < 8; ++r) {
            for (int c = 0; c < r; ++c) {
                JtJ[r * 8 + c] = JtJ[c * 8 + r];
            }
            double damp = (r >= 6 && is_heavily_blurred) ? (lambda * 3.0) : lambda;
            JtJ[r * 8 + r] += damp * (JtJ[r * 8 + r] + 1.0);
        }

        double delta[8]{};
        if (!solve_linear_system(JtJ, Jtr, 8, delta)) break;

        Homography cand = H;
        for (int i = 0; i < 8; ++i) cand.h[i] += delta[i];

        Point2f c_old = H.apply(d * 0.5, d * 0.5);
        Point2f c_new = cand.apply(d * 0.5, d * 0.5);
        if (std::hypot(c_new.x - c_old.x, c_new.y - c_old.y) > std::max(4.5, 2.8 * mod_px)) {
            lambda *= 10.0;
            continue;
        }

        double n_mu = mu, n_a = a, n_mse = cur_mse;
        double n_corr = eval_correlation(cand, n_mu, n_a, n_mse);
        if (n_mse < cur_mse * 0.998 || n_corr > cur_corr + 1e-4) {
            H = cand;
            mu = n_mu;
            a = n_a;
            cur_mse = n_mse;
            cur_corr = n_corr;
            lambda = std::max(1e-5, lambda * 0.3);
            double step_norm = std::fabs(delta[2]) + std::fabs(delta[5]) +
                               d * (std::fabs(delta[0]) + std::fabs(delta[4]));
            if (step_norm < 0.01) break;
        } else {
            lambda *= 5.0;
            if (lambda > 1e5) break;
        }
    }

    return static_cast<float>(cur_corr);
}

bool fit_curved_residual_field(const uint8_t* gray, int w, int h,
                               int version, bool inverted, Homography& H,
                               ResidualField& rf_out) noexcept {
    rf_out = ResidualField{};
    const int d = qr_dimension(version);
    Point2f p0 = H.apply(d * 0.5, d * 0.5);
    Point2f p1 = H.apply(d * 0.5 + 1.0, d * 0.5);
    float mod_px = std::max(0.8f, std::hypot(p1.x - p0.x, p1.y - p0.y));

    // Mode 1 (V >= 7): Progressive alignment-pattern grid + bilinear residual displacement field
    if (version >= 7) {
        const int cnt = alignment_center_count(version);
        const auto& coords = ALIGNMENT_CENTERS[version - 1];
        std::vector<Point2f> found(static_cast<size_t>(cnt) * cnt, {0.0f, 0.0f});
        std::vector<uint8_t> have(static_cast<size_t>(cnt) * cnt, 0);

        struct NodeOrder { int i, j; double dist_finder; };
        std::vector<NodeOrder> order;
        for (int i = 0; i < cnt; ++i) {
            for (int j = 0; j < cnt; ++j) {
                if ((i == 0 && j == 0) || (i == 0 && j == cnt - 1) || (i == cnt - 1 && j == 0)) continue;
                double u = coords[j] + 0.5, v = coords[i] + 0.5;
                double df = std::min({std::hypot(u - 3.5, v - 3.5),
                                      std::hypot(u - (d - 3.5), v - 3.5),
                                      std::hypot(u - 3.5, v - (d - 3.5))});
                order.push_back({i, j, df});
            }
        }
        std::sort(order.begin(), order.end(), [](const NodeOrder& a, const NodeOrder& b) {
            return a.dist_finder < b.dist_finder;
        });

        Point2f f_src[3] = {{3.5f, 3.5f}, {d - 3.5f, 3.5f}, {3.5f, d - 3.5f}};
        Point2f f_dst[3] = {H.apply(3.5, 3.5), H.apply(d - 3.5, 3.5), H.apply(3.5, d - 3.5)};
        std::vector<Point2f> S = {f_src[0], f_src[1], f_src[2], f_src[0], f_src[1], f_src[2]};
        std::vector<Point2f> D = {f_dst[0], f_dst[1], f_dst[2], f_dst[0], f_dst[1], f_dst[2]};

        int n_hits = 0;
        int since_fit = 0;
        for (const auto& no : order) {
            float au = static_cast<float>(coords[no.j]) + 0.5f;
            float av = static_cast<float>(coords[no.i]) + 0.5f;
            Point2f pred = H.apply(au, av);
            Point2f pu = H.apply(au + 1.0f, av);
            Point2f pv = H.apply(au, av + 1.0f);
            float lm = 0.5f * (std::hypot(pu.x - pred.x, pu.y - pred.y) +
                               std::hypot(pv.x - pred.x, pv.y - pred.y));
            Point2f pos{};
            if (find_alignment_pattern(gray, w, h, pred.x, pred.y,
                                       pu.x - pred.x, pu.y - pred.y,
                                       pv.x - pred.x, pv.y - pred.y,
                                       inverted, std::max(2.2f * lm, 3.5f), pos)) {
                found[static_cast<size_t>(no.i) * cnt + no.j] = pos;
                have[static_cast<size_t>(no.i) * cnt + no.j] = 1;
                S.push_back({au, av});
                D.push_back(pos);
                ++n_hits;
                if (++since_fit >= 2) {
                    Homography Hn{};
                    if (solve_homography_ls(S, D, Hn)) H = Hn;
                    since_fit = 0;
                }
            }
        }
        if (n_hits < 3) return false;
        {
            Homography Hn{};
            if (solve_homography_ls(S, D, Hn)) H = Hn;
        }

        rf_out.nodes.resize(static_cast<size_t>(cnt));
        for (int i = 0; i < cnt; ++i) rf_out.nodes[static_cast<size_t>(i)] = static_cast<double>(coords[i]) + 0.5;
        rf_out.residuals.assign(static_cast<size_t>(cnt) * cnt, {0.0f, 0.0f});
        std::vector<uint8_t> ok(static_cast<size_t>(cnt) * cnt, 0);

        for (int i = 0; i < cnt; ++i) {
            for (int j = 0; j < cnt; ++j) {
                if (have[static_cast<size_t>(i) * cnt + j]) {
                    Point2f p_h = H.apply(coords[j] + 0.5, coords[i] + 0.5);
                    Point2f p_f = found[static_cast<size_t>(i) * cnt + j];
                    rf_out.residuals[static_cast<size_t>(i) * cnt + j] = {p_f.x - p_h.x, p_f.y - p_h.y};
                    ok[static_cast<size_t>(i) * cnt + j] = 1;
                }
            }
        }
        // Finder corner nodes
        auto set_corner = [&](int idx, int fi) {
            Point2f p_h = H.apply(f_src[fi].x, f_src[fi].y);
            rf_out.residuals[static_cast<size_t>(idx)] = {f_dst[fi].x - p_h.x, f_dst[fi].y - p_h.y};
            ok[static_cast<size_t>(idx)] = 1;
        };
        set_corner(0, 0);
        set_corner(cnt - 1, 1);
        set_corner((cnt - 1) * cnt, 2);

        // Fill missing nodes iteratively from 4-neighbors
        for (int it = 0; it < cnt; ++it) {
            bool any = false;
            for (int i = 0; i < cnt; ++i) {
                for (int j = 0; j < cnt; ++j) {
                    if (ok[static_cast<size_t>(i) * cnt + j]) continue;
                    float sx = 0.0f, sy = 0.0f;
                    int c = 0;
                    const int nb[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
                    for (const auto& o : nb) {
                        int ni = i + o[0], nj = j + o[1];
                        if (ni < 0 || ni >= cnt || nj < 0 || nj >= cnt) continue;
                        if (ok[static_cast<size_t>(ni) * cnt + nj] != 1) continue;
                        sx += rf_out.residuals[static_cast<size_t>(ni) * cnt + nj].x;
                        sy += rf_out.residuals[static_cast<size_t>(ni) * cnt + nj].y;
                        ++c;
                    }
                    if (c > 0) {
                        rf_out.residuals[static_cast<size_t>(i) * cnt + j] = {sx / c, sy / c};
                        ok[static_cast<size_t>(i) * cnt + j] = 2;
                        any = true;
                    }
                }
            }
            for (auto& v : ok) if (v == 2) v = 1;
            if (!any) break;
        }
        const float max_res = 2.5f * mod_px;
        for (auto& r : rf_out.residuals) {
            if (std::hypot(r.x, r.y) > max_res) r = {0.0f, 0.0f};
        }
        return true;
    }

    // Mode 2 (V1-V6): Quadratic cylindrical/spherical bow warp fitted via damped Gauss-Newton!
    // Models curved bottle/can/paper distortion with 6 smooth parameters (bow_u, bow_v, bow_uv).
    const std::vector<uint8_t>& fmap = get_function_map(version);
    const double sign = inverted ? 1.0 : -1.0;

    struct BowPt {
        double u, v, target, weight;
        double bu, bv, buv;
    };
    thread_local std::vector<BowPt> pts;
    pts.clear();
    pts.reserve(512);

    auto add_pt = [&](double u, double v, double target, double wt) {
        double un = u / d;
        double vn = v / d;
        double bu = 4.0 * un * (1.0 - un);
        double bv = 4.0 * vn * (1.0 - vn);
        pts.push_back({u, v, target, wt, bu, bv, bu * bv});
    };

    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            uint8_t f = fmap[static_cast<size_t>(r) * d + c];
            if (f == 1 || f == 2) {
                double t = (f == 2) ? 1.0 : -1.0;
                double wt = 1.0;
                // Emphasize timing patterns & alignment pattern which directly observe surface bulge!
                if ((r == 6 && c >= 8 && c < d - 8) || (c == 6 && r >= 8 && r < d - 8)) wt = 2.5;
                else if (r >= 9 && c >= 9) wt = 2.8;
                add_pt(c + 0.5, r + 0.5, t, wt);
            }
        }
    }
    // Timing-pattern perpendicular edges (sharp bow signal along row 6 and col 6!)
    for (int i = 8; i < d - 8; ++i) {
        add_pt(i + 0.5, 6.0, 0.0, 1.4);
        add_pt(i + 0.5, 7.0, 0.0, 1.4);
        add_pt(6.0, i + 0.5, 0.0, 1.4);
        add_pt(7.0, i + 0.5, 0.0, 1.4);
    }

    rf_out.has_bow = true;
    rf_out.dim = static_cast<double>(d);

    auto eval_bow = [&](const ResidualField& cand, double& out_mu, double& out_a, double& out_mse) -> double {
        double sw = 0, si = 0, st = 0, sit = 0, stt = 0, sii = 0;
        for (const auto& p : pts) {
            Point2f base = H.apply(p.u, p.v);
            Point2f off = cand.at(p.u, p.v);
            float x = base.x + off.x, y = base.y + off.y;
            if (x < 1.0f || x > w - 2.0f || y < 1.0f || y > h - 2.0f) continue;
            double val = sample_gray_bilinear(gray, w, h, x, y);
            double t = sign * p.target;
            sw += p.weight; si += p.weight * val; st += p.weight * t;
            sit += p.weight * val * t; stt += p.weight * t * t; sii += p.weight * val * val;
        }
        if (sw < 30.0) { out_mu = 128; out_a = 1; out_mse = 1e12; return -1.0; }
        double iw = 1.0 / sw;
        double mui = si * iw, mut = st * iw;
        double vt = stt * iw - mut * mut, vi = sii * iw - mui * mui, cov = sit * iw - mui * mut;
        if (vt < 1e-6 || vi < 1e-4) { out_mu = mui; out_a = 0; out_mse = 1e12; return 0.0; }
        out_a = cov / vt;
        out_mu = mui - out_a * mut;
        out_mse = std::max(0.0, vi - (cov * cov) / vt);
        return cov / std::sqrt(vt * vi);
    };

    double mu = 128.0, a = 1.0, cur_mse = 1e12;
    double init_corr = eval_bow(rf_out, mu, a, cur_mse);
    double cur_corr = init_corr;
    if (cur_corr < 0.20 || a <= 1.0) {
        rf_out.has_bow = false;
        return false;
    }

    const float eps = static_cast<float>(std::clamp(mod_px * 0.25, 0.35, 1.0));
    const double max_bow = 2.8 * static_cast<double>(mod_px);
    double lambda = 0.05;

    for (int iter = 0; iter < 8; ++iter) {
        double JtJ[36]{};
        double Jtr[6]{};
        int used = 0;

        for (const auto& p : pts) {
            Point2f base = H.apply(p.u, p.v);
            Point2f off = rf_out.at(p.u, p.v);
            double x = base.x + off.x, y = base.y + off.y;
            if (x < eps + 1.0 || x > w - 2.0 - eps || y < eps + 1.0 || y > h - 2.0 - eps) continue;

            double val = sample_gray_bilinear(gray, w, h, static_cast<float>(x), static_cast<float>(y));
            double ix = (sample_gray_bilinear(gray, w, h, static_cast<float>(x) + eps, static_cast<float>(y)) -
                         sample_gray_bilinear(gray, w, h, static_cast<float>(x) - eps, static_cast<float>(y))) /
                        (2.0 * eps);
            double iy = (sample_gray_bilinear(gray, w, h, static_cast<float>(x), static_cast<float>(y) + eps) -
                         sample_gray_bilinear(gray, w, h, static_cast<float>(x), static_cast<float>(y) - eps)) /
                        (2.0 * eps);

            double res = val - (mu + a * sign * p.target);
            double wt = p.weight;
            double hdel = std::max(15.0, 1.15 * a);
            if (std::fabs(res) > hdel) wt *= hdel / std::fabs(res);

            double J[6] = {
                ix * p.bu, iy * p.bu,
                ix * p.bv, iy * p.bv,
                ix * p.buv, iy * p.buv,
            };
            for (int r = 0; r < 6; ++r) {
                Jtr[r] -= wt * J[r] * res;
                for (int c = r; c < 6; ++c) {
                    JtJ[r * 6 + c] += wt * J[r] * J[c];
                }
            }
            ++used;
        }
        if (used < 30) break;

        for (int r = 0; r < 6; ++r) {
            for (int c = 0; c < r; ++c) JtJ[r * 6 + c] = JtJ[c * 6 + r];
            double reg = (r >= 4) ? (lambda * 2.5) : lambda;
            JtJ[r * 6 + r] += reg * (JtJ[r * 6 + r] + 1.0);
        }

        double delta[6]{};
        if (!solve_linear_system(JtJ, Jtr, 6, delta)) break;

        ResidualField cand = rf_out;
        cand.bow_u.x = static_cast<float>(std::clamp(cand.bow_u.x + delta[0], -max_bow, max_bow));
        cand.bow_u.y = static_cast<float>(std::clamp(cand.bow_u.y + delta[1], -max_bow, max_bow));
        cand.bow_v.x = static_cast<float>(std::clamp(cand.bow_v.x + delta[2], -max_bow, max_bow));
        cand.bow_v.y = static_cast<float>(std::clamp(cand.bow_v.y + delta[3], -max_bow, max_bow));
        cand.bow_uv.x = static_cast<float>(std::clamp(cand.bow_uv.x + delta[4], -max_bow, max_bow));
        cand.bow_uv.y = static_cast<float>(std::clamp(cand.bow_uv.y + delta[5], -max_bow, max_bow));

        double n_mu = mu, n_a = a, n_mse = cur_mse;
        double n_corr = eval_bow(cand, n_mu, n_a, n_mse);
        if (n_mse < cur_mse * 0.996 || n_corr > cur_corr + 1e-3) {
            rf_out = cand;
            mu = n_mu; a = n_a; cur_mse = n_mse; cur_corr = n_corr;
            lambda = std::max(1e-4, lambda * 0.4);
            double sn = std::fabs(delta[0]) + std::fabs(delta[1]) + std::fabs(delta[2]) + std::fabs(delta[3]);
            if (sn < 0.02) break;
        } else {
            lambda *= 5.0;
            if (lambda > 1e4) break;
        }
    }

    if (cur_corr <= init_corr + 0.005) {
        rf_out.has_bow = false;
        return false;
    }
    return true;
}

}  // namespace neonqr::detail
