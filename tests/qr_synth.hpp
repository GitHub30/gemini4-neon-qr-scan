#pragma once

#include <qrencode.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace neonqr::synth {

struct GrayImage {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> data;
};

struct RenderParams {
    int img_w = 640;
    int img_h = 480;
    float module_px = 4.0f;       // Target pixels per QR module (can be fractional, e.g., 1.35!)
    float center_x = -1.0f;       // < 0 -> center of image
    float center_y = -1.0f;
    float angle_deg = 0.0f;       // In-plane rotation (0..360)
    float persp_x = 0.0f;         // Perspective tilt X (e.g., 0.0008 -> strong foreshortening)
    float persp_y = 0.0f;         // Perspective tilt Y
    float dark_level = 20.0f;     // Black module gray value
    float light_level = 235.0f;   // White module gray value
    float bg_level = 235.0f;      // Background outside quiet zone
    bool inverted = false;        // Light-on-dark QR
    int supersample = 4;          // 4x4 = 16x subpixel anti-aliasing (physically accurate optical sensor!)
    float subpixel_dx = 0.0f;     // Subpixel camera shift X (for multi-frame jitter)
    float subpixel_dy = 0.0f;     // Subpixel camera shift Y
    bool textured_bg = false;     // Add realistic non-uniform background clutter outside quiet zone
};

inline GrayImage render_qr(const std::string& payload, QRecLevel ec, const RenderParams& p,
                           int force_version = 0, int* out_version = nullptr) {
    QRcode* qr = QRcode_encodeString(payload.c_str(), force_version, ec, QR_MODE_8, 1);
    GrayImage img{p.img_w, p.img_h, std::vector<uint8_t>(static_cast<size_t>(p.img_w) * p.img_h)};
    if (!qr) return img;
    if (out_version) *out_version = qr->version;

    const int d = qr->width;
    const float cx = (p.center_x >= 0.0f) ? p.center_x : (p.img_w * 0.5f);
    const float cy = (p.center_y >= 0.0f) ? p.center_y : (p.img_h * 0.5f);
    const float rad = p.angle_deg * 3.14159265358979323846f / 180.0f;
    const float ca = std::cos(rad);
    const float sa = std::sin(rad);
    const float half_d = d * 0.5f;
    const float inv_m = 1.0f / p.module_px;

    const float dark_v = p.inverted ? p.light_level : p.dark_level;
    const float light_v = p.inverted ? p.dark_level : p.light_level;
    const float bg_v = p.inverted ? p.dark_level : p.bg_level;

    const int ss = std::max(1, p.supersample);
    const float inv_ss = 1.0f / static_cast<float>(ss);
    const float inv_ss2 = inv_ss * inv_ss;

    for (int y = 0; y < p.img_h; ++y) {
        uint8_t* row = img.data.data() + static_cast<size_t>(y) * p.img_w;
        for (int x = 0; x < p.img_w; ++x) {
            float acc = 0.0f;
            for (int sy = 0; sy < ss; ++sy) {
                float py = static_cast<float>(y) + (static_cast<float>(sy) + 0.5f) * inv_ss + p.subpixel_dy - cy;
                for (int sx = 0; sx < ss; ++sx) {
                    float px = static_cast<float>(x) + (static_cast<float>(sx) + 0.5f) * inv_ss + p.subpixel_dx - cx;
                    // Apply inverse perspective projection then inverse rotation
                    float denom = 1.0f + p.persp_x * px + p.persp_y * py;
                    if (denom < 0.15f) denom = 0.15f;
                    float qx = px / denom;
                    float qy = py / denom;
                    float u = (ca * qx + sa * qy) * inv_m + half_d;
                    float v = (-sa * qx + ca * qy) * inv_m + half_d;

                    if (u >= 0.0f && u < static_cast<float>(d) && v >= 0.0f && v < static_cast<float>(d)) {
                        int mc = static_cast<int>(u);
                        int mr = static_cast<int>(v);
                        bool dark = (qr->data[mr * d + mc] & 1) != 0;
                        acc += dark ? dark_v : light_v;
                    } else if (u >= -4.0f && u < static_cast<float>(d) + 4.0f &&
                               v >= -4.0f && v < static_cast<float>(d) + 4.0f) {
                        acc += light_v;  // Quiet zone
                    } else {
                        if (p.textured_bg) {
                            // Deterministic structured clutter outside quiet zone
                            float pat = 35.0f * std::sin(0.11f * x + 0.07f * y) * std::cos(0.05f * x - 0.13f * y);
                            acc += std::clamp(bg_v + pat, 0.0f, 255.0f);
                        } else {
                            acc += bg_v;
                        }
                    }
                }
            }
            row[x] = static_cast<uint8_t>(std::clamp(std::lround(acc * inv_ss2), 0L, 255L));
        }
    }

    QRcode_free(qr);
    return img;
}

