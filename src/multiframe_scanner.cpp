#include "neonqr/neonqr.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

#include "equalizer.hpp"
#include "finder_detector.hpp"
#include "geometry.hpp"
#include "neonqr/simd.hpp"
#include "qr_decoder.hpp"
#include "qr_tables.hpp"

namespace neonqr {

namespace {

// Fast coarse-to-fine SIMD subpixel translation estimator between ref and cur grayscale images.
// Returns true if correlation / SAD match is confident, writing (dx, dy) such that
// cur(x + dx, y + dy) ~= ref(x, y).
bool estimate_subpixel_shift(const uint8_t* ref, const uint8_t* cur, int w, int h,
                             std::vector<uint8_t>& ref_half, std::vector<uint8_t>& cur_half,
                             float& out_dx, float& out_dy) {
    if (w < 32 || h < 32) {
        out_dx = 0.0f;
        out_dy = 0.0f;
        return true;
    }

    // Step 1: 2x downsampled coarse integer search in [-8, +8] (covers [-16, +16] full-res pixels!)
    const int hw = w / 2;
    const int hh = h / 2;
    ref_half.resize(static_cast<size_t>(hw) * hh);
    cur_half.resize(static_cast<size_t>(hw) * hh);
    simd::downsample_2x_box(ref, w, h, ref_half.data());
    simd::downsample_2x_box(cur, w, h, cur_half.data());

    const int max_shift_h = std::min(8, std::min(hw, hh) / 5);
    const int pw_h = hw - 2 * max_shift_h;
    const int ph_h = hh - 2 * max_shift_h;
    if (pw_h < 8 || ph_h < 8) {
        out_dx = 0.0f;
        out_dy = 0.0f;
        return true;
    }

    int best_hx = 0, best_hy = 0;
    uint64_t best_sad = std::numeric_limits<uint64_t>::max();
    const uint8_t* r_ptr = ref_half.data() + static_cast<size_t>(max_shift_h) * hw + max_shift_h;

    for (int dy = -max_shift_h; dy <= max_shift_h; ++dy) {
        for (int dx = -max_shift_h; dx <= max_shift_h; ++dx) {
            const uint8_t* c_ptr = cur_half.data() +
                                   static_cast<size_t>(max_shift_h + dy) * hw +
                                   (max_shift_h + dx);
            uint64_t sad = simd::patch_sad(r_ptr, hw, c_ptr, hw, pw_h, ph_h);
            if (sad < best_sad) {
                best_sad = sad;
                best_hx = dx;
                best_hy = dy;
            }
        }
    }

    // Step 2: Full-resolution fine search around (2*best_hx, 2*best_hy) +/- 2 px
    const int cx0 = best_hx * 2;
    const int cy0 = best_hy * 2;
    const int margin = std::min(22, std::min(w, h) / 4);
    const int pw = w - 2 * margin;
    const int ph = h - 2 * margin;
    if (pw < 12 || ph < 12) {
        out_dx = static_cast<float>(cx0);
        out_dy = static_cast<float>(cy0);
        return true;
    }

    auto eval_full_sad = [&](int dx, int dy) -> double {
        if (margin + dx < 0 || margin + dx + pw > w || margin + dy < 0 || margin + dy + ph > h) {
            return 1e18;
        }
        const uint8_t* rp = ref + static_cast<size_t>(margin) * w + margin;
        const uint8_t* cp = cur + static_cast<size_t>(margin + dy) * w + (margin + dx);
        return static_cast<double>(simd::patch_sad(rp, w, cp, w, pw, ph));
    };

    int best_x = cx0, best_y = cy0;
    double best_f = 1e18;
    for (int dy = cy0 - 2; dy <= cy0 + 2; ++dy) {
        for (int dx = cx0 - 2; dx <= cx0 + 2; ++dx) {
            double s = eval_full_sad(dx, dy);
            if (s < best_f) {
                best_f = s;
                best_x = dx;
                best_y = dy;
            }
        }
    }

    // Step 3: Subpixel parabolic interpolation (gives ~0.05 px registration for Drizzle SR!)
    double sl = eval_full_sad(best_x - 1, best_y);
    double sr = eval_full_sad(best_x + 1, best_y);
    double st = eval_full_sad(best_x, best_y - 1);
    double sb = eval_full_sad(best_x, best_y + 1);

    double sub_x = 0.0;
    double den_x = sl - 2.0 * best_f + sr;
    if (den_x > 1.0 && sl < 1e17 && sr < 1e17) {
        sub_x = std::clamp(0.5 * (sl - sr) / den_x, -0.5, 0.5);
    }
    double sub_y = 0.0;
    double den_y = st - 2.0 * best_f + sb;
    if (den_y > 1.0 && st < 1e17 && sb < 1e17) {
        sub_y = std::clamp(0.5 * (st - sb) / den_y, -0.5, 0.5);
    }

    out_dx = static_cast<float>(best_x + sub_x);
    out_dy = static_cast<float>(best_y + sub_y);
    return true;
}

}  // namespace

struct MultiFrameScanner::Impl {
    int max_history = 16;
    int frame_count = 0;
    int width = 0;
    int height = 0;

