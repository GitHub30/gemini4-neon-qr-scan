#include "neonqr/neonqr.h"
#include "neonqr/neonqr.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

struct neonqr_scanner {
    neonqr::Scanner impl;
};

struct neonqr_multiframe_scanner {
    neonqr::MultiFrameScanner impl;
    explicit neonqr_multiframe_scanner(int max_hist) : impl(max_hist) {}
};

namespace {

neonqr::ScanOptions to_cpp_opts(const neonqr_options_t* opts) {
    neonqr::ScanOptions o{};
    if (!opts) return o;
    o.mode = static_cast<neonqr::ScanMode>(opts->mode);
    o.max_codes = opts->max_codes;
    o.try_inverted = (opts->try_inverted != 0);
    o.try_harder_soft_rs = (opts->try_harder_soft_rs != 0);
    o.enable_deconvolution = (opts->enable_deconvolution != 0);
    return o;
}

int fill_c_list(const std::vector<neonqr::QrResult>& src, neonqr_result_list_t* out) {
    if (!out) return -1;
    out->items = nullptr;
    out->count = 0;
    if (src.empty()) return 0;

    auto* arr = static_cast<neonqr_result_t*>(std::calloc(src.size(), sizeof(neonqr_result_t)));
    if (!arr) return -2;

    for (size_t i = 0; i < src.size(); ++i) {
        const auto& r = src[i];
        auto& d = arr[i];
        d.text_len = r.text.size();
        d.text = static_cast<char*>(std::malloc(d.text_len + 1));
        if (d.text) {
            std::memcpy(d.text, r.text.data(), d.text_len);
            d.text[d.text_len] = '\0';
        }
        d.raw_len = r.raw_bytes.size();
        if (d.raw_len > 0) {
            d.raw_bytes = static_cast<uint8_t*>(std::malloc(d.raw_len));
            if (d.raw_bytes) {
                std::memcpy(d.raw_bytes, r.raw_bytes.data(), d.raw_len);
            }
        }
        d.version = r.version;
        d.ec_level = static_cast<neonqr_ec_level_t>(r.ec_level);
        d.mask_pattern = r.mask_pattern;
        for (int c = 0; c < 4; ++c) {
            d.corners[c].x = r.corners[c].x;
            d.corners[c].y = r.corners[c].y;
        }
        d.module_size_px = r.module_size_px;
        d.confidence = r.confidence;
        d.rs_errors_corrected = r.rs_errors_corrected;
        d.rs_erasures_corrected = r.rs_erasures_corrected;
        d.frames_used = r.frames_used;
        d.decode_time_ms = r.decode_time_ms;
        size_t slen = std::min(r.pipeline_stage.size(), sizeof(d.pipeline_stage) - 1);
        std::memcpy(d.pipeline_stage, r.pipeline_stage.data(), slen);
        d.pipeline_stage[slen] = '\0';
    }
    out->items = arr;
    out->count = src.size();
    return static_cast<int>(src.size());
}

}  // namespace

extern "C" {

neonqr_options_t neonqr_default_options(void) {
    neonqr_options_t o{};
    o.mode = NEONQR_MODE_BALANCED;
    o.max_codes = 0;
    o.try_inverted = 1;
    o.try_harder_soft_rs = 1;
    o.enable_deconvolution = 1;
    return o;
}

const char* neonqr_simd_backend(void) {
    return neonqr::simd_backend_name();
}

neonqr_scanner_t* neonqr_scanner_create(void) {
    return new neonqr_scanner();
}

void neonqr_scanner_destroy(neonqr_scanner_t* scanner) {
    delete scanner;
}

int neonqr_scanner_scan(
    neonqr_scanner_t* scanner,
    const uint8_t* data,
    int width,
    int height,
    int stride,
    neonqr_pixel_format_t format,
    const neonqr_options_t* options,
    neonqr_result_list_t* out_results) {
    if (!scanner || !data || !out_results) return -1;
    neonqr::ImageView img{data, width, height, stride, static_cast<neonqr::PixelFormat>(format)};
    auto res = scanner->impl.scan(img, to_cpp_opts(options));
    return fill_c_list(res, out_results);
}

neonqr_multiframe_scanner_t* neonqr_multiframe_create(int max_history_frames) {
    return new neonqr_multiframe_scanner(max_history_frames);
}

void neonqr_multiframe_destroy(neonqr_multiframe_scanner_t* mf) {
    delete mf;
}

void neonqr_multiframe_reset(neonqr_multiframe_scanner_t* mf) {
    if (mf) mf->impl.reset();
}

int neonqr_multiframe_push(
    neonqr_multiframe_scanner_t* mf,
    const uint8_t* data,
    int width,
    int height,
    int stride,
    neonqr_pixel_format_t format,
    const neonqr_options_t* options,
    neonqr_result_list_t* out_results) {
    if (!mf || !data || !out_results) return -1;
    neonqr::ImageView img{data, width, height, stride, static_cast<neonqr::PixelFormat>(format)};
    auto res = mf->impl.push_frame(img, to_cpp_opts(options));
    return fill_c_list(res, out_results);
}

void neonqr_result_list_free(neonqr_result_list_t* list) {
    if (!list || !list->items) return;
    for (size_t i = 0; i < list->count; ++i) {
        std::free(list->items[i].text);
        std::free(list->items[i].raw_bytes);
    }
    std::free(list->items);
    list->items = nullptr;
    list->count = 0;
}

}  // extern "C"
