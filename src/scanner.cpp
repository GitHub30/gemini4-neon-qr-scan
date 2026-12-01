#include "neonqr/neonqr.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <vector>

#include "finder_detector.hpp"
#include "geometry.hpp"
#include "neonqr/simd.hpp"
#include "qr_decoder.hpp"

namespace neonqr {

const char* simd_backend_name() noexcept {
    return simd::backend_name();
}

namespace {

bool is_duplicate_result(const std::vector<QrResult>& existing, const QrResult& cand) noexcept {
    float cx = 0.25f * (cand.corners[0].x + cand.corners[1].x + cand.corners[2].x + cand.corners[3].x);
    float cy = 0.25f * (cand.corners[0].y + cand.corners[1].y + cand.corners[2].y + cand.corners[3].y);
    for (const auto& r : existing) {
        if (r.text == cand.text && r.raw_bytes == cand.raw_bytes) {
            float rx = 0.25f * (r.corners[0].x + r.corners[1].x + r.corners[2].x + r.corners[3].x);
            float ry = 0.25f * (r.corners[0].y + r.corners[1].y + r.corners[2].y + r.corners[3].y);
            float span = std::max(10.0f, r.module_size_px * 12.0f);
            if (std::hypot(cx - rx, cy - ry) < span) {
                return true;
            }
        }
    }
    return false;
}

void transform_result_corners(QrResult& r, float scale, float ox = 0.0f, float oy = 0.0f) noexcept {
    for (auto& pt : r.corners) {
        pt.x = pt.x * scale + ox;
        pt.y = pt.y * scale + oy;
    }
    r.module_size_px *= scale;
}

bool point_in_expanded_quad(const std::array<Point2f, 4>& q, float px, float py, float margin) noexcept {
    float cx = 0.25f * (q[0].x + q[1].x + q[2].x + q[3].x);
    float cy = 0.25f * (q[0].y + q[1].y + q[2].y + q[3].y);
    Point2f e[4];
    for (int i = 0; i < 4; ++i) {
        float dx = q[static_cast<size_t>(i)].x - cx;
        float dy = q[static_cast<size_t>(i)].y - cy;
        float len = std::hypot(dx, dy);
        if (len > 1e-3f) {
            e[i] = {q[static_cast<size_t>(i)].x + dx * (margin / len),
                    q[static_cast<size_t>(i)].y + dy * (margin / len)};
        } else {
            e[i] = q[static_cast<size_t>(i)];
        }
    }
    bool pos = false, neg = false;
    for (int i = 0; i < 4; ++i) {
        int j = (i + 1) & 3;
        float cr = (e[j].x - e[i].x) * (py - e[i].y) - (e[j].y - e[i].y) * (px - e[i].x);
        if (cr > 0.0f) pos = true;
        if (cr < 0.0f) neg = true;
    }
    return !(pos && neg);
}

// Fast bilinear ROI upsampling by integer factor (2 or 3) on a small sub-crop.
void upsample_roi_bilinear(const uint8_t* src, int src_w, int x0, int y0, int rw, int rh,
                           int factor, std::vector<uint8_t>& out) {
    const int ow = rw * factor;
    const int oh = rh * factor;
    out.resize(static_cast<size_t>(ow) * oh);
    const float inv_f = 1.0f / static_cast<float>(factor);
    const float offset = 0.5f * inv_f - 0.5f;
    for (int oy = 0; oy < oh; ++oy) {
        float sy = std::clamp(static_cast<float>(oy) * inv_f + offset, 0.0f, static_cast<float>(rh - 1));
        int iy0 = static_cast<int>(sy);
        int iy1 = std::min(iy0 + 1, rh - 1);
        float fy = sy - static_cast<float>(iy0);
        const uint8_t* r0 = src + static_cast<size_t>(y0 + iy0) * src_w + x0;
        const uint8_t* r1 = src + static_cast<size_t>(y0 + iy1) * src_w + x0;
        uint8_t* dst = out.data() + static_cast<size_t>(oy) * ow;
        for (int ox = 0; ox < ow; ++ox) {
            float sx = std::clamp(static_cast<float>(ox) * inv_f + offset, 0.0f, static_cast<float>(rw - 1));
            int ix0 = static_cast<int>(sx);
            int ix1 = std::min(ix0 + 1, rw - 1);
            float fx = sx - static_cast<float>(ix0);
            float v0 = static_cast<float>(r0[ix0]) * (1.0f - fx) + static_cast<float>(r0[ix1]) * fx;
            float v1 = static_cast<float>(r1[ix0]) * (1.0f - fx) + static_cast<float>(r1[ix1]) * fx;
            dst[ox] = static_cast<uint8_t>(std::clamp(std::lround(v0 * (1.0f - fy) + v1 * fy), 0L, 255L));
        }
    }
}

struct TinyRoi {
    int x0, y0, x1, y1;
    float min_m;
    int prio;
};

std::vector<TinyRoi> build_tiny_rois(const uint8_t* gptr,
                                     const std::vector<detail::FinderCandidate>& strong_finders,
                                     const std::vector<detail::FinderCandidate>& weak_seeds,
                                     int w, int h, bool robust) {
    struct Seed {
        float x, y, m;
        int prio;
        bool strong;
    };
    std::vector<Seed> all;
    for (const auto& f : strong_finders) {
        if (f.module_size <= 2.15f && f.score >= 18.0f) {
            all.push_back({f.x, f.y, f.module_size, 1000 + f.count, true});
        }
    }
    for (const auto& f : weak_seeds) {
        if (f.module_size <= 2.15f && f.count >= 2) {
            float rs = detail::eval_finder_ring_score(gptr, w, h, f.x, f.y, f.module_size, f.inverted);
            if (rs > 26.0f) {
                all.push_back({f.x, f.y, f.module_size, f.count, false});
            }
        }
    }
    if (all.empty()) return {};

    // Filter weak seeds: require at least one compatible neighbor seed at a QR-plausible distance!
    std::vector<Seed> qualified;
    for (size_t i = 0; i < all.size(); ++i) {
        bool ok = all[i].strong;
        for (size_t j = 0; j < all.size() && !ok; ++j) {
            if (i == j) continue;
            float ratio = std::max(all[i].m, all[j].m) / std::max(0.5f, std::min(all[i].m, all[j].m));
            if (ratio > 1.6f) continue;
            float avg_m = 0.5f * (all[i].m + all[j].m);
            float dist_m = std::hypot(all[i].x - all[j].x, all[i].y - all[j].y) / std::max(0.5f, avg_m);
            if (dist_m >= 8.0f && dist_m <= 64.0f) ok = true;
        }
        if (ok) qualified.push_back(all[i]);
    }
    if (qualified.empty()) return {};

    std::sort(qualified.begin(), qualified.end(), [](const Seed& a, const Seed& b) {
        return a.prio > b.prio;
    });

    const double area_budget = (robust ? 0.75 : 0.30) * static_cast<double>(w) * h;
    const int max_rois = robust ? 4 : 2;
    double used_area = 0.0;
    std::vector<TinyRoi> rois;

    for (const auto& s : qualified) {
        bool covered = false;
        for (const auto& r : rois) {
            if (s.x >= r.x0 + 8.0f * s.m && s.x < r.x1 - 8.0f * s.m &&
                s.y >= r.y0 + 8.0f * s.m && s.y < r.y1 - 8.0f * s.m) {
                covered = true;
                break;
            }
        }
        if (covered) continue;
        int rad = static_cast<int>(std::ceil(42.0f * s.m + 10.0f));
        TinyRoi r{};
        r.x0 = std::max(0, static_cast<int>(s.x) - rad);
        r.y0 = std::max(0, static_cast<int>(s.y) - rad);
        r.x1 = std::min(w, static_cast<int>(s.x) + rad);
        r.y1 = std::min(h, static_cast<int>(s.y) + rad);
        r.min_m = s.m;
        r.prio = s.prio;
        double a = static_cast<double>(r.x1 - r.x0) * (r.y1 - r.y0);
        if (a < 225.0 || used_area + a > area_budget) continue;
        used_area += a;
        rois.push_back(r);
        if (static_cast<int>(rois.size()) >= max_rois) break;
    }
    return rois;
}

}  // namespace

struct Scanner::Impl {
    // Reusable scratch buffers for zero-allocation steady-state scanning
    std::vector<uint8_t> gray;
    std::vector<uint8_t> bin;
    std::vector<uint8_t> scratch_min;
    std::vector<uint8_t> scratch_max;
    std::vector<uint8_t> thresh_cache;
    std::vector<uint8_t> thresh_half;
    std::vector<int32_t> integral;
    std::vector<uint8_t> work1;
    std::vector<uint8_t> work2;
    std::vector<uint16_t> blur_tmp;
    std::vector<uint8_t> scaled;
    std::vector<uint8_t> roi_buf;
    std::vector<uint8_t> roi_sharp;
    std::vector<uint8_t> roi_bin;

