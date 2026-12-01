#include "neonqr/neonqr.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#define NEONQR_WASM_EXPORT EMSCRIPTEN_KEEPALIVE
#else
#define NEONQR_WASM_EXPORT __attribute__((visibility("default")))
#endif

namespace {

constexpr int kMaxDim = 4096;
constexpr uint64_t kMaxPixels = 4194304ULL;  // 4 MP cap keeps peak heap well inside 256 MB Wasm limit

neonqr::Scanner g_scanner;
neonqr::MultiFrameScanner g_mf_scanner(10);
std::vector<uint8_t> g_input_buf;
std::string g_json_out;

inline double safe_finite(double v, double lo = -1e6, double hi = 1e6) {
    if (!std::isfinite(v)) return 0.0;
    return std::clamp(v, lo, hi);
}

void append_fmt(std::string& dst, const char* fmt, double v, double lo = -1e6, double hi = 1e6) {
    char buf[64];
    int n = std::snprintf(buf, sizeof(buf), fmt, safe_finite(v, lo, hi));
    if (n > 0 && static_cast<size_t>(n) < sizeof(buf)) {
        dst.append(buf, static_cast<size_t>(n));
    } else {
        dst += "0";
    }
}

void append_int(std::string& dst, int v) {
    char buf[32];
    int n = std::snprintf(buf, sizeof(buf), "%d", v);
    if (n > 0 && static_cast<size_t>(n) < sizeof(buf)) {
        dst.append(buf, static_cast<size_t>(n));
    } else {
        dst += "0";
    }
}

// Emit strictly RFC-8259-compliant valid UTF-8 JSON string (replaces invalid UTF-8 bytes with \ufffd).
void append_json_utf8_escaped(std::string& dst, const std::string& s, bool& out_valid_utf8) {
    out_valid_utf8 = true;
    dst.push_back('"');
    const size_t n = s.size();
    size_t i = 0;
    while (i < n) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            switch (c) {
                case '"':  dst += "\\\""; break;
                case '\\': dst += "\\\\"; break;
                case '\b': dst += "\\b"; break;
                case '\f': dst += "\\f"; break;
                case '\n': dst += "\\n"; break;
                case '\r': dst += "\\r"; break;
                case '\t': dst += "\\t"; break;
                default:
                    if (c < 0x20 || c == 0x7F) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                        dst += buf;
                    } else {
                        dst.push_back(static_cast<char>(c));
                    }
                    break;
            }
            ++i;
            continue;
        }

        // Validate UTF-8 multi-byte sequence
        uint32_t cp = 0;
        size_t len = 0;
        if ((c & 0xE0) == 0xC0 && i + 1 < n) {
            unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            if ((c1 & 0xC0) == 0x80) {
                cp = ((c & 0x1FU) << 6) | (c1 & 0x3FU);
                if (cp >= 0x80) len = 2;
            }
        } else if ((c & 0xF0) == 0xE0 && i + 2 < n) {
            unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80) {
                cp = ((c & 0x0FU) << 12) | ((c1 & 0x3FU) << 6) | (c2 & 0x3FU);
                if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF)) len = 3;
            }
        } else if ((c & 0xF8) == 0xF0 && i + 3 < n) {
            unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            unsigned char c3 = static_cast<unsigned char>(s[i + 3]);
            if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80 && (c3 & 0xC0) == 0x80) {
                cp = ((c & 0x07U) << 18) | ((c1 & 0x3FU) << 12) | ((c2 & 0x3FU) << 6) | (c3 & 0x3FU);
                if (cp >= 0x10000 && cp <= 0x10FFFF) len = 4;
            }
        }

        if (len > 0) {
            dst.append(s.data() + i, len);
            i += len;
        } else {
            out_valid_utf8 = false;
            dst += "\\ufffd";
            ++i;
        }
    }
    dst.push_back('"');
}

void append_hex_string(std::string& dst, const std::string& bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    dst.push_back('"');
    for (unsigned char b : bytes) {
        dst.push_back(kHex[b >> 4]);
        dst.push_back(kHex[b & 0x0F]);
    }
    dst.push_back('"');
}

const char* ec_name(neonqr::EcLevel ec) {
    switch (ec) {
        case neonqr::EcLevel::L: return "L";
        case neonqr::EcLevel::M: return "M";
        case neonqr::EcLevel::Q: return "Q";
        case neonqr::EcLevel::H: return "H";
    }
    return "M";
}

