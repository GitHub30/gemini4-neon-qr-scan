#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace neonqr {

enum class PixelFormat : int {
    Gray8 = 0,
    Rgb24 = 1,
    Bgr24 = 2,
    Rgba32 = 3,
    Bgra32 = 4,
};

enum class ScanMode : int {
    Fast = 0,      // Ultra-fast SIMD single-pass (~0.3-1.0 ms on VGA)
    Balanced = 1,  // Fast-path + micro-subpixel + Ridge-MMSE deconv + GMD soft-RS fallback
    Robust = 2,    // Adds multi-scale denoise, integral ring detector, 2x ROI super-res
    Extreme = 3,   // Exhaustive multi-scale + aggressive deconvolution + Chase-II soft-RS
};

enum class EcLevel : int {
    L = 0,
    M = 1,
    Q = 2,
    H = 3,
};

struct Point2f {
    float x = 0.0f;
    float y = 0.0f;
};

struct ImageView {
    const uint8_t* data = nullptr;
    int width = 0;
    int height = 0;
    int stride = 0;  // Bytes per row; if 0, inferred from width * bytes_per_pixel
    PixelFormat format = PixelFormat::Gray8;

    int effective_stride() const noexcept {
        if (stride > 0) return stride;
        switch (format) {
            case PixelFormat::Gray8: return width;
            case PixelFormat::Rgb24:
            case PixelFormat::Bgr24: return width * 3;
            case PixelFormat::Rgba32:
            case PixelFormat::Bgra32: return width * 4;
        }
        return width;
    }

    bool valid() const noexcept {
        return data != nullptr && width > 0 && height > 0;
    }
};

struct ScanOptions {
    ScanMode mode = ScanMode::Balanced;
    int max_codes = 0;  // 0 = decode all QR codes found
    bool try_inverted = true;
    bool try_harder_soft_rs = true;
    bool enable_deconvolution = true;
};

struct QrResult {
    std::string text;
    std::vector<uint8_t> raw_bytes;
    int version = 0;
    EcLevel ec_level = EcLevel::L;
    int mask_pattern = 0;
    std::array<Point2f, 4> corners{};  // TL, TR, BR, BL in image coordinates
    float module_size_px = 0.0f;
    float confidence = 0.0f;
    int rs_errors_corrected = 0;
    int rs_erasures_corrected = 0;
    int frames_used = 1;
    double decode_time_ms = 0.0;
    std::string pipeline_stage;
};

// Returns compile-time active SIMD backend ("ARM_NEON", "X86_AVX2", "X86_SSE41", or "SCALAR").
const char* simd_backend_name() noexcept;

class Scanner {
public:
    Scanner();
    ~Scanner();
    Scanner(Scanner&&) noexcept;
    Scanner& operator=(Scanner&&) noexcept;
    Scanner(const Scanner&) = delete;
    Scanner& operator=(const Scanner&) = delete;

    std::vector<QrResult> scan(const ImageView& image, const ScanOptions& options = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Multi-frame temporal fusion scanner:
//   1. Fast zero-latency single-frame decode when possible.
//   2. Canonical grid-space soft-LLR accumulation across frames (weighted by modulation SNR).
//   3. Cross-frame partial Reed-Solomon block stitching (for multi-block QR versions).
//   4. Pre-detection SIMD subpixel registration + 2x Shift-and-Add Drizzle super-resolution.
class MultiFrameScanner {
public:
    explicit MultiFrameScanner(int max_history_frames = 16);
    ~MultiFrameScanner();
    MultiFrameScanner(MultiFrameScanner&&) noexcept;
    MultiFrameScanner& operator=(MultiFrameScanner&&) noexcept;
    MultiFrameScanner(const MultiFrameScanner&) = delete;
    MultiFrameScanner& operator=(const MultiFrameScanner&) = delete;

    void reset();
    std::vector<QrResult> push_frame(const ImageView& frame, const ScanOptions& options = {});
    std::vector<QrResult> scan_sequence(const std::vector<ImageView>& frames,
                                        const ScanOptions& options = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace neonqr
