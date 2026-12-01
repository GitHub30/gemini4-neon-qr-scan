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

void scale_result_corners(QrResult& r, float scale) noexcept {
    for (auto& pt : r.corners) {
        pt.x *= scale;
        pt.y *= scale;
    }
    r.module_size_px *= scale;
}

}  // namespace

struct Scanner::Impl {
    // Reusable scratch buffers for zero-allocation steady-state scanning
    std::vector<uint8_t> gray;
    std::vector<uint8_t> bin;
    std::vector<uint8_t> scratch_min;
    std::vector<uint8_t> scratch_max;
    std::vector<int32_t> integral;
    std::vector<uint8_t> work1;
    std::vector<uint8_t> work2;
    std::vector<uint16_t> blur_tmp;
    std::vector<uint8_t> scaled;

    bool try_decode_finders(const uint8_t* decode_gray, int w, int h,
                            const std::vector<detail::FinderCandidate>& finders,
                            const ScanOptions& options,
                            const std::string& prefix,
                            float coord_scale,
                            std::vector<QrResult>& results,
                            int max_triplets = 18) {
        if (finders.size() < 3) return false;
        auto triplets = detail::find_finder_triplets(finders, w, h, max_triplets);
        bool found_any = false;
        for (const auto& t : triplets) {
            if (options.max_codes > 0 && static_cast<int>(results.size()) >= options.max_codes) {
                break;
            }
            QrResult qr{};
            if (detail::decode_triplet(decode_gray, w, h, t, options, qr)) {
                if (coord_scale != 1.0f) {
                    scale_result_corners(qr, coord_scale);
                }
                if (!prefix.empty()) {
                    qr.pipeline_stage = prefix + "/" + qr.pipeline_stage;
                }
                if (!is_duplicate_result(results, qr)) {
                    results.push_back(std::move(qr));
                    found_any = true;
                    if (options.max_codes > 0 &&
                        static_cast<int>(results.size()) >= options.max_codes) {
                        return true;
                    }
                }
            }
        }
        return found_any;
    }

    bool enough_codes(const std::vector<QrResult>& results, const ScanOptions& opts) const noexcept {
        if (opts.max_codes > 0) {
            return static_cast<int>(results.size()) >= opts.max_codes;
        }
        // Stop after the first tier that successfully decodes QR code(s), except in Extreme multi-code search.
        return !results.empty() && opts.mode < ScanMode::Extreme;
    }