inline void apply_gaussian_blur(GrayImage& img, float sigma_px) {
    if (sigma_px <= 0.05f) return;
    const int rad = std::max(1, static_cast<int>(std::ceil(3.0f * sigma_px)));
    std::vector<float> k(static_cast<size_t>(2 * rad + 1));
    float sum = 0.0f;
    for (int i = -rad; i <= rad; ++i) {
        float v = std::exp(-0.5f * (i * i) / (sigma_px * sigma_px));
        k[static_cast<size_t>(i + rad)] = v;
        sum += v;
    }
    for (auto& v : k) v /= sum;

    std::vector<float> tmp(static_cast<size_t>(img.w) * img.h, 0.0f);
    for (int y = 0; y < img.h; ++y) {
        const uint8_t* src = img.data.data() + static_cast<size_t>(y) * img.w;
        float* dst = tmp.data() + static_cast<size_t>(y) * img.w;
        for (int x = 0; x < img.w; ++x) {
            float acc = 0.0f;
            for (int i = -rad; i <= rad; ++i) {
                int xx = std::clamp(x + i, 0, img.w - 1);
                acc += k[static_cast<size_t>(i + rad)] * static_cast<float>(src[xx]);
            }
            dst[x] = acc;
        }
    }
    for (int y = 0; y < img.h; ++y) {
        uint8_t* dst = img.data.data() + static_cast<size_t>(y) * img.w;
        for (int x = 0; x < img.w; ++x) {
            float acc = 0.0f;
            for (int i = -rad; i <= rad; ++i) {
                int yy = std::clamp(y + i, 0, img.h - 1);
                acc += k[static_cast<size_t>(i + rad)] * tmp[static_cast<size_t>(yy) * img.w + x];
            }
            dst[x] = static_cast<uint8_t>(std::clamp(std::lround(acc), 0L, 255L));
        }
    }
}

inline void apply_motion_blur(GrayImage& img, float length_px, float angle_deg) {
    if (length_px <= 0.5f) return;
    const int taps = std::max(3, static_cast<int>(std::ceil(length_px * 2.0f)) | 1);
    const float rad = angle_deg * 3.14159265358979323846f / 180.0f;
    const float dx = std::cos(rad) * length_px / static_cast<float>(taps - 1);
    const float dy = std::sin(rad) * length_px / static_cast<float>(taps - 1);
    const int half = taps / 2;

    std::vector<uint8_t> src = img.data;
    auto sample = [&](float x, float y) -> float {
        x = std::clamp(x, 0.0f, static_cast<float>(img.w - 1));
        y = std::clamp(y, 0.0f, static_cast<float>(img.h - 1));
        int x0 = static_cast<int>(x);
        int y0 = static_cast<int>(y);
        int x1 = std::min(x0 + 1, img.w - 1);
        int y1 = std::min(y0 + 1, img.h - 1);
        float fx = x - x0;
        float fy = y - y0;
        float v0 = src[static_cast<size_t>(y0) * img.w + x0] * (1.0f - fx) +
                   src[static_cast<size_t>(y0) * img.w + x1] * fx;
        float v1 = src[static_cast<size_t>(y1) * img.w + x0] * (1.0f - fx) +
                   src[static_cast<size_t>(y1) * img.w + x1] * fx;
        return v0 * (1.0f - fy) + v1 * fy;
    };

    const float inv_t = 1.0f / static_cast<float>(taps);
    for (int y = 0; y < img.h; ++y) {
        uint8_t* dst = img.data.data() + static_cast<size_t>(y) * img.w;
        for (int x = 0; x < img.w; ++x) {
            float acc = 0.0f;
            for (int t = -half; t <= half; ++t) {
                acc += sample(static_cast<float>(x) + t * dx, static_cast<float>(y) + t * dy);
            }
            dst[x] = static_cast<uint8_t>(std::clamp(std::lround(acc * inv_t), 0L, 255L));
        }
    }
}

inline void apply_gaussian_noise(GrayImage& img, float sigma, uint32_t seed) {
    if (sigma <= 0.0f) return;
    std::mt19937 rng(seed);
    std::normal_distribution<float> dist(0.0f, sigma);
    for (auto& px : img.data) {
        float v = static_cast<float>(px) + dist(rng);
        px = static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
    }
}

inline void apply_salt_pepper(GrayImage& img, float prob, uint32_t seed) {
    if (prob <= 0.0f) return;
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    for (auto& px : img.data) {
        float r = u(rng);
        if (r < prob * 0.5f) px = 0;
        else if (r < prob) px = 255;
    }
}

inline void apply_uneven_lighting(GrayImage& img, float gradient_strength, float vignette_strength) {
    for (int y = 0; y < img.h; ++y) {
        float ny = static_cast<float>(y) / static_cast<float>(std::max(1, img.h - 1)) - 0.5f;
        uint8_t* row = img.data.data() + static_cast<size_t>(y) * img.w;
        for (int x = 0; x < img.w; ++x) {
            float nx = static_cast<float>(x) / static_cast<float>(std::max(1, img.w - 1)) - 0.5f;
            float factor = 1.0f + gradient_strength * (0.7f * nx + 0.7f * ny) -
                           vignette_strength * (nx * nx + ny * ny);
            factor = std::clamp(factor, 0.25f, 1.85f);
            float v = static_cast<float>(row[x]) * factor;
            row[x] = static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
        }
    }
}

inline void apply_glare_spot(GrayImage& img, float gx, float gy, float radius, float intensity) {
    float inv_2r2 = 1.0f / (2.0f * radius * radius);
    for (int y = 0; y < img.h; ++y) {
        uint8_t* row = img.data.data() + static_cast<size_t>(y) * img.w;
        for (int x = 0; x < img.w; ++x) {
            float d2 = (x - gx) * (x - gx) + (y - gy) * (y - gy);
            float add = intensity * std::exp(-d2 * inv_2r2);
            row[x] = static_cast<uint8_t>(std::clamp(std::lround(row[x] + add), 0L, 255L));
        }
    }
}

}  // namespace neonqr::synth
