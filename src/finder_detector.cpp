#include "finder_detector.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "neonqr/simd.hpp"

#if defined(NEONQR_SIMD_AVX2)
#include <immintrin.h>
#elif defined(NEONQR_SIMD_SSE)
#include <emmintrin.h>
#elif defined(NEONQR_SIMD_WASM128)
#include <wasm_simd128.h>
#endif

namespace neonqr::detail {

namespace {

// Fast integer-gated, edge-to-edge threshold-bias-invariant 1:1:3:1:1 ratio test.
inline bool check_ratio_binary(const int c[5], bool relaxed_tiny) noexcept {
    const int total = c[0] + c[1] + c[2] + c[3] + c[4];
    if (total < 7) return false;
    // Ultra-fast 2-cycle integer pre-filter: center bar c[2] must be ~3/7 of total
    if (c[2] * 3 < total || c[2] * 7 > total * 5) return false;
    if (total < 14) {
        if (c[2] < 2) return false;
        if (!relaxed_tiny && total <= 10 && (c[0] > 3 || c[1] > 3 || c[3] > 3 || c[4] > 3)) {
            return false;
        }
    }

    const float e1 = static_cast<float>(c[0] + c[1]);
    const float e2 = static_cast<float>(c[1] + c[2]);
    const float e3 = static_cast<float>(c[2] + c[3]);
    const float e4 = static_cast<float>(c[3] + c[4]);
    const float m = (e1 + e2 + e3 + e4) * (1.0f / 12.0f);
    if (m < 0.85f) return false;

    const float tol2 = relaxed_tiny ? (0.78f * m + 0.65f) : (0.58f * m + 0.50f);
    const float tol4 = relaxed_tiny ? (1.28f * m + 0.70f) : (0.95f * m + 0.55f);
    if (std::fabs(e1 - 2.0f * m) > tol2 || std::fabs(e4 - 2.0f * m) > tol2) return false;
    if (std::fabs(e2 - 4.0f * m) > tol4 || std::fabs(e3 - 4.0f * m) > tol4) return false;

    const float lo = 0.30f * m - 0.60f;
    const float hi = (relaxed_tiny ? 2.15f : 1.90f) * m + 0.75f;
    if (c[0] < lo || c[1] < lo || c[3] < lo || c[4] < lo) return false;
    if (c[0] > hi || c[1] > hi || c[3] > hi || c[4] > hi) return false;
    if (c[2] < (relaxed_tiny ? 1.65f : 1.90f) * m - 0.60f || c[2] > 4.4f * m + 0.75f) return false;
    return true;
}

inline bool check_ratio_float(const float w[5], float& out_m) noexcept {
    float total = w[0] + w[1] + w[2] + w[3] + w[4];
    if (total < 5.5f) return false;
    float m = total / 7.0f;
    float tol1 = std::max(0.45f, m * 0.52f);
    float tol3 = std::max(0.85f, m * 1.15f);
    if (std::fabs(w[0] - m) > tol1) return false;
    if (std::fabs(w[1] - m) > tol1) return false;
    if (std::fabs(w[2] - 3.0f * m) > tol3) return false;
    if (std::fabs(w[3] - m) > tol1) return false;
    if (std::fabs(w[4] - m) > tol1) return false;
    out_m = m;
    return true;
}

// Single-load SIMD bitmask RLE extractor (32 px/load AVX2, 16 px/load SSE/WASM128).
// Extracts ALL run boundaries inside each vector register via edge bitmask + ctz without reloading!
inline int scan_row_runs_simd(const uint8_t* row, int w, int* run_start, int* run_len,
                              bool& first_dark) noexcept {
    if (w <= 0) {
        first_dark = false;
        return 0;
    }
    uint32_t prev_bit = (row[0] != 0) ? 1U : 0U;
    first_dark = (prev_bit != 0);
    int run_st = 0;
    int nruns = 0;
    int x = 0;

#if defined(NEONQR_SIMD_AVX2)
    const __m256i vzero = _mm256_setzero_si256();
    for (; x + 32 <= w; x += 32) {
        __m256i v = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row + x));
        uint32_t mask = ~static_cast<uint32_t>(_mm256_movemask_epi8(_mm256_cmpeq_epi8(v, vzero)));
        uint32_t edges = mask ^ ((mask << 1) | prev_bit);
        prev_bit = mask >> 31;
        while (edges) {
            int pos = x + __builtin_ctz(edges);
            run_start[nruns] = run_st;
            run_len[nruns] = pos - run_st;
            ++nruns;
            run_st = pos;
            edges &= edges - 1;
        }
    }
#elif defined(NEONQR_SIMD_SSE)
    const __m128i vzero = _mm_setzero_si128();
    for (; x + 16 <= w; x += 16) {
        __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(row + x));
        uint32_t mask = (static_cast<uint32_t>(_mm_movemask_epi8(_mm_cmpeq_epi8(v, vzero))) ^ 0xFFFFU) & 0xFFFFU;
        uint32_t edges = (mask ^ ((mask << 1) | prev_bit)) & 0xFFFFU;
        prev_bit = mask >> 15;
        while (edges) {
            int pos = x + __builtin_ctz(edges);
            run_start[nruns] = run_st;
            run_len[nruns] = pos - run_st;
            ++nruns;
            run_st = pos;
            edges &= edges - 1;
        }
    }
#elif defined(NEONQR_SIMD_WASM128)
    const v128_t vzero = wasm_i8x16_splat(0);
    for (; x + 16 <= w; x += 16) {
        v128_t v = wasm_v128_load(row + x);
        uint32_t mask = (static_cast<uint32_t>(wasm_i8x16_bitmask(wasm_i8x16_eq(v, vzero))) ^ 0xFFFFU) & 0xFFFFU;
        uint32_t edges = (mask ^ ((mask << 1) | prev_bit)) & 0xFFFFU;
        prev_bit = mask >> 15;
        while (edges) {
            int pos = x + __builtin_ctz(edges);
            run_start[nruns] = run_st;
            run_len[nruns] = pos - run_st;
            ++nruns;
            run_st = pos;
            edges &= edges - 1;
        }
    }
#endif
    for (; x < w; ++x) {
        uint32_t b = (row[x] != 0) ? 1U : 0U;
        if (b != prev_bit) {
            run_start[nruns] = run_st;
            run_len[nruns] = x - run_st;
            ++nruns;
            run_st = x;
            prev_bit = b;
        }
    }
    run_start[nruns] = run_st;
    run_len[nruns] = w - run_st;
    return nruns + 1;
}