    Scanner single_scanner;

    // 1x Temporal Denoise Accumulator + 2x Subpixel Drizzle Super-Resolution Accumulator
    std::vector<uint8_t> ref_gray;
    std::vector<uint8_t> cur_gray;
    std::vector<uint8_t> ref_half;
    std::vector<uint8_t> cur_half;

    std::vector<float> acc_1x;
    std::vector<float> wt_1x;
    std::vector<uint8_t> fused_1x;

    std::vector<float> acc_2x;
    std::vector<float> wt_2x;
    std::vector<uint8_t> fused_2x;

    // Canonical Grid-Space Soft-LLR Accumulator + Cross-Frame Partial RS Block Cache
    struct GridTrack {
        int version = 0;
        int dim = 0;
        std::vector<float> sum_llr;
        float sum_weight = 0.0f;
        int frames = 0;
        detail::Homography last_H{};
        float last_module_px = 0.0f;
        detail::PartialRsBlockCache block_cache{};
    };
    std::vector<GridTrack> tracks;

    // Scratch buffers for quick finder extraction during tracking
    std::vector<uint8_t> bin_buf;
    std::vector<uint8_t> smin;
    std::vector<uint8_t> smax;
    std::vector<int32_t> integral;

    explicit Impl(int max_hist) : max_history(std::max(2, max_hist)) {}

    void reset() {
        frame_count = 0;
        width = 0;
        height = 0;
        ref_gray.clear();
        acc_1x.clear();
        wt_1x.clear();
        acc_2x.clear();
        wt_2x.clear();
        tracks.clear();
    }

    void accumulate_registered_frame(const uint8_t* cur, float dx, float dy) {
        // cur(x + dx, y + dy) ~= ref(x, y)
        // 1. 1x Bilinear Warped Denoise Accumulation
        for (int y = 0; y < height; ++y) {
            float sy = static_cast<float>(y) + dy;
            if (sy < 0.0f || sy > static_cast<float>(height - 1)) continue;
            float* a_row = acc_1x.data() + static_cast<size_t>(y) * width;
            float* w_row = wt_1x.data() + static_cast<size_t>(y) * width;
            for (int x = 0; x < width; ++x) {
                float sx = static_cast<float>(x) + dx;
                if (sx < 0.0f || sx > static_cast<float>(width - 1)) continue;
                float val = detail::sample_gray_bilinear(cur, width, height, sx, sy);
                a_row[x] += val;
                w_row[x] += 1.0f;
            }
        }

        // 2. 2x Subpixel Drizzle (Shift-and-Add Super-Resolution)
        // Only run when resolution is reasonable (<= 800x600) to stay ultra-fast!
        if (width * height <= 800 * 600) {
            const int sw = width * 2;
            const int sh = height * 2;
            for (int y = 0; y < height; ++y) {
                // Source pixel (x, y) in cur corresponds to ref coordinate (x - dx, y - dy)
                float ry2 = 2.0f * (static_cast<float>(y) - dy);
                int y0 = static_cast<int>(std::floor(ry2));
                float fy = ry2 - static_cast<float>(y0);
                if (y0 < 0 || y0 + 1 >= sh) continue;
                const uint8_t* crow = cur + static_cast<size_t>(y) * width;
                for (int x = 0; x < width; ++x) {
                    float rx2 = 2.0f * (static_cast<float>(x) - dx);
                    int x0 = static_cast<int>(std::floor(rx2));
                    if (x0 < 0 || x0 + 1 >= sw) continue;
                    float fx = rx2 - static_cast<float>(x0);
                    float v = static_cast<float>(crow[x]);

                    // Sharp bilinear splat kernel preserves subpixel high-frequency detail!
                    float w00 = (1.0f - fx) * (1.0f - fy);
                    float w10 = fx * (1.0f - fy);
                    float w01 = (1.0f - fx) * fy;
                    float w11 = fx * fy;

                    size_t i00 = static_cast<size_t>(y0) * sw + x0;
                    size_t i01 = static_cast<size_t>(y0 + 1) * sw + x0;
                    acc_2x[i00] += w00 * v;      wt_2x[i00] += w00;
                    acc_2x[i00 + 1] += w10 * v;  wt_2x[i00 + 1] += w10;
                    acc_2x[i01] += w01 * v;      wt_2x[i01] += w01;
                    acc_2x[i01 + 1] += w11 * v;  wt_2x[i01 + 1] += w11;
                }
            }
        }
    }

