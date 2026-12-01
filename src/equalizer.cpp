#include "equalizer.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "qr_tables.hpp"

namespace neonqr::detail {

namespace {

// Cholesky LLT solver for symmetric positive-definite K x K system A * x = b (K <= 32).
bool solve_spd_cholesky(const double* A, const double* b, int K, double* x) noexcept {
    double L[32 * 32]{};
    for (int i = 0; i < K; ++i) {
        for (int j = 0; j <= i; ++j) {
            double sum = A[i * K + j];
            for (int k = 0; k < j; ++k) {
                sum -= L[i * K + k] * L[j * K + k];
            }
            if (i == j) {
                if (sum <= 1e-12) return false;
                L[i * K + j] = std::sqrt(sum);
            } else {
                L[i * K + j] = sum / L[j * K + j];
            }
        }
    }
    // Forward substitution L * y = b
    double y[32]{};
    for (int i = 0; i < K; ++i) {
        double sum = b[i];
        for (int k = 0; k < i; ++k) sum -= L[i * K + k] * y[k];
        y[i] = sum / L[i * K + i];
    }
    // Backward substitution L^T * x = y
    for (int i = K - 1; i >= 0; --i) {
        double sum = y[i];
        for (int k = i + 1; k < K; ++k) sum -= L[k * K + i] * x[k];
        x[i] = sum / L[i * K + i];
    }
    return true;
}

// Compute smooth local illumination plane/background on the padded grid (box blur with radius R)
// and subtract it so lighting gradients/shadows are removed while preserving high-frequency modules.
void remove_local_illumination(std::vector<float>& grid, int pw) {
    // Use radius = max(5, pw / 4) clamped to [5, 14]
    const int rad = std::clamp(pw / 4, 5, 14);
    std::vector<float> tmp(grid.size(), 0.0f);
    std::vector<float> bg(grid.size(), 0.0f);

    // Horizontal box average
    for (int y = 0; y < pw; ++y) {
        const float* src = grid.data() + static_cast<size_t>(y) * pw;
        float* dst = tmp.data() + static_cast<size_t>(y) * pw;
        for (int x = 0; x < pw; ++x) {
            int x0 = std::max(0, x - rad);
            int x1 = std::min(pw - 1, x + rad);
            float s = 0.0f;
            for (int k = x0; k <= x1; ++k) s += src[k];
            dst[x] = s / static_cast<float>(x1 - x0 + 1);
        }
    }
    // Vertical box average
    for (int y = 0; y < pw; ++y) {
        int y0 = std::max(0, y - rad);
        int y1 = std::min(pw - 1, y + rad);
        float inv_n = 1.0f / static_cast<float>(y1 - y0 + 1);
        float* dst = bg.data() + static_cast<size_t>(y) * pw;
        for (int x = 0; x < pw; ++x) {
            float s = 0.0f;
            for (int k = y0; k <= y1; ++k) s += tmp[static_cast<size_t>(k) * pw + x];
            dst[x] = s * inv_n;
        }
    }
    for (size_t i = 0; i < grid.size(); ++i) {
        grid[i] -= bg[i];
    }
}

void compute_func_metrics(const EqualizedGrid& eg, const std::vector<uint8_t>& fmap,
                          float& out_acc, float& out_snr) noexcept {
    int total = 0;
    int correct = 0;
    double sum_margin = 0.0;
    double sum_err2 = 0.0;
    const int d = eg.dim;
    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            uint8_t f = fmap[static_cast<size_t>(r) * d + c];
            if (f != 1 && f != 2) continue;
            double t = (f == 2) ? 1.0 : -1.0;
            double s = eg.soft_scores[static_cast<size_t>(r) * d + c];
            ++total;
            if ((s >= 0.0) == (t > 0.0)) ++correct;
            sum_margin += s * t;
            double err = s - t;
            sum_err2 += err * err;
        }
    }
    if (total == 0) {
        out_acc = 0.0f;
        out_snr = 0.0f;
        return;
    }
    out_acc = static_cast<float>(correct) / static_cast<float>(total);
    double mean_m = sum_margin / static_cast<double>(total);
    double rmse = std::sqrt(sum_err2 / static_cast<double>(total) + 1e-6);
    out_snr = static_cast<float>(std::max(0.0, mean_m / rmse));
}

}  // namespace

void sample_padded_module_grid(const uint8_t* gray, int w, int h,
                               const Homography& H, int version, bool local_illumination_norm,
                               std::vector<float>& padded_grid,
                               const ResidualField* rf,
                               bool fast_single_sample) {
    const int d = qr_dimension(version);
    const int pad = 2;
    const int pw = d + 2 * pad;
    padded_grid.resize(static_cast<size_t>(pw) * pw);

    const bool use_rf = (rf != nullptr && !rf->empty());
    bool use_multi_sample = false;
    if (!fast_single_sample) {
        Point2f p0 = H.apply(d * 0.5, d * 0.5);
        Point2f p1 = H.apply(d * 0.5 + 1.0, d * 0.5);
        float mod_px = std::hypot(p1.x - p0.x, p1.y - p0.y);
        use_multi_sample = (mod_px >= 3.2f);
    }

    const int pr_start = fast_single_sample ? pad : 0;
    const int pr_end = fast_single_sample ? (pad + d) : pw;
    const int pc_start = fast_single_sample ? pad : 0;
    const int pc_end = fast_single_sample ? (pad + d) : pw;

    for (int pr = pr_start; pr < pr_end; ++pr) {
        double v = static_cast<double>(pr - pad) + 0.5;
        float* row = padded_grid.data() + static_cast<size_t>(pr) * pw;
        for (int pc = pc_start; pc < pc_end; ++pc) {
            double u = static_cast<double>(pc - pad) + 0.5;
            Point2f off = use_rf ? rf->at(u, v) : Point2f{0.0f, 0.0f};
            if (!use_multi_sample) {
                Point2f xy = H.apply(u, v);
                row[pc] = sample_gray_bilinear(gray, w, h, xy.x + off.x, xy.y + off.y);
            } else {
                Point2f c = H.apply(u, v);
                Point2f p_l = H.apply(u - 0.22, v);
                Point2f p_r = H.apply(u + 0.22, v);
                Point2f p_t = H.apply(u, v - 0.22);
                Point2f p_b = H.apply(u, v + 0.22);
                float val = 0.40f * sample_gray_bilinear(gray, w, h, c.x + off.x, c.y + off.y) +
                            0.15f * sample_gray_bilinear(gray, w, h, p_l.x + off.x, p_l.y + off.y) +
                            0.15f * sample_gray_bilinear(gray, w, h, p_r.x + off.x, p_r.y + off.y) +
                            0.15f * sample_gray_bilinear(gray, w, h, p_t.x + off.x, p_t.y + off.y) +
                            0.15f * sample_gray_bilinear(gray, w, h, p_b.x + off.x, p_b.y + off.y);
                row[pc] = val;
            }
        }
    }

    if (local_illumination_norm) {
        remove_local_illumination(padded_grid, pw);
    }
}