// Generic binary cross-check along step (dx, dy) from a dark pixel (x, y).
inline bool cross_check_dir_bin(const uint8_t* bin, int w, int h,
                                int start_x, int start_y, int dx, int dy,
                                int max_run, int c[5], float& out_center_off,
                                uint8_t dark_val = 255) noexcept {
    if (start_x < 0 || start_x >= w || start_y < 0 || start_y >= h) return false;
    if (bin[static_cast<size_t>(start_y) * w + start_x] != dark_val) return false;

    const int max_center = 3 * max_run + 3;
    int x = start_x, y = start_y, cnt = 0;
    while (x >= 0 && x < w && y >= 0 && y < h && bin[static_cast<size_t>(y) * w + x] == dark_val) {
        if (++cnt > max_center) return false;
        x -= dx; y -= dy;
    }
    int c2b = cnt;
    if (x < 0 || x >= w || y < 0 || y >= h) return false;

    cnt = 0;
    while (x >= 0 && x < w && y >= 0 && y < h && bin[static_cast<size_t>(y) * w + x] != dark_val) {
        if (++cnt > max_run) return false;
        x -= dx; y -= dy;
    }
    if (x < 0 || x >= w || y < 0 || y >= h) return false;
    int c1 = cnt;

    cnt = 0;
    while (x >= 0 && x < w && y >= 0 && y < h && bin[static_cast<size_t>(y) * w + x] == dark_val) {
        if (++cnt > max_run) return false;
        x -= dx; y -= dy;
    }
    int c0 = cnt;
    if (c0 == 0) return false;

    x = start_x + dx;
    y = start_y + dy;
    cnt = 0;
    while (x >= 0 && x < w && y >= 0 && y < h && bin[static_cast<size_t>(y) * w + x] == dark_val) {
        if (++cnt > max_center) return false;
        x += dx; y += dy;
    }
    int c2f = cnt;
    if (x < 0 || x >= w || y < 0 || y >= h) return false;

    cnt = 0;
    while (x >= 0 && x < w && y >= 0 && y < h && bin[static_cast<size_t>(y) * w + x] != dark_val) {
        if (++cnt > max_run) return false;
        x += dx; y += dy;
    }
    if (x < 0 || x >= w || y < 0 || y >= h) return false;
    int c3 = cnt;

    cnt = 0;
    while (x >= 0 && x < w && y >= 0 && y < h && bin[static_cast<size_t>(y) * w + x] == dark_val) {
        if (++cnt > max_run) return false;
        x += dx; y += dy;
    }
    int c4 = cnt;
    if (c4 == 0) return false;

    c[0] = c0; c[1] = c1; c[2] = c2b + c2f; c[3] = c3; c[4] = c4;
    float c_run = static_cast<float>(c2f - (c2b - 1)) * 0.5f;
    float c_all = static_cast<float>((c2f + c3 + c4) - (c2b - 1 + c1 + c0)) * 0.5f;
    out_center_off = 0.5f * (c_run + c_all);
    return true;
}

inline void add_or_merge_candidate(std::vector<FinderCandidate>& list,
                                   float cx, float cy, float m, float score,
                                   bool inverted) {
    for (auto& f : list) {
        if (f.inverted != inverted) continue;
        float dist_lim = std::max(3.0f, std::max(f.module_size, m) * 2.2f);
        float dx = f.x - cx;
        float dy = f.y - cy;
        if (dx * dx + dy * dy <= dist_lim * dist_lim &&
            std::fabs(f.module_size - m) <= std::max(1.5f, 0.55f * std::max(f.module_size, m))) {
            float w_old = static_cast<float>(f.count);
            float w_new = w_old + 1.0f;
            f.x = (f.x * w_old + cx) / w_new;
            f.y = (f.y * w_old + cy) / w_new;
            f.module_size = (f.module_size * w_old + m) / w_new;
            f.score = std::max(f.score, score);
            f.count += 1;
            return;
        }
    }
    if (list.size() >= 192) {
        auto rank = [](const FinderCandidate& a) {
            return a.score * (1.0f + 0.25f * std::min(a.count, 10));
        };
        auto mid = list.begin() + 96;
        std::nth_element(list.begin(), mid, list.end(),
                         [&](const FinderCandidate& a, const FinderCandidate& b) {
                             return rank(a) > rank(b);
                         });
        list.resize(96);
    }
    FinderCandidate fc{};
    fc.x = cx;
    fc.y = cy;
    fc.module_size = m;
    fc.score = score;
    fc.count = 1;
    fc.inverted = inverted;
    list.push_back(fc);
}

inline int32_t rect_sum(const int32_t* integral, int iw, int w, int h,
                        int x0, int y0, int x1, int y1) noexcept {
    x0 = std::clamp(x0, 0, w);
    y0 = std::clamp(y0, 0, h);
    x1 = std::clamp(x1, 0, w);
    y1 = std::clamp(y1, 0, h);
    if (x1 <= x0 || y1 <= y0) return 0;
    return integral[static_cast<size_t>(y1) * iw + x1] -
           integral[static_cast<size_t>(y1) * iw + x0] -
           integral[static_cast<size_t>(y0) * iw + x1] +
           integral[static_cast<size_t>(y0) * iw + x0];
}

}  // namespace

float eval_finder_ring_score(const uint8_t* gray, int w, int h,
                             float cx, float cy, float m, bool inverted) noexcept {
    if (m < 0.8f) return -1e9f;
    if (cx < 2.0f * m || cx > w - 1 - 2.0f * m || cy < 2.0f * m || cy > h - 1 - 2.0f * m) {
        return -1e9f;
    }

    constexpr float COS8[8] = {1.0f, 0.70710678f, 0.0f, -0.70710678f,
                               -1.0f, -0.70710678f, 0.0f, 0.70710678f};
    constexpr float SIN8[8] = {0.0f, 0.70710678f, 1.0f, 0.70710678f,
                               0.0f, -0.70710678f, -1.0f, -0.70710678f};

    const float sign = inverted ? -1.0f : 1.0f;
    float best_score = -1e9f;

    // Test both axis-aligned m (0/90 deg) and rotation-corrected 0.76*m (30..45 deg where H/V width = m/cos(theta)!)
    const float scales[2] = {m, m * 0.76f};
    for (int si = 0; si < 2; ++si) {
        float ms = scales[si];
        if (ms < 0.75f) continue;

        float core_sum = sample_gray_bilinear(gray, w, h, cx, cy);
        for (int k = 0; k < 8; k += 2) {
            core_sum += sample_gray_bilinear(gray, w, h, cx + 0.75f * ms * COS8[k], cy + 0.75f * ms * SIN8[k]);
        }
        float core_mean = core_sum * 0.2f;

        // si==0 checks axis-aligned square (rot=0); si==1 checks 45-deg rotated square (rot=1)
        int rot = si;
        float white_sum = 0.0f;
        float outer_sum = 0.0f;
        int n_pts = 0;
        for (int k = 0; k < 8; ++k) {
            bool is_corner = ((k + rot) & 1) != 0;
            float rw = is_corner ? (2.75f * ms) : (2.0f * ms);
            float ro = is_corner ? (4.05f * ms) : (3.0f * ms);
            float wx = cx + rw * COS8[k];
            float wy = cy + rw * SIN8[k];
            float ox = cx + ro * COS8[k];
            float oy = cy + ro * SIN8[k];
            if (ox < 0.0f || ox > w - 1 || oy < 0.0f || oy > h - 1) continue;
            white_sum += sample_gray_bilinear(gray, w, h, wx, wy);
            outer_sum += sample_gray_bilinear(gray, w, h, ox, oy);
            ++n_pts;
        }
        if (n_pts < 6) continue;
        float white_mean = white_sum / static_cast<float>(n_pts);
        float outer_mean = outer_sum / static_cast<float>(n_pts);
        float c_in = sign * (white_mean - core_mean);
        float c_out = sign * (white_mean - outer_mean);
        float s = std::min(c_in, c_out) + 0.35f * (c_in + c_out);
        if (s > best_score) best_score = s;
    }
    return best_score;
}