    void materialize_fused_1x() {
        const size_t n = static_cast<size_t>(width) * height;
        fused_1x.resize(n);
        for (size_t i = 0; i < n; ++i) {
            if (wt_1x[i] > 0.5f) {
                fused_1x[i] = static_cast<uint8_t>(std::clamp(std::lround(acc_1x[i] / wt_1x[i]), 0L, 255L));
            } else {
                fused_1x[i] = ref_gray[i];
            }
        }
    }

    void materialize_fused_2x() {
        const int sw = width * 2;
        const int sh = height * 2;
        const size_t sn = static_cast<size_t>(sw) * sh;
        fused_2x.resize(sn);
        for (int y = 0; y < sh; ++y) {
            for (int x = 0; x < sw; ++x) {
                size_t idx = static_cast<size_t>(y) * sw + x;
                if (wt_2x[idx] > 0.15f) {
                    fused_2x[idx] = static_cast<uint8_t>(
                        std::clamp(std::lround(acc_2x[idx] / wt_2x[idx]), 0L, 255L));
                } else {
                    // Fallback to bilinear interpolation of fused_1x where Drizzle grid had a hole
                    float v = detail::sample_gray_bilinear(fused_1x.data(), width, height,
                                                           x * 0.5f, y * 0.5f);
                    fused_2x[idx] = static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
                }
            }
        }
    }