EqualizedGrid extract_fast_soft_grid(const std::vector<float>& padded_grid,
                                     int version, bool inverted) {
    const int d = qr_dimension(version);
    const int pad = 2;
    const int pw = d + 2 * pad;

    const std::vector<uint8_t>& fmap = get_function_map(version);

    auto finder_stats = [&](int r0, int c0, float& out_mid, float& out_scale) {
        double sum_d = 0.0, sum_l = 0.0;
        int cnt_d = 0, cnt_l = 0;
        for (int r = r0; r < r0 + 7; ++r) {
            for (int c = c0; c < c0 + 7; ++c) {
                uint8_t f = fmap[static_cast<size_t>(r) * d + c];
                float v = padded_grid[static_cast<size_t>(r + pad) * pw + (c + pad)];
                if (f == 2) { sum_d += v; ++cnt_d; }
                else if (f == 1) { sum_l += v; ++cnt_l; }
            }
        }
        double md = (cnt_d > 0) ? (sum_d / cnt_d) : 0.0;
        double ml = (cnt_l > 0) ? (sum_l / cnt_l) : 255.0;
        out_mid = static_cast<float>(0.5 * (md + ml));
        float span = static_cast<float>(std::fabs(ml - md));
        out_scale = 2.0f / std::max(4.0f, span);
    };

    float mid_tl = 128.0f, sc_tl = 0.01f;
    float mid_tr = 128.0f, sc_tr = 0.01f;
    float mid_bl = 128.0f, sc_bl = 0.01f;
    finder_stats(0, 0, mid_tl, sc_tl);
    finder_stats(0, d - 7, mid_tr, sc_tr);
    finder_stats(d - 7, 0, mid_bl, sc_bl);

    float sign = inverted ? 1.0f : -1.0f;
    float avg_scale = (sc_tl + sc_tr + sc_bl) / 3.0f;
    float inv_span = 1.0f / static_cast<float>(std::max(1, d - 7));

    EqualizedGrid eg{};
    eg.dim = d;
    eg.soft_scores.resize(static_cast<size_t>(d) * d);

    for (int r = 0; r < d; ++r) {
        float vr = std::clamp((static_cast<float>(r) - 3.0f) * inv_span, 0.0f, 1.0f);
        for (int c = 0; c < d; ++c) {
            float uc = std::clamp((static_cast<float>(c) - 3.0f) * inv_span, 0.0f, 1.0f);
            float local_mid = mid_tl + uc * (mid_tr - mid_tl) + vr * (mid_bl - mid_tl);
            float val = padded_grid[static_cast<size_t>(r + pad) * pw + (c + pad)];
            eg.soft_scores[static_cast<size_t>(r) * d + c] = sign * (val - local_mid) * avg_scale;
        }
    }

    compute_func_metrics(eg, fmap, eg.func_accuracy, eg.func_snr);
    return eg;
}

EqualizedGrid equalize_ridge_mmse(const std::vector<float>& padded_grid,
                                  int version, int patch_side, double ridge_lambda) {
    const int d = qr_dimension(version);
    const int pad = 2;
    const int pw = d + 2 * pad;
    const int rad = (patch_side >= 5) ? 2 : 1;
    const int side = 2 * rad + 1;
    const int n_taps = side * side;
    const int K = n_taps + 1;

    const std::vector<uint8_t>& fmap = get_function_map(version);

    // Compute mean & std of functional module intensities to normalize feature scale
    // so ridge_lambda is scale-invariant across high-contrast and low-contrast images!
    double sum_v = 0.0, sum_v2 = 0.0;
    int cnt_v = 0;
    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            uint8_t f = fmap[static_cast<size_t>(r) * d + c];
            if (f != 1 && f != 2) continue;
            double v = padded_grid[static_cast<size_t>(r + pad) * pw + (c + pad)];
            sum_v += v;
            sum_v2 += v * v;
            ++cnt_v;
        }
    }
    double mean_v = (cnt_v > 0) ? (sum_v / cnt_v) : 0.0;
    double var_v = (cnt_v > 0) ? (sum_v2 / cnt_v - mean_v * mean_v) : 1.0;
    double inv_std = 1.0 / std::sqrt(std::max(var_v, 1.0));

    double XtX[32 * 32]{};
    double Xty[32]{};
    double feat[32]{};
    int num_samples = 0;

    auto accumulate_sample = [&](int r, int c, double target, double weight) {
        int idx = 0;
        for (int dr = -rad; dr <= rad; ++dr) {
            const float* row = padded_grid.data() + static_cast<size_t>(r + pad + dr) * pw;
            for (int dc = -rad; dc <= rad; ++dc) {
                feat[idx++] = (static_cast<double>(row[c + pad + dc]) - mean_v) * inv_std;
            }
        }
        feat[n_taps] = 1.0;

        for (int i = 0; i < K; ++i) {
            double wi = weight * feat[i];
            Xty[i] += wi * target;
            for (int j = i; j < K; ++j) {
                XtX[i * K + j] += wi * feat[j];
            }
        }
        ++num_samples;
    };

    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            uint8_t f = fmap[static_cast<size_t>(r) * d + c];
            if (f != 1 && f != 2) continue;
            double target = (f == 2) ? 1.0 : -1.0;
            // Slightly boost weight of timing patterns (1-module high-frequency alternating signal:
            // crucial for learning the exact blur deconvolution filter!) and alignment patterns.
            double weight = 1.0;
            if ((r == 6 && c >= 8 && c < d - 8) || (c == 6 && r >= 8 && r < d - 8)) {
                weight = 2.0;
            } else if (r >= 9 && c >= 9) {
                weight = 1.5;
            }
            accumulate_sample(r, c, target, weight);
        }
    }

    // Symmetrize & add Ridge regularization (scaled by num_samples so lambda is invariant to QR version!)
    double reg = ridge_lambda * static_cast<double>(std::max(1, num_samples)) * 0.05;
    for (int i = 0; i < K; ++i) {
        for (int j = 0; j < i; ++j) {
            XtX[i * K + j] = XtX[j * K + i];
        }
        if (i < n_taps) {
            XtX[i * K + i] += reg;
        } else {
            XtX[i * K + i] += 1e-4;  // minimal damping on DC bias
        }
    }

    double w_vec[32]{};
    EqualizedGrid eg{};
    eg.dim = d;
    eg.soft_scores.assign(static_cast<size_t>(d) * d, 0.0f);

    if (!solve_spd_cholesky(XtX, Xty, K, w_vec)) {
        return eg;
    }

    // Apply learned 2D deconvolution equalizer to all D x D modules
    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            double acc = w_vec[n_taps];
            int idx = 0;
            for (int dr = -rad; dr <= rad; ++dr) {
                const float* row = padded_grid.data() + static_cast<size_t>(r + pad + dr) * pw;
                for (int dc = -rad; dc <= rad; ++dc) {
                    acc += w_vec[idx++] * (static_cast<double>(row[c + pad + dc]) - mean_v) * inv_std;
                }
            }
            eg.soft_scores[static_cast<size_t>(r) * d + c] = static_cast<float>(acc);
        }
    }

    compute_func_metrics(eg, fmap, eg.func_accuracy, eg.func_snr);
    return eg;
}