void refine_finder_subpixel(const uint8_t* gray, int w, int h, FinderCandidate& fc) noexcept {
    float cx = fc.x;
    float cy = fc.y;
    float m = fc.module_size;
    if (m < 0.9f || cx < 3.0f * m || cx > w - 1 - 3.0f * m || cy < 3.0f * m || cy > h - 1 - 3.0f * m) {
        return;
    }

    float s_core = sample_gray_bilinear(gray, w, h, cx, cy);
    float s_ring = 0.25f * (sample_gray_bilinear(gray, w, h, cx + 2.0f * m, cy) +
                            sample_gray_bilinear(gray, w, h, cx - 2.0f * m, cy) +
                            sample_gray_bilinear(gray, w, h, cx, cy + 2.0f * m) +
                            sample_gray_bilinear(gray, w, h, cx, cy - 2.0f * m));
    float sign = fc.inverted ? -1.0f : 1.0f;
    float contrast = sign * (s_ring - s_core);
    if (contrast < 4.0f) return;

    float thresh = 0.5f * (s_core + s_ring);

    for (int iter = 0; iter < 2; ++iter) {
        float sum_w = 0.0f;
        float sum_x = 0.0f;
        float sum_y = 0.0f;
        float rad = std::min(2.0f * m, 24.0f);
        float step = std::max(0.5f, rad / 6.0f);
        for (float dy = -rad; dy <= rad + 1e-4f; dy += step) {
            for (float dx = -rad; dx <= rad + 1e-4f; dx += step) {
                if (dx * dx + dy * dy > rad * rad) continue;
                float val = sample_gray_bilinear(gray, w, h, cx + dx, cy + dy);
                float weight = sign * (thresh - val);
                if (weight > 0.0f) {
                    sum_w += weight;
                    sum_x += weight * (cx + dx);
                    sum_y += weight * (cy + dy);
                }
            }
        }
        if (sum_w > 1e-3f) {
            float nx = sum_x / sum_w;
            float ny = sum_y / sum_w;
            if (std::fabs(nx - cx) <= 1.2f * m && std::fabs(ny - cy) <= 1.2f * m) {
                cx = nx;
                cy = ny;
            }
        }
    }

    fc.x = cx;
    fc.y = cy;
    float new_score = eval_finder_ring_score(gray, w, h, cx, cy, m, fc.inverted);
    if (new_score > 0.0f) {
        fc.score = std::max(fc.score, new_score);
    }
}

