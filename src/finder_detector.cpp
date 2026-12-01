#include "finder_detector.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace neonqr::detail {

namespace {

inline bool check_ratio_binary(const int c[5], bool relaxed_tiny) noexcept {
    int total = c[0] + c[1] + c[2] + c[3] + c[4];
    if (total < 7) return false;

    float m = static_cast<float>(total) / 7.0f;
    // For tiny modules (m < 2.5 px), pixel quantization is +/-0.5..0.8 px per run!
    float max_var = relaxed_tiny
                        ? std::max(0.85f, m * 0.62f)
                        : std::max(0.65f, m * 0.52f);
    float max_var_center = relaxed_tiny
                               ? std::max(1.35f, m * 1.45f)
                               : std::max(1.05f, m * 1.25f);

    if (std::fabs(static_cast<float>(c[0]) - m) > max_var) return false;
    if (std::fabs(static_cast<float>(c[1]) - m) > max_var) return false;
    if (std::fabs(static_cast<float>(c[2]) - 3.0f * m) > max_var_center) return false;
    if (std::fabs(static_cast<float>(c[3]) - m) > max_var) return false;
    if (std::fabs(static_cast<float>(c[4]) - m) > max_var) return false;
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

inline float cross_check_vertical_bin(const uint8_t* bin, int w, int h,
                                      int start_y, int center_x, int max_center_run,
                                      int orig_total, bool relaxed_tiny,
                                      float& out_mod_size) noexcept {
    if (center_x < 0 || center_x >= w || start_y < 0 || start_y >= h) return -1.0f;
    if (bin[static_cast<size_t>(start_y) * w + center_x] == 0) return -1.0f;

    int c[5] = {0, 0, 0, 0, 0};
    int y = start_y;
    // Count center dark upwards
    while (y >= 0 && bin[static_cast<size_t>(y) * w + center_x] != 0) {
        ++c[2];
        --y;
    }
    if (y < 0) return -1.0f;
    while (y >= 0 && bin[static_cast<size_t>(y) * w + center_x] == 0 && c[1] <= max_center_run) {
        ++c[1];
        --y;
    }
    if (y < 0 || c[1] > max_center_run) return -1.0f;
    while (y >= 0 && bin[static_cast<size_t>(y) * w + center_x] != 0 && c[0] <= max_center_run) {
        ++c[0];
        --y;
    }
    if (c[0] > max_center_run) return -1.0f;

    // Count downwards from start_y + 1
    y = start_y + 1;
    while (y < h && bin[static_cast<size_t>(y) * w + center_x] != 0) {
        ++c[2];
        ++y;
    }
    if (y >= h) return -1.0f;
    while (y < h && bin[static_cast<size_t>(y) * w + center_x] == 0 && c[3] <= max_center_run) {
        ++c[3];
        ++y;
    }
    if (y >= h || c[3] > max_center_run) return -1.0f;
    while (y < h && bin[static_cast<size_t>(y) * w + center_x] != 0 && c[4] <= max_center_run) {
        ++c[4];
        ++y;
    }
    if (c[4] > max_center_run) return -1.0f;

    int total = c[0] + c[1] + c[2] + c[3] + c[4];
    if (5 * std::abs(total - orig_total) >= 3 * orig_total) return -1.0f;
    if (!check_ratio_binary(c, relaxed_tiny)) return -1.0f;

    out_mod_size = static_cast<float>(total) / 7.0f;
    return static_cast<float>(y - c[4] - c[3]) - static_cast<float>(c[2]) * 0.5f;
}

inline float cross_check_horizontal_bin(const uint8_t* bin, int w, int h,
                                        int start_x, int center_y, int max_center_run,
                                        int orig_total, bool relaxed_tiny,
                                        float& out_mod_size) noexcept {
    if (start_x < 0 || start_x >= w || center_y < 0 || center_y >= h) return -1.0f;
    const uint8_t* row = bin + static_cast<size_t>(center_y) * w;
    if (row[start_x] == 0) return -1.0f;

    int c[5] = {0, 0, 0, 0, 0};
    int x = start_x;
    while (x >= 0 && row[x] != 0) {
        ++c[2];
        --x;
    }
    if (x < 0) return -1.0f;
    while (x >= 0 && row[x] == 0 && c[1] <= max_center_run) {
        ++c[1];
        --x;
    }
    if (x < 0 || c[1] > max_center_run) return -1.0f;
    while (x >= 0 && row[x] != 0 && c[0] <= max_center_run) {
        ++c[0];
        --x;
    }
    if (c[0] > max_center_run) return -1.0f;

    x = start_x + 1;
    while (x < w && row[x] != 0) {
        ++c[2];
        ++x;
    }
    if (x >= w) return -1.0f;
    while (x < w && row[x] == 0 && c[3] <= max_center_run) {
        ++c[3];
        ++x;
    }
    if (x >= w || c[3] > max_center_run) return -1.0f;
    while (x < w && row[x] != 0 && c[4] <= max_center_run) {
        ++c[4];
        ++x;
    }
    if (c[4] > max_center_run) return -1.0f;

    int total = c[0] + c[1] + c[2] + c[3] + c[4];
    if (5 * std::abs(total - orig_total) >= 3 * orig_total) return -1.0f;
    if (!check_ratio_binary(c, relaxed_tiny)) return -1.0f;

    out_mod_size = static_cast<float>(total) / 7.0f;
    return static_cast<float>(x - c[4] - c[3]) - static_cast<float>(c[2]) * 0.5f;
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
    // Refine center (cx, cy) via 2D grayscale parabolic / local hill-climbing on the finder ring contrast
    // and subpixel inner-core centroid.
    float cx = fc.x;
    float cy = fc.y;
    float m = fc.module_size;
    if (m < 0.9f || cx < 3.0f * m || cx > w - 1 - 3.0f * m || cy < 3.0f * m || cy > h - 1 - 3.0f * m) {
        return;
    }

    // Refine center using local dark/light centroid of the inner 3x3 core (radius 1.4m)
    float s_core = sample_gray_bilinear(gray, w, h, cx, cy);
    float s_ring = 0.25f * (sample_gray_bilinear(gray, w, h, cx + 2.0f * m, cy) +
                            sample_gray_bilinear(gray, w, h, cx - 2.0f * m, cy) +
                            sample_gray_bilinear(gray, w, h, cx, cy + 2.0f * m) +
                            sample_gray_bilinear(gray, w, h, cx, cy - 2.0f * m));
    float sign = fc.inverted ? -1.0f : 1.0f;
    float contrast = sign * (s_ring - s_core);
    if (contrast < 4.0f) return;

    float thresh = 0.5f * (s_core + s_ring);

    // 2 iterations of subpixel weighted centroid within 2.1*m window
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
                float weight = sign * (thresh - val);  // positive for dark core pixels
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
    int row_step, bool relaxed_tiny, bool inverted) {
    std::vector<FinderCandidate> out;
    if (w < 15 || h < 15) return out;
    if (row_step < 1) row_step = 1;

    for (int y = row_step / 2; y < h; y += row_step) {
        const uint8_t* row = bin + static_cast<size_t>(y) * w;
        int state[5] = {0, 0, 0, 0, 0};
        int cur = 0;

        for (int x = 0; x < w; ++x) {
            // Ultra-fast 8-pixel skip over uniform white background when in light states
            if ((cur & 1) == 1 && row[x] == 0) {
                while (x + 8 <= w) {
                    uint64_t chunk = 0;
                    std::memcpy(&chunk, row + x, 8);
                    if (chunk != 0) break;
                    state[cur] += 8;
                    x += 8;
                }
                if (x >= w) break;
            } else if (cur == 0 && state[0] == 0 && row[x] == 0) {
                while (x + 8 <= w) {
                    uint64_t chunk = 0;
                    std::memcpy(&chunk, row + x, 8);
                    if (chunk != 0) break;
                    x += 8;
                }
                if (x >= w) break;
            }

            bool dark = (row[x] != 0);
            if (dark) {
                if ((cur & 1) == 1) ++cur;
                ++state[cur];
            } else {
                if ((cur & 1) == 0) {
                    if (cur == 4) {
                        if (check_ratio_binary(state, relaxed_tiny)) {
                            int total = state[0] + state[1] + state[2] + state[3] + state[4];
                            float cx_est = static_cast<float>(x - state[4] - state[3]) -
                                           static_cast<float>(state[2]) * 0.5f;
                            int cxi = static_cast<int>(cx_est);
                            float mod_v = 0.0f;
                            float cy = cross_check_vertical_bin(bin, w, h, y, cxi, state[2], total,
                                                                relaxed_tiny, mod_v);
                            if (cy >= 0.0f) {
                                float mod_h = 0.0f;
                                float cx = cross_check_horizontal_bin(
                                    bin, w, h, cxi, static_cast<int>(cy), state[2], total,
                                    relaxed_tiny, mod_h);
                                if (cx >= 0.0f) {
                                    float m = 0.5f * (mod_v + mod_h);
                                    float ring = gray
                                                     ? eval_finder_ring_score(gray, w, h, cx, cy, m, inverted)
                                                     : 20.0f;
                                    if (ring > 3.0f || (relaxed_tiny && ring > 1.0f)) {
                                        add_or_merge_candidate(out, cx, cy, m, ring, inverted);
                                    }
                                }
                            }
                            state[0] = state[2];
                            state[1] = state[3];
                            state[2] = state[4];
                            state[3] = 1;
                            state[4] = 0;
                            cur = 3;
                        } else {
                            state[0] = state[2];
                            state[1] = state[3];
                            state[2] = state[4];
                            state[3] = 1;
                            state[4] = 0;
                            cur = 3;
                        }
                    } else {
                        ++cur;
                        ++state[cur];
                    }
                } else {
                    ++state[cur];
                }
            }
        }
        // Check end of row if state ended on dark run 4
        if (cur == 4 && check_ratio_binary(state, relaxed_tiny)) {
            int total = state[0] + state[1] + state[2] + state[3] + state[4];
            float cx_est = static_cast<float>(w - state[4] - state[3]) -
                           static_cast<float>(state[2]) * 0.5f;
            int cxi = static_cast<int>(cx_est);
            float mod_v = 0.0f;
            float cy = cross_check_vertical_bin(bin, w, h, y, cxi, state[2], total, relaxed_tiny, mod_v);
            if (cy >= 0.0f) {
                float mod_h = 0.0f;
                float cx = cross_check_horizontal_bin(bin, w, h, cxi, static_cast<int>(cy),
                                                      state[2], total, relaxed_tiny, mod_h);
                if (cx >= 0.0f) {
                    float m = 0.5f * (mod_v + mod_h);
                    float ring = gray ? eval_finder_ring_score(gray, w, h, cx, cy, m, inverted) : 20.0f;
                    if (ring > 2.0f) {
                        add_or_merge_candidate(out, cx, cy, m, ring, inverted);
                    }
                }
            }
        }
    }

    cluster_and_sort_finders(out, 48);
    if (gray) {
        for (auto& fc : out) {
            refine_finder_subpixel(gray, w, h, fc);
        }
        cluster_and_sort_finders(out, 48);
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
    const uint8_t* gray, const int32_t* integral, int w, int h, bool try_inverted) {
    std::vector<FinderCandidate> out;
    if (w < 21 || h < 21) return out;

    const int iw = w + 1;
    const float max_m = static_cast<float>(std::min(w, h)) / 18.0f;
    static constexpr float SCALES[] = {1.5f, 2.0f, 2.7f, 3.6f, 4.8f, 6.4f, 8.6f, 11.5f, 15.5f, 21.0f, 28.0f};

    std::vector<FinderCandidate> raw_peaks;
    raw_peaks.reserve(256);

    for (float m : SCALES) {
        if (m > max_m) break;
        const int r1 = std::max(1, static_cast<int>(std::lround(1.5f * m)));  // half of 3m core
        const int r2 = std::max(r1 + 1, static_cast<int>(std::lround(2.5f * m)));  // half of 5m white ring
        const int r3 = std::max(r2 + 1, static_cast<int>(std::lround(3.5f * m)));  // half of 7m outer ring
        const int step = std::max(1, static_cast<int>(std::floor(m * 0.65f)));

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

        std::vector<float> resp(static_cast<size_t>(gw) * gh, 0.0f);
        std::vector<uint8_t> inv_flag(static_cast<size_t>(gw) * gh, 0);

        for (int gy = 0; gy < gh; ++gy) {
            int y = r3 + gy * step;
            for (int gx = 0; gx < gw; ++gx) {
                int x = r3 + gx * step;
                int32_t s1 = rect_sum(integral, iw, w, h, x - r1, y - r1, x + r1, y + r1);
                int32_t s2 = rect_sum(integral, iw, w, h, x - r2, y - r2, x + r2, y + r2);
                int32_t s3 = rect_sum(integral, iw, w, h, x - r3, y - r3, x + r3, y + r3);

                float mu_core = static_cast<float>(s1) * inv_a1;
                float mu_ring = static_cast<float>(s2 - s1) * inv_a2;
                float mu_outer = static_cast<float>(s3 - s2) * inv_a3;

                // Normal dark-on-light: white ring brighter than BOTH core and outer ring
                float c_in = mu_ring - mu_core;
                float c_out = mu_ring - mu_outer;
                float score_n = (c_in > 4.0f && c_out > 4.0f)
                                    ? (std::min(c_in, c_out) + 0.3f * (c_in + c_out))
                                    : 0.0f;

                float best = score_n;
                uint8_t is_inv = 0;
                if (try_inverted) {
                    float ci_in = -c_in;
                    float ci_out = -c_out;
                    float score_i = (ci_in > 4.0f && ci_out > 4.0f)
                                        ? (std::min(ci_in, ci_out) + 0.3f * (ci_in + ci_out))
                                        : 0.0f;
                    if (score_i > best) {
                        best = score_i;
                        is_inv = 1;
                    }
                }
                resp[static_cast<size_t>(gy) * gw + gx] = best;
                inv_flag[static_cast<size_t>(gy) * gw + gx] = is_inv;
            }
        }

        // 3x3 non-maximum suppression on response grid
        for (int gy = 1; gy < gh - 1; ++gy) {
            for (int gx = 1; gx < gw - 1; ++gx) {
                float v = resp[static_cast<size_t>(gy) * gw + gx];
                if (v < 12.0f) continue;
                bool is_max = true;
                for (int dy = -1; dy <= 1 && is_max; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dy == 0) continue;
                        if (resp[static_cast<size_t>(gy + dy) * gw + (gx + dx)] > v) {
                            is_max = false;
                            break;
                        }
                    }
                }
                if (!is_max) continue;

                // Subpixel parabolic interpolation in grid coordinates
                float vl = resp[static_cast<size_t>(gy) * gw + (gx - 1)];
                float vr = resp[static_cast<size_t>(gy) * gw + (gx + 1)];
                float vt = resp[static_cast<size_t>(gy - 1) * gw + gx];
                float vb = resp[static_cast<size_t>(gy + 1) * gw + gx];
                float ddx = (std::fabs(vl - 2.0f * v + vr) > 1e-3f)
                                ? std::clamp(0.5f * (vl - vr) / (vl - 2.0f * v + vr), -0.5f, 0.5f)
                                : 0.0f;
                float ddy = (std::fabs(vt - 2.0f * v + vb) > 1e-3f)
                                ? std::clamp(0.5f * (vt - vb) / (vt - 2.0f * v + vb), -0.5f, 0.5f)
                                : 0.0f;

                float fx = static_cast<float>(r3) + (static_cast<float>(gx) + ddx) * static_cast<float>(step);
                float fy = static_cast<float>(r3) + (static_cast<float>(gy) + ddy) * static_cast<float>(step);
                bool inv = (inv_flag[static_cast<size_t>(gy) * gw + gx] != 0);

                // Quick scale verification using ring score at m, 0.88*m, 1.14*m
                float best_m = m;
                float best_rs = eval_finder_ring_score(gray, w, h, fx, fy, m, inv);
                for (float sm : {0.88f * m, 1.14f * m}) {
                    float rs = eval_finder_ring_score(gray, w, h, fx, fy, sm, inv);
                    if (rs > best_rs) {
                        best_rs = rs;
                        best_m = sm;
                    }
                }
                if (best_rs > 6.0f) {
                    FinderCandidate fc{};
                    fc.x = fx;
                    fc.y = fy;
                    fc.module_size = best_m;
                    fc.score = v + 0.5f * best_rs;
                    fc.count = 2;
                    fc.inverted = inv;
                    raw_peaks.push_back(fc);
                }
            }
        }
    }

    // Merge multi-scale responses and refine top candidates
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
            FinderCandidate fc = p;
            refine_finder_subpixel(gray, w, h, fc);
            out.push_back(fc);
            if (out.size() >= 36) break;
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
    // Works even at sigma = 1.0 - 1.35 modules Gaussian blur where the outer ring merges into the quiet zone!
    static constexpr float SCALES[] = {2.2f, 3.0f, 4.0f, 5.2f, 6.8f, 9.0f, 12.0f, 16.0f};

    std::vector<FinderCandidate> peaks;
    peaks.reserve(128);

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
        std::vector<float> resp(static_cast<size_t>(gw) * gh, 0.0f);
        std::vector<uint8_t> inv_f(static_cast<size_t>(gw) * gh, 0);

        for (int gy = 0; gy < gh; ++gy) {
            int y = r2 + gy * step;
            for (int gx = 0; gx < gw; ++gx) {
                int x = r2 + gx * step;
                int32_t s1 = rect_sum(integral, iw, w, h, x - r1, y - r1, x + r1, y + r1);
                int32_t s2 = rect_sum(integral, iw, w, h, x - r2, y - r2, x + r2, y + r2);
                float diff = static_cast<float>(s2 - s1) * inv_a2 - static_cast<float>(s1) * inv_a1;
                if (diff > 18.0f) {
                    resp[static_cast<size_t>(gy) * gw + gx] = diff;
                    inv_f[static_cast<size_t>(gy) * gw + gx] = 0;
                } else if (try_inverted && -diff > 18.0f) {
                    resp[static_cast<size_t>(gy) * gw + gx] = -diff;
                    inv_f[static_cast<size_t>(gy) * gw + gx] = 1;
                }
            }
        }

        for (int gy = 1; gy < gh - 1; ++gy) {
            for (int gx = 1; gx < gw - 1; ++gx) {
                float v = resp[static_cast<size_t>(gy) * gw + gx];
                if (v < 22.0f) continue;
                bool is_max = true;
                for (int dy = -1; dy <= 1 && is_max; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if ((dx || dy) && resp[static_cast<size_t>(gy + dy) * gw + (gx + dx)] > v) {
                            is_max = false;
                            break;
                        }
                    }
                }
                if (!is_max) continue;
                float vl = resp[static_cast<size_t>(gy) * gw + (gx - 1)];
                float vr = resp[static_cast<size_t>(gy) * gw + (gx + 1)];
                float vt = resp[static_cast<size_t>(gy - 1) * gw + gx];
                float vb = resp[static_cast<size_t>(gy + 1) * gw + gx];
                float ddx = (std::fabs(vl - 2.0f * v + vr) > 1e-3f)
                                ? std::clamp(0.5f * (vl - vr) / (vl - 2.0f * v + vr), -0.5f, 0.5f)
                                : 0.0f;
                float ddy = (std::fabs(vt - 2.0f * v + vb) > 1e-3f)
                                ? std::clamp(0.5f * (vt - vb) / (vt - 2.0f * v + vb), -0.5f, 0.5f)
                                : 0.0f;
                FinderCandidate fc{};
                fc.x = static_cast<float>(r2) + (static_cast<float>(gx) + ddx) * static_cast<float>(step);
                fc.y = static_cast<float>(r2) + (static_cast<float>(gy) + ddy) * static_cast<float>(step);
                fc.module_size = m;
                fc.score = v;
                fc.count = 2;
                fc.inverted = (inv_f[static_cast<size_t>(gy) * gw + gx] != 0);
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
            float lim = std::max(5.0f, std::max(e.module_size, p.module_size) * 3.0f);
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