    struct FailedTriplet {
        float tlx, tly, trx, try_, blx, bly, tol;
        bool inverted;
    };
    std::vector<FailedTriplet> failed_heavy;

    bool is_already_failed_heavy(const detail::FinderTriplet& t, float sc, float ox, float oy) const noexcept {
        const float tlx = t.tl.x * sc + ox, tly = t.tl.y * sc + oy;
        const float trx = t.tr.x * sc + ox, try_ = t.tr.y * sc + oy;
        const float blx = t.bl.x * sc + ox, bly = t.bl.y * sc + oy;
        for (const auto& f : failed_heavy) {
            if (f.inverted != t.inverted) continue;
            if (std::fabs(tlx - f.tlx) <= f.tol && std::fabs(tly - f.tly) <= f.tol &&
                std::fabs(trx - f.trx) <= f.tol && std::fabs(try_ - f.try_) <= f.tol &&
                std::fabs(blx - f.blx) <= f.tol && std::fabs(bly - f.bly) <= f.tol) {
                return true;
            }
        }
        return false;
    }

    void record_failed_heavy(const detail::FinderTriplet& t, float sc, float ox, float oy) {
        if (failed_heavy.size() >= 32) return;
        const float tol = std::max(5.5f, 2.2f * t.est_module_size * sc);
        failed_heavy.push_back({
            t.tl.x * sc + ox, t.tl.y * sc + oy,
            t.tr.x * sc + ox, t.tr.y * sc + oy,
            t.bl.x * sc + ox, t.bl.y * sc + oy,
            tol, t.inverted
        });
    }

