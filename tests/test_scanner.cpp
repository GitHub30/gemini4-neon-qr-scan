#include <cassert>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include "neonqr/neonqr.h"
#include "neonqr/neonqr.hpp"
#include "qr_synth.hpp"

using namespace neonqr;
using namespace neonqr::synth;

namespace {

bool check_decode(Scanner& scanner, const GrayImage& img, const std::string& expected,
                  const ScanOptions& opts, const std::string& label) {
    ImageView view{img.data.data(), img.w, img.h, img.w, PixelFormat::Gray8};
    auto res = scanner.scan(view, opts);
    bool ok = !res.empty() && res[0].text == expected;
    std::cout << (ok ? "[PASS] " : "[FAIL] ") << label;
    if (ok) {
        std::cout << " | " << res[0].decode_time_ms << " ms"
                  << " | stage=" << res[0].pipeline_stage
                  << " | rs_err=" << res[0].rs_errors_corrected
                  << " rs_er=" << res[0].rs_erasures_corrected
                  << " | mod=" << res[0].module_size_px << "px";
    } else if (!res.empty()) {
        std::cout << " | WRONG TEXT: '" << res[0].text << "'";
    }
    std::cout << "\n";
    return ok;
}

}  // namespace

int main() {
    std::cout << "=== libneonqr End-to-End Test Suite (SIMD: " << simd_backend_name() << ") ===\n";
    Scanner scanner;
    ScanOptions bal{};
    bal.mode = ScanMode::Balanced;
    ScanOptions rob{};
    rob.mode = ScanMode::Robust;

    int passed = 0, total = 0;
    auto run_case = [&](bool ok) {
        ++total;
        if (ok) ++passed;
    };

    // 1. Clean VGA
    {
        RenderParams p{};
        p.module_px = 5.0f;
        auto img = render_qr("https://denso-wave.example/clean-vga", QR_ECLEVEL_M, p);
        run_case(check_decode(scanner, img, "https://denso-wave.example/clean-vga", bal, "Clean VGA (5 px/mod)"));
    }

    // 2. Arbitrary rotation (37 deg) + perspective tilt
    {
        RenderParams p{};
        p.module_px = 4.5f;
        p.angle_deg = 37.0f;
        p.persp_x = 0.0012f;
        p.persp_y = -0.0009f;
        auto img = render_qr("TILT-37DEG-PERSP-OK", QR_ECLEVEL_M, p);
        run_case(check_decode(scanner, img, "TILT-37DEG-PERSP-OK", bal, "Rotated 37deg + Perspective"));
    }

    // 3. Tiny QR (1.6 px/module in 640x480 -> ~40x40 px!)
    {
        RenderParams p{};
        p.module_px = 1.6f;
        p.center_x = 210.0f;
        p.center_y = 310.0f;
        auto img = render_qr("TINY-1.6PX-MOD", QR_ECLEVEL_M, p);
        run_case(check_decode(scanner, img, "TINY-1.6PX-MOD", bal, "Tiny QR (1.6 px/mod in VGA)"));
    }

    // 4. Ultra-tiny QR (1.35 px/module!)
    {
        RenderParams p{};
        p.module_px = 1.35f;
        p.angle_deg = 12.0f;
        auto img = render_qr("MICRO-1.35PX", QR_ECLEVEL_Q, p);
        run_case(check_decode(scanner, img, "MICRO-1.35PX", rob, "Ultra-Tiny QR (1.35 px/mod, 12deg)"));
    }

    // 5. Heavy Gaussian Defocus Blur (sigma = 1.05 modules!)
    {
        RenderParams p{};
        p.module_px = 5.0f;
        auto img = render_qr("HEAVY-DEFOCUS-BLUR-1.05M", QR_ECLEVEL_M, p);
        apply_gaussian_blur(img, 1.05f * p.module_px);
        run_case(check_decode(scanner, img, "HEAVY-DEFOCUS-BLUR-1.05M", bal, "Gaussian Blur (sigma=1.05 mod)"));
    }

    // 6. Strong Directional Motion Blur (2.2 modules at 25 deg!)
    {
        RenderParams p{};
        p.module_px = 5.0f;
        auto img = render_qr("MOTION-BLUR-2.2MOD-25DEG", QR_ECLEVEL_M, p);
        apply_motion_blur(img, 2.2f * p.module_px, 25.0f);
        run_case(check_decode(scanner, img, "MOTION-BLUR-2.2MOD-25DEG", bal, "Motion Blur (2.2 mod @ 25deg)"));
    }

    // 7. Heavy AWGN Noise (sigma = 45!)
    {
        RenderParams p{};
        p.module_px = 4.5f;
        auto img = render_qr("HEAVY-AWGN-SIGMA45", QR_ECLEVEL_M, p);
        apply_gaussian_noise(img, 45.0f, 1001);
        run_case(check_decode(scanner, img, "HEAVY-AWGN-SIGMA45", rob, "Heavy AWGN Noise (sigma=45)"));
    }

    // 8. Salt & Pepper Noise (10%)
    {
        RenderParams p{};
        p.module_px = 4.5f;
        auto img = render_qr("SALT-PEPPER-10PCT", QR_ECLEVEL_M, p);
        apply_salt_pepper(img, 0.10f, 2002);
        run_case(check_decode(scanner, img, "SALT-PEPPER-10PCT", bal, "Salt & Pepper Noise (10%)"));
    }

    // 9. Low contrast (35 gray levels) + harsh shadow gradient
    {
        RenderParams p{};
        p.module_px = 4.5f;
        p.dark_level = 95.0f;
        p.light_level = 132.0f;
        p.bg_level = 132.0f;
        auto img = render_qr("LOW-CONTRAST-SHADOW", QR_ECLEVEL_M, p);
        apply_uneven_lighting(img, 0.85f, 0.55f);
        run_case(check_decode(scanner, img, "LOW-CONTRAST-SHADOW", bal, "Low Contrast (37 gray) + Shadow"));
    }

    // 10. Inverted QR (white on black)
    {
        RenderParams p{};
        p.module_px = 4.5f;
        p.inverted = true;
        auto img = render_qr("INVERTED-WHITE-ON-BLACK", QR_ECLEVEL_M, p);
        run_case(check_decode(scanner, img, "INVERTED-WHITE-ON-BLACK", bal, "Inverted (Light-on-Dark)"));
    }

    // 11. C API smoke test
    {
        RenderParams p{};
        p.module_px = 4.0f;
        auto img = render_qr("C-API-OK-999", QR_ECLEVEL_L, p);
        neonqr_scanner_t* csc = neonqr_scanner_create();
        neonqr_options_t copts = neonqr_default_options();
        neonqr_result_list_t list{};
        int cnt = neonqr_scanner_scan(csc, img.data.data(), img.w, img.h, img.w,
                                      NEONQR_FMT_GRAY8, &copts, &list);
        bool ok = (cnt == 1 && std::string(list.items[0].text) == "C-API-OK-999");
        std::cout << (ok ? "[PASS] " : "[FAIL] ") << "C API Scan\n";
        neonqr_result_list_free(&list);
        neonqr_scanner_destroy(csc);
        run_case(ok);
    }

    // 12. Multi-Frame Extreme AWGN Burst (sigma = 80! Completely unreadable in single frame!)
    {
        MultiFrameScanner mf(16);
        std::vector<GrayImage> burst;
        std::vector<ImageView> views;
        std::string payload = "MULTIFRAME-SIGMA80-FUSION";
        for (int f = 0; f < 10; ++f) {
            RenderParams p{};
            p.img_w = 320;
            p.img_h = 240;
            p.module_px = 3.5f;
            p.subpixel_dx = 0.7f * std::sin(f * 1.1f);
            p.subpixel_dy = 0.7f * std::cos(f * 0.9f);
            auto img = render_qr(payload, QR_ECLEVEL_M, p);
            apply_gaussian_noise(img, 80.0f, 5000 + f);
            burst.push_back(std::move(img));
        }
        for (const auto& img : burst) {
            views.push_back({img.data.data(), img.w, img.h, img.w, PixelFormat::Gray8});
        }
        auto res = mf.scan_sequence(views, rob);
        bool ok = !res.empty() && res[0].text == payload;
        std::cout << (ok ? "[PASS] " : "[FAIL] ") << "Multi-Frame Extreme Noise (sigma=80, 10 frames)";
        if (ok) {
            std::cout << " | frames=" << res[0].frames_used
                      << " | total=" << res[0].decode_time_ms << " ms"
                      << " | stage=" << res[0].pipeline_stage;
        }
        std::cout << "\n";
        run_case(ok);
    }

    // 13. Multi-Frame Sub-Nyquist Tiny QR (1.15 px/module + jitter + noise -> 2x Drizzle SR!)
    {
        MultiFrameScanner mf(16);
        std::vector<GrayImage> burst;
        std::vector<ImageView> views;
        std::string payload = "SUBNYQUIST-1.15PX-SR";
        for (int f = 0; f < 12; ++f) {
            RenderParams p{};
            p.img_w = 240;
            p.img_h = 180;
            p.module_px = 1.15f;
            p.subpixel_dx = 0.45f * std::cos(f * 0.8f) + 0.15f * (f % 3);
            p.subpixel_dy = 0.45f * std::sin(f * 1.3f) + 0.12f * (f % 2);
            auto img = render_qr(payload, QR_ECLEVEL_M, p);
            apply_gaussian_blur(img, 0.35f);
            apply_gaussian_noise(img, 14.0f, 7000 + f);
            burst.push_back(std::move(img));
        }
        for (const auto& img : burst) {
            views.push_back({img.data.data(), img.w, img.h, img.w, PixelFormat::Gray8});
        }
        auto res = mf.scan_sequence(views, rob);
        bool ok = !res.empty() && res[0].text == payload;
        std::cout << (ok ? "[PASS] " : "[FAIL] ") << "Multi-Frame Sub-Nyquist Tiny (1.15 px/mod + blur + noise)";
        if (ok) {
            std::cout << " | frames=" << res[0].frames_used
                      << " | total=" << res[0].decode_time_ms << " ms"
                      << " | stage=" << res[0].pipeline_stage;
        }
        std::cout << "\n";
        run_case(ok);
    }

    std::cout << "\nSummary: " << passed << "/" << total << " passed.\n";
    return (passed == total) ? 0 : 1;
}