std::vector<FinderCandidate> detect_finders_binary(
    const uint8_t* bin, const uint8_t* gray, int w, int h,
    int row_step, bool relaxed_tiny, bool inverted,
    std::vector<FinderCandidate>* weak_seeds_out,
    bool invert_bin) {
    std::vector<FinderCandidate> out;
    if (w < 15 || h < 15) return out;
    if (row_step < 1) row_step = 1;
    const uint8_t dark_val = invert_bin ? 0 : 255;

    // Zero-heap-alloc O(1) spatial hash grid (16x16 px cells) using flat intrusive linked list!
    static constexpr int kCell = 16;
    static constexpr int kMaxOut = 192;
    const int gw = (w / kCell) + 1;
    const int gh = (h / kCell) + 1;
    const size_t gsz = static_cast<size_t>(gw) * gh;
    thread_local std::vector<int> grid_head;
    if (grid_head.size() < gsz) {
        grid_head.assign(gsz, -1);
    }
    int node_next[kMaxOut];
    int touched_cells[kMaxOut];
    int n_touched = 0;

    auto cell_x = [&](float x) noexcept { return std::clamp(static_cast<int>(x) / kCell, 0, gw - 1); };
    auto cell_y = [&](float y) noexcept { return std::clamp(static_cast<int>(y) / kCell, 0, gh - 1); };

    auto try_absorb = [&](float hx, float hy, float mh) -> bool {
        if (out.empty()) return false;
        const float rx = 2.0f * mh + 1.5f;
        const float ry = 2.6f * mh + 1.5f;
        const int x0 = cell_x(hx - rx), x1 = cell_x(hx + rx);
        const int y0 = cell_y(hy - ry), y1 = cell_y(hy + ry);
        for (int cy = y0; cy <= y1; ++cy) {
            const int* row_h = grid_head.data() + static_cast<size_t>(cy) * gw;
            for (int cx = x0; cx <= x1; ++cx) {
                for (int idx = row_h[cx]; idx >= 0; idx = node_next[idx]) {
                    FinderCandidate& f = out[static_cast<size_t>(idx)];
                    const float lim = std::max(f.module_size, mh);
                    if (std::fabs(hx - f.x) < 1.25f * lim + 1.0f &&
                        std::fabs(hy - f.y) < 2.0f * lim + 1.0f &&
                        mh < 1.85f * f.module_size && f.module_size < 1.85f * mh) {
                        ++f.count;
                        return true;
                    }
                }
            }
        }
        return false;
    };

    auto add_confirmed = [&](float cx, float cy, float m, float score) {
        if (!out.empty()) {
            const float rad = 1.6f * m + 1.5f;
            const int x0 = cell_x(cx - rad), x1 = cell_x(cx + rad);
            const int y0 = cell_y(cy - rad), y1 = cell_y(cy + rad);
            for (int gy = y0; gy <= y1; ++gy) {
                const int* row_h = grid_head.data() + static_cast<size_t>(gy) * gw;
                for (int gx = x0; gx <= x1; ++gx) {
                    for (int idx = row_h[gx]; idx >= 0; idx = node_next[idx]) {
                        FinderCandidate& f = out[static_cast<size_t>(idx)];
                        const float lim = std::max(f.module_size, m);
                        if (std::fabs(cx - f.x) < 1.0f * lim + 1.5f &&
                            std::fabs(cy - f.y) < 1.0f * lim + 1.5f &&
                            m < 1.8f * f.module_size && f.module_size < 1.8f * m) {
                            const float n = static_cast<float>(f.count);
                            f.x = (f.x * n + cx) / (n + 1.0f);
                            f.y = (f.y * n + cy) / (n + 1.0f);
                            f.module_size = (f.module_size * n + m) / (n + 1.0f);
                            f.score = std::max(f.score, score);
                            ++f.count;
                            return;
                        }
                    }
                }
            }
        }
        if (static_cast<int>(out.size()) >= kMaxOut) return;
        const int new_idx = static_cast<int>(out.size());
        FinderCandidate fc{};
        fc.x = cx;
        fc.y = cy;
        fc.module_size = m;
        fc.score = score;
        fc.count = 1;
        fc.inverted = inverted;
        out.push_back(fc);
        const int cell_idx = cell_y(cy) * gw + cell_x(cx);
        if (grid_head[static_cast<size_t>(cell_idx)] == -1) {
            touched_cells[n_touched++] = cell_idx;
        }
        node_next[new_idx] = grid_head[static_cast<size_t>(cell_idx)];
        grid_head[static_cast<size_t>(cell_idx)] = new_idx;
    };

    size_t weak_lo = 0;
    auto add_weak_seed = [&](float wx, float wy, float wm, int cur_row) {
        if (!weak_seeds_out || wm > 2.15f) return;
        const float dead_y = static_cast<float>(cur_row) - 24.0f;
        while (weak_lo < weak_seeds_out->size() && (*weak_seeds_out)[weak_lo].y < dead_y) ++weak_lo;
        for (size_t i = weak_lo; i < weak_seeds_out->size(); ++i) {
            auto& f = (*weak_seeds_out)[i];
            if (f.inverted == inverted &&
                std::fabs(wx - f.x) < 4.0f * wm + 2.0f &&
                std::fabs(wy - f.y) < 4.0f * wm + 2.0f) {
                ++f.count;
                return;
            }
        }
        if (weak_seeds_out->size() < 24) {
            FinderCandidate fc{};
            fc.x = wx;
            fc.y = wy;
            fc.module_size = wm;
            fc.score = 10.0f;
            fc.count = 1;
            fc.inverted = inverted;
            weak_seeds_out->push_back(fc);
        }
    };

    thread_local std::vector<int> run_start, run_len;
    run_start.resize(static_cast<size_t>(w) + 1);
    run_len.resize(static_cast<size_t>(w) + 1);

    for (int y = row_step / 2; y < h; y += row_step) {
        const uint8_t* row = bin + static_cast<size_t>(y) * w;
        bool first_dark = false;
        const int nruns = scan_row_runs_simd(row, w, run_start.data(), run_len.data(), first_dark);
        if (invert_bin) first_dark = !first_dark;

        // Slide over every 5-run dark-light-dark-light-dark window
        for (int i = first_dark ? 0 : 1; i + 4 < nruns; i += 2) {
            int s[5] = {
                run_len[static_cast<size_t>(i)],
                run_len[static_cast<size_t>(i + 1)],
                run_len[static_cast<size_t>(i + 2)],
                run_len[static_cast<size_t>(i + 3)],
                run_len[static_cast<size_t>(i + 4)],
            };
            if (!check_ratio_binary(s, relaxed_tiny)) continue;

            const int total = s[0] + s[1] + s[2] + s[3] + s[4];
            const float mh = static_cast<float>(total) * (1.0f / 7.0f);
            const float hx = static_cast<float>(run_start[static_cast<size_t>(i + 2)]) +
                             static_cast<float>(s[2]) * 0.5f;
            const float hy = static_cast<float>(y) + 0.5f;

            // Fast O(1) spatial absorb BEFORE expensive vertical/horizontal/diagonal/ring checks!
            if (try_absorb(hx, hy, mh)) continue;

            const int ix = std::clamp(static_cast<int>(hx), 0, w - 1);
            const int max_run = static_cast<int>(std::ceil(mh * 3.0f)) + 2;

            // 1. Vertical cross-check
            int sv[5];
            float off_v = 0.0f;
            if (!cross_check_dir_bin(bin, w, h, ix, y, 0, 1, max_run, sv, off_v, dark_val)) {
                continue;
            }
            const int total_v = sv[0] + sv[1] + sv[2] + sv[3] + sv[4];
            if (5 * std::abs(total_v - total) >= 3 * total || !check_ratio_binary(sv, relaxed_tiny)) {
                // Only record tiny weak seed if vertical 5-run actually spanned a plausible QR finder size!
                if (mh <= 2.35f && total_v >= 6 && total_v <= 24 && sv[2] >= 2) {
                    add_weak_seed(hx, hy + off_v, mh, y);
                }
                continue;
            }
            const float mv = static_cast<float>(total_v) * (1.0f / 7.0f);
            const float cy = static_cast<float>(y) + 0.5f + off_v;
            const int iy = std::clamp(static_cast<int>(cy), 0, h - 1);

            // 2. Refined horizontal cross-check at vertical center
            int sh[5];
            float off_h = 0.0f;
            const int max_run2 = static_cast<int>(std::ceil(std::max(mh, mv) * 3.0f)) + 2;
            if (!cross_check_dir_bin(bin, w, h, ix, iy, 1, 0, max_run2, sh, off_h, dark_val)) {
                add_weak_seed(hx, cy, 0.5f * (mh + mv), y);
                continue;
            }
            const int total_h = sh[0] + sh[1] + sh[2] + sh[3] + sh[4];
            if (5 * std::abs(total_h - total) >= 3 * total || !check_ratio_binary(sh, relaxed_tiny)) {
                add_weak_seed(hx, cy, 0.5f * (mh + mv), y);
                continue;
            }
            const float mh2 = static_cast<float>(total_h) * (1.0f / 7.0f);
            const float cx = static_cast<float>(ix) + 0.5f + off_h;
            const float m = 0.5f * (mv + mh2);

            // 3. Rotation-invariant diagonal cross-check (crushes false positives in textured backgrounds!)
            if (m >= 1.75f && !relaxed_tiny) {
                int sd[5];
                float off_d = 0.0f;
                const int icx = std::clamp(static_cast<int>(cx), 0, w - 1);
                if (!cross_check_dir_bin(bin, w, h, icx, iy, 1, 1, max_run2, sd, off_d, dark_val) ||
                    !check_ratio_binary(sd, true)) {
                    add_weak_seed(cx, cy, m, y);
                    continue;
                }
            }

            const float ring = gray ? eval_finder_ring_score(gray, w, h, cx, cy, m, inverted) : 20.0f;
            if (ring > 5.5f || (relaxed_tiny && ring > 4.5f)) {
                add_confirmed(cx, cy, m, ring);
            }
        }
    }

    // Reset only touched spatial-grid cells in O(out.size())!
    for (int ti = 0; ti < n_touched; ++ti) {
        grid_head[static_cast<size_t>(touched_cells[ti])] = -1;
    }

    cluster_and_sort_finders(out, 72);
    if (gray) {
        const size_t n_ref = std::min<size_t>(out.size(), 36);
        for (size_t i = 0; i < n_ref; ++i) {
            refine_finder_subpixel(gray, w, h, out[i]);
        }
        cluster_and_sort_finders(out, 72);
    }
    return out;
}

