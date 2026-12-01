#include <ZXing/ReadBarcode.h>

extern "C" {
typedef struct zbar_image_s zbar_image_t;
typedef struct zbar_image_scanner_s zbar_image_scanner_t;
typedef struct zbar_symbol_s zbar_symbol_t;
enum { ZBAR_NONE = 0, ZBAR_QRCODE = 64 };
enum { ZBAR_CFG_ENABLE = 0 };
zbar_image_scanner_t* zbar_image_scanner_create(void);
void zbar_image_scanner_destroy(zbar_image_scanner_t* scanner);
int zbar_image_scanner_set_config(zbar_image_scanner_t* scanner, int symbology, int config, int value);
zbar_image_t* zbar_image_create(void);
void zbar_image_destroy(zbar_image_t* image);
void zbar_image_set_format(zbar_image_t* image, unsigned long format);
void zbar_image_set_size(zbar_image_t* image, unsigned width, unsigned height);
void zbar_image_set_data(zbar_image_t* image, const void* data, unsigned long data_byte_length, void (*cleanup)(zbar_image_t*));
int zbar_scan_image(zbar_image_scanner_t* scanner, zbar_image_t* image);
const zbar_symbol_t* zbar_image_first_symbol(const zbar_image_t* image);
const zbar_symbol_t* zbar_symbol_next(const zbar_symbol_t* symbol);
int zbar_symbol_get_type(const zbar_symbol_t* symbol);
const char* zbar_symbol_get_data(const zbar_symbol_t* symbol);
unsigned int zbar_symbol_get_data_length(const zbar_symbol_t* symbol);
}
static inline unsigned long zbar_fourcc(char a, char b, char c, char d) {
    return (unsigned long)a | ((unsigned long)b << 8) | ((unsigned long)c << 16) | ((unsigned long)d << 24);
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

#include "neonqr/neonqr.hpp"
#include "../tests/qr_synth.hpp"

using namespace neonqr;
using namespace neonqr::synth;

namespace {

struct SingleCase {
    std::string payload;
    GrayImage img;
};

struct MultiFrameCase {
    std::string payload;
    std::vector<GrayImage> frames;
};

struct EngineStats {
    std::string name;
    int decoded = 0;
    int false_decodes = 0;
    int total = 0;
    double total_ms = 0.0;
    double success_ms = 0.0;
    std::vector<double> lat_ms;
    double total_frames_used = 0.0;

    double accuracy_pct() const { return total > 0 ? (100.0 * decoded / total) : 0.0; }
    double mean_ms() const { return total > 0 ? (total_ms / total) : 0.0; }
    double median_ms() const {
        if (lat_ms.empty()) return 0.0;
        auto v = lat_ms;
        std::sort(v.begin(), v.end());
        return v[v.size() / 2];
    }
    double p95_ms() const {
        if (lat_ms.empty()) return 0.0;
        auto v = lat_ms;
        std::sort(v.begin(), v.end());
        return v[std::min(v.size() - 1, static_cast<size_t>(v.size() * 0.95))];
    }
    double avg_frames() const { return decoded > 0 ? (total_frames_used / decoded) : 0.0; }
};

struct CategoryReport {
    std::string category;
    std::string description;
    bool is_multiframe = false;
    std::vector<EngineStats> engines;
};

// Reference Decoder 1: ZXing-C++ 2.2.1
std::string run_zxing(const GrayImage& img, const ZXing::ReaderOptions& opts, double& out_ms) {
    auto t0 = std::chrono::steady_clock::now();
    ZXing::ImageView view(img.data.data(), img.w, img.h, ZXing::ImageFormat::Lum);
    auto r = ZXing::ReadBarcode(view, opts);
    out_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return r.isValid() ? r.text() : std::string{};
}

// Reference Decoder 2: ZBar 0.23.93 (pure C API, QR-only mode for maximum speed & fairness)
std::string run_zbar(zbar_image_scanner_t* zbar_sc, const GrayImage& img, double& out_ms) {
    auto t0 = std::chrono::steady_clock::now();
    zbar_image_t* zimg = zbar_image_create();
    zbar_image_set_format(zimg, zbar_fourcc('Y', '8', '0', '0'));
    zbar_image_set_size(zimg, static_cast<unsigned>(img.w), static_cast<unsigned>(img.h));
    zbar_image_set_data(zimg, img.data.data(), img.data.size(), nullptr);
    int n = zbar_scan_image(zbar_sc, zimg);
    std::string text;
    if (n > 0) {
        for (const zbar_symbol_t* sym = zbar_image_first_symbol(zimg); sym; sym = zbar_symbol_next(sym)) {
            if (zbar_symbol_get_type(sym) == ZBAR_QRCODE) {
                text.assign(zbar_symbol_get_data(sym), zbar_symbol_get_data_length(sym));
                break;
            }
        }
    }
    zbar_image_destroy(zimg);
    out_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return text;
}

// Our library: libneonqr
std::string run_neonqr(Scanner& sc, const GrayImage& img, const ScanOptions& opts, double& out_ms) {
    auto t0 = std::chrono::steady_clock::now();
    ImageView view{img.data.data(), img.w, img.h, img.w, PixelFormat::Gray8};
    auto res = sc.scan(view, opts);
    out_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return res.empty() ? std::string{} : res[0].text;
}

CategoryReport eval_single_category(const std::string& name, const std::string& desc,
                                    const std::vector<SingleCase>& cases,
                                    Scanner& sc_fast, Scanner& sc_bal, Scanner& sc_rob,
                                    zbar_image_scanner_t* zbar_sc) {
    CategoryReport rep{};
    rep.category = name;
    rep.description = desc;

    ScanOptions opt_fast{}; opt_fast.mode = ScanMode::Fast; opt_fast.max_codes = 1;
    ScanOptions opt_bal{};  opt_bal.mode = ScanMode::Balanced; opt_bal.max_codes = 1;
    ScanOptions opt_rob{};  opt_rob.mode = ScanMode::Robust; opt_rob.max_codes = 1;

    ZXing::ReaderOptions zx_fast;
    zx_fast.setFormats(ZXing::BarcodeFormat::QRCode);
    zx_fast.setTryHarder(false);
    zx_fast.setTryRotate(false);
    zx_fast.setTryInvert(false);
    zx_fast.setTryDownscale(false);

    ZXing::ReaderOptions zx_hard;
    zx_hard.setFormats(ZXing::BarcodeFormat::QRCode);
    zx_hard.setTryHarder(true);
    zx_hard.setTryRotate(true);
    zx_hard.setTryInvert(true);
    zx_hard.setTryDownscale(true);

    std::vector<EngineStats> stats = {
        {"neonqr (Fast)", 0, 0, 0, 0, 0, {}, 0},
        {"neonqr (Balanced)", 0, 0, 0, 0, 0, {}, 0},
        {"neonqr (Robust)", 0, 0, 0, 0, 0, {}, 0},
        {"ZXing-C++ (Fast)", 0, 0, 0, 0, 0, {}, 0},
        {"ZXing-C++ (TryHarder)", 0, 0, 0, 0, 0, {}, 0},
        {"ZBar 0.23", 0, 0, 0, 0, 0, {}, 0},
    };

    auto record = [](EngineStats& st, const std::string& got, const std::string& expected, double ms) {
        st.total += 1;
        st.total_ms += ms;
        st.lat_ms.push_back(ms);
        if (!got.empty()) {
            if (got == expected) {
                st.decoded += 1;
                st.success_ms += ms;
            } else {
                st.false_decodes += 1;
            }
        }
    };

    auto run_and_record = [&](EngineStats& st, const std::string& expected, auto&& fn) {
        double ms = 0.0;
        std::string got = fn(ms);
        record(st, got, expected, ms);
    };

    for (const auto& c : cases) {
        run_and_record(stats[0], c.payload, [&](double& ms) { return run_neonqr(sc_fast, c.img, opt_fast, ms); });
        run_and_record(stats[1], c.payload, [&](double& ms) { return run_neonqr(sc_bal, c.img, opt_bal, ms); });
        run_and_record(stats[2], c.payload, [&](double& ms) { return run_neonqr(sc_rob, c.img, opt_rob, ms); });
        run_and_record(stats[3], c.payload, [&](double& ms) { return run_zxing(c.img, zx_fast, ms); });
        run_and_record(stats[4], c.payload, [&](double& ms) { return run_zxing(c.img, zx_hard, ms); });
        run_and_record(stats[5], c.payload, [&](double& ms) { return run_zbar(zbar_sc, c.img, ms); });
    }

    rep.engines = std::move(stats);
    return rep;
}

CategoryReport eval_multiframe_category(const std::string& name, const std::string& desc,
                                        const std::vector<MultiFrameCase>& cases,
                                        zbar_image_scanner_t* zbar_sc) {
    CategoryReport rep{};
    rep.category = name;
    rep.description = desc;
    rep.is_multiframe = true;

    ScanOptions opt_rob{};
    opt_rob.mode = ScanMode::Robust;
    opt_rob.max_codes = 1;

    ZXing::ReaderOptions zx_hard;
    zx_hard.setFormats(ZXing::BarcodeFormat::QRCode);
    zx_hard.setTryHarder(true);
    zx_hard.setTryRotate(true);
    zx_hard.setTryInvert(true);
    zx_hard.setTryDownscale(true);

    std::vector<EngineStats> stats = {
        {"neonqr (MultiFrame)", 0, 0, 0, 0, 0, {}, 0},
        {"ZXing-C++ (Best-of-N)", 0, 0, 0, 0, 0, {}, 0},
        {"ZBar (Best-of-N)", 0, 0, 0, 0, 0, {}, 0},
    };

    MultiFrameScanner mf(16);
    for (const auto& c : cases) {
        // 1. neonqr MultiFrameScanner (stops as soon as fused sequence decodes!)
        std::vector<ImageView> views;
        views.reserve(c.frames.size());
        for (const auto& f : c.frames) {
            views.push_back({f.data.data(), f.w, f.h, f.w, PixelFormat::Gray8});
        }
        auto t0 = std::chrono::steady_clock::now();
        auto res = mf.scan_sequence(views, opt_rob);
        double ms_mf = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        stats[0].total += 1;
        stats[0].total_ms += ms_mf;
        stats[0].lat_ms.push_back(ms_mf);
        if (!res.empty()) {
            if (res[0].text == c.payload) {
                stats[0].decoded += 1;
                stats[0].success_ms += ms_mf;
                stats[0].total_frames_used += res[0].frames_used;
            } else {
                stats[0].false_decodes += 1;
            }
        }

        // 2. ZXing-C++ TryHarder trying frames one-by-one until decode (best-of-N)
        double zx_total = 0.0;
        std::string zx_got;
        int zx_frames = 0;
        for (const auto& f : c.frames) {
            double ms = 0.0;
            zx_got = run_zxing(f, zx_hard, ms);
            zx_total += ms;
            ++zx_frames;
            if (!zx_got.empty()) break;
        }
        stats[1].total += 1;
        stats[1].total_ms += zx_total;
        stats[1].lat_ms.push_back(zx_total);
        if (!zx_got.empty()) {
            if (zx_got == c.payload) {
                stats[1].decoded += 1;
                stats[1].success_ms += zx_total;
                stats[1].total_frames_used += zx_frames;
            } else {
                stats[1].false_decodes += 1;
            }
        }

        // 3. ZBar trying frames one-by-one until decode (best-of-N)
        double zb_total = 0.0;
        std::string zb_got;
        int zb_frames = 0;
        for (const auto& f : c.frames) {
            double ms = 0.0;
            zb_got = run_zbar(zbar_sc, f, ms);
            zb_total += ms;
            ++zb_frames;
            if (!zb_got.empty()) break;
        }
        stats[2].total += 1;
        stats[2].total_ms += zb_total;
        stats[2].lat_ms.push_back(zb_total);
        if (!zb_got.empty()) {
            if (zb_got == c.payload) {
                stats[2].decoded += 1;
                stats[2].success_ms += zb_total;
                stats[2].total_frames_used += zb_frames;
            } else {
                stats[2].false_decodes += 1;
            }
        }
    }

    rep.engines = std::move(stats);
    return rep;
}

void print_table(const std::vector<CategoryReport>& reports) {
    std::cout << "\n========================================================================================================\n";
    std::cout << "  BENCHMARK RESULTS: libneonqr (" << simd_backend_name()
              << ") vs ZXing-C++ 2.2.1 vs ZBar 0.23.93\n";
    std::cout << "========================================================================================================\n";
    for (const auto& rep : reports) {
        std::cout << "\n[" << rep.category << "] " << rep.description << "\n";
        std::cout << std::left << std::setw(24) << "  Engine"
                  << std::right << std::setw(12) << "Accuracy"
                  << std::setw(10) << "Decoded"
                  << std::setw(8) << "False"
                  << std::setw(12) << "Mean(ms)"
                  << std::setw(12) << "Med(ms)"
                  << std::setw(12) << "P95(ms)";
        if (rep.is_multiframe) std::cout << std::setw(11) << "AvgFrames";
        std::cout << "\n  " << std::string(rep.is_multiframe ? 99 : 88, '-') << "\n";
        for (const auto& e : rep.engines) {
            std::ostringstream acc, dec;
            acc << std::fixed << std::setprecision(1) << e.accuracy_pct() << "%";
            dec << e.decoded << "/" << e.total;
            std::cout << "  " << std::left << std::setw(22) << e.name
                      << std::right << std::setw(12) << acc.str()
                      << std::setw(10) << dec.str()
                      << std::setw(8) << e.false_decodes
                      << std::setw(12) << std::fixed << std::setprecision(2) << e.mean_ms()
                      << std::setw(12) << std::fixed << std::setprecision(2) << e.median_ms()
                      << std::setw(12) << std::fixed << std::setprecision(2) << e.p95_ms();
            if (rep.is_multiframe) {
                std::cout << std::setw(11) << std::fixed << std::setprecision(1) << e.avg_frames();
            }
            std::cout << "\n";
        }
    }
}

void write_json(const std::vector<CategoryReport>& reports, const std::string& path) {
    std::ofstream f(path);
    f << "{\n  \"simd_backend\": \"" << simd_backend_name() << "\",\n  \"categories\": [\n";
    for (size_t i = 0; i < reports.size(); ++i) {
        const auto& r = reports[i];
        f << "    {\n";
        f << "      \"category\": \"" << r.category << "\",\n";
        f << "      \"description\": \"" << r.description << "\",\n";
        f << "      \"is_multiframe\": " << (r.is_multiframe ? "true" : "false") << ",\n";
        f << "      \"engines\": [\n";
        for (size_t j = 0; j < r.engines.size(); ++j) {
            const auto& e = r.engines[j];
            f << "        {\"name\": \"" << e.name
              << "\", \"decoded\": " << e.decoded
              << ", \"total\": " << e.total
              << ", \"false_decodes\": " << e.false_decodes
              << ", \"accuracy_pct\": " << std::fixed << std::setprecision(2) << e.accuracy_pct()
              << ", \"mean_ms\": " << std::fixed << std::setprecision(3) << e.mean_ms()
              << ", \"median_ms\": " << std::fixed << std::setprecision(3) << e.median_ms()
              << ", \"p95_ms\": " << std::fixed << std::setprecision(3) << e.p95_ms()
              << ", \"avg_frames\": " << std::fixed << std::setprecision(2) << e.avg_frames()
              << "}" << (j + 1 < r.engines.size() ? "," : "") << "\n";
        }
        f << "      ]\n    }" << (i + 1 < reports.size() ? "," : "") << "\n";
    }
    f << "  ]\n}\n";
}

}  // namespace

int main() {
    Scanner sc_fast, sc_bal, sc_rob;
    zbar_image_scanner_t* zbar_sc = zbar_image_scanner_create();
    zbar_image_scanner_set_config(zbar_sc, ZBAR_NONE, ZBAR_CFG_ENABLE, 0);
    zbar_image_scanner_set_config(zbar_sc, ZBAR_QRCODE, ZBAR_CFG_ENABLE, 1);

    std::vector<CategoryReport> reports;

    // Warmup CPU & allocator
    {
        RenderParams wp{};
        auto wimg = render_qr("WARMUP", QR_ECLEVEL_M, wp);
        double dummy = 0;
        ScanOptions o{};
        run_neonqr(sc_fast, wimg, o, dummy);
        run_neonqr(sc_bal, wimg, o, dummy);
        run_neonqr(sc_rob, wimg, o, dummy);
    }

    // 1. Clean Standard VGA (640x480, 4-6 px/mod, V1-V5) - Peak Speed & Latency Benchmark
    {
        std::vector<SingleCase> cases;
        for (int i = 0; i < 20; ++i) {
            RenderParams p{};
            p.img_w = 640; p.img_h = 480;
            p.module_px = 4.0f + 0.12f * i;
            p.center_x = 240.0f + (i % 5) * 40.0f;
            p.center_y = 180.0f + (i / 5) * 30.0f;
            p.angle_deg = (i % 4) * 90.0f;
            std::string payload = "https://neonqr.io/item/" + std::to_string(10000 + i * 73);
            cases.push_back({payload, render_qr(payload, QR_ECLEVEL_M, p)});
        }
        reports.push_back(eval_single_category(
            "01_Clean_VGA", "640x480 clean QR (4.0-6.3 px/mod, 0/90/180/270 deg)",
            cases, sc_fast, sc_bal, sc_rob, zbar_sc));
    }

    // 2. Arbitrary 360-deg Rotation + Strong Perspective Tilt
    {
        std::vector<SingleCase> cases;
        for (int i = 0; i < 20; ++i) {
            RenderParams p{};
            p.img_w = 640; p.img_h = 480;
            p.module_px = 4.2f + (i % 3) * 0.6f;
            p.angle_deg = 17.0f * i + 11.0f;
            p.persp_x = (i % 2 == 0 ? 1.0f : -1.0f) * (0.0006f + 0.00012f * (i % 5));
            p.persp_y = (i % 3 == 0 ? 1.0f : -1.0f) * (0.0005f + 0.00010f * (i % 4));
            std::string payload = "ROT-PERSP-CASE-" + std::to_string(i);
            cases.push_back({payload, render_qr(payload, QR_ECLEVEL_M, p)});
        }
        reports.push_back(eval_single_category(
            "02_Rotation_Perspective", "360-deg rotation + strong perspective foreshortening",
            cases, sc_fast, sc_bal, sc_rob, zbar_sc));
    }

    // 3. Tiny QR (1.6 - 2.2 px/module in 640x480 -> ~38-55 px code!)
    {
        std::vector<SingleCase> cases;
        for (int i = 0; i < 20; ++i) {
            RenderParams p{};
            p.img_w = 640; p.img_h = 480;
            p.module_px = 1.60f + 0.03f * i;
            p.center_x = 180.0f + (i % 5) * 70.0f;
            p.center_y = 140.0f + (i / 5) * 60.0f;
            p.angle_deg = (i % 6) * 15.0f;
            p.textured_bg = (i % 3 == 0);
            std::string payload = "TINY-QR-" + std::to_string(i);
            cases.push_back({payload, render_qr(payload, QR_ECLEVEL_M, p)});
        }
        reports.push_back(eval_single_category(
            "03_Tiny_QR", "Tiny QR (1.6-2.2 px/mod, ~38-55px total in VGA)",
            cases, sc_fast, sc_bal, sc_rob, zbar_sc));
    }

    // 4. Ultra-Tiny / Microscopic QR (1.20 - 1.55 px/module -> ~27-38 px code!)
    {
        std::vector<SingleCase> cases;
        for (int i = 0; i < 20; ++i) {
            RenderParams p{};
            p.img_w = 480; p.img_h = 360;
            p.module_px = 1.20f + 0.018f * i;
            p.center_x = 150.0f + (i % 4) * 55.0f;
            p.center_y = 110.0f + (i / 4) * 35.0f;
            p.angle_deg = (i % 5) * 9.0f;
            std::string payload = "MICRO-" + std::to_string(100 + i);
            cases.push_back({payload, render_qr(payload, QR_ECLEVEL_Q, p)});
        }
        reports.push_back(eval_single_category(
            "04_Microscopic_QR", "Microscopic QR (1.20-1.55 px/mod, ~27-38px total)",
            cases, sc_fast, sc_bal, sc_rob, zbar_sc));
    }

    // 5. Moderate-to-Heavy Gaussian Defocus Blur (sigma = 0.70 - 1.15 modules!)
    {
        std::vector<SingleCase> cases;
        for (int i = 0; i < 20; ++i) {
            RenderParams p{};
            p.img_w = 640; p.img_h = 480;
            p.module_px = 5.0f;
            p.angle_deg = (i % 4) * 12.0f;
            float sigma_mod = 0.70f + 0.024f * i;  // 0.70 .. 1.156 modules!
            std::string payload = "DEFOCUS-BLUR-" + std::to_string(i);
            auto img = render_qr(payload, QR_ECLEVEL_M, p);
            apply_gaussian_blur(img, sigma_mod * p.module_px);
            cases.push_back({payload, std::move(img)});
        }
        reports.push_back(eval_single_category(
            "05_Gaussian_Defocus", "Optical Gaussian defocus blur (sigma = 0.70-1.15 modules)",
            cases, sc_fast, sc_bal, sc_rob, zbar_sc));
    }

    // 6. Directional Linear Motion Blur (1.4 - 2.7 modules smear at arbitrary angles!)
    {
        std::vector<SingleCase> cases;
        for (int i = 0; i < 20; ++i) {
            RenderParams p{};
            p.img_w = 640; p.img_h = 480;
            p.module_px = 5.0f;
            float len_mod = 1.40f + 0.068f * i;  // 1.4 .. 2.7 modules
            float dir_deg = 19.0f * i;
            std::string payload = "MOTION-BLUR-" + std::to_string(i);
            auto img = render_qr(payload, QR_ECLEVEL_M, p);
            apply_motion_blur(img, len_mod * p.module_px, dir_deg);
            cases.push_back({payload, std::move(img)});
        }
        reports.push_back(eval_single_category(
            "06_Motion_Blur", "Directional motion blur (1.4-2.7 modules @ 0-360 deg)",
            cases, sc_fast, sc_bal, sc_rob, zbar_sc));
    }

    // 7. Heavy AWGN Sensor Noise (sigma = 30 - 65 gray levels!)
    {
        std::vector<SingleCase> cases;
        for (int i = 0; i < 20; ++i) {
            RenderParams p{};
            p.img_w = 640; p.img_h = 480;
            p.module_px = 4.5f;
            p.angle_deg = (i % 5) * 14.0f;
            float sigma = 30.0f + 1.85f * i;  // 30 .. 65.15
            std::string payload = "AWGN-NOISE-" + std::to_string(i);
            auto img = render_qr(payload, QR_ECLEVEL_M, p);
            apply_gaussian_noise(img, sigma, 3000 + i);
            cases.push_back({payload, std::move(img)});
        }
        reports.push_back(eval_single_category(
            "07_AWGN_Noise", "Heavy Gaussian sensor noise (sigma = 30-65 gray levels)",
            cases, sc_fast, sc_bal, sc_rob, zbar_sc));
    }

    // 8. Salt & Pepper Impulse Noise (5% - 16% corrupted pixels!)
    {
        std::vector<SingleCase> cases;
        for (int i = 0; i < 20; ++i) {
            RenderParams p{};
            p.img_w = 640; p.img_h = 480;
            p.module_px = 4.5f;
            float prob = 0.05f + 0.0058f * i;  // 5% .. 16%
            std::string payload = "IMPULSE-SP-" + std::to_string(i);
            auto img = render_qr(payload, QR_ECLEVEL_M, p);
            apply_salt_pepper(img, prob, 4000 + i);
            cases.push_back({payload, std::move(img)});
        }
        reports.push_back(eval_single_category(
            "08_Salt_Pepper", "Salt & Pepper impulse noise (5%-16% corrupted pixels)",
            cases, sc_fast, sc_bal, sc_rob, zbar_sc));
    }

    // 9. Low Contrast + Harsh Shadows / Glare + Inverted (Light-on-Dark)
    {
        std::vector<SingleCase> cases;
        for (int i = 0; i < 20; ++i) {
            RenderParams p{};
            p.img_w = 640; p.img_h = 480;
            p.module_px = 4.5f;
            p.angle_deg = (i % 4) * 20.0f;
            p.inverted = (i % 3 == 0);
            float span = 28.0f + (i % 5) * 8.0f;  // 28..60 gray contrast!
            p.dark_level = 100.0f - span * 0.5f;
            p.light_level = 100.0f + span * 0.5f;
            p.bg_level = p.light_level;
            std::string payload = "ILLUM-INV-" + std::to_string(i);
            auto img = render_qr(payload, QR_ECLEVEL_M, p);
            apply_uneven_lighting(img, 0.75f, 0.50f);
            if (i % 4 == 1) apply_glare_spot(img, 340.0f, 250.0f, 35.0f, 75.0f);
            cases.push_back({payload, std::move(img)});
        }
        reports.push_back(eval_single_category(
            "09_LowContrast_Shadow_Inv", "Low contrast (28-60 gray) + harsh shadow/glare + inverted",
            cases, sc_fast, sc_bal, sc_rob, zbar_sc));
    }

    // 10. Combined Real-World Brutal Stress (Tiny + Blur + Noise + Rotation + Shadows!)
    {
        std::vector<SingleCase> cases;
        for (int i = 0; i < 20; ++i) {
            RenderParams p{};
            p.img_w = 640; p.img_h = 480;
            p.module_px = 1.9f + 0.10f * i;  // 1.9..3.8 px/mod
            p.angle_deg = 7.0f * i;
            p.persp_x = 0.0004f * ((i % 2) ? 1 : -1);
            p.dark_level = 55.0f;
            p.light_level = 195.0f;
            p.bg_level = 190.0f;
            std::string payload = "COMBO-STRESS-" + std::to_string(i);
            auto img = render_qr(payload, QR_ECLEVEL_M, p);
            apply_gaussian_blur(img, (0.45f + 0.02f * (i % 8)) * p.module_px);
            apply_uneven_lighting(img, 0.55f, 0.35f);
            apply_gaussian_noise(img, 18.0f + (i % 5) * 5.0f, 6000 + i);
            cases.push_back({payload, std::move(img)});
        }
        reports.push_back(eval_single_category(
            "10_Combined_Stress", "Tiny (1.9-3.8px) + defocus + AWGN + tilt + shadow",
            cases, sc_fast, sc_bal, sc_rob, zbar_sc));
    }

    // 11. Multi-Frame Burst A: Extreme Sensor Noise (sigma = 75 - 100, 10 jittered frames)
    {
        std::vector<MultiFrameCase> cases;
        for (int i = 0; i < 12; ++i) {
            MultiFrameCase mc{};
            mc.payload = "MF-NOISE-" + std::to_string(100 + i);
            float sigma = 75.0f + 2.2f * i;  // 75 .. 99.2!
            for (int f = 0; f < 10; ++f) {
                RenderParams p{};
                p.img_w = 320; p.img_h = 240;
                p.module_px = 3.2f;
                p.angle_deg = (i % 4) * 15.0f;
                p.subpixel_dx = 1.5f * std::sin(f * 0.9f + i);
                p.subpixel_dy = 1.5f * std::cos(f * 1.1f + i);
                auto img = render_qr(mc.payload, QR_ECLEVEL_M, p);
                apply_gaussian_noise(img, sigma, 8000 + i * 100 + f);
                mc.frames.push_back(std::move(img));
            }
            cases.push_back(std::move(mc));
        }
        reports.push_back(eval_multiframe_category(
            "11_MultiFrame_ExtremeNoise", "10 jittered frames with extreme AWGN (sigma = 75-99)",
            cases, zbar_sc));
    }

    // 12. Multi-Frame Burst B: Sub-Nyquist Microscopic QR (1.05 - 1.25 px/mod + blur + noise, 10 frames)
    {
        std::vector<MultiFrameCase> cases;
        for (int i = 0; i < 12; ++i) {
            MultiFrameCase mc{};
            mc.payload = "MF-MICRO-" + std::to_string(200 + i);
            float m_px = 1.05f + 0.018f * i;  // 1.05 .. 1.25 px/mod!
            for (int f = 0; f < 10; ++f) {
                RenderParams p{};
                p.img_w = 240; p.img_h = 180;
                p.module_px = m_px;
                p.subpixel_dx = 0.55f * std::cos(f * 0.85f + i) + 0.15f * (f % 3);
                p.subpixel_dy = 0.55f * std::sin(f * 1.25f + i) + 0.15f * (f % 2);
                auto img = render_qr(mc.payload, QR_ECLEVEL_M, p);
                apply_gaussian_blur(img, 0.38f);
                apply_gaussian_noise(img, 18.0f, 9000 + i * 100 + f);
                mc.frames.push_back(std::move(img));
            }
            cases.push_back(std::move(mc));
        }
        reports.push_back(eval_multiframe_category(
            "12_MultiFrame_SubNyquist", "10 jittered frames of microscopic QR (1.05-1.25 px/mod) + blur + noise",
            cases, zbar_sc));
    }

    print_table(reports);
    write_json(reports, "benchmarks/results.json");
    std::cout << "\nSaved detailed benchmark JSON to benchmarks/results.json\n";
    return 0;
}
