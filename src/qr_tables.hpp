#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "neonqr/neonqr.hpp"

namespace neonqr::detail {

struct RsBlockSpec {
    uint16_t total_codewords;
    uint8_t ec_per_block;
    uint8_t g1_blocks;
    uint8_t g1_data_cw;
    uint8_t g2_blocks;
    uint8_t g2_data_cw;
};

// Exact ISO/IEC 18004 Table 9: Error correction characteristics for Versions 1..40, EC L/M/Q/H.
// Indexed as RS_SPECS[version - 1][ec_level], where ec_level: 0=L, 1=M, 2=Q, 3=H.
// Note: format info EC bits map as: 01->L(0), 00->M(1), 11->Q(2), 10->H(3).
constexpr RsBlockSpec RS_SPECS[40][4] = {
    // V1 (26)
    {{26, 7, 1, 19, 0, 0}, {26, 10, 1, 16, 0, 0}, {26, 13, 1, 13, 0, 0}, {26, 17, 1, 9, 0, 0}},
    // V2 (44)
    {{44, 10, 1, 34, 0, 0}, {44, 16, 1, 28, 0, 0}, {44, 22, 1, 22, 0, 0}, {44, 28, 1, 16, 0, 0}},
    // V3 (70)
    {{70, 15, 1, 55, 0, 0}, {70, 26, 1, 44, 0, 0}, {70, 18, 2, 17, 0, 0}, {70, 22, 2, 13, 0, 0}},
    // V4 (100)
    {{100, 20, 1, 80, 0, 0}, {100, 18, 2, 32, 0, 0}, {100, 26, 2, 24, 0, 0}, {100, 16, 4, 9, 0, 0}},
    // V5 (134)
    {{134, 26, 1, 108, 0, 0}, {134, 24, 2, 43, 0, 0}, {134, 18, 2, 15, 2, 16}, {134, 22, 2, 11, 2, 12}},
    // V6 (172)
    {{172, 18, 2, 68, 0, 0}, {172, 16, 4, 27, 0, 0}, {172, 24, 4, 19, 0, 0}, {172, 28, 4, 15, 0, 0}},
    // V7 (196)
    {{196, 20, 2, 78, 0, 0}, {196, 18, 4, 31, 0, 0}, {196, 18, 2, 14, 4, 15}, {196, 26, 4, 13, 1, 14}},
    // V8 (242)
    {{242, 24, 2, 97, 0, 0}, {242, 22, 2, 38, 2, 39}, {242, 22, 4, 18, 2, 19}, {242, 26, 4, 14, 2, 15}},
    // V9 (292)
    {{292, 30, 2, 116, 0, 0}, {292, 22, 3, 36, 2, 37}, {292, 20, 4, 16, 4, 17}, {292, 24, 4, 12, 4, 13}},
    // V10 (346)
    {{346, 18, 2, 68, 2, 69}, {346, 26, 4, 43, 1, 44}, {346, 24, 6, 19, 2, 20}, {346, 28, 6, 15, 2, 16}},
    // V11 (404)
    {{404, 20, 4, 81, 0, 0}, {404, 30, 1, 50, 4, 51}, {404, 28, 4, 22, 4, 23}, {404, 24, 3, 12, 8, 13}},
    // V12 (466)
    {{466, 24, 2, 92, 2, 93}, {466, 22, 6, 36, 2, 37}, {466, 26, 4, 20, 6, 21}, {466, 28, 7, 14, 4, 15}},
    // V13 (532)
    {{532, 26, 4, 107, 0, 0}, {532, 22, 8, 37, 1, 38}, {532, 24, 8, 20, 4, 21}, {532, 22, 12, 11, 4, 12}},
    // V14 (581)
    {{581, 30, 3, 115, 1, 116}, {581, 24, 4, 40, 5, 41}, {581, 20, 11, 16, 5, 17}, {581, 24, 11, 12, 5, 13}},
    // V15 (655)
    {{655, 22, 5, 87, 1, 88}, {655, 24, 5, 41, 5, 42}, {655, 30, 5, 24, 7, 25}, {655, 24, 11, 12, 7, 13}},
    // V16 (733)
    {{733, 24, 5, 98, 1, 99}, {733, 28, 7, 45, 3, 46}, {733, 24, 15, 19, 2, 20}, {733, 30, 3, 15, 13, 16}},
    // V17 (815)
    {{815, 28, 1, 107, 5, 108}, {815, 28, 10, 46, 1, 47}, {815, 28, 1, 22, 15, 23}, {815, 28, 2, 14, 17, 15}},
    // V18 (901)
    {{901, 30, 5, 120, 1, 121}, {901, 26, 9, 43, 4, 44}, {901, 28, 17, 22, 1, 23}, {901, 28, 2, 14, 19, 15}},
    // V19 (991)
    {{991, 28, 3, 113, 4, 114}, {991, 26, 3, 44, 11, 45}, {991, 26, 17, 21, 4, 22}, {991, 26, 9, 13, 16, 14}},
    // V20 (1085)
    {{1085, 28, 3, 107, 5, 108}, {1085, 26, 3, 41, 13, 42}, {1085, 30, 15, 24, 5, 25}, {1085, 28, 15, 15, 10, 16}},
    // V21 (1156)
    {{1156, 28, 4, 116, 4, 117}, {1156, 26, 17, 42, 0, 0}, {1156, 28, 17, 22, 6, 23}, {1156, 30, 19, 16, 6, 17}},
    // V22 (1258)
    {{1258, 28, 2, 111, 7, 112}, {1258, 28, 17, 46, 0, 0}, {1258, 30, 7, 24, 16, 25}, {1258, 24, 34, 13, 0, 0}},
    // V23 (1364)
    {{1364, 30, 4, 121, 5, 122}, {1364, 28, 4, 47, 14, 48}, {1364, 30, 11, 24, 14, 25}, {1364, 30, 16, 15, 14, 16}},
    // V24 (1474)
    {{1474, 30, 6, 117, 4, 118}, {1474, 28, 6, 45, 14, 46}, {1474, 30, 11, 24, 16, 25}, {1474, 30, 30, 16, 2, 17}},
    // V25 (1588)
    {{1588, 26, 8, 106, 4, 107}, {1588, 28, 8, 47, 13, 48}, {1588, 30, 7, 24, 22, 25}, {1588, 30, 22, 15, 13, 16}},
    // V26 (1706)
    {{1706, 28, 10, 114, 2, 115}, {1706, 28, 19, 46, 4, 47}, {1706, 28, 28, 22, 6, 23}, {1706, 30, 33, 16, 4, 17}},
    // V27 (1828)
    {{1828, 30, 8, 122, 4, 123}, {1828, 28, 22, 45, 3, 46}, {1828, 30, 8, 23, 26, 24}, {1828, 30, 12, 15, 28, 16}},
    // V28 (1921)
    {{1921, 30, 3, 117, 10, 118}, {1921, 28, 3, 45, 23, 46}, {1921, 30, 4, 24, 31, 25}, {1921, 30, 11, 15, 31, 16}},
    // V29 (2051)
    {{2051, 30, 7, 116, 7, 117}, {2051, 28, 21, 45, 7, 46}, {2051, 30, 1, 23, 37, 24}, {2051, 30, 19, 15, 26, 16}},
    // V30 (2185)
    {{2185, 30, 5, 115, 10, 116}, {2185, 28, 19, 47, 10, 48}, {2185, 30, 15, 24, 25, 25}, {2185, 30, 23, 15, 25, 16}},
    // V31 (2323)
    {{2323, 30, 13, 115, 3, 116}, {2323, 28, 2, 46, 29, 47}, {2323, 30, 42, 24, 1, 25}, {2323, 30, 23, 15, 28, 16}},
    // V32 (2465)
    {{2465, 30, 17, 115, 0, 0}, {2465, 28, 10, 46, 23, 47}, {2465, 30, 10, 24, 35, 25}, {2465, 30, 19, 15, 35, 16}},
    // V33 (2611)
    {{2611, 30, 17, 115, 1, 116}, {2611, 28, 14, 46, 21, 47}, {2611, 30, 29, 24, 19, 25}, {2611, 30, 11, 15, 46, 16}},
    // V34 (2761)
    {{2761, 30, 13, 115, 6, 116}, {2761, 28, 14, 46, 23, 47}, {2761, 30, 44, 24, 7, 25}, {2761, 30, 59, 16, 1, 17}},
    // V35 (2876)
    {{2876, 30, 12, 121, 7, 122}, {2876, 28, 12, 47, 26, 48}, {2876, 30, 39, 24, 14, 25}, {2876, 30, 22, 15, 41, 16}},
    // V36 (3034)
    {{3034, 30, 6, 121, 14, 122}, {3034, 28, 6, 47, 34, 48}, {3034, 30, 46, 24, 10, 25}, {3034, 30, 2, 15, 64, 16}},
    // V37 (3196)
    {{3196, 30, 17, 122, 4, 123}, {3196, 28, 29, 46, 14, 47}, {3196, 30, 49, 24, 10, 25}, {3196, 30, 24, 15, 46, 16}},
    // V38 (3362)
    {{3362, 30, 4, 122, 18, 123}, {3362, 28, 13, 46, 32, 47}, {3362, 30, 48, 24, 14, 25}, {3362, 30, 42, 15, 32, 16}},
    // V39 (3532)
    {{3532, 30, 20, 117, 4, 118}, {3532, 28, 40, 47, 7, 48}, {3532, 30, 43, 24, 22, 25}, {3532, 30, 10, 15, 67, 16}},
    // V40 (3706)
    {{3706, 30, 19, 118, 6, 119}, {3706, 28, 18, 47, 31, 48}, {3706, 30, 34, 24, 34, 25}, {3706, 30, 20, 15, 61, 16}},
};

// Alignment pattern center coordinates for Versions 1..40 (0-terminated, max 7 entries).
constexpr uint8_t ALIGNMENT_CENTERS[40][7] = {
    {0},                              // V1
    {6, 18, 0},                       // V2
    {6, 22, 0},                       // V3
    {6, 26, 0},                       // V4
    {6, 30, 0},                       // V5
    {6, 34, 0},                       // V6
    {6, 22, 38, 0},                   // V7
    {6, 24, 42, 0},                   // V8
    {6, 26, 46, 0},                   // V9
    {6, 28, 50, 0},                   // V10
    {6, 30, 54, 0},                   // V11
    {6, 32, 58, 0},                   // V12
    {6, 34, 62, 0},                   // V13
    {6, 26, 46, 66, 0},               // V14
    {6, 26, 48, 70, 0},               // V15
    {6, 26, 50, 74, 0},               // V16
    {6, 30, 54, 78, 0},               // V17
    {6, 30, 56, 82, 0},               // V18
    {6, 30, 58, 86, 0},               // V19
    {6, 34, 62, 90, 0},               // V20
    {6, 28, 50, 72, 94, 0},           // V21
    {6, 26, 50, 74, 98, 0},           // V22
    {6, 30, 54, 78, 102, 0},          // V23
    {6, 28, 54, 80, 106, 0},          // V24
    {6, 32, 58, 84, 110, 0},          // V25
    {6, 30, 58, 86, 114, 0},          // V26
    {6, 34, 62, 90, 118, 0},          // V27
    {6, 26, 50, 74, 98, 122, 0},      // V28
    {6, 30, 54, 78, 102, 126, 0},     // V29
    {6, 26, 52, 78, 104, 130, 0},     // V30
    {6, 30, 56, 82, 108, 134, 0},     // V31
    {6, 34, 60, 86, 112, 138, 0},     // V32
    {6, 30, 58, 86, 114, 142, 0},     // V33
    {6, 34, 62, 90, 118, 146, 0},     // V34
    {6, 30, 54, 78, 102, 126, 150},   // V35
    {6, 24, 50, 76, 102, 128, 154},   // V36
    {6, 28, 54, 80, 106, 132, 158},   // V37
    {6, 32, 58, 84, 110, 136, 162},   // V38
    {6, 26, 54, 82, 110, 138, 166},   // V39
    {6, 30, 58, 86, 114, 142, 170},   // V40
};

inline int alignment_center_count(int version) noexcept {
    if (version < 2 || version > 40) return 0;
    int c = 0;
    for (int i = 0; i < 7; ++i) {
        if (ALIGNMENT_CENTERS[version - 1][i] != 0) ++c;
    }
    return c;
}

inline int qr_dimension(int version) noexcept {
    return 17 + 4 * version;
}

// Compute exact BCH(15,5) format codeword XORed with 0x5412 for a 5-bit format data value (0..31).
// Bit layout of data5: bits[4:3] = ec_format_bits (01=L, 00=M, 11=Q, 10=H), bits[2:0] = mask (0..7).
constexpr uint16_t compute_format_codeword(uint8_t data5) noexcept {
    uint32_t d = static_cast<uint32_t>(data5) << 10;
    uint32_t r = d;
    const uint32_t poly = 0x537;  // x^10 + x^8 + x^5 + x^4 + x^2 + x + 1
    for (int i = 14; i >= 10; --i) {
        if ((r >> i) & 1U) r ^= (poly << (i - 10));
    }
    return static_cast<uint16_t>((d | r) ^ 0x5412U);
}

constexpr std::array<uint16_t, 32> make_format_table() noexcept {
    std::array<uint16_t, 32> tbl{};
    for (uint8_t i = 0; i < 32; ++i) {
        tbl[i] = compute_format_codeword(i);
    }
    return tbl;
}

inline constexpr std::array<uint16_t, 32> FORMAT_CODEWORDS = make_format_table();

// Compute exact Golay(18,6) version codeword for version 7..40.
constexpr uint32_t compute_version_codeword(int version) noexcept {
    uint32_t d = static_cast<uint32_t>(version) << 12;
    uint32_t r = d;
    const uint32_t poly = 0x1F25;  // x^12 + x^11 + x^10 + x^9 + x^8 + x^5 + x^2 + 1
    for (int i = 17; i >= 12; --i) {
        if ((r >> i) & 1U) r ^= (poly << (i - 12));
    }
    return d | r;
}

inline EcLevel ec_level_from_format_bits(int ec_bits) noexcept {
    // ISO/IEC 18004 Table 12: 01->L, 00->M, 11->Q, 10->H
    switch (ec_bits & 3) {
        case 1: return EcLevel::L;
        case 0: return EcLevel::M;
        case 3: return EcLevel::Q;
        case 2: return EcLevel::H;
    }
    return EcLevel::L;
}

inline bool qr_mask_bit(int mask, int r, int c) noexcept {
    switch (mask & 7) {
        case 0: return ((r + c) & 1) == 0;
        case 1: return (r & 1) == 0;
        case 2: return (c % 3) == 0;
        case 3: return ((r + c) % 3) == 0;
        case 4: return (((r / 2) + (c / 3)) & 1) == 0;
        case 5: return (((r * c) & 1) + ((r * c) % 3)) == 0;
        case 6: return ((((r * c) & 1) + ((r * c) % 3)) & 1) == 0;
        case 7: return ((((r + c) & 1) + ((r * c) % 3)) & 1) == 0;
    }
    return false;
}

// Build a D x D functional-module mask for a given QR version.
// Entry values:
//   0 = data/EC module (unknown polarity)
//   1 = known LIGHT functional module (-1 polarity)
//   2 = known DARK functional module (+1 polarity)
//   3 = format/version info module (excluded from data/EC, unknown polarity until decoded)
inline void build_function_map(int version, std::vector<uint8_t>& fmap) {
    const int d = qr_dimension(version);
    fmap.assign(static_cast<size_t>(d) * d, 0);
    auto set = [&](int r, int c, uint8_t val) {
        if (r >= 0 && r < d && c >= 0 && c < d) {
            fmap[static_cast<size_t>(r) * d + c] = val;
        }
    };

    // Finder patterns (7x7) + 1-module white separators
    auto place_finder = [&](int r0, int c0) {
        for (int dr = -1; dr <= 7; ++dr) {
            for (int dc = -1; dc <= 7; ++dc) {
                int r = r0 + dr;
                int c = c0 + dc;
                if (r < 0 || r >= d || c < 0 || c >= d) continue;
                bool dark = false;
                if (dr >= 0 && dr <= 6 && dc >= 0 && dc <= 6) {
                    if (dr == 0 || dr == 6 || dc == 0 || dc == 6) {
                        dark = true;
                    } else if (dr >= 2 && dr <= 4 && dc >= 2 && dc <= 4) {
                        dark = true;
                    }
                }
                set(r, c, dark ? 2 : 1);
            }
        }
    };
    place_finder(0, 0);
    place_finder(0, d - 7);
    place_finder(d - 7, 0);

    // Timing patterns (row 6 and col 6, between separators)
    for (int i = 8; i < d - 8; ++i) {
        uint8_t v = ((i & 1) == 0) ? 2 : 1;
        set(6, i, v);
        set(i, 6, v);
    }

    // Alignment patterns (5x5)
    if (version >= 2) {
        const int cnt = alignment_center_count(version);
        const auto& coords = ALIGNMENT_CENTERS[version - 1];
        for (int i = 0; i < cnt; ++i) {
            for (int j = 0; j < cnt; ++j) {
                // Skip 3 corners overlapping finder patterns
                if ((i == 0 && j == 0) || (i == 0 && j == cnt - 1) || (i == cnt - 1 && j == 0)) {
                    continue;
                }
                int cr = coords[i];
                int cc = coords[j];
                for (int dr = -2; dr <= 2; ++dr) {
                    for (int dc = -2; dc <= 2; ++dc) {
                        int ad = (std::abs(dr) > std::abs(dc)) ? std::abs(dr) : std::abs(dc);
                        bool dark = (ad == 0 || ad == 2);
                        set(cr + dr, cc + dc, dark ? 2 : 1);
                    }
                }
            }
        }
    }

    // Format info areas
    for (int i = 0; i <= 8; ++i) {
        if (i != 6) {
            set(8, i, 3);
            set(i, 8, 3);
        }
    }
    for (int i = 0; i < 8; ++i) {
        set(8, d - 1 - i, 3);
    }
    for (int i = 0; i < 7; ++i) {
        set(d - 1 - i, 8, 3);
    }
    // Always-dark module at (d - 8, 8)
    set(d - 8, 8, 2);

    // Version info areas (V >= 7)
    if (version >= 7) {
        for (int i = 0; i < 6; ++i) {
            for (int j = 0; j < 3; ++j) {
                set(i, d - 11 + j, 3);
                set(d - 11 + j, i, 3);
            }
        }
    }
}

// O(1) thread-safe cached functional map for versions 1..40 (zero per-call heap allocations).
inline const std::vector<uint8_t>& get_function_map(int version) {
    static const std::array<std::vector<uint8_t>, 40> cache = []() {
        std::array<std::vector<uint8_t>, 40> arr;
        for (int v = 1; v <= 40; ++v) {
            build_function_map(v, arr[static_cast<size_t>(v - 1)]);
        }
        return arr;
    }();
    return cache[static_cast<size_t>(std::clamp(version, 1, 40) - 1)];
}

// Compile-time consistency verification of RS_SPECS against ISO/IEC 18004 capacity formula.
constexpr bool verify_rs_specs_table() noexcept {
    for (int v = 1; v <= 40; ++v) {
        const int d = 17 + 4 * v;
        int total_bits = d * d - 192 - 2 * (d - 16) - 31;
        if (v >= 7) total_bits -= 36;
        if (v >= 2) {
            int k = 0;
            for (int i = 0; i < 7; ++i) {
                if (ALIGNMENT_CENTERS[v - 1][i] != 0) ++k;
            }
            total_bits -= 25 * (k * k - 3);
            total_bits += 10 * (k - 2);
        }
        const int expected_cw = total_bits / 8;
        for (int ec = 0; ec < 4; ++ec) {
            const auto& s = RS_SPECS[v - 1][ec];
            if (s.total_codewords != expected_cw) return false;
            const int sum = s.g1_blocks * (s.g1_data_cw + s.ec_per_block) +
                            s.g2_blocks * (s.g2_data_cw + s.ec_per_block);
            if (sum != expected_cw) return false;
        }
    }
    return true;
}

static_assert(verify_rs_specs_table(), "RS_SPECS table violates ISO/IEC 18004 codeword counts!");

}  // namespace neonqr::detail
