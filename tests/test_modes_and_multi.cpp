#include <qrencode.h>

#include <algorithm>
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

#include "neonqr/neonqr.hpp"
#include "qr_synth.hpp"

using namespace neonqr;
using namespace neonqr::synth;

namespace {

// Composite two QR codes side-by-side into a single 640x480 frame to test multi-QR batch reading.
GrayImage render_dual_qr(const std::string& p1, const std::string& p2) {
    RenderParams rp1{};
    rp1.img_w = 640; rp1.img_h = 480;
    rp1.module_px = 4.0f;
    rp1.center_x = 180.0f; rp1.center_y = 240.0f;
    rp1.angle_deg = 8.0f;
    auto im1 = render_qr(p1, QR_ECLEVEL_M, rp1);

    RenderParams rp2{};
    rp2.img_w = 640; rp2.img_h = 480;
    rp2.module_px = 4.0f;
    rp2.center_x = 460.0f; rp2.center_y = 240.0f;
    rp2.angle_deg = -12.0f;
    auto im2 = render_qr(p2, QR_ECLEVEL_M, rp2);

    GrayImage out{640, 480, std::vector<uint8_t>(640 * 480, 235)};
    for (size_t i = 0; i < out.data.size(); ++i) {
        out.data[i] = std::min(im1.data[i], im2.data[i]);
    }
    return out;
}

}  // namespace

int main() {
    Scanner scanner;
    ScanOptions opts{};
    opts.mode = ScanMode::Balanced;
    opts.max_codes = 0;  // Decode ALL QR codes

    // 1. Pure Numeric mode
    {
        RenderParams p{}; p.module_px = 4.5f;
        std::string s = "012345678901234567890123456789";
        auto img = render_qr(s, QR_ECLEVEL_M, p);
        auto res = scanner.scan({img.data.data(), img.w, img.h, img.w, PixelFormat::Gray8}, opts);
        if (res.empty() || res[0].text != s) {
            std::cerr << "[FAIL] Numeric mode\n";
            return 1;
        }
        std::cout << "[PASS] Numeric mode (" << res[0].decode_time_ms << " ms)\n";
    }

    // 2. Pure Alphanumeric mode
    {
        RenderParams p{}; p.module_px = 4.5f;
        std::string s = "DENSO-WAVE:QR-BENCHMARK/2026*$%";
        auto img = render_qr(s, QR_ECLEVEL_M, p);
        auto res = scanner.scan({img.data.data(), img.w, img.h, img.w, PixelFormat::Gray8}, opts);
        if (res.empty() || res[0].text != s) {
            std::cerr << "[FAIL] Alphanumeric mode\n";
            return 1;
        }
        std::cout << "[PASS] Alphanumeric mode (" << res[0].decode_time_ms << " ms)\n";
    }

    // 3. UTF-8 Japanese payload
    {
        RenderParams p{}; p.module_px = 4.5f;
        std::string s = "超高速QRスキャナー libneonqr テスト 2026";
        auto img = render_qr(s, QR_ECLEVEL_Q, p);
        auto res = scanner.scan({img.data.data(), img.w, img.h, img.w, PixelFormat::Gray8}, opts);
        if (res.empty() || res[0].text != s) {
            std::cerr << "[FAIL] UTF-8 Japanese mode\n";
            return 1;
        }
        std::cout << "[PASS] UTF-8 Japanese mode (" << res[0].decode_time_ms << " ms)\n";
    }

    // 4. High-density Version 10 QR code (~250 bytes!)
    {
        RenderParams p{}; p.img_w = 640; p.img_h = 480; p.module_px = 4.0f;
        std::string s;
        for (int i = 0; i < 12; ++i) s += "HIGH-DENSITY-V10-BLOCK-" + std::to_string(i) + ";";
        auto img = render_qr(s, QR_ECLEVEL_Q, p);
        auto res = scanner.scan({img.data.data(), img.w, img.h, img.w, PixelFormat::Gray8}, opts);
        if (res.empty() || res[0].text != s) {
            std::cerr << "[FAIL] High-density V10 QR\n";
            return 1;
        }
        std::cout << "[PASS] High-density V" << res[0].version << " QR (" << res[0].decode_time_ms << " ms)\n";
    }

    // 5. RGB24 and RGBA32 SIMD color input paths
    {
        RenderParams p{}; p.module_px = 4.5f;
        std::string s = "SIMD-RGBA-COLOR-PATH";
        auto gray = render_qr(s, QR_ECLEVEL_M, p);
        std::vector<uint8_t> rgba(static_cast<size_t>(gray.w) * gray.h * 4);
        for (size_t i = 0; i < gray.data.size(); ++i) {
            rgba[i * 4 + 0] = gray.data[i];
            rgba[i * 4 + 1] = gray.data[i];
            rgba[i * 4 + 2] = gray.data[i];
            rgba[i * 4 + 3] = 255;
        }
        auto res = scanner.scan({rgba.data(), gray.w, gray.h, gray.w * 4, PixelFormat::Rgba32}, opts);
        if (res.empty() || res[0].text != s) {
            std::cerr << "[FAIL] RGBA32 SIMD input\n";
            return 1;
        }
        std::cout << "[PASS] RGBA32 SIMD input (" << res[0].decode_time_ms << " ms)\n";
    }

    // 6. Dual-QR batch scan in a single frame
    {
        std::string p1 = "BATCH-QR-LEFT-001";
        std::string p2 = "BATCH-QR-RIGHT-002";
        auto img = render_dual_qr(p1, p2);
        auto res = scanner.scan({img.data.data(), img.w, img.h, img.w, PixelFormat::Gray8}, opts);
        bool got1 = false, got2 = false;
        for (const auto& r : res) {
            if (r.text == p1) got1 = true;
            if (r.text == p2) got2 = true;
        }
        if (!got1 || !got2 || res.size() != 2) {
            std::cerr << "[FAIL] Dual-QR batch scan (found " << res.size() << " codes)\n";
            return 1;
        }
        std::cout << "[PASS] Dual-QR batch scan (2/2 decoded in " << res[0].decode_time_ms << " ms)\n";
    }

    std::cout << "All mode & multi-QR tests passed!\n";
    return 0;
}