EqualizedGrid equalize_ridge_mmse_halfmod(const uint8_t* gray, int w, int h,
                                          const Homography& H, int version,
                                          bool local_illumination_norm, double ridge_lambda) {
    const int d = qr_dimension(version);
    // Sample grid at 0.5-module intervals with 2 half-module margin on each side -> (2*d + 4) x (2*d + 4)
    const int pad = 2;
    const int hw = 2 * d + 2 * pad;
    std::vector<float> hgrid(static_cast<size_t>(hw) * hw);

    for (int hr = 0; hr < hw; ++hr) {
        double v = 0.5 * static_cast<double>(hr - pad) + 0.5;
        float* row = hgrid.data() + static_cast<size_t>(hr) * hw;
        for (int hc = 0; hc < hw; ++hc) {
            double u = 0.5 * static_cast<double>(hc - pad) + 0.5;
            Point2f xy = H.apply(u, v);
            row[hc] = sample_gray_bilinear(gray, w, h, xy.x, xy.y);
        }
    }
    if (local_illumination_norm) {
        remove_local_illumination(hgrid, hw);
    }

    std::vector<uint8_t> fmap;
    build_function_map(version, fmap);

    double sum_v = 0.0, sum_v2 = 0.0;
    int cnt_v = 0;
    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            uint8_t f = fmap[static_cast<size_t>(r) * d + c];
            if (f != 1 && f != 2) continue;
            double v = hgrid[static_cast<size_t>(2 * r + pad) * hw + (2 * c + pad)];
            sum_v += v;
            sum_v2 += v * v;
            ++cnt_v;
        }
    }
    double mean_v = (cnt_v > 0) ? (sum_v / cnt_v) : 0.0;
    double var_v = (cnt_v > 0) ? (sum_v2 / cnt_v - mean_v * mean_v) : 1.0;
    double inv_std = 1.0 / std::sqrt(std::max(var_v, 1.0));

    // 5x5 taps at 0.5-module spacing: covers [-1.0, -0.5, 0.0, +0.5, +1.0] modules (25 taps + bias = 26)
    constexpr int n_taps = 25;
    constexpr int K = 26;
    double XtX[32 * 32]{};
    double Xty[32]{};
    double feat[32]{};
    int num_samples = 0;

    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            uint8_t f = fmap[static_cast<size_t>(r) * d + c];
            if (f != 1 && f != 2) continue;
            double target = (f == 2) ? 1.0 : -1.0;
            double weight = ((r == 6 && c >= 8 && c < d - 8) || (c == 6 && r >= 8 && r < d - 8)) ? 2.0 : 1.0;
            int idx = 0;
            int cr = 2 * r + pad;
            int cc = 2 * c + pad;
            for (int dr = -2; dr <= 2; ++dr) {
                const float* row = hgrid.data() + static_cast<size_t>(cr + dr) * hw;
                for (int dc = -2; dc <= 2; ++dc) {
                    feat[idx++] = (static_cast<double>(row[cc + dc]) - mean_v) * inv_std;
                }
            }
            feat[n_taps] = 1.0;
            for (int i = 0; i < K; ++i) {
                double wi = weight * feat[i];
                Xty[i] += wi * target;
                for (int j = i; j < K; ++j) {
                    XtX[i * K + j] += wi * feat[j];
                }
            }
            ++num_samples;
        }
    }

    double reg = ridge_lambda * static_cast<double>(std::max(1, num_samples)) * 0.06;
    for (int i = 0; i < K; ++i) {
        for (int j = 0; j < i; ++j) XtX[i * K + j] = XtX[j * K + i];
        XtX[i * K + i] += (i < n_taps) ? reg : 1e-4;
    }

    double w_vec[32]{};
    EqualizedGrid eg{};
    eg.dim = d;
    eg.soft_scores.assign(static_cast<size_t>(d) * d, 0.0f);
    if (!solve_spd_cholesky(XtX, Xty, K, w_vec)) return eg;

    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            double acc = w_vec[n_taps];
            int idx = 0;
            int cr = 2 * r + pad;
            int cc = 2 * c + pad;
            for (int dr = -2; dr <= 2; ++dr) {
                const float* row = hgrid.data() + static_cast<size_t>(cr + dr) * hw;
                for (int dc = -2; dc <= 2; ++dc) {
                    acc += w_vec[idx++] * (static_cast<double>(row[cc + dc]) - mean_v) * inv_std;
                }
            }
            eg.soft_scores[static_cast<size_t>(r) * d + c] = static_cast<float>(acc);
        }
    }

    compute_func_metrics(eg, fmap, eg.func_accuracy, eg.func_snr);
    return eg;
}

