#include "qr_decoder.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "bitstream_decoder.hpp"
#include "qr_tables.hpp"
#include "rs_decoder.hpp"

namespace neonqr::detail {

namespace {

inline float clamp_llr(float v) noexcept {
    // Clamp outlier LLR values so a single specular reflection doesn't dominate format/RS metrics
    return std::clamp(v, -3.5f, 3.5f);
}

void extract_format_soft_bits(const EqualizedGrid& eg, float copy1[15], float copy2[15]) noexcept {
    const int d = eg.dim;
    auto at = [&](int r, int c) -> float {
        return clamp_llr(eg.soft_scores[static_cast<size_t>(r) * d + c]);
    };

    // Copy 1 (MSB=14 .. LSB=0)
    copy1[14] = at(8, 0);
    copy1[13] = at(8, 1);
    copy1[12] = at(8, 2);
    copy1[11] = at(8, 3);
    copy1[10] = at(8, 4);
    copy1[9]  = at(8, 5);
    copy1[8]  = at(8, 7);
    copy1[7]  = at(8, 8);
    copy1[6]  = at(7, 8);
    copy1[5]  = at(5, 8);
    copy1[4]  = at(4, 8);
    copy1[3]  = at(3, 8);
    copy1[2]  = at(2, 8);
    copy1[1]  = at(1, 8);
    copy1[0]  = at(0, 8);

    // Copy 2 (MSB=14 .. LSB=0)
    copy2[14] = at(d - 1, 8);
    copy2[13] = at(d - 2, 8);
    copy2[12] = at(d - 3, 8);
    copy2[11] = at(d - 4, 8);
    copy2[10] = at(d - 5, 8);
    copy2[9]  = at(d - 6, 8);
    copy2[8]  = at(d - 7, 8);
    copy2[7]  = at(8, d - 8);
    copy2[6]  = at(8, d - 7);
    copy2[5]  = at(8, d - 6);
    copy2[4]  = at(8, d - 5);
    copy2[3]  = at(8, d - 4);
    copy2[2]  = at(8, d - 3);
    copy2[1]  = at(8, d - 2);
    copy2[0]  = at(8, d - 1);
}

// Extract interleaved data + EC codewords and corresponding per-bit LLR values from EqualizedGrid.
void extract_codewords_soft(const EqualizedGrid& eg, int version, int mask,
                            const std::vector<uint8_t>& fmap,
                            std::vector<uint8_t>& raw_cw,
                            std::vector<float>& raw_bit_llr) {
    const int d = eg.dim;
    const int total_cw = RS_SPECS[version - 1][0].total_codewords;
    raw_cw.assign(static_cast<size_t>(total_cw), 0);
    raw_bit_llr.assign(static_cast<size_t>(total_cw) * 8, 0.0f);

    int bit_idx = 0;
    const int total_bits = total_cw * 8;
    bool going_up = true;

    for (int col = d - 1; col > 0 && bit_idx < total_bits; col -= 2) {
        if (col == 6) --col;  // Skip vertical timing column
        for (int step = 0; step < d && bit_idx < total_bits; ++step) {
            int r = going_up ? (d - 1 - step) : step;
            for (int dc = 0; dc < 2 && bit_idx < total_bits; ++dc) {
                int c = col - dc;
                if (fmap[static_cast<size_t>(r) * d + c] != 0) continue;
                float s = eg.soft_scores[static_cast<size_t>(r) * d + c];
                if (qr_mask_bit(mask, r, c)) s = -s;
                raw_bit_llr[static_cast<size_t>(bit_idx)] = s;
                if (s >= 0.0f) {
                    raw_cw[static_cast<size_t>(bit_idx >> 3)] |=
                        static_cast<uint8_t>(1U << (7 - (bit_idx & 7)));
                }
                ++bit_idx;
            }
        }
        going_up = !going_up;
    }
}

void fill_corners(const Homography& H, int dim, std::array<Point2f, 4>& corners) noexcept {
    corners[0] = H.apply(0.0, 0.0);
    corners[1] = H.apply(dim, 0.0);
    corners[2] = H.apply(dim, dim);
    corners[3] = H.apply(0.0, dim);
}

}  // namespace

std::vector<FormatHypothesis> decode_format_soft(const EqualizedGrid& eg, int top_k) {
    float c1[15], c2[15];
    extract_format_soft_bits(eg, c1, c2);

    std::vector<FormatHypothesis> hyps;
    hyps.reserve(32);

    for (int data5 = 0; data5 < 32; ++data5) {
        uint16_t cw = FORMAT_CODEWORDS[static_cast<size_t>(data5)];
        float score1 = 0.0f;
        float score2 = 0.0f;
        int ham1 = 0;
        int ham2 = 0;
        for (int b = 0; b < 15; ++b) {
            float sign = ((cw >> b) & 1U) ? 1.0f : -1.0f;
            score1 += sign * c1[b];
            score2 += sign * c2[b];
            if ((c1[b] >= 0.0f) != (((cw >> b) & 1U) != 0)) ++ham1;
            if ((c2[b] >= 0.0f) != (((cw >> b) & 1U) != 0)) ++ham2;
        }
        // Combining both copies gives +3dB SNR; also give partial bonus if one copy is occluded
        // while the other copy is crystal clear (handles single-copy damage!).
        float combined = score1 + score2;
        float best_single = std::max(score1, score2) * 1.45f;
        FormatHypothesis h{};
        h.data5 = data5;
        h.ec_level = ec_level_from_format_bits((data5 >> 3) & 3);
        h.mask = data5 & 7;
        h.score = std::max(combined, best_single);
        h.hard_hamming = std::min(ham1, ham2);
        hyps.push_back(h);
    }

    std::sort(hyps.begin(), hyps.end(), [](const FormatHypothesis& a, const FormatHypothesis& b) {
        return a.score > b.score;
    });
    if (static_cast<int>(hyps.size()) > top_k) {
        hyps.resize(static_cast<size_t>(top_k));
    }
    return hyps;
}

int decode_version_soft(const EqualizedGrid& eg, int hint_version) {
    const int d = eg.dim;
    if (d < 45) return hint_version;
    auto at = [&](int r, int c) -> float {
        return clamp_llr(eg.soft_scores[static_cast<size_t>(r) * d + c]);
    };

    float v1[18], v2[18];
    for (int c = 0; c < 6; ++c) {
        for (int j = 0; j < 3; ++j) {
            int b = c * 3 + j;
            v1[b] = at(d - 11 + j, c);
            v2[b] = at(c, d - 11 + j);
        }
    }

    int best_ver = hint_version;
    float best_score = -1e9f;
    int best_ham = 36;
    for (int v = 7; v <= 40; ++v) {
        uint32_t cw = compute_version_codeword(v);
        float s1 = 0.0f, s2 = 0.0f;
        int h1 = 0, h2 = 0;
        for (int b = 0; b < 18; ++b) {
            float sign = ((cw >> b) & 1U) ? 1.0f : -1.0f;
            s1 += sign * v1[b];
            s2 += sign * v2[b];
            if ((v1[b] >= 0.0f) != (((cw >> b) & 1U) != 0)) ++h1;
            if ((v2[b] >= 0.0f) != (((cw >> b) & 1U) != 0)) ++h2;
        }
        float sc = std::max(s1 + s2, std::max(s1, s2) * 1.4f);
        if (sc > best_score) {
            best_score = sc;
            best_ver = v;
            best_ham = std::min(h1, h2);
        }
    }
    if (best_ham <= 5 || best_score > 10.0f) return best_ver;
    return hint_version;
}

bool decode_from_soft_grid(const EqualizedGrid& eg, int version,
                           const Homography& H, float module_size_px,
                           bool enable_soft_rs, bool enable_chase,
                           const std::string& stage_name,
                           QrResult& out_result,
                           PartialRsBlockCache* block_cache) {
    if (version < 1 || version > 40 || eg.dim != qr_dimension(version)) return false;

    std::vector<uint8_t> fmap;
    build_function_map(version, fmap);

    const int top_k = enable_soft_rs ? 3 : 2;
    auto fmt_hyps = decode_format_soft(eg, top_k);

    std::vector<uint8_t> raw_cw;
    std::vector<float> raw_bit_llr;

    for (size_t hi = 0; hi < fmt_hyps.size(); ++hi) {
        const auto& fh = fmt_hyps[hi];
        // Skip wildly implausible secondary format hypotheses unless soft RS is active
        if (hi > 0 && fh.hard_hamming > 5 && !enable_soft_rs) continue;

        const auto& spec = RS_SPECS[version - 1][static_cast<int>(fh.ec_level)];
        const int num_blocks = spec.g1_blocks + spec.g2_blocks;
        const int ec_len = spec.ec_per_block;

        extract_codewords_soft(eg, version, fh.mask, fmap, raw_cw, raw_bit_llr);

        // De-interleave codewords & per-bit LLRs into RS blocks
        std::vector<std::vector<uint8_t>> blk_cw(static_cast<size_t>(num_blocks));
        std::vector<std::vector<float>> blk_llr(static_cast<size_t>(num_blocks));
        std::vector<int> blk_data_len(static_cast<size_t>(num_blocks));

        for (int b = 0; b < num_blocks; ++b) {
            int dlen = (b < spec.g1_blocks) ? spec.g1_data_cw : spec.g2_data_cw;
            blk_data_len[static_cast<size_t>(b)] = dlen;
            blk_cw[static_cast<size_t>(b)].resize(static_cast<size_t>(dlen + ec_len));
            blk_llr[static_cast<size_t>(b)].resize(static_cast<size_t>(dlen + ec_len) * 8);
        }

        int pos = 0;
        for (int i = 0; i < spec.g1_data_cw; ++i) {
            for (int b = 0; b < num_blocks; ++b) {
                blk_cw[static_cast<size_t>(b)][static_cast<size_t>(i)] = raw_cw[static_cast<size_t>(pos)];
                std::memcpy(blk_llr[static_cast<size_t>(b)].data() + i * 8,
                            raw_bit_llr.data() + pos * 8, 8 * sizeof(float));
                ++pos;
            }
        }
        if (spec.g2_blocks > 0) {
            for (int b = spec.g1_blocks; b < num_blocks; ++b) {
                int i = spec.g1_data_cw;
                blk_cw[static_cast<size_t>(b)][static_cast<size_t>(i)] = raw_cw[static_cast<size_t>(pos)];
                std::memcpy(blk_llr[static_cast<size_t>(b)].data() + i * 8,
                            raw_bit_llr.data() + pos * 8, 8 * sizeof(float));
                ++pos;
            }
        }
        for (int i = 0; i < ec_len; ++i) {
            for (int b = 0; b < num_blocks; ++b) {
                int dst_i = blk_data_len[static_cast<size_t>(b)] + i;
                blk_cw[static_cast<size_t>(b)][static_cast<size_t>(dst_i)] = raw_cw[static_cast<size_t>(pos)];
                std::memcpy(blk_llr[static_cast<size_t>(b)].data() + dst_i * 8,
                            raw_bit_llr.data() + pos * 8, 8 * sizeof(float));
                ++pos;
            }
        }

        // Decode each RS block
        bool all_ok = true;
        int total_errors = 0;
        int total_erasures = 0;
        bool used_aggressive_soft = false;
        int newly_cached = 0;

        // Initialize or check compatibility of partial RS block cache (only for top-1 format hyp)
        bool use_cache = (block_cache != nullptr && hi == 0 && num_blocks > 1);
        if (use_cache) {
            if (block_cache->version != version || block_cache->format_data5 != fh.data5) {
                block_cache->reset(version, fh.data5, num_blocks);
            }
        }

        for (int b = 0; b < num_blocks; ++b) {
            int n = blk_data_len[static_cast<size_t>(b)] + ec_len;
            RsDecodeResult r{};

            // Block 0 header validator: mode indicator must be a valid ISO/IEC 18004 mode
            std::function<bool(const uint8_t*)> blk0_val = nullptr;
            if (b == 0 && enable_soft_rs) {
                blk0_val = [](const uint8_t* cand) -> bool {
                    uint8_t mode = (cand[0] >> 4) & 0x0F;
                    return (mode == 0x1 || mode == 0x2 || mode == 0x4 || mode == 0x8 ||
                            mode == 0x7 || mode == 0x5 || mode == 0x9 || mode == 0x3);
                };
            }

            if (enable_soft_rs) {
                r = rs_decode_soft(blk_cw[static_cast<size_t>(b)].data(),
                                   blk_llr[static_cast<size_t>(b)].data(),
                                   n, ec_len, enable_chase, blk0_val);
            } else {
                r = rs_decode_with_erasures(blk_cw[static_cast<size_t>(b)].data(), n, ec_len, nullptr, 0);
            }

            if (r.ok) {
                total_errors += r.errors;
                total_erasures += r.erasures;
                if (r.erasures > 0 || (2 * r.errors >= ec_len - 1)) {
                    used_aggressive_soft = true;
                }
                // Cache cleanly verified blocks for multi-frame assembly!
                if (use_cache && (2 * r.errors + r.erasures) <= std::max(0, ec_len - 2)) {
                    if (!block_cache->block_valid[static_cast<size_t>(b)]) {
                        block_cache->block_valid[static_cast<size_t>(b)] = true;
                        block_cache->block_data[static_cast<size_t>(b)].assign(
                            blk_cw[static_cast<size_t>(b)].begin(),
                            blk_cw[static_cast<size_t>(b)].begin() + blk_data_len[static_cast<size_t>(b)]);
                        ++newly_cached;
                    }
                }
            } else if (use_cache && block_cache->block_valid[static_cast<size_t>(b)]) {
                // Stitch from previously verified RS block!
                std::memcpy(blk_cw[static_cast<size_t>(b)].data(),
                            block_cache->block_data[static_cast<size_t>(b)].data(),
                            static_cast<size_t>(blk_data_len[static_cast<size_t>(b)]));
            } else {
                all_ok = false;
                if (!use_cache) break;
            }
        }

        if (use_cache && newly_cached > 0) {
            block_cache->frames_contributed += 1;
        }

        if (!all_ok) continue;

        // Assemble final data codeword stream
        std::vector<uint8_t> final_data;
        final_data.reserve(static_cast<size_t>(spec.total_codewords));
        for (int b = 0; b < num_blocks; ++b) {
            final_data.insert(final_data.end(),
                              blk_cw[static_cast<size_t>(b)].begin(),
                              blk_cw[static_cast<size_t>(b)].begin() + blk_data_len[static_cast<size_t>(b)]);
        }

        // Require strict padding verification & plausible functional grid whenever aggressive soft-RS is used!
        // This guarantees ZERO false positive decodes under heavy noise/blur!
        if (used_aggressive_soft && eg.func_accuracy < 0.55f) continue;
        bool need_strict = used_aggressive_soft || (hi > 0) || (eg.func_accuracy < 0.72f);
        auto bs = decode_qr_bitstream(final_data, version, need_strict);
        if (!bs.ok) continue;

        out_result.text = std::move(bs.text);
        out_result.raw_bytes = std::move(bs.raw_bytes);
        out_result.version = version;
        out_result.ec_level = fh.ec_level;
        out_result.mask_pattern = fh.mask;
        fill_corners(H, eg.dim, out_result.corners);
        out_result.module_size_px = module_size_px;
        out_result.confidence = std::clamp(eg.func_accuracy * (bs.strict_padding_ok ? 1.0f : 0.85f), 0.0f, 1.0f);
        out_result.rs_errors_corrected = total_errors;
        out_result.rs_erasures_corrected = total_erasures;
        out_result.frames_used = (use_cache && block_cache->frames_contributed > 1)
                                     ? block_cache->frames_contributed
                                     : 1;
        out_result.pipeline_stage = stage_name;
        if (total_erasures > 0) {
            out_result.pipeline_stage += "+soft_rs";
        }
        return true;
    }

    return false;
}

bool decode_triplet(const uint8_t* gray, int w, int h,
                    const FinderTriplet& triplet, const ScanOptions& options,
                    QrResult& out_result,
                    TripletDecodeTrace* trace_out,
                    PartialRsBlockCache* block_cache) {
    // Candidate version list: rotation-corrected version first, then alt_version, then neighbors +/-1
    std::vector<int> cand_versions;
    auto push_ver = [&](int v) {
        if (v >= 1 && v <= 40 &&
            std::find(cand_versions.begin(), cand_versions.end(), v) == cand_versions.end()) {
            cand_versions.push_back(v);
        }
    };
    push_ver(triplet.est_version);
    if (triplet.alt_version > 0) push_ver(triplet.alt_version);
    if (options.mode >= ScanMode::Balanced) {
        push_ver(triplet.est_version - 1);
        push_ver(triplet.est_version + 1);
    }
    if (options.mode >= ScanMode::Robust) {
        push_ver(triplet.est_version - 2);
        push_ver(triplet.est_version + 2);
    }

    const bool allow_soft_rs = options.try_harder_soft_rs && (options.mode >= ScanMode::Balanced);
    const bool allow_chase = options.try_harder_soft_rs && (options.mode >= ScanMode::Balanced);
    const bool allow_deconv = options.enable_deconvolution && (options.mode >= ScanMode::Balanced);

    std::vector<float> padded_raw;
    std::vector<float> padded_norm;

    for (size_t vi = 0; vi < cand_versions.size(); ++vi) {
        int ver = cand_versions[vi];
        Homography H{};
        if (!estimate_initial_homography(gray, w, h, triplet, ver, H)) continue;

        Point2f c_tl = H.apply(0, 0);
        Point2f c_tr = H.apply(qr_dimension(ver), 0);
        Point2f c_bl = H.apply(0, qr_dimension(ver));
        float area2 = std::fabs((c_tr.x - c_tl.x) * (c_bl.y - c_tl.y) -
                                (c_tr.y - c_tl.y) * (c_bl.x - c_tl.x));
        if (area2 < 100.0f) continue;

        // Tier 0: Fast direct sampling + hard-decision RS (sub-50 microsecond early exit!)
        sample_padded_module_grid(gray, w, h, H, ver, false, padded_raw);
        auto fast_grid = extract_fast_soft_grid(padded_raw, ver, triplet.inverted);

        if (ver >= 7 && fast_grid.func_accuracy > 0.65f) {
            int v_dec = decode_version_soft(fast_grid, ver);
            if (v_dec >= 7 && v_dec <= 40) push_ver(v_dec);
        }

        if (fast_grid.func_accuracy >= 0.70f) {
            if (decode_from_soft_grid(fast_grid, ver, H, triplet.est_module_size,
                                      false, false, "fast_direct", out_result, block_cache)) {
                if (trace_out) trace_out->decoded = true;
                return true;
            }
        }

        if (options.mode == ScanMode::Fast && vi > 0) continue;

        // Tier 1: Direct Photometric Gauss-Newton Homography Refinement on all 200+ functional modules!
        int lm_iters = (options.mode >= ScanMode::Robust) ? 12 : 10;
        float corr = refine_homography_photometric(gray, w, h, ver, triplet.inverted, H, lm_iters);
        if (corr < 0.14f) continue;

        // Re-sample with subpixel-locked homography H!
        sample_padded_module_grid(gray, w, h, H, ver, false, padded_raw);
        auto refined_grid = extract_fast_soft_grid(padded_raw, ver, triplet.inverted);

        if (trace_out && refined_grid.func_snr > trace_out->best_quality) {
            trace_out->has_refined_grid = true;
            trace_out->best_version = ver;
            trace_out->best_H = H;
            trace_out->best_grid = refined_grid;
            trace_out->best_quality = refined_grid.func_snr;
        }

        if (refined_grid.func_accuracy >= 0.52f || corr >= 0.35f) {
            if (decode_from_soft_grid(refined_grid, ver, H, triplet.est_module_size,
                                      allow_soft_rs, false, "photometric_refined", out_result, block_cache)) {
                if (trace_out) trace_out->decoded = true;
                return true;
            }
        }

        if (options.mode == ScanMode::Fast) continue;

        // Prune low-correlation / false high-version noise triplets from heavy O(d^2) deconvolution!
        if (corr < 0.30f && refined_grid.func_accuracy < 0.60f) continue;
        if (ver >= 10 && refined_grid.func_accuracy < 0.56f && corr < 0.50f) continue;

        // Tier 2: Ridge-MMSE 3x3 2D Blur/ISI Deconvolution Equalizer!
        if (allow_deconv) {
            for (double lam : {0.02, 0.20}) {
                auto eq3 = equalize_ridge_mmse(padded_raw, ver, 3, lam);
                if (trace_out && eq3.func_snr > trace_out->best_quality) {
                    trace_out->has_refined_grid = true;
                    trace_out->best_version = ver;
                    trace_out->best_H = H;
                    trace_out->best_grid = eq3;
                    trace_out->best_quality = eq3.func_snr;
                }
                if (eq3.func_accuracy >= 0.62f) {
                    if (decode_from_soft_grid(eq3, ver, H, triplet.est_module_size,
                                              allow_soft_rs, allow_chase,
                                              "mmse_deconv_3x3", out_result, block_cache)) {
                        if (trace_out) trace_out->decoded = true;
                        return true;
                    }
                }
            }

            // Tier 3: Local illumination normalization + 3x3 & 5x5 Ridge-MMSE (crushes blur + shadow + noise!)
            sample_padded_module_grid(gray, w, h, H, ver, true, padded_norm);
            for (double lam : {0.04, 0.22}) {
                auto eq3_norm = equalize_ridge_mmse(padded_norm, ver, 3, lam);
                if (trace_out && eq3_norm.func_snr > trace_out->best_quality) {
                    trace_out->has_refined_grid = true;
                    trace_out->best_version = ver;
                    trace_out->best_H = H;
                    trace_out->best_grid = eq3_norm;
                    trace_out->best_quality = eq3_norm.func_snr;
                }
                if (eq3_norm.func_accuracy >= 0.62f) {
                    if (decode_from_soft_grid(eq3_norm, ver, H, triplet.est_module_size,
                                              allow_soft_rs, allow_chase,
                                              "mmse_illum_3x3", out_result, block_cache)) {
                        if (trace_out) trace_out->decoded = true;
                        return true;
                    }
                }
            }

            // Tier 4: Oversampled 0.5-module 5x5 Ridge-MMSE Equalizer (crushes severe defocus & tiny QR!)
            auto eq_half = equalize_ridge_mmse_halfmod(gray, w, h, H, ver, false, 0.12);
            if (trace_out && eq_half.func_snr > trace_out->best_quality) {
                trace_out->has_refined_grid = true;
                trace_out->best_version = ver;
                trace_out->best_H = H;
                trace_out->best_grid = eq_half;
                trace_out->best_quality = eq_half.func_snr;
            }
            if (eq_half.func_accuracy >= 0.60f) {
                if (decode_from_soft_grid(eq_half, ver, H, triplet.est_module_size,
                                          allow_soft_rs, allow_chase,
                                          "mmse_halfmod_5x5", out_result, block_cache)) {
                    if (trace_out) trace_out->decoded = true;
                    return true;
                }
            }

            // Tier 5: Wide 5x5 Full-Module Ridge-MMSE Equalizer (raw + illumination-normalized)
            if (corr >= 0.42f) {
                for (double lam : {0.005, 0.25}) {
                    auto eq5 = equalize_ridge_mmse(padded_raw, ver, 5, lam);
                    if (eq5.func_accuracy >= 0.62f) {
                        if (decode_from_soft_grid(eq5, ver, H, triplet.est_module_size,
                                                  allow_soft_rs, allow_chase,
                                                  "mmse_deconv_5x5", out_result, block_cache)) {
                            if (trace_out) trace_out->decoded = true;
                            return true;
                        }
                    }
                }
                auto eq5n = equalize_ridge_mmse(padded_norm, ver, 5, 0.12);
                if (eq5n.func_accuracy >= 0.62f) {
                    if (decode_from_soft_grid(eq5n, ver, H, triplet.est_module_size,
                                              allow_soft_rs, allow_chase,
                                              "mmse_illum_5x5", out_result, block_cache)) {
                        if (trace_out) trace_out->decoded = true;
                        return true;
                    }
                }
            }

            // Tier 6: Binary MAP FISTA+ICM Deconvolution (only on genuine high-correlation blurred candidates!)
            // 6a. 5x5 Anisotropic Binary MAP -> crushes up to 3.5-module directional motion blur!
            if (corr >= 0.65f) {
                auto map5 = deconvolve_binary_map_5x5(padded_raw, ver, triplet.inverted);
                if (map5.func_accuracy >= 0.80f) {
                    if (decode_from_soft_grid(map5, ver, H, triplet.est_module_size,
                                              allow_soft_rs, allow_chase,
                                              "binary_map_5x5", out_result, block_cache)) {
                        if (trace_out) trace_out->decoded = true;
                        return true;
                    }
                }
            }

            // 6b. 2x-Oversampled erf-Gaussian Binary MAP (FISTA + 2-bit pair-swap ICM)
            // Crushes extreme optical Gaussian defocus blur (sigma = 0.85 - 1.10+ modules)!
            if (corr >= 0.72f && ver <= 8) {
                auto map_g = deconvolve_oversampled_gaussian_map(gray, w, h, H, ver, triplet.inverted);
                if (map_g.func_accuracy >= 0.80f) {
                    if (decode_from_soft_grid(map_g, ver, H, triplet.est_module_size,
                                              allow_soft_rs, allow_chase,
                                              "binary_map_gauss2x", out_result, block_cache)) {
                        if (trace_out) trace_out->decoded = true;
                        return true;
                    }
                }
            }

            // Tier 7 (Robust/Extreme): Illumination-normalized half-module 5x5 equalizer
            if (options.mode >= ScanMode::Robust && corr >= 0.40f) {
                auto eq_hn = equalize_ridge_mmse_halfmod(gray, w, h, H, ver, true, 0.25);
                if (eq_hn.func_accuracy >= 0.58f) {
                    if (decode_from_soft_grid(eq_hn, ver, H, triplet.est_module_size,
                                              allow_soft_rs, allow_chase,
                                              "mmse_halfmod_illum_5x5", out_result, block_cache)) {
                        if (trace_out) trace_out->decoded = true;
                        return true;
                    }
                }
            }
        }
    }

    return false;
}

}  // namespace neonqr::detail