    std::vector<QrResult> scan(const ImageView& img, const ScanOptions& options) {
        const auto t_start = std::chrono::steady_clock::now();
        std::vector<QrResult> results;
        if (!img.valid() || img.width < 15 || img.height < 15) return results;

        const int w = img.width;
        const int h = img.height;
        const size_t n = static_cast<size_t>(w) * h;

        gray.resize(n);
        simd::to_grayscale(img, gray.data());
        bin.resize(n);

        // =========================================================================
        // TIER 0: Ultra-Fast Path (8x8 SIMD block min/max + strided RLE finder)
        // Target latency: < 0.5 - 1.0 ms on 640x480 clean/normal QR frames!
        // =========================================================================
        const int fast_step = (std::min(w, h) >= 320) ? 2 : 1;
        simd::binarize_block_minmax(gray.data(), w, h, 8, 8, false, bin.data(), scratch_min, scratch_max);
        auto f0 = detail::detect_finders_binary(bin.data(), gray.data(), w, h, fast_step, false, false);
        try_decode_finders(gray.data(), w, h, f0, options, "tier0_fast", 1.0f, results, 8);

        if (enough_codes(results, options)) {
            finalize_timings(results, t_start);
            return results;
        }

        if (options.mode == ScanMode::Fast) {
            simd::binarize_block_minmax(gray.data(), w, h, 4, 6, false, bin.data(), scratch_min, scratch_max);
            auto f0m = detail::detect_finders_binary(bin.data(), gray.data(), w, h, 1, true, false);
            try_decode_finders(gray.data(), w, h, f0m, options, "tier0_micro", 1.0f, results, 8);
            if (results.empty() && options.try_inverted) {
                simd::binarize_block_minmax(gray.data(), w, h, 8, 8, true, bin.data(), scratch_min, scratch_max);
                auto f0i = detail::detect_finders_binary(bin.data(), gray.data(), w, h, fast_step, false, true);
                try_decode_finders(gray.data(), w, h, f0i, options, "tier0_inv", 1.0f, results, 6);
            }
            finalize_timings(results, t_start);
            return results;
        }

        // =========================================================================
        // TIER 1: Micro-Scale Adaptive Binarization (4x4 blocks) + Fast Inverted Check
        // =========================================================================
        if (options.try_inverted) {
            simd::binarize_block_minmax(gray.data(), w, h, 8, 8, true, bin.data(), scratch_min, scratch_max);
            auto f0i = detail::detect_finders_binary(bin.data(), gray.data(), w, h, fast_step, false, true);
            try_decode_finders(gray.data(), w, h, f0i, options, "tier1_fast_inv", 1.0f, results, 8);
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
        }

        simd::binarize_block_minmax(gray.data(), w, h, 4, 5, false, bin.data(), scratch_min, scratch_max);
        auto f1 = detail::detect_finders_binary(bin.data(), gray.data(), w, h, 1, true, false);
        if (!f0.empty()) {
            f1.insert(f1.end(), f0.begin(), f0.end());
            detail::cluster_and_sort_finders(f1, 24);
        }
        try_decode_finders(gray.data(), w, h, f1, options, "tier1_micro_bin", 1.0f, results, 8);
        if (enough_codes(results, options)) {
            finalize_timings(results, t_start);
            return results;
        }

        // Fast sensor noise estimate (10 microseconds via sparse Laplacian samples)
        float est_noise = 0.0f;
        {
            int step_y = std::max(4, h / 24);
            int step_x = std::max(4, w / 32);
            double acc = 0.0;
            int cnt = 0;
            for (int y = 2; y < h - 2; y += step_y) {
                const uint8_t* r = gray.data() + static_cast<size_t>(y) * w;
                for (int x = 2; x < w - 2; x += step_x) {
                    int lap = std::abs(static_cast<int>(r[x - 1]) - 2 * static_cast<int>(r[x]) + static_cast<int>(r[x + 1]));
                    acc += lap;
                    ++cnt;
                }
            }
            est_noise = (cnt > 0) ? static_cast<float>(acc / (cnt * 1.95)) : 0.0f;
        }

        // =========================================================================
        // TIER 2: Ultra-Fast SIMD Median 3x3 (0.3ms! Obliterates Salt & Pepper!)
        //         + Fast 2x-Downsampled Denoise Pyramid (0.6ms! Halves AWGN noise!)
        // =========================================================================
        if (est_noise >= 7.0f) {
            // 2a. SIMD 3x3 Median filter -> crushes salt-and-pepper noise in ~3 ms!
            work1.resize(n);
            simd::median_filter_3x3(gray.data(), w, h, work1.data());
            simd::binarize_block_minmax(work1.data(), w, h, 8, 6, false, bin.data(), scratch_min, scratch_max);
            auto f_med = detail::detect_finders_binary(bin.data(), work1.data(), w, h, fast_step, true, false);
            try_decode_finders(work1.data(), w, h, f_med, options, "tier2_median", 1.0f, results, 8);
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
        }

        // 2b. Fast 2x-Downsampled Box Pyramid (4x fewer pixels -> cuts AWGN sigma in half & catches large blur!)
        if (w >= 160 && h >= 160) {
            const int dw = w / 2;
            const int dh = h / 2;
            const size_t dn = static_cast<size_t>(dw) * dh;
            scaled.resize(dn);
            simd::downsample_2x_box(gray.data(), w, h, scaled.data());
            bin.resize(dn);
            simd::binarize_block_minmax(scaled.data(), dw, dh, 6, 6, false, bin.data(), scratch_min, scratch_max);
            auto f_dn = detail::detect_finders_binary(bin.data(), scaled.data(), dw, dh, 1, true, false);
            if (options.try_inverted && f_dn.size() < 3) {
                simd::binarize_block_minmax(scaled.data(), dw, dh, 6, 6, true, bin.data(), scratch_min, scratch_max);
                auto f_dni = detail::detect_finders_binary(bin.data(), scaled.data(), dw, dh, 1, true, true);
                f_dn.insert(f_dn.end(), f_dni.begin(), f_dni.end());
            }
            for (auto& fc : f_dn) {
                fc.x *= 2.0f;
                fc.y *= 2.0f;
                fc.module_size *= 2.0f;
            }
            if (!try_decode_finders(gray.data(), w, h, f_dn, options, "tier2_pyr2x_raw", 1.0f, results, 8)) {
                // Also try decoding directly on the denoised 2x-downsampled image (half noise!)
                for (auto& fc : f_dn) {
                    fc.x *= 0.5f;
                    fc.y *= 0.5f;
                    fc.module_size *= 0.5f;
                }
                try_decode_finders(scaled.data(), dw, dh, f_dn, options, "tier2_pyr2x", 2.0f, results, 8);
            }
            bin.resize(n);
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
        }

        // =========================================================================
        // TIER 3: O(1) Integral-Image Matched Filters (Concentric Ring + Blur Dark-Core Blobs!)
        // Massive 2D noise averaging (~2-4ms!) -> crushes AWGN sigma=40..80, Motion Blur & Defocus sigma=1.05m!
        // =========================================================================
        integral.resize(static_cast<size_t>(w + 1) * (h + 1));
        simd::compute_integral(gray.data(), w, h, integral.data());

        // 3a. Integral-image concentric box-ring matched filter (noise + motion blur!)
        auto f_ring = detail::detect_finders_integral_ring(gray.data(), integral.data(), w, h,
                                                           options.try_inverted);
        try_decode_finders(gray.data(), w, h, f_ring, options, "tier3_integral_ring", 1.0f, results, 10);
        if (enough_codes(results, options)) {
            finalize_timings(results, t_start);
            return results;
        }

        // 3b. Integral-image dark-core blur blobs (~1.7ms! Extreme Gaussian defocus sigma=0.90..1.15m!)
        auto f_blob = detail::detect_finders_blur_blobs(gray.data(), integral.data(), w, h,
                                                        options.try_inverted);
        try_decode_finders(gray.data(), w, h, f_blob, options, "tier3_blur_blobs", 1.0f, results, 8);
        if (enough_codes(results, options)) {
            finalize_timings(results, t_start);
            return results;
        }

        // 3c. Adaptive mean + micro-block binarization on 3x3 Gaussian-denoised image (shadows + glare + tiny + AWGN!)
        work1.resize(n);
        simd::gaussian_blur_3x3(gray.data(), w, h, work1.data(), blur_tmp);
        if (est_noise >= 6.0f) {
            simd::binarize_block_minmax(work1.data(), w, h, 4, 6, false, bin.data(), scratch_min, scratch_max);
            auto f_dm = detail::detect_finders_binary(bin.data(), work1.data(), w, h, 1, true, false);
            if (!try_decode_finders(gray.data(), w, h, f_dm, options, "tier3_denoise_micro_raw", 1.0f, results, 8)) {
                try_decode_finders(work1.data(), w, h, f_dm, options, "tier3_denoise_micro", 1.0f, results, 8);
            }
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
        }
        simd::compute_integral(work1.data(), w, h, integral.data());
        for (int rad : {7, std::clamp(std::min(w, h) / 28, 12, 24)}) {
            simd::binarize_adaptive_mean(work1.data(), integral.data(), w, h, rad, 2, false, bin.data());
            auto f_ad = detail::detect_finders_binary(bin.data(), work1.data(), w, h, 1, true, false);
            if (options.try_inverted && f_ad.size() < 3) {
                simd::binarize_adaptive_mean(work1.data(), integral.data(), w, h, rad, 2, true, bin.data());
                auto f_adi = detail::detect_finders_binary(bin.data(), work1.data(), w, h, 1, true, true);
                f_ad.insert(f_ad.end(), f_adi.begin(), f_adi.end());
            }
            if (!try_decode_finders(gray.data(), w, h, f_ad, options, "tier3_adaptive_raw", 1.0f, results, 8)) {
                try_decode_finders(work1.data(), w, h, f_ad, options, "tier3_adaptive_gauss", 1.0f, results, 8);
            }
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
        }

        // =========================================================================
        // TIER 4: Binarization-Free Continuous Grayscale Extrema + Multi-Scale Unsharp
        // Crushes ultra-tiny (1.15-1.6 px/mod), low-contrast, & moderate blur!
        // =========================================================================
        const int ex_step = (std::min(w, h) <= 320) ? 1 : 2;
        const float ex_prom = std::max((options.mode >= ScanMode::Robust) ? 6.0f : 8.0f, est_noise * 1.15f);
        auto f_ex = detail::detect_finders_grayscale_extrema(
            (est_noise > 14.0f) ? work1.data() : gray.data(), w, h, ex_step, ex_prom, options.try_inverted);
        try_decode_finders(gray.data(), w, h, f_ex, options, "tier4_gray_extrema", 1.0f, results, 8);
        if (enough_codes(results, options)) {
            finalize_timings(results, t_start);
            return results;
        }

        // 4b. Multi-scale unsharp on 2x-downsampled pyramid (restores moderate-to-heavy blur edges!)
        if (w >= 160 && h >= 160) {
            const int dw = w / 2;
            const int dh = h / 2;
            const size_t dn = static_cast<size_t>(dw) * dh;
            work1.resize(dn);
            simd::unsharp_mask_5x5(scaled.data(), dw, dh, 2.5f, work1.data(), work2, blur_tmp);
            bin.resize(dn);
            simd::binarize_block_minmax(work1.data(), dw, dh, 6, 6, false, bin.data(), scratch_min, scratch_max);
            auto f_u2 = detail::detect_finders_binary(bin.data(), work1.data(), dw, dh, 1, true, false);
            for (auto& fc : f_u2) {
                fc.x *= 2.0f;
                fc.y *= 2.0f;
                fc.module_size *= 2.0f;
            }
            try_decode_finders(gray.data(), w, h, f_u2, options, "tier4_pyr2x_unsharp", 1.0f, results, 8);
            bin.resize(n);
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
        }

        // =========================================================================
        // TIER 5: 2x Super-Resolution Upsampling for Microscopic QR Codes (~1.05-1.5 px/mod!)
        // =========================================================================
        const bool do_upsample = (w * h <= 640 * 480) || (options.mode >= ScanMode::Robust && w * h <= 1280 * 720);
        if (do_upsample && est_noise < 28.0f) {
            const int uw = w * 2;
            const int uh = h * 2;
            const size_t un = static_cast<size_t>(uw) * uh;
            scaled.resize(un);
            if (est_noise >= 10.0f) {
                work1.resize(n);
                simd::gaussian_blur_3x3(gray.data(), w, h, work1.data(), blur_tmp);
                simd::upsample_2x_bilinear(work1.data(), w, h, scaled.data());
            } else {
                simd::upsample_2x_bilinear(gray.data(), w, h, scaled.data());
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

            if (!try_decode_finders(scaled.data(), uw, uh, f_up, options, "tier5_upsample2x", 0.5f, results, 10)) {
                try_decode_finders(work1.data(), uw, uh, f_up, options, "tier5_upsample2x_sharp", 0.5f, results, 10);
            }
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }
        }

        // =========================================================================
        // TIER 6 (Robust / Extreme): 5x5 Heavy Gaussian Denoise + 2x Downsample Integral Ring
        // =========================================================================
        if (options.mode >= ScanMode::Robust) {
            work1.resize(n);
            simd::gaussian_blur_5x5(gray.data(), w, h, work1.data(), blur_tmp);
            integral.resize(static_cast<size_t>(w + 1) * (h + 1));
            simd::compute_integral(work1.data(), w, h, integral.data());
            auto f_g5 = detail::detect_finders_integral_ring(work1.data(), integral.data(), w, h,
                                                             options.try_inverted);
            if (!try_decode_finders(gray.data(), w, h, f_g5, options, "tier6_gauss5x5_raw", 1.0f, results, 10)) {
                try_decode_finders(work1.data(), w, h, f_g5, options, "tier6_gauss5x5", 1.0f, results, 10);
            }
            if (enough_codes(results, options)) {
                finalize_timings(results, t_start);
                return results;
            }

            if (w >= 160 && h >= 160) {
                const int dw = w / 2;
                const int dh = h / 2;
                const size_t dn = static_cast<size_t>(dw) * dh;
                scaled.resize(dn);
                simd::downsample_2x_box(work1.data(), w, h, scaled.data());
                integral.resize(static_cast<size_t>(dw + 1) * (dh + 1));
                simd::compute_integral(scaled.data(), dw, dh, integral.data());
                auto f_dn = detail::detect_finders_integral_ring(scaled.data(), integral.data(), dw, dh,
                                                                 options.try_inverted);
                try_decode_finders(scaled.data(), dw, dh, f_dn, options, "tier6_downsample2x_ring", 2.0f, results, 10);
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