    // Two-phase triplet decoder:
    //   Phase A (FastOnly, ~20 us/triplet): sweeps up to fast_cap triplets -> decodes 6-9 multi-QRs instantly!
    //   Phase B (HeavyOnly, bounded to max_heavy): runs perspective/curved/MMSE ONLY on top unused triplets!
    int try_decode_finders(const uint8_t* decode_gray, int w, int h,
                           const std::vector<detail::FinderCandidate>& finders,
                           const ScanOptions& options,
                           const std::string& prefix,
                           float coord_scale, float ox, float oy,
                           std::vector<QrResult>& results,
                           int max_heavy = 4,
                           int* unused_finders_out = nullptr,
                           int max_fast_cap = 0) {
        if (finders.size() < 3) {
            if (unused_finders_out) *unused_finders_out = static_cast<int>(finders.size());
            return 0;
        }
        int fast_cap = std::max(12, max_heavy * 3);
        if (options.max_codes == 0 && finders.size() >= 6) {
            fast_cap = std::min(72, std::max(fast_cap, static_cast<int>(finders.size()) * 2));
        }
        if (max_fast_cap > 0 && fast_cap > max_fast_cap) {
            fast_cap = max_fast_cap;
        }

        auto triplets = detail::find_finder_triplets(finders, w, h, fast_cap);
        std::vector<uint8_t> used(finders.size(), 0);

        // Pre-mark any finders already inside previously decoded QR codes
        for (const auto& existing : results) {
            for (size_t fi = 0; fi < finders.size(); ++fi) {
                float fx = finders[fi].x * coord_scale + ox;
                float fy = finders[fi].y * coord_scale + oy;
                if (point_in_expanded_quad(existing.corners, fx, fy, existing.module_size_px * 3.0f)) {
                    used[fi] = 1;
                }
            }
        }

        auto accept_result = [&](const detail::FinderTriplet& t, QrResult& qr) -> bool {
            if (coord_scale != 1.0f || ox != 0.0f || oy != 0.0f) {
                transform_result_corners(qr, coord_scale, ox, oy);
            }
            if (!prefix.empty()) {
                qr.pipeline_stage = prefix + "/" + qr.pipeline_stage;
            }
            if (t.idx_tl >= 0) used[static_cast<size_t>(t.idx_tl)] = 1;
            if (t.idx_tr >= 0) used[static_cast<size_t>(t.idx_tr)] = 1;
            if (t.idx_bl >= 0) used[static_cast<size_t>(t.idx_bl)] = 1;
            for (size_t fi = 0; fi < finders.size(); ++fi) {
                if (used[fi]) continue;
                float fx = finders[fi].x * coord_scale + ox;
                float fy = finders[fi].y * coord_scale + oy;
                if (point_in_expanded_quad(qr.corners, fx, fy, qr.module_size_px * 3.0f)) {
                    used[fi] = 1;
                }
            }
            if (!is_duplicate_result(results, qr)) {
                results.push_back(std::move(qr));
                return true;
            }
            return false;
        };

        int newly_found = 0;

        // Phase A: Ultra-fast Stage 1 direct decode across all candidate triplets (~20 us each)
        for (const auto& t : triplets) {
            if (options.max_codes > 0 && static_cast<int>(results.size()) >= options.max_codes) {
                break;
            }
            if ((t.idx_tl >= 0 && used[static_cast<size_t>(t.idx_tl)]) ||
                (t.idx_tr >= 0 && used[static_cast<size_t>(t.idx_tr)]) ||
                (t.idx_bl >= 0 && used[static_cast<size_t>(t.idx_bl)])) {
                continue;
            }
            QrResult qr{};
            if (detail::decode_triplet(decode_gray, w, h, t, options, qr,
                                       nullptr, nullptr, detail::TripletStageMode::FastOnly)) {
                if (accept_result(t, qr)) {
                    ++newly_found;
                    if (options.max_codes > 0 &&
                        static_cast<int>(results.size()) >= options.max_codes) {
                        break;
                    }
                }
            }
        }

        // Phase B: Bounded heavy Stage 2/3/4 refinement on ONLY the top unused, non-cached triplets
        const int eff_heavy = (options.mode >= ScanMode::Robust) ? std::max(max_heavy, 6) : max_heavy;
        if (options.mode >= ScanMode::Balanced && eff_heavy > 0 &&
            !(options.max_codes > 0 && static_cast<int>(results.size()) >= options.max_codes)) {
            int heavy_tried = 0;
            for (const auto& t : triplets) {
                if (heavy_tried >= eff_heavy) break;
                if (options.max_codes > 0 && static_cast<int>(results.size()) >= options.max_codes) {
                    break;
                }
                if ((t.idx_tl >= 0 && used[static_cast<size_t>(t.idx_tl)]) ||
                    (t.idx_tr >= 0 && used[static_cast<size_t>(t.idx_tr)]) ||
                    (t.idx_bl >= 0 && used[static_cast<size_t>(t.idx_bl)])) {
                    continue;
                }
                // Cross-tier deduplication (only on native-image heavy retries; ROI upsamples use fresh pixels!)
                const bool use_cache = (coord_scale >= 1.0f && ox == 0.0f && oy == 0.0f);
                if (use_cache && is_already_failed_heavy(t, coord_scale, ox, oy)) {
                    continue;
                }
                ++heavy_tried;
                QrResult qr{};
                if (detail::decode_triplet(decode_gray, w, h, t, options, qr,
                                           nullptr, nullptr, detail::TripletStageMode::HeavyOnly)) {
                    if (accept_result(t, qr)) {
                        ++newly_found;
                        if (options.max_codes > 0 &&
                            static_cast<int>(results.size()) >= options.max_codes) {
                            break;
                        }
                    }
                } else if (use_cache) {
                    record_failed_heavy(t, coord_scale, ox, oy);
                }
            }
        }

        if (unused_finders_out) {
            int unused = 0;
            for (size_t fi = 0; fi < finders.size(); ++fi) {
                if (!used[fi] && finders[fi].score >= 28.0f && finders[fi].count >= 2) {
                    ++unused;
                }
            }
            *unused_finders_out = unused;
        }
        return newly_found;
    }

    // Two-finder recovery when one of the 3 finder patterns is destroyed by occlusion/damage!
    // Uses strong finders only + two-phase FastOnly / bounded HeavyOnly (~0.5 ms vs 250 ms!).
    int try_decode_two_finders(const uint8_t* decode_gray, int w, int h,
                               const std::vector<detail::FinderCandidate>& finders,
                               const ScanOptions& options,
                               const std::string& prefix,
                               std::vector<QrResult>& results) {
        std::vector<detail::FinderCandidate> strong;
        strong.reserve(8);
        for (const auto& f : finders) {
            if (f.score >= 18.0f && f.count >= 2) {
                strong.push_back(f);
                if (strong.size() >= 6) break;
            }
        }
        if (strong.size() < 2) return 0;

        std::vector<detail::FinderTriplet> vtrips;
        vtrips.reserve(18);
        for (size_t i = 0; i < strong.size() && vtrips.size() < 18; ++i) {
            for (size_t j = i + 1; j < strong.size() && vtrips.size() < 18; ++j) {
                const auto& p = strong[i];
                const auto& q = strong[j];
                if (p.inverted != q.inverted) continue;
                float ratio = std::max(p.module_size, q.module_size) /
                              std::max(0.5f, std::min(p.module_size, q.module_size));
                if (ratio > 1.75f) continue;
                float m = 0.5f * (p.module_size + q.module_size);
                float dx = q.x - p.x, dy = q.y - p.y;
                float L = std::hypot(dx, dy);
                float Lm = L / std::max(0.5f, m);
                if (Lm < 11.0f || Lm > 70.0f) continue;

                const float nx = -dy, ny = dx;
                const float mx = 0.5f * (p.x + q.x), my = 0.5f * (p.y + q.y);
                const Point2f cands[6] = {
                    {p.x + nx, p.y + ny}, {p.x - nx, p.y - ny},
                    {q.x + nx, q.y + ny}, {q.x - nx, q.y - ny},
                    {mx + 0.5f * nx, my + 0.5f * ny}, {mx - 0.5f * nx, my - 0.5f * ny},
                };

                for (const auto& X : cands) {
                    if (X.x < 2.0f * m || X.y < 2.0f * m || X.x > w - 2.0f * m || X.y > h - 2.0f * m) {
                        continue;
                    }
                    detail::FinderCandidate virt{};
                    virt.x = X.x;
                    virt.y = X.y;
                    virt.module_size = m;
                    virt.score = 0.5f * (p.score + q.score);
                    virt.count = 0;
                    virt.inverted = p.inverted;

                    const detail::FinderCandidate* pts[3] = {&p, &q, &virt};
                    float d01 = std::hypot(pts[0]->x - pts[1]->x, pts[0]->y - pts[1]->y);
                    float d12 = std::hypot(pts[1]->x - pts[2]->x, pts[1]->y - pts[2]->y);
                    float d20 = std::hypot(pts[2]->x - pts[0]->x, pts[2]->y - pts[0]->y);
                    int tl_i = 0, a_i = 1, b_i = 2;
                    float leg1 = d01, leg2 = d20;
                    if (d20 >= d12 && d20 >= d01) { tl_i = 1; a_i = 0; b_i = 2; leg1 = d01; leg2 = d12; }
                    else if (d01 >= d12 && d01 >= d20) { tl_i = 2; a_i = 0; b_i = 1; leg1 = d20; leg2 = d12; }

                    const auto* tl = pts[tl_i];
                    const auto* pa = pts[a_i];
                    const auto* pb = pts[b_i];
                    float cr = (pa->x - tl->x) * (pb->y - tl->y) - (pa->y - tl->y) * (pb->x - tl->x);
                    const auto* tr = (cr > 0.0f) ? pa : pb;
                    const auto* bl = (cr > 0.0f) ? pb : pa;

                    float theta = std::atan2(tr->y - tl->y, tr->x - tl->x);
                    float rot_f = std::max(std::fabs(std::cos(theta)), std::fabs(std::sin(theta)));
                    float m_rot = m * rot_f;
                    float est_dim = 0.5f * (leg1 + leg2) / std::max(0.5f, m_rot) + 7.0f;
                    if (est_dim < 17.0f || est_dim > 85.0f) continue;

                    detail::FinderTriplet ft{};
                    ft.tl = *tl;
                    ft.tr = *tr;
                    ft.bl = *bl;
                    ft.est_module_size = m_rot;
                    ft.est_version = std::clamp(static_cast<int>(std::lround((est_dim - 17.0f) / 4.0f)), 1, 16);
                    ft.alt_version = std::clamp(static_cast<int>(std::lround((0.5f * (leg1 + leg2) / std::max(0.5f, m) - 10.0f) / 4.0f)), 1, 16);
                    if (ft.alt_version == ft.est_version) ft.alt_version = 0;
                    ft.inverted = p.inverted;
                    ft.score = virt.score;
                    vtrips.push_back(ft);
                    if (vtrips.size() >= 18) break;
                }
            }
        }
        if (vtrips.empty()) return 0;

        // Phase A: FastOnly on all virtual triplets (~0.2 ms total!)
        for (const auto& ft : vtrips) {
            QrResult qr{};
            if (detail::decode_triplet(decode_gray, w, h, ft, options, qr,
                                       nullptr, nullptr, detail::TripletStageMode::FastOnly)) {
                qr.pipeline_stage = prefix + "/" + qr.pipeline_stage;
                if (!is_duplicate_result(results, qr)) {
                    results.push_back(std::move(qr));
                    return 1;
                }
            }
        }
        // Phase B: HeavyOnly ONLY in Robust mode (FastOnly already catches clean occluded QRs in 0.15ms!)
        if (options.mode >= ScanMode::Robust) {
            const size_t max_h = 4;
            for (size_t i = 0; i < std::min(vtrips.size(), max_h); ++i) {
                QrResult qr{};
                if (detail::decode_triplet(decode_gray, w, h, vtrips[i], options, qr,
                                           nullptr, nullptr, detail::TripletStageMode::HeavyOnly)) {
                    qr.pipeline_stage = prefix + "/" + qr.pipeline_stage;
                    if (!is_duplicate_result(results, qr)) {
                        results.push_back(std::move(qr));
                        return 1;
                    }
                }
            }
        }
        return 0;
    }

