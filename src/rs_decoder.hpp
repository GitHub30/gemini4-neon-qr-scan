#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <vector>

namespace neonqr::detail {

// GF(2^8) arithmetic for ISO/IEC 18004 QR Code (primitive poly 0x11D, generator alpha = 2).
struct Gf256 {
    uint8_t exp[512];
    uint8_t log[256];

    constexpr Gf256() : exp{}, log{} {
        int x = 1;
        for (int i = 0; i < 255; ++i) {
            exp[i] = static_cast<uint8_t>(x);
            exp[i + 255] = static_cast<uint8_t>(x);
            log[x] = static_cast<uint8_t>(i);
            x <<= 1;
            if (x & 0x100) x ^= 0x11D;
        }
        exp[510] = exp[0];
        exp[511] = exp[1];
        log[0] = 0;
    }

    inline uint8_t mul(uint8_t a, uint8_t b) const noexcept {
        if (a == 0 || b == 0) return 0;
        return exp[static_cast<int>(log[a]) + static_cast<int>(log[b])];
    }

    inline uint8_t div(uint8_t a, uint8_t b) const noexcept {
        if (a == 0) return 0;
        return exp[static_cast<int>(log[a]) + 255 - static_cast<int>(log[b])];
    }

    inline uint8_t inv(uint8_t a) const noexcept {
        return exp[255 - static_cast<int>(log[a])];
    }
};

inline constexpr Gf256 GF{};

struct RsDecodeResult {
    bool ok = false;
    int errors = 0;
    int erasures = 0;
    float soft_cost = 0.0f;  // Sum of |llr| for flipped bits (lower = higher confidence)
};

// Exact Reed-Solomon decoder with erasures (2*e + s <= n_ec) over GF(2^8), fcr = 0.
// cw has length n <= 255; cw[0] is coefficient of x^(n-1), cw[n-1] is coefficient of x^0.
// erasures contains byte indices in [0, n-1] (must be distinct, count <= n_ec).
inline RsDecodeResult rs_decode_with_erasures(uint8_t* cw, int n, int n_ec,
                                              const int* erasures, int num_erasures) noexcept {
    RsDecodeResult res{};
    if (n <= 0 || n > 255 || n_ec <= 0 || n_ec >= n || num_erasures < 0 || num_erasures > n_ec) {
        return res;
    }

    // 1. Compute syndromes S[0..n_ec-1]
    uint8_t S[72]{};
    bool any_nonzero = false;
    for (int j = 0; j < n_ec; ++j) {
        const uint8_t a = GF.exp[j];
        uint8_t s = 0;
        for (int i = 0; i < n; ++i) {
            s = GF.mul(s, a) ^ cw[i];
        }
        S[j] = s;
        if (s != 0) any_nonzero = true;
    }

    if (!any_nonzero) {
        res.ok = true;
        return res;
    }

    // 2. Build erasure locator polynomial Gamma(x) = prod_{k} (1 + X_k * x)
    uint8_t gamma[72]{};
    gamma[0] = 1;
    int deg_gamma = num_erasures;
    uint8_t erasure_loc[72]{};
    bool is_erased[256]{};
    for (int k = 0; k < num_erasures; ++k) {
        int idx = erasures[k];
        if (idx < 0 || idx >= n || is_erased[idx]) return res;
        is_erased[idx] = true;
        int exp_pos = n - 1 - idx;
        uint8_t Xk = GF.exp[exp_pos];
        erasure_loc[k] = Xk;
        for (int i = k + 1; i >= 1; --i) {
            gamma[i] ^= GF.mul(gamma[i - 1], Xk);
        }
    }

    // 3. Forney modified syndromes T(x) = Gamma(x) * S(x) mod x^n_ec
    uint8_t T[72]{};
    for (int j = 0; j < n_ec; ++j) {
        uint8_t acc = 0;
        int lim = (j < deg_gamma) ? j : deg_gamma;
        for (int m = 0; m <= lim; ++m) {
            acc ^= GF.mul(gamma[m], S[j - m]);
        }
        T[j] = acc;
    }

    // 4. Berlekamp-Massey on U[k] = T[k + num_erasures], k = 0 .. M-1
    const int M = n_ec - num_erasures;
    uint8_t C[72]{};
    uint8_t B[72]{};
    uint8_t tmp[72]{};
    C[0] = 1;
    B[0] = 1;
    int L = 0;
    int m_shift = 1;
    uint8_t b_prev = 1;

    for (int k = 0; k < M; ++k) {
        uint8_t d = T[k + num_erasures];
        for (int i = 1; i <= L; ++i) {
            d ^= GF.mul(C[i], T[k + num_erasures - i]);
        }
        if (d == 0) {
            ++m_shift;
        } else {
            std::memcpy(tmp, C, static_cast<size_t>(M + 1));
            uint8_t coef = GF.div(d, b_prev);
            for (int i = 0; i + m_shift <= M; ++i) {
                if (B[i] != 0) {
                    C[i + m_shift] ^= GF.mul(coef, B[i]);
                }
            }
            if (2 * L <= k) {
                L = k + 1 - L;
                std::memcpy(B, tmp, static_cast<size_t>(M + 1));
                b_prev = d;
                m_shift = 1;
            } else {
                ++m_shift;
            }
        }
    }

    if (2 * L + num_erasures > n_ec) {
        return res;
    }

    // 5. Chien search for roots of error locator C(x) (degree L)
    int err_indices[72]{};
    uint8_t err_loc[72]{};
    int found_errors = 0;
    if (L > 0) {
        for (int i = 0; i < n; ++i) {
            int exp_pos = n - 1 - i;
            uint8_t x_inv = GF.exp[255 - exp_pos];  // X_i^{-1}
            uint8_t eval = C[0];
            uint8_t xp = x_inv;
            for (int j = 1; j <= L; ++j) {
                eval ^= GF.mul(C[j], xp);
                xp = GF.mul(xp, x_inv);
            }
            if (eval == 0) {
                if (is_erased[i]) {
                    // Collision with an already-marked erasure indicates decoding failure.
                    return res;
                }
                if (found_errors >= L) return res;
                err_indices[found_errors] = i;
                err_loc[found_errors] = GF.exp[exp_pos];
                ++found_errors;
            }
        }
        if (found_errors != L) {
            return res;
        }
    }

    // 6. Combined errata locator Psi(x) = C(x) * Gamma(x), degree V = L + num_erasures
    const int V = L + num_erasures;
    uint8_t psi[72]{};
    for (int i = 0; i <= L; ++i) {
        if (C[i] == 0) continue;
        for (int j = 0; j <= deg_gamma; ++j) {
            psi[i + j] ^= GF.mul(C[i], gamma[j]);
        }
    }

    // 7. Errata evaluator Omega(x) = S(x) * Psi(x) mod x^n_ec
    uint8_t omega[72]{};
    for (int i = 0; i < n_ec; ++i) {
        uint8_t acc = 0;
        int lim = (i < V) ? i : V;
        for (int j = 0; j <= lim; ++j) {
            acc ^= GF.mul(psi[j], S[i - j]);
        }
        omega[i] = acc;
    }

    // 8. Forney algorithm to compute error & erasure magnitudes
    // Apply to a temporary copy so cw is untouched on failure.
    uint8_t cand[256];
    std::memcpy(cand, cw, static_cast<size_t>(n));

    auto apply_forney = [&](int idx, uint8_t Xk) -> bool {
        uint8_t x_inv = GF.inv(Xk);
        // Evaluate Omega(x_inv)
        uint8_t num = 0;
        uint8_t xp = 1;
        for (int j = 0; j < n_ec; ++j) {
            num ^= GF.mul(omega[j], xp);
            xp = GF.mul(xp, x_inv);
        }
        // Evaluate formal derivative Psi'(x_inv) = sum_{odd j} psi[j] * x_inv^(j-1)
        uint8_t den = 0;
        uint8_t x2 = GF.mul(x_inv, x_inv);
        xp = 1;
        for (int j = 1; j <= V; j += 2) {
            den ^= GF.mul(psi[j], xp);
            xp = GF.mul(xp, x2);
        }
        if (den == 0) return false;
        uint8_t mag = GF.mul(Xk, GF.div(num, den));
        cand[idx] ^= mag;
        return true;
    };

    for (int k = 0; k < num_erasures; ++k) {
        if (!apply_forney(erasures[k], erasure_loc[k])) return res;
    }
    for (int k = 0; k < found_errors; ++k) {
        if (!apply_forney(err_indices[k], err_loc[k])) return res;
    }

    // 9. Strict syndrome re-verification (all syndromes must be strictly 0)
    for (int j = 0; j < n_ec; ++j) {
        const uint8_t a = GF.exp[j];
        uint8_t s = 0;
        for (int i = 0; i < n; ++i) {
            s = GF.mul(s, a) ^ cand[i];
        }
        if (s != 0) return res;
    }

    std::memcpy(cw, cand, static_cast<size_t>(n));
    res.ok = true;
    res.errors = found_errors;
    res.erasures = num_erasures;
    return res;
}

// Compute soft bit-flip distance between hard decisions (from bit_llr) and candidate codeword.
// bit_llr[8*i + b] > 0 means dark/1, < 0 means light/0 (MSB first: b=0 is bit 7).
inline float compute_soft_flip_cost(const uint8_t* cand, const float* bit_llr, int n) noexcept {
    float cost = 0.0f;
    for (int i = 0; i < n; ++i) {
        uint8_t byte = cand[i];
        const float* llr = bit_llr + i * 8;
        for (int b = 0; b < 8; ++b) {
            bool bit = ((byte >> (7 - b)) & 1U) != 0;
            bool hard = (llr[b] >= 0.0f);
            if (bit != hard) {
                cost += std::fabs(llr[b]);
            }
        }
    }
    return cost;
}

// Soft-Decision Reed-Solomon Decoder:
//   1. Fast hard-decision BM (s = 0).
//   2. Forney Generalized Minimum Distance (GMD) erasure schedule sorted by codeword reliability.
//   3. Chase-II bit-flipping on least reliable bits (combined with GMD erasures).
// Selects the minimum soft-flip-cost valid codeword.
// Optional extra_validator(cand) can validate block-0 header/mode bits if desired.
inline RsDecodeResult rs_decode_soft(
    uint8_t* cw, const float* bit_llr, int n, int n_ec,
    bool enable_chase = true,
    const std::function<bool(const uint8_t*)>& validator = nullptr) {
    // Tier 0: Fast hard-decision decode
    uint8_t work[256];
    std::memcpy(work, cw, static_cast<size_t>(n));
    auto hard_res = rs_decode_with_erasures(work, n, n_ec, nullptr, 0);
    if (hard_res.ok) {
        if (!validator || validator(work)) {
            hard_res.soft_cost = bit_llr ? compute_soft_flip_cost(work, bit_llr, n) : 0.0f;
            std::memcpy(cw, work, static_cast<size_t>(n));
            return hard_res;
        }
    }

    if (bit_llr == nullptr) {
        return {};
    }

    // Compute per-codeword reliability: minimum |llr| of its 8 bits, plus second-weakest tie-break
    struct ByteRel {
        int idx;
        float rel;
    };
    ByteRel rels[256];
    for (int i = 0; i < n; ++i) {
        float min1 = std::numeric_limits<float>::max();
        float min2 = std::numeric_limits<float>::max();
        const float* llr = bit_llr + i * 8;
        for (int b = 0; b < 8; ++b) {
            float a = std::fabs(llr[b]);
            if (a < min1) {
                min2 = min1;
                min1 = a;
            } else if (a < min2) {
                min2 = a;
            }
        }
        rels[i] = {i, min1 + 0.15f * min2};
    }
    std::sort(rels, rels + n, [](const ByteRel& a, const ByteRel& b) { return a.rel < b.rel; });

    int erasure_list[72];
    for (int k = 0; k < n_ec && k < n; ++k) {
        erasure_list[k] = rels[k].idx;
    }

    uint8_t best_cw[256]{};
    RsDecodeResult best{};
    best.soft_cost = std::numeric_limits<float>::max();

    // Estimate average bit reliability scale to reject absurdly high-cost false decodes
    float mean_abs_llr = 0.0f;
    for (int i = 0; i < n * 8; ++i) mean_abs_llr += std::fabs(bit_llr[i]);
    mean_abs_llr = std::max(mean_abs_llr / static_cast<float>(n * 8), 1e-4f);

    auto evaluate_candidate = [&](const uint8_t* cand, const RsDecodeResult& r) {
        if (!r.ok) return;
        if (validator && !validator(cand)) return;
        float cost = compute_soft_flip_cost(cand, bit_llr, n);
        // When erasure decoding leaves <= 1 syndrome byte of detection redundancy (2*e + s >= n_ec - 1),
        // require genuinely low soft bit-flip cost to reject Lagrange-interpolated random noise!
        int leftover = n_ec - (2 * r.errors + r.erasures);
        if (leftover <= 1 && r.erasures > 0 &&
            cost > 0.35f * static_cast<float>(n_ec) * mean_abs_llr) {
            return;
        }
        float adj_cost = cost + (leftover == 0 ? 0.35f * mean_abs_llr : 0.0f);
        if (!best.ok || adj_cost < best.soft_cost) {
            best = r;
            best.soft_cost = adj_cost;
            std::memcpy(best_cw, cand, static_cast<size_t>(n));
        }
    };

    // Tier 1: Forney GMD erasure schedule
    // Try even/odd erasure counts from 1 up to n_ec (limit max erasures to n_ec - 1 when n_ec >= 10
    // unless nothing else works, to prevent random misdecodes).
    int max_safe_erasures = (n_ec >= 8) ? (n_ec - 1) : n_ec;
    for (int s = 1; s <= max_safe_erasures; ++s) {
        // Notice: changing s from odd to even with same (n_ec - s)/2 only adds erasure capacity
        // when (n_ec - s) has the right parity; trying all s up to n_ec is tiny (~20 iterations, < 0.1 ms).
        if (s > 4 && ((n_ec - s) & 1) == 1 && s < max_safe_erasures) continue;
        std::memcpy(work, cw, static_cast<size_t>(n));
        auto r = rs_decode_with_erasures(work, n, n_ec, erasure_list, s);
        evaluate_candidate(work, r);
        // Early exit if we found a very clean solution with >= 2 syndrome bytes of safety margin
        if (best.ok && (n_ec - (2 * best.errors + best.erasures)) >= 2 &&
            best.soft_cost < 3.0f * mean_abs_llr) {
            break;
        }
    }

    // Tier 2: Chase-II bit-flipping on least reliable individual bits (fixes extra errors beyond t!)
    if (enable_chase && (!best.ok || best.soft_cost > 4.0f * mean_abs_llr)) {
        struct BitRel {
            int bit_pos;
            float abs_llr;
        };
        std::array<BitRel, 6> weakest{};
        int p_count = std::min(5, n * 8);
        for (int k = 0; k < p_count; ++k) {
            weakest[k] = {-1, std::numeric_limits<float>::max()};
        }
        for (int i = 0; i < n * 8; ++i) {
            float a = std::fabs(bit_llr[i]);
            if (a < weakest[p_count - 1].abs_llr) {
                int pos = p_count - 1;
                while (pos > 0 && a < weakest[pos - 1].abs_llr) {
                    weakest[pos] = weakest[pos - 1];
                    --pos;
                }
                weakest[pos] = {i, a};
            }
        }

        // Flip combinations of the 4 weakest bits (15 patterns) + optionally 2 erasures on remaining weakest bytes
        const int chase_bits = std::min(4, p_count);
        const int num_patterns = (1 << chase_bits);
        for (int pat = 1; pat < num_patterns; ++pat) {
            std::memcpy(work, cw, static_cast<size_t>(n));
            for (int b = 0; b < chase_bits; ++b) {
                if ((pat >> b) & 1) {
                    int bp = weakest[b].bit_pos;
                    work[bp >> 3] ^= static_cast<uint8_t>(1U << (7 - (bp & 7)));
                }
            }
            auto r0 = rs_decode_with_erasures(work, n, n_ec, nullptr, 0);
            evaluate_candidate(work, r0);
            if (!r0.ok && n_ec >= 6) {
                // Also try with 2 erasures on weakest bytes not containing flipped bits
                int er2[4];
                int ecnt = 0;
                for (int k = 0; k < n && ecnt < 2; ++k) {
                    er2[ecnt++] = rels[k].idx;
                }
                std::memcpy(work, cw, static_cast<size_t>(n));
                for (int b = 0; b < chase_bits; ++b) {
                    if ((pat >> b) & 1) {
                        int bp = weakest[b].bit_pos;
                        work[bp >> 3] ^= static_cast<uint8_t>(1U << (7 - (bp & 7)));
                    }
                }
                auto r2 = rs_decode_with_erasures(work, n, n_ec, er2, ecnt);
                evaluate_candidate(work, r2);
            }
        }
    }

    // Last-resort full-erasure GMD (s = n_ec), only if validator is passed or cost is genuinely low
    if (!best.ok && max_safe_erasures < n_ec) {
        std::memcpy(work, cw, static_cast<size_t>(n));
        auto r = rs_decode_with_erasures(work, n, n_ec, erasure_list, n_ec);
        if (r.ok) {
            float cost = compute_soft_flip_cost(work, bit_llr, n);
            if (cost < 0.35f * static_cast<float>(n_ec) * mean_abs_llr) {
                evaluate_candidate(work, r);
            }
        }
    }

    if (best.ok) {
        std::memcpy(cw, best_cw, static_cast<size_t>(n));
    }
    return best;
}

}  // namespace neonqr::detail
