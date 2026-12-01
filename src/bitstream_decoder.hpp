#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace neonqr::detail {

struct BitstreamResult {
    bool ok = false;
    bool strict_padding_ok = false;
    std::string text;
    std::vector<uint8_t> raw_bytes;
};

class BitReader {
public:
    BitReader(const uint8_t* data, size_t byte_len)
        : data_(data), total_bits_(byte_len * 8), pos_(0) {}

    size_t bits_left() const noexcept { return total_bits_ - pos_; }
    size_t bit_pos() const noexcept { return pos_; }

    bool read_bits(size_t n, uint32_t& out) noexcept {
        if (n > 32 || pos_ + n > total_bits_) return false;
        uint32_t v = 0;
        for (size_t i = 0; i < n; ++i) {
            size_t byte_idx = pos_ >> 3;
            int bit_idx = 7 - static_cast<int>(pos_ & 7);
            v = (v << 1) | ((data_[byte_idx] >> bit_idx) & 1U);
            ++pos_;
        }
        out = v;
        return true;
    }

private:
    const uint8_t* data_;
    size_t total_bits_;
    size_t pos_;
};

inline int char_count_bits(int version, uint32_t mode) noexcept {
    int tier = (version <= 9) ? 0 : (version <= 26 ? 1 : 2);
    switch (mode) {
        case 0x1: {  // Numeric
            constexpr int b[3] = {10, 12, 14};
            return b[tier];
        }
        case 0x2: {  // Alphanumeric
            constexpr int b[3] = {9, 11, 13};
            return b[tier];
        }
        case 0x4: {  // Byte
            constexpr int b[3] = {8, 16, 16};
            return b[tier];
        }
        case 0x8: {  // Kanji
            constexpr int b[3] = {8, 10, 12};
            return b[tier];
        }
        default: return 0;
    }
}