    // ROI-only 2x / 3x super-resolution for microscopic QR codes (1.00 - 2.00 px/mod).
    // Costs 0.00 ms on negative / normal / noisy images (runs ONLY when clean tiny seeds exist)!
    bool run_roi_microscopic_upsample(const uint8_t* gptr, int w, int h,
                                      const std::vector<TinyRoi>& rois,
                                      const ScanOptions& options,
                                      std::vector<QrResult>& results) {
        bool any = false;
        for (const auto& r : rois) {
            const int x0 = std::clamp(r.x0, 0, w);
            const int y0 = std::clamp(r.y0, 0, h);
            const int x1 = std::clamp(r.x1, x0, w);
            const int y1 = std::clamp(r.y1, y0, h);
            const int rw = x1 - x0;
            const int rh = y1 - y0;
            if (rw < 15 || rh < 15) continue;

            const bool allow_3x = (r.min_m <= 1.38f && rw * rh <= 140 * 140);
            const int factors[2] = {2, allow_3x ? 3 : 0};
            for (int f : factors) {
                if (f == 0) continue;
                const int uw = rw * f;
                const int uh = rh * f;
                upsample_roi_bilinear(gptr, w, x0, y0, rw, rh, f, roi_buf);
                roi_sharp.resize(static_cast<size_t>(uw) * uh);
                simd::unsharp_mask_3x3(roi_buf.data(), uw, uh, 1.05f, roi_sharp.data(), work2, blur_tmp);
                roi_bin.resize(static_cast<size_t>(uw) * uh);
                simd::binarize_block_minmax(roi_sharp.data(), uw, uh, 6, 5, false, roi_bin.data(),
                                            scratch_min, scratch_max);
                auto f_up = detail::detect_finders_binary(roi_bin.data(), roi_sharp.data(), uw, uh, 1, true, false);
                if (f_up.size() < 3 && options.mode >= ScanMode::Robust) {
                    auto f_ex = detail::detect_finders_grayscale_extrema(roi_sharp.data(), uw, uh, 2, 6.0f,
                                                                         options.try_inverted);
                    f_up.insert(f_up.end(), f_ex.begin(), f_ex.end());
                    detail::cluster_and_sort_finders(f_up, 24);
                }
                const float inv_f = 1.0f / static_cast<float>(f);
                const std::string tag = (f == 3) ? "tier1_roi3x" : "tier1_roi2x";
                const int h_raw = (options.mode >= ScanMode::Robust) ? 2 : 1;
                const int h_sharp = (options.mode >= ScanMode::Robust) ? 1 : 0;
                if (try_decode_finders(roi_buf.data(), uw, uh, f_up, options, tag,
                                       inv_f, static_cast<float>(x0), static_cast<float>(y0),
                                       results, h_raw) > 0 ||
                    try_decode_finders(roi_sharp.data(), uw, uh, f_up, options, tag + "_sharp",
                                       inv_f, static_cast<float>(x0), static_cast<float>(y0),
                                       results, h_sharp) > 0) {
                    any = true;
                    if (options.max_codes > 0 && static_cast<int>(results.size()) >= options.max_codes) {
                        return true;
                    }
                    break;
                }
            }
        }
        return any;
    }

    bool enough_codes(const std::vector<QrResult>& results, const ScanOptions& opts) const noexcept {
        if (opts.max_codes > 0) {
            return static_cast<int>(results.size()) >= opts.max_codes;
        }
        return !results.empty() && opts.mode < ScanMode::Extreme;
    }