void serialize_results(const std::vector<neonqr::QrResult>& results) {
    g_json_out.clear();
    g_json_out.reserve(512 + results.size() * 512);
    g_json_out.push_back('[');
    for (size_t i = 0; i < results.size(); ++i) {
        if (i > 0) g_json_out.push_back(',');
        const auto& r = results[i];
        bool valid_utf8 = true;
        g_json_out += "{\"text\":";
        append_json_utf8_escaped(g_json_out, r.text, valid_utf8);
        if (!valid_utf8) {
            // Export raw bytes as hex so JS Worker can cleanly decode Shift-JIS Kanji / legacy ECI!
            g_json_out += ",\"rawHex\":";
            append_hex_string(g_json_out, r.text);
        }
        g_json_out += ",\"version\":";
        append_int(g_json_out, r.version);
        g_json_out += ",\"ec\":\"";
        g_json_out += ec_name(r.ec_level);
        g_json_out += "\",\"mask\":";
        append_int(g_json_out, r.mask_pattern);
        g_json_out += ",\"corners\":[";
        for (int c = 0; c < 4; ++c) {
            if (c > 0) g_json_out.push_back(',');
            g_json_out.push_back('[');
            append_fmt(g_json_out, "%.2f", r.corners[c].x);
            g_json_out.push_back(',');
            append_fmt(g_json_out, "%.2f", r.corners[c].y);
            g_json_out.push_back(']');
        }
        g_json_out += "],\"modulePx\":";
        append_fmt(g_json_out, "%.2f", r.module_size_px, 0.0, 1e5);
        g_json_out += ",\"confidence\":";
        append_fmt(g_json_out, "%.3f", r.confidence, 0.0, 1.0);
        g_json_out += ",\"rsErrors\":";
        append_int(g_json_out, r.rs_errors_corrected);
        g_json_out += ",\"rsErasures\":";
        append_int(g_json_out, r.rs_erasures_corrected);
        g_json_out += ",\"frames\":";
        append_int(g_json_out, r.frames_used);
        g_json_out += ",\"ms\":";
        append_fmt(g_json_out, "%.2f", r.decode_time_ms, 0.0, 1e7);
        g_json_out += ",\"stage\":";
        bool dummy = true;
        append_json_utf8_escaped(g_json_out, r.pipeline_stage, dummy);
        g_json_out.push_back('}');
    }
    g_json_out.push_back(']');
}

bool valid_dims(int w, int h, int bpp) {
    if (w < 15 || h < 15 || w > kMaxDim || h > kMaxDim) return false;
    uint64_t px = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
    if (px > kMaxPixels) return false;
    uint64_t bytes = px * static_cast<uint64_t>(bpp);
    return bytes <= g_input_buf.size();
}

neonqr::ScanOptions make_opts(int mode, int max_codes, int try_inverted) {
    neonqr::ScanOptions o{};
    if (mode < 0) mode = 0;
    if (mode > 3) mode = 3;
    o.mode = static_cast<neonqr::ScanMode>(mode);
    o.max_codes = max_codes;
    o.try_inverted = (try_inverted != 0);
    o.try_harder_soft_rs = true;
    o.enable_deconvolution = true;
    return o;
}

}  // namespace

extern "C" {

NEONQR_WASM_EXPORT const char* neonqr_wasm_backend() {
    return neonqr::simd_backend_name();
}

NEONQR_WASM_EXPORT uint8_t* neonqr_wasm_get_input_buf(uint32_t byte_len) {
    if (byte_len == 0 || byte_len > kMaxPixels * 4ULL) return nullptr;
    if (g_input_buf.size() < byte_len) {
        g_input_buf.resize(byte_len);
    }
    return g_input_buf.data();
}

NEONQR_WASM_EXPORT void neonqr_wasm_release_buffers() {
    g_mf_scanner.reset();
    std::vector<uint8_t>().swap(g_input_buf);
    std::string().swap(g_json_out);
}

NEONQR_WASM_EXPORT int neonqr_wasm_scan_rgba(int w, int h, int mode, int max_codes, int try_inverted) {
    if (!valid_dims(w, h, 4)) {
        g_json_out = "[]";
        return -1;
    }
    neonqr::ImageView img{g_input_buf.data(), w, h, w * 4, neonqr::PixelFormat::Rgba32};
    auto res = g_scanner.scan(img, make_opts(mode, max_codes, try_inverted));
    serialize_results(res);
    return static_cast<int>(res.size());
}

NEONQR_WASM_EXPORT int neonqr_wasm_scan_gray(int w, int h, int mode, int max_codes, int try_inverted) {
    if (!valid_dims(w, h, 1)) {
        g_json_out = "[]";
        return -1;
    }
    neonqr::ImageView img{g_input_buf.data(), w, h, w, neonqr::PixelFormat::Gray8};
    auto res = g_scanner.scan(img, make_opts(mode, max_codes, try_inverted));
    serialize_results(res);
    return static_cast<int>(res.size());
}

NEONQR_WASM_EXPORT void neonqr_wasm_mf_reset() {
    g_mf_scanner.reset();
}

NEONQR_WASM_EXPORT int neonqr_wasm_mf_push_rgba(int w, int h, int mode, int max_codes, int try_inverted) {
    if (!valid_dims(w, h, 4)) {
        g_json_out = "[]";
        return -1;
    }
    neonqr::ImageView img{g_input_buf.data(), w, h, w * 4, neonqr::PixelFormat::Rgba32};
    auto res = g_mf_scanner.push_frame(img, make_opts(mode, max_codes, try_inverted));
    serialize_results(res);
    return static_cast<int>(res.size());
}

NEONQR_WASM_EXPORT int neonqr_wasm_mf_push_gray(int w, int h, int mode, int max_codes, int try_inverted) {
    if (!valid_dims(w, h, 1)) {
        g_json_out = "[]";
        return -1;
    }
    neonqr::ImageView img{g_input_buf.data(), w, h, w, neonqr::PixelFormat::Gray8};
    auto res = g_mf_scanner.push_frame(img, make_opts(mode, max_codes, try_inverted));
    serialize_results(res);
    return static_cast<int>(res.size());
}

NEONQR_WASM_EXPORT const char* neonqr_wasm_result_ptr() {
    return g_json_out.c_str();
}

NEONQR_WASM_EXPORT uint32_t neonqr_wasm_result_len() {
    return static_cast<uint32_t>(g_json_out.size());
}

}  // extern "C"