namespace {

inline float find_subpixel_crossing(const uint8_t* line, int step_bytes, int i0, int i1,
                                    float target, bool rising) noexcept {
    if (i0 >= i1) return static_cast<float>(i0);
    for (int i = i0; i < i1; ++i) {
        float v0 = static_cast<float>(line[static_cast<size_t>(i) * step_bytes]);
        float v1 = static_cast<float>(line[static_cast<size_t>(i + 1) * step_bytes]);
        if ((rising && v0 <= target && v1 >= target) ||
            (!rising && v0 >= target && v1 <= target)) {
            float dv = v1 - v0;
            if (std::fabs(dv) < 1e-4f) return static_cast<float>(i) + 0.5f;
            float frac = std::clamp((target - v0) / dv, 0.0f, 1.0f);
            return static_cast<float>(i) + frac;
        }
    }
    return 0.5f * static_cast<float>(i0 + i1);
}

struct ExtremaPt {
    int pos;
    float val;
    bool is_max;
};

// Zero-allocation extrema extractor into fixed/preallocated buffer.
inline int extract_line_extrema_buf(const uint8_t* start, int step_bytes, int len,
                                    float prom, ExtremaPt* out, int max_out) noexcept {
    if (len < 7 || max_out <= 0) return 0;
    int cnt = 0;

    int cur_min_pos = 0, cur_max_pos = 0;
    float cur_min = static_cast<float>(start[0]);
    float cur_max = cur_min;
    int mode = 0;

    for (int i = 1; i < len && cnt < max_out - 1; ++i) {
        float v = static_cast<float>(start[static_cast<size_t>(i) * step_bytes]);
        if (mode == 0) {
            if (v < cur_min) { cur_min = v; cur_min_pos = i; }
            if (v > cur_max) { cur_max = v; cur_max_pos = i; }
            if (cur_max - cur_min >= prom) {
                if (cur_min_pos < cur_max_pos) {
                    out[cnt++] = {cur_min_pos, cur_min, false};
                    mode = 1;
                } else {
                    out[cnt++] = {cur_max_pos, cur_max, true};
                    mode = -1;
                }
            }
        } else if (mode == 1) {
            if (v >= cur_max) {
                cur_max = v;
                cur_max_pos = i;
            } else if (cur_max - v >= prom) {
                out[cnt++] = {cur_max_pos, cur_max, true};
                cur_min = v;
                cur_min_pos = i;
                mode = -1;
            }
        } else {
            if (v <= cur_min) {
                cur_min = v;
                cur_min_pos = i;
            } else if (v - cur_min >= prom) {
                out[cnt++] = {cur_min_pos, cur_min, false};
                cur_max = v;
                cur_max_pos = i;
                mode = 1;
            }
        }
    }
    if (cnt < max_out) {
        if (mode == 1) out[cnt++] = {cur_max_pos, cur_max, true};
        else if (mode == -1) out[cnt++] = {cur_min_pos, cur_min, false};
    }
    return cnt;
}

inline void extract_line_extrema(const uint8_t* start, int step_bytes, int len,
                                 float prom, std::vector<ExtremaPt>& out) {
    out.resize(static_cast<size_t>(std::min(len, 512)));
    int n = extract_line_extrema_buf(start, step_bytes, len, prom, out.data(),
                                     static_cast<int>(out.size()));
    out.resize(static_cast<size_t>(n));
}

// Zero-allocation vertical 1:1:3:1:1 grayscale verification.
inline bool vertical_grayscale_verify(const uint8_t* gray, int w, int h,
                                      int cx, int cy_est, float m_est, bool inverted,
                                      float& out_cy, float& out_m) noexcept {
    int half = static_cast<int>(std::ceil(m_est * 5.2f)) + 3;
    int y0 = std::max(0, cy_est - half);
    int y1 = std::min(h - 1, cy_est + half);
    int len = y1 - y0 + 1;
    if (len < 7) return false;

    const uint8_t* col_start = gray + static_cast<size_t>(y0) * w + cx;
    ExtremaPt ex[64];
    int ex_n = extract_line_extrema_buf(col_start, w, len, 5.0f, ex, 64);
    if (ex_n < 5) return false;

    int target_local_y = cy_est - y0;
    for (int k = 0; k + 4 < ex_n; ++k) {
        if (ex[k].is_max != inverted) continue;
        if (std::abs(ex[k + 2].pos - target_local_y) > static_cast<int>(std::ceil(m_est * 2.5f)) + 2) {
            continue;
        }
        bool rising01 = !inverted;
        float e01 = find_subpixel_crossing(col_start, w, ex[k].pos, ex[k + 1].pos,
                                           0.5f * (ex[k].val + ex[k + 1].val), rising01);
        float e12 = find_subpixel_crossing(col_start, w, ex[k + 1].pos, ex[k + 2].pos,
                                           0.5f * (ex[k + 1].val + ex[k + 2].val), !rising01);
        float e23 = find_subpixel_crossing(col_start, w, ex[k + 2].pos, ex[k + 3].pos,
                                           0.5f * (ex[k + 2].val + ex[k + 3].val), rising01);
        float e34 = find_subpixel_crossing(col_start, w, ex[k + 3].pos, ex[k + 4].pos,
                                           0.5f * (ex[k + 3].val + ex[k + 4].val), !rising01);

        float w1 = e12 - e01;
        float w2 = e23 - e12;
        float w3 = e34 - e23;
        if (w1 <= 0.4f || w2 <= 1.2f || w3 <= 0.4f) continue;

        float e_left = e01 - w1;
        if (k > 0) {
            float el = find_subpixel_crossing(col_start, w, ex[k - 1].pos, ex[k].pos,
                                              0.5f * (ex[k - 1].val + ex[k].val), !rising01);
            if (e01 - el > 0.35f && e01 - el < w2 * 1.1f) e_left = el;
        }
        float e_right = e34 + w3;
        if (k + 5 < ex_n) {
            float er = find_subpixel_crossing(col_start, w, ex[k + 4].pos, ex[k + 5].pos,
                                              0.5f * (ex[k + 4].val + ex[k + 5].val), rising01);
            if (er - e34 > 0.35f && er - e34 < w2 * 1.1f) e_right = er;
        }

        float widths[5] = {e01 - e_left, w1, w2, w3, e_right - e34};
        float m_v = 0.0f;
        if (check_ratio_float(widths, m_v)) {
            if (std::fabs(m_v - m_est) <= std::max(1.2f, 0.55f * m_est)) {
                out_cy = static_cast<float>(y0) + 0.5f * (e12 + e23);
                out_m = m_v;
                return true;
            }
        }
    }
    return false;
}

}  // namespace