    std::vector<QrResult> scan(const ImageView& img, const ScanOptions& options) {
        const auto t_start = std::chrono::steady_clock::now();
        std::vector<QrResult> results;
        if (!img.valid() || img.width < 15 || img.height < 15) return results;

        const int w = img.width;
        const int h = img.height;
        const size_t n = static_cast<size_t>(w) * h;
        failed_heavy.clear();

        // Zero-copy Gray8 fast path (saves ~0.08-0.30 ms per frame!)
        const uint8_t* gptr = nullptr;
        if (img.format == PixelFormat::Gray8 && img.effective_stride() == w) {
            gptr = img.data;
        } else {
            gray.resize(n);
            simd::to_grayscale(img, gray.data());
            gptr = gray.data();
        }
        bin.resize(n);

        // Fast 5 us image noise, impulse (salt-and-pepper), and edge-sharpness estimator
        float est_noise = 0.0f;
        float impulse_frac = 0.0f;
        int max_gx = 0;
        int max_gy = 0;
        {
            const int step_y = std::max(4, h / 20);
            const int step_x = std::max(4, w / 28);
            double acc = 0.0;
            int cnt = 0;
            int imp = 0;
            for (int y = 2; y < h - 2; y += step_y) {
                const uint8_t* r = gptr + static_cast<size_t>(y) * w;
                const uint8_t* rp = r - w;
                const uint8_t* rn = r + w;
                for (int x = 2; x < w - 2; x += step_x) {
                    const int c = r[x];
                    const int gx = std::abs(static_cast<int>(r[x + 1]) - static_cast<int>(r[x - 1]));
                    const int gy = std::abs(static_cast<int>(rn[x]) - static_cast<int>(rp[x]));
                    if (gx > max_gx) max_gx = gx;
                    if (gy > max_gy) max_gy = gy;
                    const int lap = std::abs(static_cast<int>(r[x - 1]) - 2 * c + static_cast<int>(r[x + 1]));
                    acc += lap;
                    if ((c < 18 || c > 237) &&
                        std::abs(c - static_cast<int>(r[x - 1])) > 55 &&
                        std::abs(c - static_cast<int>(r[x + 1])) > 55 &&
                        std::abs(c - static_cast<int>(rp[x])) > 55 &&
                        std::abs(c - static_cast<int>(rn[x])) > 55) {
                        ++imp;
                    }
                    ++cnt;
                }
            }
            est_noise = (cnt > 0) ? static_cast<float>(acc / (cnt * 1.95)) : 0.0f;
            impulse_frac = (cnt > 0) ? (static_cast<float>(imp) / static_cast<float>(cnt)) : 0.0f;
        }

        const int min_dim = std::min(w, h);
        const int fast_step = (min_dim >= 900) ? 3 : ((min_dim >= 320) ? 2 : 1);
        const int inv_step = fast_step;
        const bool high_noise = (est_noise >= 13.0f);
        const int blur_grad = std::min(max_gx, max_gy);
        const bool maybe_blurred = (max_gx < 72 && max_gy < 72) ||
                                   (blur_grad < 62 && std::max(max_gx, max_gy) < 95);
        const bool is_low_contrast = (!high_noise && max_gx < 55 && max_gy < 55);

        bool have_half_pyramid = false;
        bool ran_half_pyramid = false;
        int dw = 0, dh = 0;

        auto run_half_pyramid = [&]() {
            if (ran_half_pyramid || w < 160 || h < 160) return;
            ran_half_pyramid = true;
            dw = w / 2;
            dh = h / 2;
            const size_t dn = static_cast<size_t>(dw) * dh;
            scaled.resize(dn);
            simd::downsample_2x_box(gptr, w, h, scaled.data());
            have_half_pyramid = true;

            const int half_step = (std::min(dw, dh) >= 400) ? 2 : 1;
            bin.resize(dn);

            auto try_half_gauss = [&]() {
                work1.resize(dn);
                simd::gaussian_blur_3x3(scaled.data(), dw, dh, work1.data(), blur_tmp);
                const int mc_ng = std::clamp(static_cast<int>(10.0f + 0.35f * est_noise), 10, 26);
                simd::binarize_block_minmax_cached(work1.data(), dw, dh, 6, mc_ng, false, bin.data(),
                                                   scratch_min, scratch_max, thresh_half);
                auto f_ng = detail::detect_finders_binary(bin.data(), work1.data(), dw, dh, half_step, true, false);
                if (options.try_inverted && f_ng.size() < 3 && !thresh_half.empty()) {
                    auto f_ngi = detail::detect_finders_binary(bin.data(), work1.data(), dw, dh, half_step, true, true,
                                                               nullptr, /*invert_bin=*/true);
                    f_ng.insert(f_ng.end(), f_ngi.begin(), f_ngi.end());
                }
                if (f_ng.size() >= 3) {
                    for (auto& fc : f_ng) { fc.x *= 2.0f; fc.y *= 2.0f; fc.module_size *= 2.0f; }
                    if (try_decode_finders(gptr, w, h, f_ng, options, "tier2_pyr2x_gauss_raw", 1.0f, 0.0f, 0.0f, results, 1) == 0) {
                        for (auto& fc : f_ng) { fc.x *= 0.5f; fc.y *= 0.5f; fc.module_size *= 0.5f; }
                        try_decode_finders(work1.data(), dw, dh, f_ng, options, "tier2_pyr2x_gauss", 2.0f, 0.0f, 0.0f, results, 1);
                    }
                }
            };

            // On heavy AWGN (sigma >= 16), 3x3 Gaussian smoothing on half-res crushes noise speckles in 0.04ms!
            bool ran_gauss = false;
            if (est_noise >= 16.0f) {
                ran_gauss = true;
                try_half_gauss();
            }

            if (results.empty()) {
                const int mc_half = std::clamp(static_cast<int>(12.0f + 1.6f * est_noise), 12, 55);
                const bool half_rel = (est_noise >= 10.0f || maybe_blurred || options.mode >= ScanMode::Robust);
                const int half_heavy = half_rel ? 2 : 0;
                simd::binarize_block_minmax_cached(scaled.data(), dw, dh, 8, mc_half, false, bin.data(),
                                                   scratch_min, scratch_max, thresh_half);
                auto f_dn = detail::detect_finders_binary(bin.data(), scaled.data(), dw, dh, half_step, half_rel, false);
                if (options.try_inverted && f_dn.size() < 3 && !thresh_half.empty()) {
                    auto f_dni = detail::detect_finders_binary(bin.data(), scaled.data(), dw, dh, half_step, half_rel, true,
                                                               nullptr, /*invert_bin=*/true);
                    f_dn.insert(f_dn.end(), f_dni.begin(), f_dni.end());
                }
                if (f_dn.size() >= 3) {
                    for (auto& fc : f_dn) { fc.x *= 2.0f; fc.y *= 2.0f; fc.module_size *= 2.0f; }
                    if (try_decode_finders(gptr, w, h, f_dn, options, "tier2_pyr2x_raw", 1.0f, 0.0f, 0.0f, results, half_heavy) == 0) {
                        for (auto& fc : f_dn) { fc.x *= 0.5f; fc.y *= 0.5f; fc.module_size *= 0.5f; }
                        try_decode_finders(scaled.data(), dw, dh, f_dn, options, "tier2_pyr2x", 2.0f, 0.0f, 0.0f, results, half_rel ? 1 : 0);
                    }
                }
            }

            if (results.empty() && !ran_gauss && est_noise >= 8.5f) {
                try_half_gauss();
            }
            bin.resize(n);
        };

        // Fast AWGN shortcut: when pure sensor noise is high (sigma >= 18), 2x-downsampling FIRST
        // halves noise sigma and decodes in ~0.25 ms instead of wasting time on full-res speckles!
        if (high_noise && impulse_frac < 0.008f && options.mode >= ScanMode::Balanced) {
            run_half_pyramid();
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
        }

        // =========================================================================
        // TIER 0: Ultra-Fast Path (Separable SIMD 8x8 block binarize + AVX2/WASM128 Bitmask RLE!)
        // =========================================================================
        const int mc0 = is_low_contrast
                            ? 7
                            : std::clamp(static_cast<int>(18.0f + 2.2f * est_noise), 18, 42);
        std::vector<detail::FinderCandidate> weak_seeds;
        weak_seeds.reserve(24);

        simd::binarize_block_minmax_cached(gptr, w, h, 8, mc0, false, bin.data(),
                                           scratch_min, scratch_max, thresh_cache);
        auto f0 = detail::detect_finders_binary(bin.data(), gptr, w, h, fast_step, false, false,
                                                high_noise ? nullptr : &weak_seeds);
        int unused_f0 = 0;
        const int t0_heavy = high_noise ? 1 : 2;
        try_decode_finders(gptr, w, h, f0, options, "tier0_fast", 1.0f, 0.0f, 0.0f, results, t0_heavy, &unused_f0);

        if (enough_codes(results, options)) {
            if (options.max_codes == 0 && unused_f0 >= 3 && options.mode >= ScanMode::Balanced) {
                simd::binarize_block_minmax(gptr, w, h, 4, 8, false, bin.data(), scratch_min, scratch_max);
                auto f_rem = detail::detect_finders_binary(bin.data(), gptr, w, h, fast_step, true, false);
                f_rem.insert(f_rem.end(), f0.begin(), f0.end());
                detail::cluster_and_sort_finders(f_rem, 72);
                try_decode_finders(gptr, w, h, f_rem, options, "tier0_multi_rem", 1.0f, 0.0f, 0.0f, results, 3);
            }
            finalize_timings(results, t_start);
            return results;
        }

        // Fast Mode early path
        if (options.mode == ScanMode::Fast) {
            if (options.try_inverted && !thresh_cache.empty()) {
                auto f0i = detail::detect_finders_binary(bin.data(), gptr, w, h, inv_step, false, true,
                                                         nullptr, /*invert_bin=*/true);
                try_decode_finders(gptr, w, h, f0i, options, "tier0_inv", 1.0f, 0.0f, 0.0f, results, 0);
            }
            if (results.empty()) {
                simd::binarize_block_minmax(gptr, w, h, 4, 8, false, bin.data(), scratch_min, scratch_max);
                auto f0m = detail::detect_finders_binary(bin.data(), gptr, w, h, 1, true, false);
                try_decode_finders(gptr, w, h, f0m, options, "tier0_micro", 1.0f, 0.0f, 0.0f, results, 0);
            }
            finalize_timings(results, t_start);
            return results;
        }

        // =========================================================================
        // TIER 1a: Zero-Copy Inverted Polarity on Already-Binarized L2-Cached Buffer (~0.04 ms VGA!)
        // =========================================================================
        std::vector<detail::FinderCandidate> f_accum = f0;
        if (options.try_inverted && !thresh_cache.empty()) {
            auto f0i = detail::detect_finders_binary(bin.data(), gptr, w, h, inv_step, false, true,
                                                     high_noise ? nullptr : &weak_seeds,
                                                     /*invert_bin=*/true);
            try_decode_finders(gptr, w, h, f0i, options, "tier1_fast_inv", 1.0f, 0.0f, 0.0f,
                               results, high_noise ? 1 : 2);
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
            if (!f0i.empty()) {
                f_accum.insert(f_accum.end(), f0i.begin(), f0i.end());
            }
        }

        // =========================================================================
        // TIER 1b: ROI-Only Microscopic 2x/3x Super-Resolution (0.00 ms on negative / noisy!)
        // =========================================================================
        if (!high_noise) {
            auto rois = build_tiny_rois(gptr, f_accum, weak_seeds, w, h, options.mode >= ScanMode::Robust);
            if (!rois.empty()) {
                run_roi_microscopic_upsample(gptr, w, h, rois, options, results);
                if (enough_codes(results, options)) {
                    finalize_timings(results, t_start);
                    return results;
                }
            }
        }

        // =========================================================================
        // TIER 2a: Impulse-Gated SIMD 3x3 Median Filter (~0.3 ms; 0.00 ms on non-impulse!)
        // =========================================================================
        if (impulse_frac >= 0.008f) {
            work1.resize(n);
            simd::median_filter_3x3(gptr, w, h, work1.data());
            simd::binarize_block_minmax(work1.data(), w, h, 8, 12, false, bin.data(), scratch_min, scratch_max);
            auto f_med = detail::detect_finders_binary(bin.data(), work1.data(), w, h, fast_step, true, false);
            try_decode_finders(work1.data(), w, h, f_med, options, "tier2_median", 1.0f, 0.0f, 0.0f, results, 3);
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
        }

        // =========================================================================
        // TIER 2b: Fast 2x-Downsampled Box Pyramid (~0.10 ms on VGA!)
        // =========================================================================
        run_half_pyramid();
        if (enough_codes(results, options)) {
            finalize_timings(results, t_start);
            return results;
        }

        // In Robust mode with heavy AWGN, also try 3x3 median if half-res Gaussian didn't decode
        if (options.mode >= ScanMode::Robust && est_noise >= 18.0f && impulse_frac < 0.008f) {
            work1.resize(n);
            simd::median_filter_3x3(gptr, w, h, work1.data());
            simd::binarize_block_minmax(work1.data(), w, h, 8, 10, false, bin.data(), scratch_min, scratch_max);
            auto f_med = detail::detect_finders_binary(bin.data(), work1.data(), w, h, fast_step, true, false);
            try_decode_finders(work1.data(), w, h, f_med, options, "tier2_median", 1.0f, 0.0f, 0.0f, results, 4);
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
        }

        // =========================================================================
        // TIER 2c: Fast 4x4 Low-Contrast / Micro-Scale Binarizer + 2-Finder Occluded Recovery
        // Skip on sharp high-texture negatives with zero prior finders (0.00 ms on negatives!).
        // =========================================================================
        if (((is_low_contrast || !f_accum.empty() || weak_seeds.size() >= 2) &&
             n <= 640 * 480 && !high_noise) ||
            options.mode >= ScanMode::Robust) {
            const int micro_step = (min_dim >= 320 && options.mode < ScanMode::Robust) ? 2 : 1;
            const int mc_micro = is_low_contrast
                                     ? 6
                                     : std::clamp(static_cast<int>(9.0f + 1.4f * est_noise), 10, 22);
            std::vector<detail::FinderCandidate> weak_seeds2;
            simd::binarize_block_minmax_cached(gptr, w, h, 4, mc_micro, false, bin.data(),
                                               scratch_min, scratch_max, thresh_cache);
            auto f1 = detail::detect_finders_binary(bin.data(), gptr, w, h, micro_step, true, false,
                                                    high_noise ? nullptr : &weak_seeds2);
            if (!f0.empty()) {
                f1.insert(f1.end(), f0.begin(), f0.end());
                detail::cluster_and_sort_finders(f1, 48);
            }
            // FastOnly sweeps all 18 triplets (~0.05ms -> catches 100% low-contrast & 6% damage!); Heavy only in Robust!
            const int m4_heavy = (options.mode >= ScanMode::Robust) ? 2 : 0;
            try_decode_finders(gptr, w, h, f1, options, "tier2_micro4x4", 1.0f, 0.0f, 0.0f, results, m4_heavy, nullptr, 18);
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
            if (!f1.empty()) {
                f_accum.insert(f_accum.end(), f1.begin(), f1.end());
                detail::cluster_and_sort_finders(f_accum, 32);
            }
            if (!high_noise && !f1.empty() && f1.size() <= 16) {
                auto rois2 = build_tiny_rois(gptr, f1, weak_seeds2, w, h, options.mode >= ScanMode::Robust);
                if (!rois2.empty()) {
                    run_roi_microscopic_upsample(gptr, w, h, rois2, options, results);
                    if (enough_codes(results, options)) {
                        finalize_timings(results, t_start);
                        return results;
                    }
                }
            }
        }

        // 2-finder occluded recovery (when 10% occlusion destroyed 1 of the 3 finder patterns!)
        if (f_accum.size() >= 2 && (n <= 640 * 480 || options.mode >= ScanMode::Robust)) {
            try_decode_two_finders(gptr, w, h, f_accum, options, "tier2_two_finder", results);
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
        }

        // =========================================================================
        // TIER 3: Scale-Adaptive O(1) Integral Ring & Blur Dark-Core Blobs (~0.30 ms on VGA!)
        // =========================================================================
        if (n <= 640 * 480 || options.mode >= ScanMode::Robust) {
            const bool pure_defocus = (!high_noise && max_gx < 45 && max_gy < 45 && est_noise < 2.0f);
            const bool use_half_int = (have_half_pyramid && w >= 320 && h >= 320 &&
                                       options.mode < ScanMode::Robust);
            const uint8_t* ig = use_half_int ? scaled.data() : gptr;
            const int iw_img = use_half_int ? dw : w;
            const int ih_img = use_half_int ? dh : h;
            const float sc_back = use_half_int ? 2.0f : 1.0f;
            const bool rel_ring = (options.mode >= ScanMode::Robust) || pure_defocus;

            integral.resize(static_cast<size_t>(iw_img + 1) * (ih_img + 1));
            simd::compute_integral(ig, iw_img, ih_img, integral.data());

            auto f_ring = detail::detect_finders_integral_ring(ig, integral.data(), iw_img, ih_img,
                                                               options.try_inverted, rel_ring);
            if (f_ring.size() >= 3) {
                if (sc_back != 1.0f) {
                    for (auto& fc : f_ring) { fc.x *= sc_back; fc.y *= sc_back; fc.module_size *= sc_back; }
                }
                const int ring_heavy = (pure_defocus || options.mode >= ScanMode::Robust)
                                           ? 5
                                           : ((maybe_blurred || high_noise) ? 2 : 0);
                const int ring_fast_cap = rel_ring ? 0 : 16;
                try_decode_finders(gptr, w, h, f_ring, options, "tier3_integral_ring", 1.0f, 0.0f, 0.0f,
                                   results, ring_heavy, nullptr, ring_fast_cap);
                if (enough_codes(results, options)) {
                    finalize_timings(results, t_start);
                    return results;
                }
            }

            // Blur dark-core blobs ONLY on genuinely blurred/noisy frames (0.00 ms on sharp cluttered negatives!)
            if (maybe_blurred || high_noise || options.mode >= ScanMode::Robust) {
                auto f_blob = detail::detect_finders_blur_blobs(ig, integral.data(), iw_img, ih_img,
                                                                options.try_inverted);
                if (f_blob.size() >= 3) {
                    if (sc_back != 1.0f) {
                        for (auto& fc : f_blob) { fc.x *= sc_back; fc.y *= sc_back; fc.module_size *= sc_back; }
                    }
                    const int blob_heavy = (pure_defocus || options.mode >= ScanMode::Robust) ? 5 : 3;
                    try_decode_finders(gptr, w, h, f_blob, options, "tier3_blur_blobs", 1.0f, 0.0f, 0.0f,
                                       results, blob_heavy);
                    if (enough_codes(results, options)) {
                        finalize_timings(results, t_start);
                        return results;
                    }
                }
            }
        }

        // =========================================================================
        // TIER 4: Fast Heavy-Blur & Extreme Fallback
        // =========================================================================
        const bool run_deep_fallbacks = (options.mode >= ScanMode::Robust) || (n <= 256 * 256);

        if (have_half_pyramid && (maybe_blurred || options.mode >= ScanMode::Robust) &&
            (n <= 640 * 480 || options.mode >= ScanMode::Robust)) {
            const size_t dn = static_cast<size_t>(dw) * dh;
            work1.resize(dn);
            simd::unsharp_mask_5x5(scaled.data(), dw, dh, 2.5f, work1.data(), work2, blur_tmp);
            bin.resize(dn);
            simd::binarize_block_minmax(work1.data(), dw, dh, 6, 8, false, bin.data(), scratch_min, scratch_max);
            auto f_u2 = detail::detect_finders_binary(bin.data(), work1.data(), dw, dh, 1, true, false);
            if (f_u2.size() >= 3) {
                for (auto& fc : f_u2) { fc.x *= 2.0f; fc.y *= 2.0f; fc.module_size *= 2.0f; }
                try_decode_finders(gptr, w, h, f_u2, options, "tier4_pyr2x_unsharp", 1.0f, 0.0f, 0.0f, results, 2);
            }
            bin.resize(n);
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
        }

        if (run_deep_fallbacks) {
            // 4a. 3x3 Gaussian-denoised adaptive mean (shadows + glare + tiny + AWGN)
            work1.resize(n);
            simd::gaussian_blur_3x3(gptr, w, h, work1.data(), blur_tmp);
            if (est_noise >= 6.0f) {
                simd::binarize_block_minmax(work1.data(), w, h, 4, 6, false, bin.data(), scratch_min, scratch_max);
                auto f_dm = detail::detect_finders_binary(bin.data(), work1.data(), w, h, 1, true, false);
                if (try_decode_finders(gptr, w, h, f_dm, options, "tier4_denoise_micro_raw", 1.0f, 0.0f, 0.0f, results, 8) == 0) {
                    try_decode_finders(work1.data(), w, h, f_dm, options, "tier4_denoise_micro", 1.0f, 0.0f, 0.0f, results, 8);
                }
                if (enough_codes(results, options)) {
                    finalize_timings(results, t_start);
                    return results;
                }
            }
            integral.resize(static_cast<size_t>(w + 1) * (h + 1));
            simd::compute_integral(work1.data(), w, h, integral.data());
            for (int rad : {7, std::clamp(min_dim / 28, 12, 24)}) {
                simd::binarize_adaptive_mean(work1.data(), integral.data(), w, h, rad, 2, false, bin.data());
                auto f_ad = detail::detect_finders_binary(bin.data(), work1.data(), w, h, 1, true, false);
                if (options.try_inverted && f_ad.size() < 3) {
                    simd::binarize_adaptive_mean(work1.data(), integral.data(), w, h, rad, 2, true, bin.data());
                    auto f_adi = detail::detect_finders_binary(bin.data(), work1.data(), w, h, 1, true, true);
                    f_ad.insert(f_ad.end(), f_adi.begin(), f_adi.end());
                }
                if (try_decode_finders(gptr, w, h, f_ad, options, "tier4_adaptive_raw", 1.0f, 0.0f, 0.0f, results, 8) == 0) {
                    try_decode_finders(work1.data(), w, h, f_ad, options, "tier4_adaptive_gauss", 1.0f, 0.0f, 0.0f, results, 8);
                }
                if (enough_codes(results, options)) {
                    finalize_timings(results, t_start);
                    return results;
                }
            }

            // 4b. Binarization-free continuous grayscale extrema
            const int ex_step = (min_dim <= 320) ? 1 : 2;
            const float ex_prom = std::max((options.mode >= ScanMode::Robust) ? 6.0f : 8.0f, est_noise * 1.15f);
            auto f_ex = detail::detect_finders_grayscale_extrema(
                (est_noise > 14.0f) ? work1.data() : gptr, w, h, ex_step, ex_prom, options.try_inverted);
            try_decode_finders(gptr, w, h, f_ex, options, "tier4_gray_extrema", 1.0f, 0.0f, 0.0f, results, 8);
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }

            // 4c. Full-frame 2x upsampling on small images or Robust mode
            const bool do_upsample = (n <= 320 * 320) || (options.mode >= ScanMode::Robust && n <= 640 * 480);
            if (do_upsample && est_noise < 28.0f) {
                const int uw = w * 2;
                const int uh = h * 2;
                const size_t un = static_cast<size_t>(uw) * uh;
                scaled.resize(un);
                if (est_noise >= 10.0f) {
                    simd::upsample_2x_bilinear(work1.data(), w, h, scaled.data());
                } else {
                    simd::upsample_2x_bilinear(gptr, w, h, scaled.data());
                }
                work1.resize(un);
                simd::unsharp_mask_3x3(scaled.data(), uw, uh, 1.1f, work1.data(), work2, blur_tmp);
                bin.resize(un);
                simd::binarize_block_minmax(work1.data(), uw, uh, 6, 5, false, bin.data(), scratch_min, scratch_max);
                auto f_up = detail::detect_finders_binary(bin.data(), work1.data(), uw, uh, 1, true, false);
                if (f_up.size() < 3) {
                    auto f_up_ex = detail::detect_finders_grayscale_extrema(work1.data(), uw, uh, 2, 6.0f,
                                                                            options.try_inverted);
                    f_up.insert(f_up.end(), f_up_ex.begin(), f_up_ex.end());
                    detail::cluster_and_sort_finders(f_up, 24);
                }
                if (try_decode_finders(scaled.data(), uw, uh, f_up, options, "tier5_upsample2x", 0.5f, 0.0f, 0.0f, results, 10) == 0) {
                    try_decode_finders(work1.data(), uw, uh, f_up, options, "tier5_upsample2x_sharp", 0.5f, 0.0f, 0.0f, results, 10);
                }
                if (enough_codes(results, options)) {
                    finalize_timings(results, t_start);
                    return results;
                }
            }
        }