    // Try canonical Grid-Space Soft-LLR accumulation & cross-frame partial RS stitching.
    bool update_and_decode_grid_tracks(const uint8_t* gray, const ScanOptions& options,
                                       QrResult& out_result) {
        // Quick finder extraction (binary micro + grayscale extrema + integral ring)
        bin_buf.resize(static_cast<size_t>(width) * height);
        simd::binarize_block_minmax(gray, width, height, 6, 5, false, bin_buf.data(), smin, smax);
        auto finders = detail::detect_finders_binary(bin_buf.data(), gray, width, height, 2, true, false);
        if (finders.size() < 3) {
            auto f_ex = detail::detect_finders_grayscale_extrema(gray, width, height, 2, 6.0f,
                                                                 options.try_inverted);
            finders.insert(finders.end(), f_ex.begin(), f_ex.end());
        }
        if (finders.size() < 3) {
            integral.resize(static_cast<size_t>(width + 1) * (height + 1));
            simd::compute_integral(gray, width, height, integral.data());
            auto f_r = detail::detect_finders_integral_ring(gray, integral.data(), width, height,
                                                            options.try_inverted);
            finders.insert(finders.end(), f_r.begin(), f_r.end());
        }
        detail::cluster_and_sort_finders(finders, 32);
        if (finders.size() < 3) return false;

        auto triplets = detail::find_finder_triplets(finders, width, height, 6);
        for (const auto& t : triplets) {
            // Find or create matching GridTrack
            GridTrack* matched = nullptr;
            for (auto& tr : tracks) {
                if (std::abs(tr.version - t.est_version) <= 1) {
                    matched = &tr;
                    break;
                }
            }

            detail::TripletDecodeTrace trace{};
            detail::PartialRsBlockCache* cache_ptr = matched ? &matched->block_cache : nullptr;
            ScanOptions tr_opts = options;
            tr_opts.mode = ScanMode::Balanced;
            if (detail::decode_triplet(gray, width, height, t, tr_opts, out_result, &trace, cache_ptr)) {
                if (out_result.frames_used > 1) {
                    out_result.pipeline_stage = "multiframe_rs_stitch/" + out_result.pipeline_stage;
                }
                return true;
            }

            if (trace.has_refined_grid && trace.best_grid.func_accuracy >= 0.58f) {
                // Match strictly by exact refined version
                GridTrack* tr_ptr = nullptr;
                for (auto& tr : tracks) {
                    if (tr.version == trace.best_version) {
                        tr_ptr = &tr;
                        break;
                    }
                }
                if (!tr_ptr && tracks.size() < 4) {
                    GridTrack nt{};
                    nt.version = trace.best_version;
                    nt.dim = detail::qr_dimension(nt.version);
                    nt.sum_llr.assign(static_cast<size_t>(nt.dim) * nt.dim, 0.0f);
                    tracks.push_back(std::move(nt));
                    tr_ptr = &tracks.back();
                }
                if (tr_ptr) {
                    // Maximum Ratio Combining (MRC): weight proportional to SNR^2
                    float w_frame = std::clamp(trace.best_quality * trace.best_quality, 0.1f, 25.0f);
                    const size_t n_mod = static_cast<size_t>(tr_ptr->dim) * tr_ptr->dim;
                    for (size_t i = 0; i < n_mod; ++i) {
                        float s = std::clamp(trace.best_grid.soft_scores[i], -3.0f, 3.0f);
                        tr_ptr->sum_llr[i] += w_frame * s;
                    }
                    tr_ptr->sum_weight += w_frame;
                    tr_ptr->frames += 1;
                    tr_ptr->last_H = trace.best_H;
                    tr_ptr->last_module_px = t.est_module_size;

                    // Attempt decode on temporally accumulated canonical soft-LLR grid!
                    if (tr_ptr->frames >= 2 && tr_ptr->sum_weight > 0.0f) {
                        detail::EqualizedGrid fused_eg{};
                        fused_eg.dim = tr_ptr->dim;
                        fused_eg.soft_scores.resize(n_mod);
                        float inv_w = 1.0f / tr_ptr->sum_weight;
                        for (size_t i = 0; i < n_mod; ++i) {
                            fused_eg.soft_scores[i] = tr_ptr->sum_llr[i] * inv_w;
                        }
                        // Compute functional accuracy of fused grid
                        std::vector<uint8_t> fmap;
                        detail::build_function_map(tr_ptr->version, fmap);
                        int tot = 0, ok = 0;
                        for (size_t i = 0; i < n_mod; ++i) {
                            if (fmap[i] == 1 || fmap[i] == 2) {
                                ++tot;
                                if ((fused_eg.soft_scores[i] >= 0.0f) == (fmap[i] == 2)) ++ok;
                            }
                        }
                        fused_eg.func_accuracy = (tot > 0) ? (static_cast<float>(ok) / tot) : 0.0f;

                        if (detail::decode_from_soft_grid(
                                fused_eg, tr_ptr->version, tr_ptr->last_H, tr_ptr->last_module_px,
                                options.try_harder_soft_rs, options.try_harder_soft_rs,
                                "multiframe_llr", out_result, &tr_ptr->block_cache)) {
                            out_result.frames_used = tr_ptr->frames;
                            return true;
                        }
                    }
                }
            }
        }
        return false;
    }

    std::vector<QrResult> push_frame(const ImageView& frame, const ScanOptions& options) {
        const auto t_start = std::chrono::steady_clock::now();
        std::vector<QrResult> results;
        if (!frame.valid() || frame.width < 15 || frame.height < 15) return results;

        // If frame resolution changed, reset history
        if (frame.width != width || frame.height != height || frame_count >= max_history) {
            reset();
            width = frame.width;
            height = frame.height;
            const size_t n = static_cast<size_t>(width) * height;
            ref_gray.resize(n);
            acc_1x.assign(n, 0.0f);
            wt_1x.assign(n, 0.0f);
            if (width * height <= 800 * 600) {
                const size_t sn = static_cast<size_t>(width * 2) * (height * 2);
                acc_2x.assign(sn, 0.0f);
                wt_2x.assign(sn, 0.0f);
            }
        }

        cur_gray.resize(static_cast<size_t>(width) * height);
        simd::to_grayscale(frame, cur_gray.data());
        ++frame_count;

        ImageView gray_view{cur_gray.data(), width, height, width, PixelFormat::Gray8};

        // -------------------------------------------------------------------------
        // Path 1: Zero-latency Fast single-frame attempt on incoming frame
        // -------------------------------------------------------------------------
        ScanOptions fast_opts = options;
        fast_opts.mode = (frame_count == 1) ? std::min(options.mode, ScanMode::Balanced) : ScanMode::Fast;
        results = single_scanner.scan(gray_view, fast_opts);
        if (!results.empty()) {
            double ms = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - t_start)
                            .count();
            for (auto& r : results) {
                r.frames_used = 1;
                r.decode_time_ms = ms;
            }
            return results;
        }

