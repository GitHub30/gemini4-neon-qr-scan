#ifndef NEONQR_H
#define NEONQR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum neonqr_pixel_format {
    NEONQR_FMT_GRAY8 = 0,
    NEONQR_FMT_RGB24 = 1,
    NEONQR_FMT_BGR24 = 2,
    NEONQR_FMT_RGBA32 = 3,
    NEONQR_FMT_BGRA32 = 4
} neonqr_pixel_format_t;

typedef enum neonqr_scan_mode {
    NEONQR_MODE_FAST = 0,
    NEONQR_MODE_BALANCED = 1,
    NEONQR_MODE_ROBUST = 2,
    NEONQR_MODE_EXTREME = 3
} neonqr_scan_mode_t;

typedef enum neonqr_ec_level {
    NEONQR_EC_L = 0,
    NEONQR_EC_M = 1,
    NEONQR_EC_Q = 2,
    NEONQR_EC_H = 3
} neonqr_ec_level_t;

typedef struct neonqr_point2f {
    float x;
    float y;
} neonqr_point2f_t;

typedef struct neonqr_options {
    neonqr_scan_mode_t mode;
    int max_codes;             /* 0 = unlimited */
    int try_inverted;          /* 1 = allow light-on-dark QR */
    int try_harder_soft_rs;    /* 1 = enable GMD/Chase soft-decision RS */
    int enable_deconvolution;  /* 1 = enable Ridge-MMSE blur equalizer */
} neonqr_options_t;

typedef struct neonqr_result {
    char* text;
    size_t text_len;
    uint8_t* raw_bytes;
    size_t raw_len;
    int version;
    neonqr_ec_level_t ec_level;
    int mask_pattern;
    neonqr_point2f_t corners[4]; /* TL, TR, BR, BL */
    float module_size_px;
    float confidence;
    int rs_errors_corrected;
    int rs_erasures_corrected;
    int frames_used;
    double decode_time_ms;
    char pipeline_stage[64];
} neonqr_result_t;

typedef struct neonqr_result_list {
    neonqr_result_t* items;
    size_t count;
} neonqr_result_list_t;

typedef struct neonqr_scanner neonqr_scanner_t;
typedef struct neonqr_multiframe_scanner neonqr_multiframe_scanner_t;

neonqr_options_t neonqr_default_options(void);
const char* neonqr_simd_backend(void);

neonqr_scanner_t* neonqr_scanner_create(void);
void neonqr_scanner_destroy(neonqr_scanner_t* scanner);

int neonqr_scanner_scan(
    neonqr_scanner_t* scanner,
    const uint8_t* data,
    int width,
    int height,
    int stride,
    neonqr_pixel_format_t format,
    const neonqr_options_t* options,
    neonqr_result_list_t* out_results);

neonqr_multiframe_scanner_t* neonqr_multiframe_create(int max_history_frames);
void neonqr_multiframe_destroy(neonqr_multiframe_scanner_t* mf);
void neonqr_multiframe_reset(neonqr_multiframe_scanner_t* mf);

int neonqr_multiframe_push(
    neonqr_multiframe_scanner_t* mf,
    const uint8_t* data,
    int width,
    int height,
    int stride,
    neonqr_pixel_format_t format,
    const neonqr_options_t* options,
    neonqr_result_list_t* out_results);

void neonqr_result_list_free(neonqr_result_list_t* list);

#ifdef __cplusplus
}
#endif

#endif /* NEONQR_H */