// Decode ISO/IEC 18004 QR data codewords into UTF-8 text & raw bytes.
// When require_strict_padding is true (used when aggressive soft-decision RS was employed),
// verifies that trailing padding bits are 0 and trailing pad bytes strictly alternate 0xEC / 0x11.
inline BitstreamResult decode_qr_bitstream(const std::vector<uint8_t>& data_cw, int version,
                                           bool require_strict_padding = false) {
    BitstreamResult res{};
    if (data_cw.empty() || version < 1 || version > 40) return res;

    static constexpr char ALNUM_TABLE[45] = {
        '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', 'A', 'B', 'C', 'D', 'E',
        'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O', 'P', 'Q', 'R', 'S', 'T',
        'U', 'V', 'W', 'X', 'Y', 'Z', ' ', '$', '%', '*', '+', '-', '.', '/', ':'};

    BitReader br(data_cw.data(), data_cw.size());
    bool had_any_segment = false;
    bool terminated = false;

    while (br.bits_left() >= 4) {
        uint32_t mode = 0;
        if (!br.read_bits(4, mode)) return res;

        if (mode == 0x0) {
            terminated = true;
            break;
        } else if (mode == 0x1) {  // Numeric
            uint32_t count = 0;
            if (!br.read_bits(static_cast<size_t>(char_count_bits(version, mode)), count)) return res;
            had_any_segment = true;
            while (count >= 3) {
                uint32_t v = 0;
                if (!br.read_bits(10, v) || v >= 1000) return res;
                char d0 = static_cast<char>('0' + (v / 100));
                char d1 = static_cast<char>('0' + ((v / 10) % 10));
                char d2 = static_cast<char>('0' + (v % 10));
                res.text.push_back(d0);
                res.text.push_back(d1);
                res.text.push_back(d2);
                res.raw_bytes.push_back(static_cast<uint8_t>(d0));
                res.raw_bytes.push_back(static_cast<uint8_t>(d1));
                res.raw_bytes.push_back(static_cast<uint8_t>(d2));
                count -= 3;
            }
            if (count == 2) {
                uint32_t v = 0;
                if (!br.read_bits(7, v) || v >= 100) return res;
                char d0 = static_cast<char>('0' + (v / 10));
                char d1 = static_cast<char>('0' + (v % 10));
                res.text.push_back(d0);
                res.text.push_back(d1);
                res.raw_bytes.push_back(static_cast<uint8_t>(d0));
                res.raw_bytes.push_back(static_cast<uint8_t>(d1));
            } else if (count == 1) {
                uint32_t v = 0;
                if (!br.read_bits(4, v) || v >= 10) return res;
                char d0 = static_cast<char>('0' + v);
                res.text.push_back(d0);
                res.raw_bytes.push_back(static_cast<uint8_t>(d0));
            }
        } else if (mode == 0x2) {  // Alphanumeric
            uint32_t count = 0;
            if (!br.read_bits(static_cast<size_t>(char_count_bits(version, mode)), count)) return res;
            had_any_segment = true;
            while (count >= 2) {
                uint32_t v = 0;
                if (!br.read_bits(11, v) || v >= 45 * 45) return res;
                char c0 = ALNUM_TABLE[v / 45];
                char c1 = ALNUM_TABLE[v % 45];
                res.text.push_back(c0);
                res.text.push_back(c1);
                res.raw_bytes.push_back(static_cast<uint8_t>(c0));
                res.raw_bytes.push_back(static_cast<uint8_t>(c1));
                count -= 2;
            }
            if (count == 1) {
                uint32_t v = 0;
                if (!br.read_bits(6, v) || v >= 45) return res;
                char c0 = ALNUM_TABLE[v];
                res.text.push_back(c0);
                res.raw_bytes.push_back(static_cast<uint8_t>(c0));
            }
        } else if (mode == 0x4) {  // Byte
            uint32_t count = 0;
            if (!br.read_bits(static_cast<size_t>(char_count_bits(version, mode)), count)) return res;
            if (count * 8 > br.bits_left()) return res;
            had_any_segment = true;
            for (uint32_t i = 0; i < count; ++i) {
                uint32_t b = 0;
                if (!br.read_bits(8, b)) return res;
                res.text.push_back(static_cast<char>(b));
                res.raw_bytes.push_back(static_cast<uint8_t>(b));
            }
        } else if (mode == 0x8) {  // Kanji (Shift-JIS double byte)
            uint32_t count = 0;
            if (!br.read_bits(static_cast<size_t>(char_count_bits(version, mode)), count)) return res;
            if (count * 13 > br.bits_left()) return res;
            had_any_segment = true;
            for (uint32_t i = 0; i < count; ++i) {
                uint32_t v = 0;
                if (!br.read_bits(13, v)) return res;
                uint32_t sjis = ((v / 0xC0) << 8) | (v % 0xC0);
                sjis += (sjis < 0x1F00) ? 0x8140 : 0xC140;
                uint8_t hi = static_cast<uint8_t>((sjis >> 8) & 0xFF);
                uint8_t lo = static_cast<uint8_t>(sjis & 0xFF);
                res.raw_bytes.push_back(hi);
                res.raw_bytes.push_back(lo);
                res.text.push_back(static_cast<char>(hi));
                res.text.push_back(static_cast<char>(lo));
            }
        } else if (mode == 0x7) {  // ECI
            uint32_t b1 = 0;
            if (!br.read_bits(8, b1)) return res;
            if ((b1 & 0x80U) == 0) {
                // 1 byte ECI assignment
            } else if ((b1 & 0xC0U) == 0x80U) {
                uint32_t b2 = 0;
                if (!br.read_bits(8, b2)) return res;
            } else if ((b1 & 0xE0U) == 0xC0U) {
                uint32_t b2 = 0;
                if (!br.read_bits(16, b2)) return res;
            } else {
                return res;
            }
        } else if (mode == 0x5 || mode == 0x9) {  // FNC1 first / second position
            if (mode == 0x9) {
                uint32_t app_id = 0;
                if (!br.read_bits(8, app_id)) return res;
            }
        } else if (mode == 0x3) {  // Structured Append
            uint32_t sa_hdr = 0;
            if (!br.read_bits(16, sa_hdr)) return res;
        } else {
            return res;  // Invalid mode indicator
        }
    }

    if (!had_any_segment) return res;

    // Validate trailing pad bits & alternating 0xEC / 0x11 pad bytes
    bool pad_ok = true;
    size_t rem_in_byte = (8 - (br.bit_pos() & 7)) & 7;
    if (rem_in_byte > 0 && br.bits_left() >= rem_in_byte) {
        uint32_t z = 0;
        br.read_bits(rem_in_byte, z);
        if (z != 0) pad_ok = false;
    } else if (!terminated && br.bits_left() > 0) {
        uint32_t z = 0;
        br.read_bits(br.bits_left(), z);
        if (z != 0) pad_ok = false;
    }

    int pad_idx = 0;
    while (br.bits_left() >= 8) {
        uint32_t pb = 0;
        br.read_bits(8, pb);
        uint32_t expected = (pad_idx & 1) == 0 ? 0xECU : 0x11U;
        if (pb != expected) {
            pad_ok = false;
            break;
        }
        ++pad_idx;
    }

    res.strict_padding_ok = pad_ok;
    if (require_strict_padding && !pad_ok) {
        return res;
    }

    res.ok = true;
    return res;
}

}  // namespace neonqr::detail
