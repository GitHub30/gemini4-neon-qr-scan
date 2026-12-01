#include <qrencode.h>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include "bitstream_decoder.hpp"
#include "equalizer.hpp"
#include "neonqr/neonqr.hpp"
#include "qr_decoder.hpp"
#include "qr_tables.hpp"
#include "rs_decoder.hpp"

using namespace neonqr;
using namespace neonqr::detail;

namespace {

// Encode RS parity bytes for testing rs_decoder directly (matches ISO/IEC 18004 generator poly).
std::vector<uint8_t> rs_encode(const std::vector<uint8_t>& data, int n_ec) {
    // g(x) = prod_{j=0..n_ec-1} (x - alpha^j)
    std::vector<uint8_t> gen(static_cast<size_t>(n_ec) + 1, 0);
    gen[0] = 1;
    for (int j = 0; j < n_ec; ++j) {
        uint8_t root = GF.exp[j];
        for (int i = j + 1; i >= 1; --i) {
            gen[static_cast<size_t>(i)] ^= GF.mul(gen[static_cast<size_t>(i - 1)], root);
        }
    }
    std::vector<uint8_t> cw(data.size() + static_cast<size_t>(n_ec), 0);
    std::memcpy(cw.data(), data.data(), data.size());
    std::vector<uint8_t> rem = cw;
    for (size_t i = 0; i < data.size(); ++i) {
        uint8_t factor = rem[i];
        if (factor == 0) continue;
        for (int j = 0; j <= n_ec; ++j) {
            rem[i + static_cast<size_t>(j)] ^= GF.mul(gen[static_cast<size_t>(j)], factor);
        }
    }
    for (int j = 0; j < n_ec; ++j) {
        cw[data.size() + static_cast<size_t>(j)] = rem[data.size() + static_cast<size_t>(j)];
    }
    return cw;
}

void test_rs_decoder() {
    std::mt19937 rng(42);
    for (int n_ec : {7, 10, 16, 22, 30}) {
        const int data_len = 32;
        const int n = data_len + n_ec;
        std::vector<uint8_t> data(static_cast<size_t>(data_len));
        for (auto& b : data) b = static_cast<uint8_t>(rng() & 0xFF);
        auto orig = rs_encode(data, n_ec);

        // 1. Zero errors
        auto cw = orig;
        auto r0 = rs_decode_with_erasures(cw.data(), n, n_ec, nullptr, 0);
        assert(r0.ok && r0.errors == 0 && r0.erasures == 0 && cw == orig);

        // 2. Max hard errors: t = n_ec / 2
        int t = n_ec / 2;
        cw = orig;
        for (int k = 0; k < t; ++k) {
            cw[static_cast<size_t>(k * 2 + 1)] ^= static_cast<uint8_t>((rng() % 254) + 1);
        }
        auto rt = rs_decode_with_erasures(cw.data(), n, n_ec, nullptr, 0);
        assert(rt.ok && rt.errors == t && cw == orig);

        // 3. Max pure erasures: s = n_ec (TWICE hard capacity!)
        cw = orig;
        std::vector<int> er_pos;
        for (int k = 0; k < n_ec; ++k) {
            int pos = (k * 3) % n;
            while (std::find(er_pos.begin(), er_pos.end(), pos) != er_pos.end()) pos = (pos + 1) % n;
            er_pos.push_back(pos);
            cw[static_cast<size_t>(pos)] ^= static_cast<uint8_t>((rng() % 254) + 1);
        }
        auto rs_er = rs_decode_with_erasures(cw.data(), n, n_ec, er_pos.data(), n_ec);
        assert(rs_er.ok && rs_er.errors == 0 && rs_er.erasures == n_ec && cw == orig);

        // 4. Mixed errors + erasures: 2*e + s = n_ec
        int e = n_ec / 4;
        int s = n_ec - 2 * e;
        cw = orig;
        er_pos.clear();
        for (int k = 0; k < s; ++k) {
            er_pos.push_back(k);
            cw[static_cast<size_t>(k)] ^= 0xA5;
        }
        for (int k = 0; k < e; ++k) {
            cw[static_cast<size_t>(s + 2 + k)] ^= 0x5A;
        }
        auto rm = rs_decode_with_erasures(cw.data(), n, n_ec, er_pos.data(), s);
        assert(rm.ok && rm.errors == e && rm.erasures == s && cw == orig);

        // 5. GMD Soft-Decision Decoding beyond hard-decision limit!
        // Corrupt (t + 2) bytes where soft LLR marks the corrupted bytes as low-confidence!
        if (t + 2 <= n_ec - 1) {
            cw = orig;
            std::vector<float> llr(static_cast<size_t>(n) * 8);
            for (int i = 0; i < n; ++i) {
                for (int b = 0; b < 8; ++b) {
                    bool bit = ((orig[static_cast<size_t>(i)] >> (7 - b)) & 1) != 0;
                    llr[static_cast<size_t>(i * 8 + b)] = bit ? 2.5f : -2.5f;
                }
            }
            for (int k = 0; k < t + 2; ++k) {
                int idx = k * 2;
                cw[static_cast<size_t>(idx)] ^= 0x01;  // flip LSB
                // Make LSB low confidence in soft LLR
                llr[static_cast<size_t>(idx * 8 + 7)] = ((cw[static_cast<size_t>(idx)] & 1) ? 0.08f : -0.08f);
            }
            // Hard decode MUST fail on t + 2 errors:
            auto cw_hard = cw;
            auto rh = rs_decode_with_erasures(cw_hard.data(), n, n_ec, nullptr, 0);
            assert(!rh.ok);
            // Soft GMD+Chase decode MUST recover exact original codeword!
            auto rsoft = rs_decode_soft(cw.data(), llr.data(), n, n_ec, true);
            assert(rsoft.ok && cw == orig);
        }
    }
    std::cout << "[PASS] Reed-Solomon GF(256) hard, erasure, mixed, and GMD+Chase soft-decision tests\n";
}

// Verify ALL 40 versions x 4 EC levels (160 specs) directly against libqrencode!
void test_all_160_qr_versions() {
    const QRecLevel qec[4] = {QR_ECLEVEL_L, QR_ECLEVEL_M, QR_ECLEVEL_Q, QR_ECLEVEL_H};
    const EcLevel expected_ec[4] = {EcLevel::L, EcLevel::M, EcLevel::Q, EcLevel::H};

    int passed = 0;
    for (int v = 1; v <= 40; ++v) {
        for (int eci = 0; eci < 4; ++eci) {
            // V1-H fits up to 7 bytes and V2-H fits up to 14 bytes in 8-bit byte mode
            std::string payload = (v <= 2)
                                      ? ("V" + std::to_string(v) + "E" + std::to_string(eci) + "OK!")
                                      : ("NEONQR_V" + std::to_string(v) + "_EC" + std::to_string(eci) + "_TEST12345");
            QRcode* qr = QRcode_encodeString(payload.c_str(), v, qec[eci], QR_MODE_8, 1);
            if (!qr || qr->version != v || qr->width != qr_dimension(v)) {
                std::cerr << "libqrencode encode mismatch V" << v << " EC=" << eci << "\n";
                std::exit(1);
            }
            const int d = qr->width;

            EqualizedGrid eg{};
            eg.dim = d;
            eg.func_accuracy = 1.0f;
            eg.func_snr = 10.0f;
            eg.soft_scores.resize(static_cast<size_t>(d) * d);
            for (int r = 0; r < d; ++r) {
                for (int c = 0; c < d; ++c) {
                    bool dark = (qr->data[r * d + c] & 1) != 0;
                    eg.soft_scores[static_cast<size_t>(r) * d + c] = dark ? 2.0f : -2.0f;
                }
            }

            Homography H{};
            QrResult res{};
            bool ok = decode_from_soft_grid(eg, v, H, 4.0f, false, false, "unit", res);
            if (!ok || res.text != payload || res.version != v || res.ec_level != expected_ec[eci]) {
                std::cerr << "FAILED V" << v << " EC=" << eci << " ok=" << ok
                          << " got='" << res.text << "' expected='" << payload << "'\n";
                QRcode_free(qr);
                std::exit(1);
            }
            QRcode_free(qr);
            ++passed;
        }
    }
    std::cout << "[PASS] All " << passed << "/160 ISO/IEC 18004 QR configurations (V1..V40 x L/M/Q/H) verified against libqrencode!\n";
}

}  // namespace

int main() {
    std::cout << "libneonqr SIMD backend: " << simd_backend_name() << "\n";
    test_rs_decoder();
    test_all_160_qr_versions();
    return 0;
}