std::vector<FinderCandidate> detect_finders_grayscale_extrema(
    const uint8_t* gray, int w, int h, int row_step,
    float min_prominence, bool try_inverted) {
    std::vector<FinderCandidate> out;
    if (w < 15 || h < 15) return out;
    if (row_step < 1) row_step = 1;

    std::vector<ExtremaPt> ex;
    ex.reserve(256);

    for (int y = row_step / 2; y < h; y += row_step) {
        const uint8_t* row = gray + static_cast<size_t>(y) * w;
        extract_line_extrema(row, 1, w, min_prominence, ex);
        if (ex.size() < 5) continue;

        for (size_t k = 0; k + 4 < ex.size(); ++k) {
            bool inv = ex[k].is_max;
            if (inv && !try_inverted) continue;

            // Check that peak/trough amplitudes are consistent with a finder pattern
            float outer_min_contrast = inv ? std::min(ex[k].val - ex[k + 1].val, ex[k + 4].val - ex[k + 3].val)
                                           : std::min(ex[k + 1].val - ex[k].val, ex[k + 3].val - ex[k + 4].val);
            float center_contrast = inv ? std::min(ex[k + 2].val - ex[k + 1].val, ex[k + 2].val - ex[k + 3].val)
                                        : std::min(ex[k + 1].val - ex[k + 2].val, ex[k + 3].val - ex[k + 2].val);
            if (outer_min_contrast < min_prominence * 0.7f || center_contrast < min_prominence * 0.8f) {
                continue;
            }

            bool rising01 = !inv;
            float e01 = find_subpixel_crossing(row, 1, ex[k].pos, ex[k + 1].pos,
                                               0.5f * (ex[k].val + ex[k + 1].val), rising01);
            float e12 = find_subpixel_crossing(row, 1, ex[k + 1].pos, ex[k + 2].pos,
                                               0.5f * (ex[k + 1].val + ex[k + 2].val), !rising01);
            float e23 = find_subpixel_crossing(row, 1, ex[k + 2].pos, ex[k + 3].pos,
                                               0.5f * (ex[k + 2].val + ex[k + 3].val), rising01);
            float e34 = find_subpixel_crossing(row, 1, ex[k + 3].pos, ex[k + 4].pos,
                                               0.5f * (ex[k + 3].val + ex[k + 4].val), !rising01);

            float w1 = e12 - e01;
            float w2 = e23 - e12;
            float w3 = e34 - e23;
            if (w1 <= 0.45f || w2 <= 1.4f || w3 <= 0.45f) continue;

            // Quick 1:3:1 inner ratio filter before computing outer edges
            float m_in = (w1 + w2 + w3) / 5.0f;
            if (m_in < 0.85f || m_in > static_cast<float>(std::min(w, h)) / 18.0f) continue;
            if (std::fabs(w1 - m_in) > std::max(0.55f, 0.55f * m_in)) continue;
            if (std::fabs(w3 - m_in) > std::max(0.55f, 0.55f * m_in)) continue;
            if (std::fabs(w2 - 3.0f * m_in) > std::max(0.95f, 1.15f * m_in)) continue;

            float e_left = e01 - m_in;
            if (k > 0) {
                float el = find_subpixel_crossing(row, 1, ex[k - 1].pos, ex[k].pos,
                                                  0.5f * (ex[k - 1].val + ex[k].val), !rising01);
                if (e01 - el > 0.35f && e01 - el < w2) e_left = el;
            }
            float e_right = e34 + m_in;
            if (k + 5 < ex.size()) {
                float er = find_subpixel_crossing(row, 1, ex[k + 4].pos, ex[k + 5].pos,
                                                  0.5f * (ex[k + 4].val + ex[k + 5].val), rising01);
                if (er - e34 > 0.35f && er - e34 < w2) e_right = er;
            }

            float widths[5] = {e01 - e_left, w1, w2, w3, e_right - e34};
            float m_h = 0.0f;
            if (!check_ratio_float(widths, m_h)) continue;

            float cx = 0.5f * (e12 + e23);
            int cxi = std::clamp(static_cast<int>(std::lround(cx)), 0, w - 1);

            float cy = static_cast<float>(y);
            float m_v = m_h;
            bool v_ok = vertical_grayscale_verify(gray, w, h, cxi, y, m_h, inv, cy, m_v);
            float m_avg = v_ok ? 0.5f * (m_h + m_v) : m_h;

            float ring = eval_finder_ring_score(gray, w, h, cx, cy, m_avg, inv);
            if ((v_ok && ring > min_prominence * 0.45f) ||
                (!v_ok && ring > min_prominence * 1.4f)) {
                add_or_merge_candidate(out, cx, cy, m_avg, ring, inv);
            }
        }
    }

    cluster_and_sort_finders(out, 48);
    for (auto& fc : out) {
        refine_finder_subpixel(gray, w, h, fc);
    }
    cluster_and_sort_finders(out, 48);
    return out;
}