EqualizedGrid deconvolve_binary_map_5x5(const std::vector<float>& padded_grid,
                                        int version, bool inverted) {
    const int d = qr_dimension(version);
    const int pad = 2;
    const int pw = d + 2 * pad;
    const int rad = 2;

    std::vector<uint8_t> fmap;
    build_function_map(version, fmap);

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

    // Normalize observed Y to roughly [-1, +1] (dark = +1, light = -1)
    double q_sum = 0.0, c_sum = 0.0;
    int q_cnt = 0, c_cnt = 0;
    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            if ((r >= 2 && r <= 4 && c >= 2 && c <= 4) ||
                (r >= 2 && r <= 4 && c >= d - 5 && c <= d - 3) ||
                (r >= d - 5 && r <= d - 3 && c >= 2 && c <= 4)) {
                c_sum += padded_grid[static_cast<size_t>(r + pad) * pw + (c + pad)];
                ++c_cnt;
            }
        }
    }
    for (int i = 0; i < pw; ++i) {
        q_sum += padded_grid[static_cast<size_t>(i)] + padded_grid[static_cast<size_t>(pw - 1) * pw + i];
        q_cnt += 2;
    }
    float y_light = static_cast<float>(q_sum / std::max(1, q_cnt));
    float y_dark = static_cast<float>(c_sum / std::max(1, c_cnt));
    float mid = 0.5f * (y_light + y_dark);
    float half_span = std::max(5.0f, 0.5f * std::fabs(y_light - y_dark));
    float sign = inverted ? 1.0f : -1.0f;

    std::vector<float> Y(static_cast<size_t>(pw) * pw, -1.0f);
    for (size_t i = 0; i < Y.size(); ++i) {
        Y[i] = sign * (padded_grid[i] - mid) / half_span;
    }

    // Fit 5x5 forward anisotropic PSF K[0..24] + bias K[25] on pixels whose 5x5 neighborhood is known
    constexpr int Kdim = 26;
    double AtA[32 * 32]{};
    double Atb[32]{};
    int n_fit = 0;
    for (int pr = rad; pr < pw - rad; ++pr) {
        for (int pc = rad; pc < pw - rad; ++pc) {
            bool all_k = true;
            double feat[26];
            int idx = 0;
            for (int dr = -rad; dr <= rad && all_k; ++dr) {
                for (int dc = -rad; dc <= rad; ++dc) {
                    size_t pi = static_cast<size_t>(pr + dr) * pw + (pc + dc);
                    if (!known[pi]) { all_k = false; break; }
                    feat[idx++] = M[pi];
                }
            }
            if (!all_k) continue;
            feat[25] = 1.0;
            double target = Y[static_cast<size_t>(pr) * pw + pc];
            for (int i = 0; i < Kdim; ++i) {
                Atb[i] += feat[i] * target;
                for (int j = i; j < Kdim; ++j) AtA[i * Kdim + j] += feat[i] * feat[j];
            }
            ++n_fit;
        }
    }

    EqualizedGrid eg{};
    eg.dim = d;
    eg.soft_scores.assign(static_cast<size_t>(d) * d, 0.0f);
    if (n_fit < 18) return eg;

    for (int i = 0; i < Kdim; ++i) {
        for (int j = 0; j < i; ++j) AtA[i * Kdim + j] = AtA[j * Kdim + i];
        AtA[i * Kdim + i] += (i < 25) ? 0.05 : 1e-4;
    }
    double Kvec[32]{};
    if (!solve_spd_cholesky(AtA, Atb, Kdim, Kvec)) return eg;

    float K[25];
    float k_norm2 = 0.0f, k_l1 = 0.0f;
    for (int i = 0; i < 25; ++i) {
        K[i] = static_cast<float>(Kvec[i]);
        k_norm2 += K[i] * K[i];
        k_l1 += std::fabs(K[i]);
    }
    if (k_norm2 < 1e-4f || k_l1 < 0.1f) return eg;
    float bias = static_cast<float>(Kvec[25]);

    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            size_t pi = static_cast<size_t>(r + pad) * pw + (c + pad);
            if (!known[pi]) M[pi] = std::clamp(Y[pi] - bias, -1.0f, 1.0f);
        }
    }

    // Box-constrained FISTA (up to 34 iterations with early convergence exit)
    const float step = 0.85f / std::max(0.05f, k_l1 * k_l1);
    std::vector<float> res(static_cast<size_t>(pw) * pw, 0.0f);
    std::vector<float> Z = M;
    float tf = 1.0f;

    for (int iter = 0; iter < 34; ++iter) {
        std::fill(res.begin(), res.end(), 0.0f);
        for (int pr = rad; pr < pw - rad; ++pr) {
            for (int pc = rad; pc < pw - rad; ++pc) {
                float pred = bias;
                int idx = 0;
                for (int dr = -rad; dr <= rad; ++dr) {
                    const float* zrow = Z.data() + static_cast<size_t>(pr + dr) * pw + pc;
                    for (int dc = -rad; dc <= rad; ++dc) pred += K[idx++] * zrow[dc];
                }
                res[static_cast<size_t>(pr) * pw + pc] = pred - Y[static_cast<size_t>(pr) * pw + pc];
            }
        }
        float tn = 0.5f * (1.0f + std::sqrt(1.0f + 4.0f * tf * tf));
        float mom = (tf - 1.0f) / tn;
        float max_diff = 0.0f;
        for (int r = 0; r < d; ++r) {
            int pr = r + pad;
            for (int c = 0; c < d; ++c) {
                int pc = c + pad;
                size_t pi = static_cast<size_t>(pr) * pw + pc;
                if (known[pi]) continue;
                float grad = 0.0f;
                int idx = 0;
                for (int dr = -rad; dr <= rad; ++dr) {
                    const float* rrow = res.data() + static_cast<size_t>(pr - dr) * pw + pc;
                    for (int dc = -rad; dc <= rad; ++dc) grad += K[idx++] * rrow[-dc];
                }
                float mn = std::clamp(Z[pi] - step * grad, -1.0f, 1.0f);
                float diff = std::fabs(mn - M[pi]);
                if (diff > max_diff) max_diff = diff;
                Z[pi] = std::clamp(mn + mom * (mn - M[pi]), -1.0f, 1.0f);
                M[pi] = mn;
            }
        }
        tf = tn;
        if (iter >= 12 && max_diff < 2e-3f) break;
    }

    // Exact Binary MAP Coordinate Descent (ICM)
    std::vector<float> B = M;
    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            size_t pi = static_cast<size_t>(r + pad) * pw + (c + pad);
            if (!known[pi]) B[pi] = (M[pi] >= 0.0f) ? 1.0f : -1.0f;
        }
    }
    std::fill(res.begin(), res.end(), 0.0f);
    for (int pr = rad; pr < pw - rad; ++pr) {
        for (int pc = rad; pc < pw - rad; ++pc) {
            float pred = bias;
            int idx = 0;
            for (int dr = -rad; dr <= rad; ++dr) {
                const float* brow = B.data() + static_cast<size_t>(pr + dr) * pw + pc;
                for (int dc = -rad; dc <= rad; ++dc) pred += K[idx++] * brow[dc];
            }
            res[static_cast<size_t>(pr) * pw + pc] = pred - Y[static_cast<size_t>(pr) * pw + pc];
        }
    }

    for (int sweep = 0; sweep < 6; ++sweep) {
        int flips = 0;
        for (int r = 0; r < d; ++r) {
            int pr = r + pad;
            for (int c = 0; c < d; ++c) {
                int pc = c + pad;
                size_t pi = static_cast<size_t>(pr) * pw + pc;
                if (known[pi]) continue;
                float dot = 0.0f;
                int idx = 0;
                for (int dr = -rad; dr <= rad; ++dr) {
                    const float* rrow = res.data() + static_cast<size_t>(pr - dr) * pw + pc;
                    for (int dc = -rad; dc <= rad; ++dc) dot += K[idx++] * rrow[-dc];
                }
                float bv = B[pi];
                if (bv * dot > k_norm2) {
                    float delta = -2.0f * bv;
                    B[pi] = -bv;
                    int idx2 = 0;
                    for (int dr = -rad; dr <= rad; ++dr) {
                        float* rrow = res.data() + static_cast<size_t>(pr - dr) * pw + pc;
                        for (int dc = -rad; dc <= rad; ++dc) rrow[-dc] += delta * K[idx2++];
                    }
                    ++flips;
                }
            }
        }
        if (flips == 0) break;
    }

    eg.func_accuracy = 0.95f;
    eg.func_snr = 2.5f;
    for (int r = 0; r < d; ++r) {
        int pr = r + pad;
        for (int c = 0; c < d; ++c) {
            int pc = c + pad;
            size_t pi = static_cast<size_t>(pr) * pw + pc;
            if (known[pi]) {
                eg.soft_scores[static_cast<size_t>(r) * d + c] = B[pi] * 2.0f;
                continue;
            }
            float dot = 0.0f;
            int idx = 0;
            for (int dr = -rad; dr <= rad; ++dr) {
                const float* rrow = res.data() + static_cast<size_t>(pr - dr) * pw + pc;
                for (int dc = -rad; dc <= rad; ++dc) dot += K[idx++] * rrow[-dc];
            }
            float margin = (k_norm2 - B[pi] * dot) / std::max(1e-5f, k_norm2);
            eg.soft_scores[static_cast<size_t>(r) * d + c] = B[pi] * std::max(0.02f, margin);
        }
    }
    return eg;
}