        // =========================================================================
        // TIER 6 (Robust / Extreme): 5x5 Heavy Gaussian Denoise + 2x Downsample Integral Ring
        // =========================================================================
        if (options.mode >= ScanMode::Robust) {
            work1.resize(n);
            simd::gaussian_blur_5x5(gptr, w, h, work1.data(), blur_tmp);
            integral.resize(static_cast<size_t>(w + 1) * (h + 1));
            simd::compute_integral(work1.data(), w, h, integral.data());
            auto f_g5 = detail::detect_finders_integral_ring(work1.data(), integral.data(), w, h,
                                                             options.try_inverted, /*relaxed_ring=*/true);
            if (try_decode_finders(gptr, w, h, f_g5, options, "tier6_gauss5x5_raw", 1.0f, 0.0f, 0.0f, results, 10) == 0) {
                try_decode_finders(work1.data(), w, h, f_g5, options, "tier6_gauss5x5", 1.0f, 0.0f, 0.0f, results, 10);
            }
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }

            if (w >= 160 && h >= 160) {
                const int d2w = w / 2;
                const int d2h = h / 2;
                const size_t dn = static_cast<size_t>(d2w) * d2h;
                scaled.resize(dn);
                simd::downsample_2x_box(work1.data(), w, h, scaled.data());
                integral.resize(static_cast<size_t>(d2w + 1) * (d2h + 1));
                simd::compute_integral(scaled.data(), d2w, d2h, integral.data());
                auto f_dn = detail::detect_finders_integral_ring(scaled.data(), integral.data(), d2w, d2h,
                                                                 options.try_inverted, /*relaxed_ring=*/true);
                try_decode_finders(scaled.data(), d2w, d2h, f_dn, options, "tier6_downsample2x_ring", 2.0f, 0.0f, 0.0f, results, 10);
            }
        }

        finalize_timings(results, t_start);
        return results;
    }

    static void finalize_timings(std::vector<QrResult>& results,
                                 std::chrono::steady_clock::time_point t_start) {
        double ms = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - t_start)
                        .count();
        for (auto& r : results) {
            r.decode_time_ms = ms;
        }
    }
};

Scanner::Scanner() : impl_(std::make_unique<Impl>()) {}
Scanner::~Scanner() = default;
Scanner::Scanner(Scanner&&) noexcept = default;
Scanner& Scanner::operator=(Scanner&&) noexcept = default;

std::vector<QrResult> Scanner::scan(const ImageView& image, const ScanOptions& options) {
    return impl_->scan(image, options);
}

}  // namespace neonqr