std::vector<FinderCandidate> detect_finders_integral_ring(
    const uint8_t* gray, const int32_t* integral, int w, int h,
    bool try_inverted, bool relaxed_ring) {
    std::vector<FinderCandidate> out;
    if (w < 24 || h < 24) return out;

    const int iw = w + 1;
    const float max_m = static_cast<float>(std::min(w, h)) / 18.0f;
    static constexpr float SCALES_FAST[] = {2.0f, 3.0f, 4.5f, 6.8f, 10.2f, 15.5f};
    static constexpr float SCALES_FULL[] = {2.0f, 2.8f, 4.0f, 5.8f, 8.5f, 12.5f, 18.0f};
    const float* scales = relaxed_ring ? SCALES_FULL : SCALES_FAST;
    const int n_scales = relaxed_ring ? 7 : 6;
    const float peak_min = relaxed_ring ? 10.0f : 15.0f;
    const float ring_min = relaxed_ring ? 3.0f : 5.5f;
    const size_t max_raw = relaxed_ring ? 96 : 64;
    const size_t max_out = relaxed_ring ? 28 : 18;

    std::vector<FinderCandidate> raw_peaks;
    raw_peaks.reserve(256);
    thread_local std::vector<float> resp;
    thread_local std::vector<uint8_t> inv_flag;

    for (int si = 0; si < n_scales; ++si) {
        const float m = scales[si];
        if (m > max_m) break;
        const int r1 = std::max(1, static_cast<int>(std::lround(1.5f * m)));
        const int r2 = std::max(r1 + 1, static_cast<int>(std::lround(2.5f * m)));
        const int r3 = std::max(r2 + 1, static_cast<int>(std::lround(3.5f * m)));
        const int step = std::max(2, static_cast<int>(std::floor(m * (relaxed_ring ? 1.15f : 1.25f))));

        const float a1 = static_cast<float>((2 * r1) * (2 * r1));
        const float a2 = static_cast<float>((2 * r2) * (2 * r2) - (2 * r1) * (2 * r1));
        const float a3 = static_cast<float>((2 * r3) * (2 * r3) - (2 * r2) * (2 * r2));
        if (a1 <= 0.0f || a2 <= 0.0f || a3 <= 0.0f) continue;

        const float inv_a1 = 1.0f / a1;
        const float inv_a2 = 1.0f / a2;
        const float inv_a3 = 1.0f / a3;

        const int gw = (w - 2 * r3) / step;
        const int gh = (h - 2 * r3) / step;
        if (gw < 3 || gh < 3) continue;

        const size_t gsz = static_cast<size_t>(gw) * gh;
        resp.assign(gsz, 0.0f);
        inv_flag.assign(gsz, 0);

        for (int gy = 0; gy < gh; ++gy) {
            const int y = r3 + gy * step;
            const int32_t* r1_top = integral + static_cast<size_t>(y - r1) * iw;
            const int32_t* r1_bot = integral + static_cast<size_t>(y + r1) * iw;
            const int32_t* r2_top = integral + static_cast<size_t>(y - r2) * iw;
            const int32_t* r2_bot = integral + static_cast<size_t>(y + r2) * iw;
            const int32_t* r3_top = integral + static_cast<size_t>(y - r3) * iw;
            const int32_t* r3_bot = integral + static_cast<size_t>(y + r3) * iw;
            float* r_dst = resp.data() + static_cast<size_t>(gy) * gw;
            uint8_t* i_dst = inv_flag.data() + static_cast<size_t>(gy) * gw;

            for (int gx = 0; gx < gw; ++gx) {
                const int x = r3 + gx * step;
                const int32_t s1 = r1_bot[x + r1] - r1_bot[x - r1] - r1_top[x + r1] + r1_top[x - r1];
                const int32_t s2 = r2_bot[x + r2] - r2_bot[x - r2] - r2_top[x + r2] + r2_top[x - r2];
                const int32_t s3 = r3_bot[x + r3] - r3_bot[x - r3] - r3_top[x + r3] + r3_top[x - r3];

                const float mu_core = static_cast<float>(s1) * inv_a1;
                const float mu_ring = static_cast<float>(s2 - s1) * inv_a2;
                const float mu_outer = static_cast<float>(s3 - s2) * inv_a3;

                const float c_in = mu_ring - mu_core;
                const float c_out = mu_ring - mu_outer;
                if (c_in > 4.5f && c_out > 4.5f) {
                    r_dst[gx] = std::min(c_in, c_out) + 0.3f * (c_in + c_out);
                } else if (try_inverted && c_in < -4.5f && c_out < -4.5f) {
                    const float ci_in = -c_in;
                    const float ci_out = -c_out;
                    r_dst[gx] = std::min(ci_in, ci_out) + 0.3f * (ci_in + ci_out);
                    i_dst[gx] = 1;
                }
            }
        }

        // 3x3 non-maximum suppression on response grid (NO per-peak bilinear calls here -> 40x faster!)
        for (int gy = 1; gy < gh - 1; ++gy) {
            const float* rp = resp.data() + static_cast<size_t>(gy - 1) * gw;
            const float* rc = resp.data() + static_cast<size_t>(gy) * gw;
            const float* rn = resp.data() + static_cast<size_t>(gy + 1) * gw;
            const uint8_t* ic = inv_flag.data() + static_cast<size_t>(gy) * gw;
            for (int gx = 1; gx < gw - 1; ++gx) {
                const float v = rc[gx];
                if (v < peak_min) continue;
                if (rp[gx - 1] > v || rp[gx] > v || rp[gx + 1] > v ||
                    rc[gx - 1] > v || rc[gx + 1] > v ||
                    rn[gx - 1] > v || rn[gx] > v || rn[gx + 1] > v) {
                    continue;
                }

                const float vl = rc[gx - 1], vr = rc[gx + 1];
                const float vt = rp[gx], vb = rn[gx];
                const float ddx = (std::fabs(vl - 2.0f * v + vr) > 1e-3f)
                                      ? std::clamp(0.5f * (vl - vr) / (vl - 2.0f * v + vr), -0.5f, 0.5f)
                                      : 0.0f;
                const float ddy = (std::fabs(vt - 2.0f * v + vb) > 1e-3f)
                                      ? std::clamp(0.5f * (vt - vb) / (vt - 2.0f * v + vb), -0.5f, 0.5f)
                                      : 0.0f;

                FinderCandidate fc{};
                fc.x = static_cast<float>(r3) + (static_cast<float>(gx) + ddx) * static_cast<float>(step);
                fc.y = static_cast<float>(r3) + (static_cast<float>(gy) + ddy) * static_cast<float>(step);
                fc.module_size = m;
                fc.score = v;
                fc.count = 2;
                fc.inverted = (ic[gx] != 0);
                raw_peaks.push_back(fc);
            }
        }
    }

    // Sort raw peaks and ONLY run ring verification + subpixel refinement on top spatial maxima!
    if (raw_peaks.size() > max_raw) {
        std::nth_element(raw_peaks.begin(), raw_peaks.begin() + static_cast<ptrdiff_t>(max_raw), raw_peaks.end(),
                         [](const FinderCandidate& a, const FinderCandidate& b) { return a.score > b.score; });
        raw_peaks.resize(max_raw);
    }
    std::sort(raw_peaks.begin(), raw_peaks.end(),
              [](const FinderCandidate& a, const FinderCandidate& b) { return a.score > b.score; });

    for (const auto& p : raw_peaks) {
        bool merged = false;
        for (auto& existing : out) {
            if (existing.inverted != p.inverted) continue;
            float dist_lim = std::max(3.5f, std::max(existing.module_size, p.module_size) * 2.5f);
            float dx = existing.x - p.x;
            float dy = existing.y - p.y;
            if (dx * dx + dy * dy <= dist_lim * dist_lim) {
                merged = true;
                break;
            }
        }
        if (!merged) {
            float best_m = p.module_size;
            float best_rs = eval_finder_ring_score(gray, w, h, p.x, p.y, p.module_size, p.inverted);
            for (float sm : {0.88f * p.module_size, 1.14f * p.module_size}) {
                float rs = eval_finder_ring_score(gray, w, h, p.x, p.y, sm, p.inverted);
                if (rs > best_rs) {
                    best_rs = rs;
                    best_m = sm;
                }
            }
            if (best_rs > ring_min) {
                FinderCandidate fc = p;
                fc.module_size = best_m;
                fc.score = p.score + 0.5f * best_rs;
                refine_finder_subpixel(gray, w, h, fc);
                out.push_back(fc);
                if (out.size() >= max_out) break;
            }
        }
    }
    return out;
}

