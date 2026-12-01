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
    return std::clamp(v, -3.5f, 3.5f);
}

void extract_format_soft_bits(const EqualizedGrid& eg, float copy1[15], float copy2[15]) noexcept {
    const int d = eg.dim;
    auto at = [&](int r, int c) -> float {
        return clamp_llr(eg.soft_scores[static_cast<size_t>(r) * d + c]);
    };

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
        if (col == 6) --col;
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

void fill_corners(const Homography& H, int dim, std::array<Point2f, 4>& corners,
                  const ResidualField* rf = nullptr, bool mirrored = false) noexcept {
    const double coords[4][2] = {{0.0, 0.0}, {static_cast<double>(dim), 0.0},
                                 {static_cast<double>(dim), static_cast<double>(dim)},
                                 {0.0, static_cast<double>(dim)}};
    for (int i = 0; i < 4; ++i) {
        Point2f p = H.apply(coords[i][0], coords[i][1]);
        if (rf && !rf->empty()) {
            Point2f off = rf->at(coords[i][0], coords[i][1]);
            p.x += off.x;
            p.y += off.y;
        }
        corners[static_cast<size_t>(i)] = p;
    }
    if (mirrored) {
        std::swap(corners[1], corners[3]);
    }
}

EqualizedGrid transpose_grid(const EqualizedGrid& eg) {
    EqualizedGrid out{};
    const int d = eg.dim;
    out.dim = d;
    out.func_accuracy = eg.func_accuracy;
    out.func_snr = eg.func_snr;
    out.soft_scores.resize(static_cast<size_t>(d) * d);
    for (int r = 0; r < d; ++r) {
        for (int c = 0; c < d; ++c) {
            out.soft_scores[static_cast<size_t>(r) * d + c] =
                eg.soft_scores[static_cast<size_t>(c) * d + r];
        }
    }
    return out;
}

bool decode_from_soft_grid_oriented(const EqualizedGrid& eg, int version,
                                    const Homography& H, float module_size_px,
                                    bool enable_soft_rs, bool enable_chase,
                                    const std::string& stage_name,
                                    bool mirrored,
                                    const ResidualField* rf,
                                    QrResult& out_result,
                                    PartialRsBlockCache* block_cache,
                                    bool* out_strong_fmt = nullptr) {
    if (version < 1 || version > 40 || eg.dim != qr_dimension(version)) return false;

    const std::vector<uint8_t>& fmap = get_function_map(version);
    const int top_k = enable_soft_rs ? 3 : 2;
    auto fmt_hyps = decode_format_soft(eg, top_k);

    if (out_strong_fmt && !fmt_hyps.empty()) {
        *out_strong_fmt = (fmt_hyps[0].hard_hamming <= 1 && fmt_hyps[0].score >= 22.0f);
    }

    if (mirrored && !fmt_hyps.empty()) {
        // Fast skip on non-mirrored grids when transposed format is clearly noise
        if (fmt_hyps[0].hard_hamming > (enable_soft_rs ? 4 : 3) && fmt_hyps[0].score < 11.0f) {
            return false;
        }
    }

    std::vector<uint8_t> raw_cw;
    std::vector<float> raw_bit_llr;
    const float top_fmt_score = fmt_hyps.empty() ? 0.0f : fmt_hyps[0].score;

    for (size_t hi = 0; hi < fmt_hyps.size(); ++hi) {
        const auto& fh = fmt_hyps[hi];
        if (hi > 0 && fh.hard_hamming > 5 && !enable_soft_rs) continue;
        if (mirrored && hi > 0 && fh.hard_hamming > 3) continue;

        const bool use_soft = enable_soft_rs &&
                              (hi == 0 || fh.hard_hamming <= 4 || fh.score >= top_fmt_score * 0.75f);
        const bool use_chase = enable_chase && use_soft &&
                               (!mirrored
                                    ? (hi == 0
                                           ? (fh.hard_hamming <= 5)
                                           : (hi == 1 && fh.hard_hamming <= 3 && fh.score >= top_fmt_score * 0.85f))
                                    : (hi == 0 && fh.hard_hamming <= 2 && fh.score >= 16.0f));

        const auto& spec = RS_SPECS[version - 1][static_cast<int>(fh.ec_level)];
        const int num_blocks = spec.g1_blocks + spec.g2_blocks;
        const int ec_len = spec.ec_per_block;

        extract_codewords_soft(eg, version, fh.mask, fmap, raw_cw, raw_bit_llr);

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

        bool all_ok = true;
        int total_errors = 0;
        int total_erasures = 0;
        bool used_aggressive_soft = false;
        int newly_cached = 0;

        bool use_cache = (block_cache != nullptr && !mirrored && hi == 0 && num_blocks > 1);
        if (use_cache) {
            if (block_cache->version != version || block_cache->format_data5 != fh.data5) {
                block_cache->reset(version, fh.data5, num_blocks);
            }
        }

        for (int b = 0; b < num_blocks; ++b) {
            int n = blk_data_len[static_cast<size_t>(b)] + ec_len;
            RsDecodeResult r{};

            std::function<bool(const uint8_t*)> blk0_val = nullptr;
            if (b == 0 && use_soft) {
                blk0_val = [](const uint8_t* cand) -> bool {
                    uint8_t mode = (cand[0] >> 4) & 0x0F;
                    return (mode == 0x1 || mode == 0x2 || mode == 0x4 || mode == 0x8 ||
                            mode == 0x7 || mode == 0x5 || mode == 0x9 || mode == 0x3);
                };
            }

            if (use_soft) {
                r = rs_decode_soft(blk_cw[static_cast<size_t>(b)].data(),
                                   blk_llr[static_cast<size_t>(b)].data(),
                                   n, ec_len, use_chase, blk0_val);
            } else {
                r = rs_decode_with_erasures(blk_cw[static_cast<size_t>(b)].data(), n, ec_len, nullptr, 0);
            }

            if (r.ok) {
                total_errors += r.errors;
                total_erasures += r.erasures;
                if (r.erasures > 0 || (2 * r.errors >= ec_len - 1)) {
                    used_aggressive_soft = true;
                }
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

        std::vector<uint8_t> final_data;
        final_data.reserve(static_cast<size_t>(spec.total_codewords));
        for (int b = 0; b < num_blocks; ++b) {
            final_data.insert(final_data.end(),
                              blk_cw[static_cast<size_t>(b)].begin(),
                              blk_cw[static_cast<size_t>(b)].begin() + blk_data_len[static_cast<size_t>(b)]);
        }

        if (used_aggressive_soft && eg.func_accuracy < 0.55f) continue;
        bool need_strict = used_aggressive_soft ||
                           (hi > 0 && (total_errors > 0 || eg.func_accuracy < 0.65f)) ||
                           (mirrored && (total_errors > 0 || fh.hard_hamming > 2));
        auto bs = decode_qr_bitstream(final_data, version, need_strict);
        if (!bs.ok) continue;

        out_result.text = std::move(bs.text);
        out_result.raw_bytes = std::move(bs.raw_bytes);
        out_result.version = version;
        out_result.ec_level = fh.ec_level;
        out_result.mask_pattern = fh.mask;
        fill_corners(H, eg.dim, out_result.corners, rf, mirrored);
        out_result.module_size_px = module_size_px;
        out_result.confidence = std::clamp(eg.func_accuracy * (bs.strict_padding_ok ? 1.0f : 0.85f), 0.0f, 1.0f);
        out_result.rs_errors_corrected = total_errors;
        out_result.rs_erasures_corrected = total_erasures;
        out_result.frames_used = (use_cache && block_cache->frames_contributed > 1)
                                     ? block_cache->frames_contributed
                                     : 1;
        out_result.pipeline_stage = stage_name;
        if (mirrored) out_result.pipeline_stage += "+mirrored";
        if (total_erasures > 0) out_result.pipeline_stage += "+soft_rs";
        return true;
    }

    return false;
}

bool decode_from_soft_grid_impl(const EqualizedGrid& eg, int version,
                                const Homography& H, float module_size_px,
                                bool enable_soft_rs, bool enable_chase,
                                const std::string& stage_name,
                                const ResidualField* rf,
                                QrResult& out_result,
                                PartialRsBlockCache* block_cache) {
    bool strong_norm_fmt = false;
    if (decode_from_soft_grid_oriented(eg, version, H, module_size_px,
                                       enable_soft_rs, enable_chase, stage_name,
                                       false, rf, out_result, block_cache, &strong_norm_fmt)) {
        return true;
    }
    if (strong_norm_fmt) {
        return false;  // Normal orientation matched a valid format BCH codeword (Hamming <= 1) -> not mirrored!
    }
    // Check mirrored QR orientation (transposed module grid, ~10 us check!)
    EqualizedGrid eg_t = transpose_grid(eg);
    return decode_from_soft_grid_oriented(eg_t, version, H, module_size_px,
                                          enable_soft_rs, enable_chase, stage_name,
                                          true, rf, out_result, nullptr, nullptr);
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
    return decode_from_soft_grid_impl(eg, version, H, module_size_px,
                                      enable_soft_rs, enable_chase, stage_name,
                                      nullptr, out_result, block_cache);
}

bool decode_triplet(const uint8_t* gray, int w, int h,
                    const FinderTriplet& triplet, const ScanOptions& options,
                    QrResult& out_result,
                    TripletDecodeTrace* trace_out,
                    PartialRsBlockCache* block_cache,
                    TripletStageMode stage_mode) {
    // Stage 0: 3-microsecond finder contrast gate rejects bogus texture triplets immediately!
    const bool has_virtual_finder = (triplet.tl.count == 0 || triplet.tr.count == 0 || triplet.bl.count == 0);
    if (!has_virtual_finder) {
        Homography H_chk{};
        if (!estimate_affine_homography(triplet, triplet.est_version, H_chk)) return false;
        float fc = quick_triplet_finder_contrast(gray, w, h, H_chk, triplet.est_version, triplet.inverted);
        if (fc < 3.5f) return false;
    }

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

    // =========================================================================
    // Stage 1: Ultra-Fast Direct Pass (< 35 us on clean/normal/HD/multi/mirrored QR!)
    // Uses exact affine or 1/m projective seed + tiny local alignment probe + single-sample inner grid.
    // =========================================================================
    if (stage_mode != TripletStageMode::HeavyOnly) {
        const size_t fast_ver_limit = std::min<size_t>(cand_versions.size(), (triplet.alt_version > 0) ? 2 : 1);
        for (size_t vi = 0; vi < cand_versions.size(); ++vi) {
            if (vi >= fast_ver_limit && vi >= 2) break;
            int ver = cand_versions[vi];
            Homography H_fast{};
            if (!estimate_initial_homography(gray, w, h, triplet, ver, H_fast, /*fast_only=*/true)) continue;

            Point2f c_tl = H_fast.apply(0, 0);
            Point2f c_tr = H_fast.apply(qr_dimension(ver), 0);
            Point2f c_bl = H_fast.apply(0, qr_dimension(ver));
            float area2 = std::fabs((c_tr.x - c_tl.x) * (c_bl.y - c_tl.y) -
                                    (c_tr.y - c_tl.y) * (c_bl.x - c_tl.x));
            if (area2 < 100.0f) continue;

            if (ver >= 5) {
                const int d = qr_dimension(ver);
                const Point2f p_tl = H_fast.apply(3.5, 3.5);
                const Point2f p_tr = H_fast.apply(d - 3.5, 3.5);
                const Point2f p_bl = H_fast.apply(3.5, d - 3.5);
                const Point2f w0 = H_fast.apply(1.5, 3.5);
                const Point2f w1 = H_fast.apply(5.5, 3.5);
                const Point2f w2 = H_fast.apply(d - 5.5, 3.5);
                const Point2f w3 = H_fast.apply(3.5, d - 5.5);
                const float d_ref = (sample_gray_bilinear(gray, w, h, p_tl.x, p_tl.y) +
                                     sample_gray_bilinear(gray, w, h, p_tr.x, p_tr.y) +
                                     sample_gray_bilinear(gray, w, h, p_bl.x, p_bl.y)) * (1.0f / 3.0f);
                const float l_ref = (sample_gray_bilinear(gray, w, h, w0.x, w0.y) +
                                     sample_gray_bilinear(gray, w, h, w1.x, w1.y) +
                                     sample_gray_bilinear(gray, w, h, w2.x, w2.y) +
                                     sample_gray_bilinear(gray, w, h, w3.x, w3.y)) * 0.25f;
                const float sgn = triplet.inverted ? 1.0f : -1.0f;
                if (sgn * (d_ref - l_ref) < 3.0f) continue;
                const float mid = 0.5f * (d_ref + l_ref);
                int hit = 0, tot = 0;
                const int tstep = (d > 65) ? 2 : 1;
                for (int k = 8; k < d - 8; k += tstep) {
                    const bool exp_dark = ((k & 1) == 0);
                    const Point2f ph = H_fast.apply(k + 0.5, 6.5);
                    const Point2f pv = H_fast.apply(6.5, k + 0.5);
                    if ((sgn * (sample_gray_bilinear(gray, w, h, ph.x, ph.y) - mid) >= 0.0f) == exp_dark) ++hit;
                    if ((sgn * (sample_gray_bilinear(gray, w, h, pv.x, pv.y) - mid) >= 0.0f) == exp_dark) ++hit;
                    tot += 2;
                }
                if (tot > 0 && hit * 100 < tot * 56) continue;
            }

            sample_padded_module_grid(gray, w, h, H_fast, ver, false, padded_raw, nullptr, /*fast_single_sample=*/true);
            auto fast_grid = extract_fast_soft_grid(padded_raw, ver, triplet.inverted);

            if (ver >= 7 && fast_grid.func_accuracy > 0.62f) {
                int v_dec = decode_version_soft(fast_grid, ver);
                if (v_dec >= 7 && v_dec <= 40 && v_dec != ver) {
                    if (std::find(cand_versions.begin(), cand_versions.end(), v_dec) == cand_versions.end()) {
                        cand_versions.insert(cand_versions.begin() + static_cast<ptrdiff_t>(vi + 1), v_dec);
                    }
                }
            }

            if (fast_grid.func_accuracy >= 0.65f) {
                if (decode_from_soft_grid_impl(fast_grid, ver, H_fast, triplet.est_module_size,
                                               false, false, "fast_direct", nullptr, out_result, block_cache)) {
                    if (trace_out) trace_out->decoded = true;
                    return true;
                }
            }
        }
        if (stage_mode == TripletStageMode::FastOnly) return false;
    }

    // =========================================================================
    // Stage 2: Perspective-Guided Alignment + Photometric 8-DOF Refinement
    // Evaluates candidate versions cheaply, keeping ONLY the single best version for Stage 3/4!
    // =========================================================================
    int best_ver = -1;
    float best_corr = -1.0f;
    float best_rank = -1.0f;
    Homography best_H{};
    EqualizedGrid best_grid{};
    std::vector<float> best_padded;

    const int lm_iters = (options.mode >= ScanMode::Robust) ? 10 : 7;
    const size_t max_refine_vers = (options.mode == ScanMode::Fast)
                                       ? 1
                                       : ((options.mode >= ScanMode::Robust) ? 5 : 3);

    for (size_t vi = 0; vi < max_refine_vers && vi < cand_versions.size(); ++vi) {
        int ver = cand_versions[vi];
        Homography H{};
        if (!estimate_initial_homography(gray, w, h, triplet, ver, H, /*fast_only=*/false)) continue;

        Point2f c_tl = H.apply(0, 0);
        Point2f c_tr = H.apply(qr_dimension(ver), 0);
        Point2f c_bl = H.apply(0, qr_dimension(ver));
        float area2 = std::fabs((c_tr.x - c_tl.x) * (c_bl.y - c_tl.y) -
                                (c_tr.y - c_tl.y) * (c_bl.x - c_tl.x));
        if (area2 < 100.0f) continue;

        float corr = refine_homography_photometric(gray, w, h, ver, triplet.inverted, H, lm_iters, false);
        if (corr < 0.14f) {
            if (vi == 0 && corr < 0.08f && ver < 10 && !has_virtual_finder && options.mode < ScanMode::Robust) {
                return false;  // Bogus texture triplet: all 3 finders failed even basic photometric correlation!
            }
            continue;
        }

        sample_padded_module_grid(gray, w, h, H, ver, false, padded_raw, nullptr, false);
        auto refined_grid = extract_fast_soft_grid(padded_raw, ver, triplet.inverted);

        if (ver >= 7 && (refined_grid.func_accuracy > 0.58f || corr > 0.35f)) {
            int v_dec = decode_version_soft(refined_grid, ver);
            if (v_dec >= 7 && v_dec <= 40 &&
                std::find(cand_versions.begin(), cand_versions.end(), v_dec) == cand_versions.end()) {
                cand_versions.push_back(v_dec);
            }
        }

        if (trace_out && refined_grid.func_snr > trace_out->best_quality) {
            trace_out->has_refined_grid = true;
            trace_out->best_version = ver;
            trace_out->best_H = H;
            trace_out->best_grid = refined_grid;
            trace_out->best_quality = refined_grid.func_snr;
        }

        if (refined_grid.func_accuracy >= 0.52f || corr >= 0.35f) {
            if (decode_from_soft_grid_impl(refined_grid, ver, H, triplet.est_module_size,
                                           allow_soft_rs, false, "photometric_refined", nullptr,
                                           out_result, block_cache)) {
                if (trace_out) trace_out->decoded = true;
                return true;
            }
        }

        float rank = corr + 0.55f * refined_grid.func_accuracy;
        if (rank > best_rank) {
            best_rank = rank;
            best_corr = corr;
            best_ver = ver;
            best_H = H;
            best_grid = std::move(refined_grid);
            best_padded = padded_raw;
        }
        // If the primary estimated version already aligns >90% of functional modules with corr>=0.85,
        // the version is unambiguously confirmed — skip testing ver-1 / ver+1 (~2 ms saved!).
        if (vi == 0 && best_corr >= 0.85f && best_grid.func_accuracy >= 0.90f) {
            break;
        }
    }

    if (options.mode == ScanMode::Fast || best_ver < 1) return false;

    // Prune weak/bogus texture & blob triplets BEFORE curved warp & O(d^2) deconvolution!
    if (best_corr < 0.34f && best_grid.func_accuracy < 0.62f) return false;
    if (best_grid.func_accuracy < 0.48f && best_corr < 0.70f) return false;
    if (best_ver >= 10 && (best_grid.func_accuracy < 0.62f || best_corr < 0.46f)) return false;

    const bool is_robust = (options.mode >= ScanMode::Robust);
    const bool mid_chase = is_robust && allow_chase;

    // Microscopic fast-jump: on sub-1.38px QRs (or 2x/3x upsampled tiny ROIs where mod <= 3.85px & ver<=6),
    // try 3x3 MMSE (0.06ms) then jump straight to 2x-oversampled Gaussian MAP BEFORE running curved/5x5 passes!
    bool ran_gauss_map_early = false;
    if (allow_deconv && best_ver <= 6 && best_corr >= 0.76f &&
        (triplet.est_module_size <= 1.38f ||
         (triplet.est_module_size <= 3.85f && best_grid.func_accuracy >= 0.78f))) {
        auto eq3_fast = equalize_ridge_mmse(best_padded, best_ver, 3, 0.06);
        if (eq3_fast.func_accuracy >= 0.62f) {
            if (decode_from_soft_grid_impl(eq3_fast, best_ver, best_H, triplet.est_module_size,
                                           allow_soft_rs, mid_chase, "mmse_deconv_3x3", nullptr,
                                           out_result, block_cache)) {
                if (trace_out) trace_out->decoded = true;
                return true;
            }
        }
        ran_gauss_map_early = true;
        auto map_g = deconvolve_oversampled_gaussian_map(gray, w, h, best_H, best_ver, triplet.inverted);
        if (map_g.func_accuracy >= 0.80f) {
            if (decode_from_soft_grid_impl(map_g, best_ver, best_H, triplet.est_module_size,
                                           allow_soft_rs, allow_chase, "binary_map_gauss2x", nullptr,
                                           out_result, block_cache)) {
                if (trace_out) trace_out->decoded = true;
                return true;
            }
        }
    }

    // =========================================================================
    // Stage 3: Curved / Non-Planar Surface Unwarping (ONLY on best_ver!)
    // - V7-V40: alignment-grid bilinear residual displacement field
    // - V1-V6: quadratic cylindrical/spherical surface bow warp
    // =========================================================================
    if (best_corr >= 0.42f && best_grid.func_accuracy >= 0.56f) {
        Homography H_curv = best_H;
        ResidualField rf{};
        if (fit_curved_residual_field(gray, w, h, best_ver, triplet.inverted, H_curv, rf)) {
            sample_padded_module_grid(gray, w, h, H_curv, best_ver, false, padded_raw, &rf, false);
            auto curv_grid = extract_fast_soft_grid(padded_raw, best_ver, triplet.inverted);
            if (curv_grid.func_accuracy >= 0.55f) {
                if (decode_from_soft_grid_impl(curv_grid, best_ver, H_curv, triplet.est_module_size,
                                               allow_soft_rs, mid_chase,
                                               "curved_unwarp", &rf, out_result, block_cache)) {
                    if (trace_out) trace_out->decoded = true;
                    return true;
                }
            }
            if (allow_deconv) {
                auto eq_c = equalize_ridge_mmse(padded_raw, best_ver, 3, 0.08);
                if (eq_c.func_accuracy >= 0.62f) {
                    if (decode_from_soft_grid_impl(eq_c, best_ver, H_curv, triplet.est_module_size,
                                                   allow_soft_rs, mid_chase,
                                                   "curved_mmse_3x3", &rf, out_result, block_cache)) {
                        if (trace_out) trace_out->decoded = true;
                        return true;
                    }
                }
            }
        }
    }

    if (!allow_deconv) return false;

    // =========================================================================
    // Stage 4: 2D Physical Optical Deconvolution (ONLY on single best_ver!)
    // =========================================================================
    const int ver = best_ver;
    const Homography& H = best_H;
    const float corr = best_corr;
    padded_raw = std::move(best_padded);

    // 4a. Ridge-MMSE 3x3 2D Blur/ISI Equalizer
    const double lam3_list[2] = {ran_gauss_map_early ? 0.0 : 0.06, is_robust ? 0.22 : 0.0};
    for (double lam : lam3_list) {
        if (lam <= 0.0) continue;
        auto eq3 = equalize_ridge_mmse(padded_raw, ver, 3, lam);
        if (trace_out && eq3.func_snr > trace_out->best_quality) {
            trace_out->has_refined_grid = true;
            trace_out->best_version = ver;
            trace_out->best_H = H;
            trace_out->best_grid = eq3;
            trace_out->best_quality = eq3.func_snr;
        }
        if (eq3.func_accuracy >= 0.62f) {
            if (decode_from_soft_grid_impl(eq3, ver, H, triplet.est_module_size,
                                           allow_soft_rs, mid_chase,
                                           "mmse_deconv_3x3", nullptr, out_result, block_cache)) {
                if (trace_out) trace_out->decoded = true;
                return true;
            }
        }
    }

    // 4b. Local illumination normalization + 3x3 Ridge-MMSE
    sample_padded_module_grid(gray, w, h, H, ver, true, padded_norm, nullptr, false);
    const double lam3n_list[2] = {0.08, is_robust ? 0.24 : 0.0};
    for (double lam : lam3n_list) {
        if (lam <= 0.0) continue;
        auto eq3_norm = equalize_ridge_mmse(padded_norm, ver, 3, lam);
        if (trace_out && eq3_norm.func_snr > trace_out->best_quality) {
            trace_out->has_refined_grid = true;
            trace_out->best_version = ver;
            trace_out->best_H = H;
            trace_out->best_grid = eq3_norm;
            trace_out->best_quality = eq3_norm.func_snr;
        }
        if (eq3_norm.func_accuracy >= 0.62f) {
            if (decode_from_soft_grid_impl(eq3_norm, ver, H, triplet.est_module_size,
                                           allow_soft_rs, mid_chase,
                                           "mmse_illum_3x3", nullptr, out_result, block_cache)) {
                if (trace_out) trace_out->decoded = true;
                return true;
            }
        }
    }

    // 4c. Oversampled 0.5-module 5x5 Ridge-MMSE Equalizer
    if (corr >= 0.38f && ver <= 12) {
        auto eq_half = equalize_ridge_mmse_halfmod(gray, w, h, H, ver, false, 0.08);
        if (trace_out && eq_half.func_snr > trace_out->best_quality) {
            trace_out->has_refined_grid = true;
            trace_out->best_version = ver;
            trace_out->best_H = H;
            trace_out->best_grid = eq_half;
            trace_out->best_quality = eq_half.func_snr;
        }
        if (eq_half.func_accuracy >= 0.60f) {
            if (decode_from_soft_grid_impl(eq_half, ver, H, triplet.est_module_size,
                                           allow_soft_rs, mid_chase,
                                           "mmse_halfmod_5x5", nullptr, out_result, block_cache)) {
                if (trace_out) trace_out->decoded = true;
                return true;
            }
        }
    }

    // 4d. Wide 5x5 Full-Module Ridge-MMSE Equalizer
    if (corr >= 0.46f && ver <= 12) {
        const double lam5_list[2] = {0.04, is_robust ? 0.25 : 0.0};
        for (double lam : lam5_list) {
            if (lam <= 0.0) continue;
            auto eq5 = equalize_ridge_mmse(padded_raw, ver, 5, lam);
            if (eq5.func_accuracy >= 0.62f) {
                if (decode_from_soft_grid_impl(eq5, ver, H, triplet.est_module_size,
                                               allow_soft_rs, mid_chase,
                                               "mmse_deconv_5x5", nullptr, out_result, block_cache)) {
                    if (trace_out) trace_out->decoded = true;
                    return true;
                }
            }
        }
        if (is_robust) {
            auto eq5n = equalize_ridge_mmse(padded_norm, ver, 5, 0.12);
            if (eq5n.func_accuracy >= 0.62f) {
                if (decode_from_soft_grid_impl(eq5n, ver, H, triplet.est_module_size,
                                               allow_soft_rs, allow_chase, "mmse_illum_5x5", nullptr,
                                               out_result, block_cache)) {
                    if (trace_out) trace_out->decoded = true;
                    return true;
                }
            }
        }
    }

    // 4e. 5x5 Anisotropic Binary MAP (FISTA + ICM) -> crushes up to 3.5-mod motion blur & sub-2.2px tiny!
    // Skip on sharp curved/occluded codes (func_accuracy >= 0.92 with large modules) where motion blur isn't present.
    if (corr >= 0.68f && ver <= 7 &&
        (best_grid.func_accuracy < 0.92f || triplet.est_module_size <= 2.3f || is_robust)) {
        auto map5 = deconvolve_binary_map_5x5(padded_raw, ver, triplet.inverted);
        if (map5.func_accuracy >= 0.80f) {
            if (decode_from_soft_grid_impl(map5, ver, H, triplet.est_module_size,
                                           allow_soft_rs, allow_chase, "binary_map_5x5", nullptr,
                                           out_result, block_cache)) {
                if (trace_out) trace_out->decoded = true;
                return true;
            }
        }
    }

    // 4f. 2x-Oversampled erf-Gaussian Binary MAP -> crushes extreme Gaussian defocus sigma=0.85-1.15m & 1.0px tiny!
    if (!ran_gauss_map_early && corr >= 0.74f && ver <= 6) {
        Homography H_g = H;
        if (corr >= 0.95f && best_grid.func_accuracy < 0.65f) {
            Homography H_aff{};
            if (estimate_affine_homography(triplet, ver, H_aff)) {
                float c_aff = refine_homography_photometric(gray, w, h, ver, triplet.inverted, H_aff, 10, false);
                if (c_aff > corr) H_g = H_aff;
            }
        }
        auto map_g = deconvolve_oversampled_gaussian_map(gray, w, h, H_g, ver, triplet.inverted);
        if (map_g.func_accuracy >= 0.80f) {
            if (decode_from_soft_grid_impl(map_g, ver, H_g, triplet.est_module_size,
                                           allow_soft_rs, allow_chase, "binary_map_gauss2x", nullptr,
                                           out_result, block_cache)) {
                if (trace_out) trace_out->decoded = true;
                return true;
            }
        }
    }

    // 4g. Robust/Extreme illumination-normalized half-module 5x5 equalizer
    if (is_robust && corr >= 0.42f && ver <= 12) {
        auto eq_hn = equalize_ridge_mmse_halfmod(gray, w, h, H, ver, true, 0.25);
        if (eq_hn.func_accuracy >= 0.58f) {
            if (decode_from_soft_grid_impl(eq_hn, ver, H, triplet.est_module_size,
                                           allow_soft_rs, allow_chase, "mmse_halfmod_illum_5x5", nullptr,
                                           out_result, block_cache)) {
                if (trace_out) trace_out->decoded = true;
                return true;
            }
        }
    }

    return false;
}

}  // namespace neonqr::detail