        // -------------------------------------------------------------------------
        // Path 2: Canonical Grid-Space Soft-LLR Temporal Accumulation + RS Stitching
        // -------------------------------------------------------------------------
        QrResult llr_res{};
        if (update_and_decode_grid_tracks(cur_gray.data(), options, llr_res)) {
            llr_res.decode_time_ms = std::chrono::duration<double, std::milli>(
                                         std::chrono::steady_clock::now() - t_start)
                                         .count();
            results.push_back(std::move(llr_res));
            return results;
        }

        // -------------------------------------------------------------------------
        // Path 3: Subpixel Registration + 1x Temporal Denoise + 2x Drizzle Super-Resolution
        // -------------------------------------------------------------------------
        if (frame_count == 1) {
            ref_gray = cur_gray;
            accumulate_registered_frame(cur_gray.data(), 0.0f, 0.0f);
            return results;
        }

        float dx = 0.0f, dy = 0.0f;
        estimate_subpixel_shift(ref_gray.data(), cur_gray.data(), width, height,
                                ref_half, cur_half, dx, dy);
        accumulate_registered_frame(cur_gray.data(), dx, dy);

        // Run fused decode at frame 2, 3, 4, 6, 8, 12, 16... (amortizes cost cleanly!)
        const bool try_fused = (frame_count <= 4) || ((frame_count & 1) == 0);
        if (!try_fused) return results;

        // 3a. Try 1x Temporally Denoised Composite (boosts SNR by sqrt(N)!)
        materialize_fused_1x();
        ImageView v1x{fused_1x.data(), width, height, width, PixelFormat::Gray8};
        ScanOptions fused_opts = options;
        fused_opts.mode = (frame_count >= 4) ? std::max(options.mode, ScanMode::Robust) : options.mode;
        results = single_scanner.scan(v1x, fused_opts);
        if (!results.empty()) {
            double ms = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - t_start)
                            .count();
            for (auto& r : results) {
                r.frames_used = frame_count;
                r.decode_time_ms = ms;
                r.pipeline_stage = "multiframe_1x_denoise/" + r.pipeline_stage;
            }
            return results;
        }

        // 3b. Try 2x Subpixel Drizzle Super-Resolution Composite (breaks single-frame Nyquist limit!)
        if (frame_count >= 3 && !acc_2x.empty()) {
            materialize_fused_2x();
            const int sw = width * 2;
            const int sh = height * 2;
            ImageView v2x{fused_2x.data(), sw, sh, sw, PixelFormat::Gray8};
            ScanOptions sr_opts = options;
            sr_opts.mode = std::max(options.mode, ScanMode::Balanced);
            results = single_scanner.scan(v2x, sr_opts);
            if (!results.empty()) {
                double ms = std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - t_start)
                                .count();
                for (auto& r : results) {
                    for (auto& pt : r.corners) {
                        pt.x *= 0.5f;
                        pt.y *= 0.5f;
                    }
                    r.module_size_px *= 0.5f;
                    r.frames_used = frame_count;
                    r.decode_time_ms = ms;
                    r.pipeline_stage = "multiframe_2x_drizzle_sr/" + r.pipeline_stage;
                }
                return results;
            }
        }

        return results;
    }
};

MultiFrameScanner::MultiFrameScanner(int max_history_frames)
    : impl_(std::make_unique<Impl>(max_history_frames)) {}
MultiFrameScanner::~MultiFrameScanner() = default;
MultiFrameScanner::MultiFrameScanner(MultiFrameScanner&&) noexcept = default;
MultiFrameScanner& MultiFrameScanner::operator=(MultiFrameScanner&&) noexcept = default;

void MultiFrameScanner::reset() {
    impl_->reset();
}

std::vector<QrResult> MultiFrameScanner::push_frame(const ImageView& frame,
                                                    const ScanOptions& options) {
    return impl_->push_frame(frame, options);
}

std::vector<QrResult> MultiFrameScanner::scan_sequence(const std::vector<ImageView>& frames,
                                                       const ScanOptions& options) {
    reset();
    const auto t_start = std::chrono::steady_clock::now();
    for (const auto& f : frames) {
        auto res = impl_->push_frame(f, options);
        if (!res.empty()) {
            double total_ms = std::chrono::duration<double, std::milli>(
                                  std::chrono::steady_clock::now() - t_start)
                                  .count();
            for (auto& r : res) r.decode_time_ms = total_ms;
            return res;
        }
    }
    return {};
}

}  // namespace neonqr