std::vector<FinderCandidate> detect_finders_blur_blobs(
    const uint8_t* /*gray*/, const int32_t* integral, int w, int h, bool try_inverted) {
    std::vector<FinderCandidate> out;
    if (w < 32 || h < 32) return out;

    const int iw = w + 1;
    const float max_m = static_cast<float>(std::min(w, h)) / 18.0f;
    // Matches the entire ~6m blurred dark finder mass against its surrounding 10m halo/quiet-zone.
    // Includes 1.8f & 2.4f so half-res 2x pyramids also catch m=4..5px heavy Gaussian blur (sigma=1.05m)!
    static constexpr float SCALES[] = {1.8f, 2.4f, 3.2f, 4.2f, 5.6f, 7.5f, 10.0f, 13.5f};

    std::vector<FinderCandidate> peaks;
    peaks.reserve(128);
    thread_local std::vector<float> resp;
    thread_local std::vector<uint8_t> inv_f;

    for (float m : SCALES) {
        if (m > max_m) break;
        const int r1 = std::max(3, static_cast<int>(std::lround(2.7f * m)));
        const int r2 = std::max(r1 + 3, static_cast<int>(std::lround(4.9f * m)));
        const int step = std::max(2, static_cast<int>(std::floor(m * 1.1f)));
        const int gw = (w - 2 * r2) / step;
        const int gh = (h - 2 * r2) / step;
        if (gw < 3 || gh < 3) continue;

        const float inv_a1 = 1.0f / static_cast<float>((2 * r1) * (2 * r1));
        const float inv_a2 = 1.0f / static_cast<float>((2 * r2) * (2 * r2) - (2 * r1) * (2 * r1));
        resp.assign(static_cast<size_t>(gw) * gh, 0.0f);
        inv_f.assign(static_cast<size_t>(gw) * gh, 0);

        for (int gy = 0; gy < gh; ++gy) {
            const int y = r2 + gy * step;
            const int32_t* r1_top = integral + static_cast<size_t>(y - r1) * iw;
            const int32_t* r1_bot = integral + static_cast<size_t>(y + r1) * iw;
            const int32_t* r2_top = integral + static_cast<size_t>(y - r2) * iw;
            const int32_t* r2_bot = integral + static_cast<size_t>(y + r2) * iw;
            float* r_dst = resp.data() + static_cast<size_t>(gy) * gw;
            uint8_t* i_dst = inv_f.data() + static_cast<size_t>(gy) * gw;
            for (int gx = 0; gx < gw; ++gx) {
                const int x = r2 + gx * step;
                const int32_t s1 = r1_bot[x + r1] - r1_bot[x - r1] - r1_top[x + r1] + r1_top[x - r1];
                const int32_t s2 = r2_bot[x + r2] - r2_bot[x - r2] - r2_top[x + r2] + r2_top[x - r2];
                const float diff = static_cast<float>(s2 - s1) * inv_a2 - static_cast<float>(s1) * inv_a1;
                if (diff > 18.0f) {
                    r_dst[gx] = diff;
                    i_dst[gx] = 0;
                } else if (try_inverted && -diff > 18.0f) {
                    r_dst[gx] = -diff;
                    i_dst[gx] = 1;
                }
            }
        }

        for (int gy = 1; gy < gh - 1; ++gy) {
            const float* rp = resp.data() + static_cast<size_t>(gy - 1) * gw;
            const float* rc = resp.data() + static_cast<size_t>(gy) * gw;
            const float* rn = resp.data() + static_cast<size_t>(gy + 1) * gw;
            const uint8_t* ic = inv_f.data() + static_cast<size_t>(gy) * gw;
            for (int gx = 1; gx < gw - 1; ++gx) {
                const float v = rc[gx];
                if (v < 22.0f) continue;
                if (rp[gx - 1] > v || rp[gx] > v || rp[gx + 1] > v ||
                    rc[gx - 1] > v || rc[gx + 1] > v ||
                    rn[gx - 1] > v || rn[gx] > v || rn[gx + 1] > v) {
                    continue;
                }
                const float vl = rc[gx - 1], vr = rc[gx + 1];
                const float vt = rp[gx], vb = rn[gx];
                const float ddx = (std::fabs(vl - 2.0f * v + vr) > 1e-3f)
                                      ? std::clamp(0.5f * (vl - vr) / (vl - 2.0f * v + vr), -0.5f, 0.5f)
                                      : 0.0f;
                const float ddy = (std::fabs(vt - 2.0f * v + vb) > 1e-3f)
                                      ? std::clamp(0.5f * (vt - vb) / (vt - 2.0f * v + vb), -0.5f, 0.5f)
                                      : 0.0f;
                FinderCandidate fc{};
                fc.x = static_cast<float>(r2) + (static_cast<float>(gx) + ddx) * static_cast<float>(step);
                fc.y = static_cast<float>(r2) + (static_cast<float>(gy) + ddy) * static_cast<float>(step);
                fc.module_size = m;
                fc.score = v;
                fc.count = 2;
                fc.inverted = (ic[gx] != 0);
                peaks.push_back(fc);
            }
        }
    }

    std::sort(peaks.begin(), peaks.end(),
              [](const FinderCandidate& a, const FinderCandidate& b) { return a.score > b.score; });
    for (const auto& p : peaks) {
        bool dup = false;
        for (const auto& e : out) {
            if (e.inverted != p.inverted) continue;
            float lim = std::max(5.0f, std::max(e.module_size, p.module_size) * 2.8f);
            float dx = e.x - p.x, dy = e.y - p.y;
            if (dx * dx + dy * dy <= lim * lim) { dup = true; break; }
        }
        if (!dup) {
            out.push_back(p);
            if (out.size() >= 18) break;
        }
    }
    return out;
}

void cluster_and_sort_finders(std::vector<FinderCandidate>& candidates, int max_keep) {
    if (candidates.empty()) return;
    std::sort(candidates.begin(), candidates.end(), [](const FinderCandidate& a, const FinderCandidate& b) {
        float sa = a.score * (1.0f + 0.2f * std::min(a.count, 10));
        float sb = b.score * (1.0f + 0.2f * std::min(b.count, 10));
        return sa > sb;
    });

    std::vector<FinderCandidate> merged;
    merged.reserve(std::min<size_t>(candidates.size(), static_cast<size_t>(max_keep)));
    for (const auto& c : candidates) {
        bool dup = false;
        for (auto& m : merged) {
            if (m.inverted != c.inverted) continue;
            float dist_lim = std::max(2.5f, std::max(m.module_size, c.module_size) * 2.0f);
            float dx = m.x - c.x;
            float dy = m.y - c.y;
            if (dx * dx + dy * dy <= dist_lim * dist_lim &&
                std::fabs(m.module_size - c.module_size) <= std::max(1.5f, 0.5f * std::max(m.module_size, c.module_size))) {
                m.count += c.count;
                m.score = std::max(m.score, c.score);
                dup = true;
                break;
            }
        }
        if (!dup) {
            merged.push_back(c);
            if (static_cast<int>(merged.size()) >= max_keep) break;
        }
    }
    candidates.swap(merged);
}

}  // namespace neonqr::detail