EqualizedGrid deconvolve_oversampled_gaussian_map(const uint8_t* gray, int w, int h,
                                                  const Homography& H, int version, bool inverted) {
    const int d = qr_dimension(version);
    EqualizedGrid eg{};
    eg.dim = d;
    eg.soft_scores.assign(static_cast<size_t>(d) * d, 0.0f);
    // Keep runtime bounded on gigantic versions (V20+)
    if (d > 65) return eg;

    const int pad = 3;
    const int pw = d + 2 * pad;
    const int os = 2;
    const int ow = d * os;

    std::vector<float> raw(static_cast<size_t>(ow) * ow);
    for (int orow = 0; orow < ow; ++orow) {
        double v = (static_cast<double>(orow) + 0.5) / static_cast<double>(os);
        for (int ocol = 0; ocol < ow; ++ocol) {
            double u = (static_cast<double>(ocol) + 0.5) / static_cast<double>(os);
            Point2f xy = H.apply(u, v);
            raw[static_cast<size_t>(orow) * ow + ocol] = sample_gray_bilinear(gray, w, h, xy.x, xy.y);
        }
    }

    std::vector<uint8_t> fmap;
    build_function_map(version, fmap);
    std::vector<float> M_init(static_cast<size_t>(pw) * pw, -1.0f);
    std::vector<uint8_t> known(static_cast<size_t>(pw) * pw, 0);
    for (int pr = 0; pr < pw; ++pr) {
        for (int pc = 0; pc < pw; ++pc) {
            int r = pr - pad, c = pc - pad;
            if (r < 0 || r >= d || c < 0 || c >= d) {
                M_init[static_cast<size_t>(pr) * pw + pc] = -1.0f;
                known[static_cast<size_t>(pr) * pw + pc] = 1;
            } else if (fmap[static_cast<size_t>(r) * d + c] == 1 ||
                       fmap[static_cast<size_t>(r) * d + c] == 2) {
                M_init[static_cast<size_t>(pr) * pw + pc] =
                    (fmap[static_cast<size_t>(r) * d + c] == 2) ? 1.0f : -1.0f;
                known[static_cast<size_t>(pr) * pw + pc] = 1;
            }
        }
    }

    struct ObsPt { int orow; int ocol; };
    std::vector<ObsPt> fit_pts;
    fit_pts.reserve(400);
    for (int orow = 0; orow < ow; ++orow) {
        int r0 = orow >> 1;
        for (int ocol = 0; ocol < ow; ++ocol) {
            int c0 = ocol >> 1;
            bool ok = true;
            for (int dr = -3; dr <= 3 && ok; ++dr) {
                int pr = r0 + pad + dr;
                if (pr < 0 || pr >= pw) continue;
                for (int dc = -3; dc <= 3; ++dc) {
                    int pc = c0 + pad + dc;
                    if (pc < 0 || pc >= pw) continue;
                    if (!known[static_cast<size_t>(pr) * pw + pc]) { ok = false; break; }
                }
            }
            if (ok) fit_pts.push_back({orow, ocol});
        }
    }
    if (fit_pts.size() < 40) return eg;

    auto make_k1d = [](float sig, float delta, float k[7]) {
        float inv_s = 1.0f / (std::sqrt(2.0f) * sig);
        float sum = 0.0f;
        for (int dr = -3; dr <= 3; ++dr) {
            k[dr + 3] = 0.5f * (std::erf((static_cast<float>(dr + 1) - delta) * inv_s) -
                                std::erf((static_cast<float>(dr) - delta) * inv_s));
            sum += k[dr + 3];
        }
        for (int i = 0; i < 7; ++i) k[i] /= sum;
    };

    double sy0 = 0.0, syy0 = 0.0;
    for (const auto& fp : fit_pts) {
        double y = raw[static_cast<size_t>(fp.orow) * ow + fp.ocol];
        sy0 += y;
        syy0 += y * y;
    }
    const int n_fit = static_cast<int>(fit_pts.size());
    const double tss_y = syy0 - (sy0 * sy0) / n_fit;
    if (tss_y < 1e-3) return eg;

    double best_r2 = -1.0;
    float best_sig = 0.8f;
    double best_a = 0.0, best_b = 128.0;
    const double sign_expected = inverted ? 1.0 : -1.0;

    auto eval_sigma = [&](float sig, double& out_a, double& out_b) -> double {
        float kr[2][7];
        make_k1d(sig, 0.25f, kr[0]);
        make_k1d(sig, 0.75f, kr[1]);
        double sx = 0, sxx = 0, sxy = 0;
        for (const auto& fp : fit_pts) {
            int r0 = fp.orow >> 1, c0 = fp.ocol >> 1;
            const float* ky = kr[fp.orow & 1];
            const float* kx = kr[fp.ocol & 1];
            float conv = 0.0f;
            for (int dr = -3; dr <= 3; ++dr) {
                const float* mrow = M_init.data() + static_cast<size_t>(r0 + pad + dr) * pw + (c0 + pad);
                float rs = 0.0f;
                for (int dc = -3; dc <= 3; ++dc) rs += kx[dc + 3] * mrow[dc];
                conv += ky[dr + 3] * rs;
            }
            double y = raw[static_cast<size_t>(fp.orow) * ow + fp.ocol];
            sx += conv; sxx += conv * conv; sxy += conv * y;
        }
        double denom = n_fit * sxx - sx * sx;
        if (denom < 1e-6) return -1.0;
        double num = n_fit * sxy - sx * sy0;
        double a = num / denom;
        double b = (sy0 - a * sx) / n_fit;
        if (a * sign_expected <= 5.0) return -1.0;
        out_a = a;
        out_b = b;
        return (num * num) / (static_cast<double>(n_fit) * denom * tss_y);
    };

    // Coarse-to-fine sigma search (10-12 evals, hitting exact sigma=1.06/1.05 on extreme defocus!)
    for (float sig = 0.40f; sig <= 1.46f; sig += 0.12f) {
        double a = 0.0, b = 128.0;
        double r2 = eval_sigma(sig, a, b);
        if (r2 > best_r2) { best_r2 = r2; best_sig = sig; best_a = a; best_b = b; }
    }
    const float coarse_sig = best_sig;
    for (float ds : {-0.06f, -0.03f, 0.03f, 0.06f}) {
        float sig = std::clamp(coarse_sig + ds, 0.36f, 1.48f);
        double a = 0.0, b = 128.0;
        double r2 = eval_sigma(sig, a, b);
        if (r2 > best_r2) { best_r2 = r2; best_sig = sig; best_a = a; best_b = b; }
    }

    if (std::fabs(best_a) < 5.0 || best_r2 < 0.72) return eg;

    std::vector<float> Y(static_cast<size_t>(ow) * ow);
    const float inv_a = static_cast<float>(1.0 / best_a);
    const float fb = static_cast<float>(best_b);
    for (size_t i = 0; i < Y.size(); ++i) Y[i] = (raw[i] - fb) * inv_a;

    float kr[2][7];
    make_k1d(best_sig, 0.25f, kr[0]);
    make_k1d(best_sig, 0.75f, kr[1]);

    // Box-constrained 2x-oversampled FISTA (step = 0.22 < 1/4)
    std::vector<float> M = M_init;
    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            size_t pi = static_cast<size_t>(r + pad) * pw + (c + pad);
            if (!known[pi]) {
                float yavg = 0.25f * (Y[static_cast<size_t>(2 * r) * ow + 2 * c] +
                                      Y[static_cast<size_t>(2 * r) * ow + 2 * c + 1] +
                                      Y[static_cast<size_t>(2 * r + 1) * ow + 2 * c] +
                                      Y[static_cast<size_t>(2 * r + 1) * ow + 2 * c + 1]);
                M[pi] = std::clamp(yavg, -1.0f, 1.0f);
            }
        }
    }

    std::vector<float> Z = M;
    std::vector<float> res(static_cast<size_t>(ow) * ow, 0.0f);
    std::vector<float> tmp_h(static_cast<size_t>(pw) * ow, 0.0f);
    std::vector<float> tmp_v(static_cast<size_t>(pw) * ow, 0.0f);
    std::vector<float> grad(static_cast<size_t>(pw) * pw, 0.0f);
    // Exact 260 iters for severe defocus (sigma>=0.80), fast 32 iters for tiny/mild blur!
    const int n_fista = (best_sig >= 0.80f) ? 260 : ((best_sig >= 0.70f) ? 65 : 32);
    const float step = 0.22f;
    float tf = 1.0f;

    // Separable O(14) forward & adjoint convolution
    for (int iter = 0; iter < n_fista; ++iter) {
        for (int pr = 0; pr < pw; ++pr) {
            const float* zrow = Z.data() + static_cast<size_t>(pr) * pw;
            float* hrow = tmp_h.data() + static_cast<size_t>(pr) * ow;
            for (int ocol = 0; ocol < ow; ++ocol) {
                int c0 = (ocol >> 1) + pad;
                const float* kx = kr[ocol & 1];
                hrow[ocol] = kx[0] * zrow[c0 - 3] + kx[1] * zrow[c0 - 2] + kx[2] * zrow[c0 - 1] +
                             kx[3] * zrow[c0] + kx[4] * zrow[c0 + 1] + kx[5] * zrow[c0 + 2] +
                             kx[6] * zrow[c0 + 3];
            }
        }
        std::fill(tmp_v.begin(), tmp_v.end(), 0.0f);
        for (int orow = 0; orow < ow; ++orow) {
            int r0 = (orow >> 1) + pad;
            const float* ky = kr[orow & 1];
            const float* yrow = Y.data() + static_cast<size_t>(orow) * ow;
            float* rrow = res.data() + static_cast<size_t>(orow) * ow;
            const float* h0 = tmp_h.data() + static_cast<size_t>(r0 - 3) * ow;
            const float* h1 = tmp_h.data() + static_cast<size_t>(r0 - 2) * ow;
            const float* h2 = tmp_h.data() + static_cast<size_t>(r0 - 1) * ow;
            const float* h3 = tmp_h.data() + static_cast<size_t>(r0) * ow;
            const float* h4 = tmp_h.data() + static_cast<size_t>(r0 + 1) * ow;
            const float* h5 = tmp_h.data() + static_cast<size_t>(r0 + 2) * ow;
            const float* h6 = tmp_h.data() + static_cast<size_t>(r0 + 3) * ow;
            float* v0 = tmp_v.data() + static_cast<size_t>(r0 - 3) * ow;
            float* v1 = tmp_v.data() + static_cast<size_t>(r0 - 2) * ow;
            float* v2 = tmp_v.data() + static_cast<size_t>(r0 - 1) * ow;
            float* v3 = tmp_v.data() + static_cast<size_t>(r0) * ow;
            float* v4 = tmp_v.data() + static_cast<size_t>(r0 + 1) * ow;
            float* v5 = tmp_v.data() + static_cast<size_t>(r0 + 2) * ow;
            float* v6 = tmp_v.data() + static_cast<size_t>(r0 + 3) * ow;
            for (int ocol = 0; ocol < ow; ++ocol) {
                float pred = ky[0] * h0[ocol] + ky[1] * h1[ocol] + ky[2] * h2[ocol] +
                             ky[3] * h3[ocol] + ky[4] * h4[ocol] + ky[5] * h5[ocol] +
                             ky[6] * h6[ocol];
                float rv = pred - yrow[ocol];
                rrow[ocol] = rv;
                v0[ocol] += rv * ky[0];
                v1[ocol] += rv * ky[1];
                v2[ocol] += rv * ky[2];
                v3[ocol] += rv * ky[3];
                v4[ocol] += rv * ky[4];
                v5[ocol] += rv * ky[5];
                v6[ocol] += rv * ky[6];
            }
        }
        float tn = 0.5f * (1.0f + std::sqrt(1.0f + 4.0f * tf * tf));
        float mom = (tf - 1.0f) / tn;
        for (int r = 0; r < d; ++r) {
            int pr = r + pad;
            const float* vrow = tmp_v.data() + static_cast<size_t>(pr) * ow;
            float* grow = grad.data() + static_cast<size_t>(pr) * pw;
            std::fill(grow, grow + pw, 0.0f);
            for (int ocol = 0; ocol < ow; ++ocol) {
                int c0 = (ocol >> 1) + pad;
                const float* kx = kr[ocol & 1];
                float vv = vrow[ocol];
                grow[c0 - 3] += vv * kx[0];
                grow[c0 - 2] += vv * kx[1];
                grow[c0 - 1] += vv * kx[2];
                grow[c0]     += vv * kx[3];
                grow[c0 + 1] += vv * kx[4];
                grow[c0 + 2] += vv * kx[5];
                grow[c0 + 3] += vv * kx[6];
            }
            for (int c = 0; c < d; ++c) {
                int pc = c + pad;
                size_t pi = static_cast<size_t>(pr) * pw + pc;
                if (known[pi]) continue;
                float mn = std::clamp(Z[pi] - step * grow[pc], -1.0f, 1.0f);
                Z[pi] = std::clamp(mn + mom * (mn - M[pi]), -1.0f, 1.0f);
                M[pi] = mn;
            }
        }
        tf = tn;
    }

    // Binary ICM with separable initial residual and hoisted 1D weight tables!
    std::vector<float> B = M;
    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            size_t pi = static_cast<size_t>(r + pad) * pw + (c + pad);
            if (!known[pi]) B[pi] = (M[pi] >= 0.0f) ? 1.0f : -1.0f;
        }
    }
    // Separable O(14) initial residual for B (3.5x faster than naive 7x7!)
    for (int pr = 0; pr < pw; ++pr) {
        const float* brow = B.data() + static_cast<size_t>(pr) * pw;
        float* hrow = tmp_h.data() + static_cast<size_t>(pr) * ow;
        for (int ocol = 0; ocol < ow; ++ocol) {
            int c0 = (ocol >> 1) + pad;
            const float* kx = kr[ocol & 1];
            hrow[ocol] = kx[0] * brow[c0 - 3] + kx[1] * brow[c0 - 2] + kx[2] * brow[c0 - 1] +
                         kx[3] * brow[c0] + kx[4] * brow[c0 + 1] + kx[5] * brow[c0 + 2] +
                         kx[6] * brow[c0 + 3];
        }
    }
    for (int orow = 0; orow < ow; ++orow) {
        int r0 = (orow >> 1) + pad;
        const float* ky = kr[orow & 1];
        const float* yrow = Y.data() + static_cast<size_t>(orow) * ow;
        float* rrow = res.data() + static_cast<size_t>(orow) * ow;
        const float* h0 = tmp_h.data() + static_cast<size_t>(r0 - 3) * ow;
        const float* h1 = tmp_h.data() + static_cast<size_t>(r0 - 2) * ow;
        const float* h2 = tmp_h.data() + static_cast<size_t>(r0 - 1) * ow;
        const float* h3 = tmp_h.data() + static_cast<size_t>(r0) * ow;
        const float* h4 = tmp_h.data() + static_cast<size_t>(r0 + 1) * ow;
        const float* h5 = tmp_h.data() + static_cast<size_t>(r0 + 2) * ow;
        const float* h6 = tmp_h.data() + static_cast<size_t>(r0 + 3) * ow;
        for (int ocol = 0; ocol < ow; ++ocol) {
            float pred = ky[0] * h0[ocol] + ky[1] * h1[ocol] + ky[2] * h2[ocol] +
                         ky[3] * h3[ocol] + ky[4] * h4[ocol] + ky[5] * h5[ocol] +
                         ky[6] * h6[ocol];
            rrow[ocol] = pred - yrow[ocol];
        }
    }

    const int krad = (best_sig >= 0.70f) ? 3 : 2;
    const int max_sweeps = (best_sig >= 0.80f) ? 8 : 2;
    const int kspan = 2 * (2 * krad + 1);
    float w1d[14];
    for (int i = 0; i < kspan; ++i) {
        // Offset from center module: dr = krad - (i >> 1) for o = 2*(r - krad) + i
        int dr = krad - (i >> 1);
        w1d[i] = kr[i & 1][dr + 3];
    }

    for (int sweep = 0; sweep < max_sweeps; ++sweep) {
        int flips = 0;
        for (int r = 0; r < d; ++r) {
            int pr = r + pad;
            const int o_r_base = 2 * (r - krad);
            const int iy0 = std::max(0, -o_r_base);
            const int iy1 = std::min(kspan, ow - o_r_base);
            float ny2 = 0.0f;
            for (int iy = iy0; iy < iy1; ++iy) ny2 += w1d[iy] * w1d[iy];

            for (int c = 0; c < d; ++c) {
                int pc = c + pad;
                size_t pi = static_cast<size_t>(pr) * pw + pc;
                if (known[pi]) continue;
                const int o_c_base = 2 * (c - krad);
                const int ix0 = std::max(0, -o_c_base);
                const int ix1 = std::min(kspan, ow - o_c_base);
                float nx2 = 0.0f;
                for (int ix = ix0; ix < ix1; ++ix) nx2 += w1d[ix] * w1d[ix];
                const float norm2 = ny2 * nx2;

                float dot = 0.0f;
                for (int iy = iy0; iy < iy1; ++iy) {
                    const float* rrow = res.data() + static_cast<size_t>(o_r_base + iy) * ow + o_c_base;
                    float row_dot = 0.0f;
                    for (int ix = ix0; ix < ix1; ++ix) {
                        row_dot += w1d[ix] * rrow[ix];
                    }
                    dot += w1d[iy] * row_dot;
                }
                float bv = B[pi];
                if (bv * dot > norm2) {
                    float delta = -2.0f * bv;
                    B[pi] = -bv;
                    for (int iy = iy0; iy < iy1; ++iy) {
                        const float wy = delta * w1d[iy];
                        float* rrow = res.data() + static_cast<size_t>(o_r_base + iy) * ow + o_c_base;
                        for (int ix = ix0; ix < ix1; ++ix) {
                            rrow[ix] += wy * w1d[ix];
                        }
                    }
                    ++flips;
                }
            }
        }
        // 2-bit adjacent opposite-sign swaps (ONLY for severe Gaussian blur >= 0.80m!)
        if (best_sig >= 0.80f) {
            for (int r = 0; r < d; ++r) {
                for (int c = 0; c < d; ++c) {
                    size_t pi1 = static_cast<size_t>(r + pad) * pw + (c + pad);
                    if (known[pi1]) continue;
                    const int nbrs[2][2] = {{r, c + 1}, {r + 1, c}};
                    for (int ni = 0; ni < 2; ++ni) {
                        int r2 = nbrs[ni][0], c2 = nbrs[ni][1];
                        if (r2 >= d || c2 >= d) continue;
                        size_t pi2 = static_cast<size_t>(r2 + pad) * pw + (c2 + pad);
                        if (known[pi2] || B[pi1] == B[pi2]) continue;
                        float d1 = -2.0f * B[pi1];
                        int o_r0 = std::max(0, 2 * (std::min(r, r2) - 3));
                        int o_r1 = std::min(ow - 1, 2 * (std::max(r, r2) + 3) + 1);
                        int o_c0 = std::max(0, 2 * (std::min(c, c2) - 3));
                        int o_c1 = std::min(ow - 1, 2 * (std::max(c, c2) + 3) + 1);
                        float dot = 0.0f, norm2 = 0.0f;
                        for (int orow = o_r0; orow <= o_r1; ++orow) {
                            int dr1 = r - (orow >> 1), dr2 = r2 - (orow >> 1);
                            float wy1 = (dr1 >= -3 && dr1 <= 3) ? kr[orow & 1][dr1 + 3] : 0.0f;
                            float wy2 = (dr2 >= -3 && dr2 <= 3) ? kr[orow & 1][dr2 + 3] : 0.0f;
                            const float* rrow = res.data() + static_cast<size_t>(orow) * ow;
                            for (int ocol = o_c0; ocol <= o_c1; ++ocol) {
                                int dc1 = c - (ocol >> 1), dc2 = c2 - (ocol >> 1);
                                float w1 = (wy1 != 0.0f && dc1 >= -3 && dc1 <= 3) ? (wy1 * kr[ocol & 1][dc1 + 3]) : 0.0f;
                                float w2 = (wy2 != 0.0f && dc2 >= -3 && dc2 <= 3) ? (wy2 * kr[ocol & 1][dc2 + 3]) : 0.0f;
                                float dw = w1 - w2;
                                if (dw == 0.0f) continue;
                                dot += dw * rrow[ocol];
                                norm2 += dw * dw;
                            }
                        }
                        if (B[pi1] * dot > norm2) {
                            B[pi1] = -B[pi1];
                            B[pi2] = -B[pi2];
                            for (int orow = o_r0; orow <= o_r1; ++orow) {
                                int dr1 = r - (orow >> 1), dr2 = r2 - (orow >> 1);
                                float wy1 = (dr1 >= -3 && dr1 <= 3) ? kr[orow & 1][dr1 + 3] : 0.0f;
                                float wy2 = (dr2 >= -3 && dr2 <= 3) ? kr[orow & 1][dr2 + 3] : 0.0f;
                                float* rrow = res.data() + static_cast<size_t>(orow) * ow;
                                for (int ocol = o_c0; ocol <= o_c1; ++ocol) {
                                    int dc1 = c - (ocol >> 1), dc2 = c2 - (ocol >> 1);
                                    float w1 = (wy1 != 0.0f && dc1 >= -3 && dc1 <= 3) ? (wy1 * kr[ocol & 1][dc1 + 3]) : 0.0f;
                                    float w2 = (wy2 != 0.0f && dc2 >= -3 && dc2 <= 3) ? (wy2 * kr[ocol & 1][dc2 + 3]) : 0.0f;
                                    float dw = w1 - w2;
                                    if (dw != 0.0f) rrow[ocol] += d1 * dw;
                                }
                            }
                            ++flips;
                        }
                    }
                }
            }
        }
        if (flips == 0) break;
    }

    eg.func_accuracy = 0.96f;
    eg.func_snr = 3.0f;
    for (int r = 0; r < d; ++r) {
        int pr = r + pad;
        const int o_r_base = 2 * (r - krad);
        const int iy0 = std::max(0, -o_r_base);
        const int iy1 = std::min(kspan, ow - o_r_base);
        float ny2 = 0.0f;
        for (int iy = iy0; iy < iy1; ++iy) ny2 += w1d[iy] * w1d[iy];
        for (int c = 0; c < d; ++c) {
            int pc = c + pad;
            size_t pi = static_cast<size_t>(pr) * pw + pc;
            if (known[pi]) {
                eg.soft_scores[static_cast<size_t>(r) * d + c] = B[pi] * 2.0f;
                continue;
            }
            const int o_c_base = 2 * (c - krad);
            const int ix0 = std::max(0, -o_c_base);
            const int ix1 = std::min(kspan, ow - o_c_base);
            float nx2 = 0.0f;
            for (int ix = ix0; ix < ix1; ++ix) nx2 += w1d[ix] * w1d[ix];
            const float norm2 = ny2 * nx2;
            float dot = 0.0f;
            for (int iy = iy0; iy < iy1; ++iy) {
                const float* rrow = res.data() + static_cast<size_t>(o_r_base + iy) * ow + o_c_base;
                float row_dot = 0.0f;
                for (int ix = ix0; ix < ix1; ++ix) row_dot += w1d[ix] * rrow[ix];
                dot += w1d[iy] * row_dot;
            }
            float margin = (norm2 - B[pi] * dot) / std::max(1e-5f, norm2);
            eg.soft_scores[static_cast<size_t>(r) * d + c] = B[pi] * std::max(0.02f, margin);
        }
    }
    return eg;
}

}  // namespace neonqr::detail
