// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// A small RFC 1950/1951 decoder. Fixed and dynamic Huffman blocks, stored
// blocks, and the Adler-32 trailer. Every loop has an explicit bound: a
// truncated or hostile stream must fail, never read past the input or write
// past the output.

#include "aotps3/inflate.h"

#include <cstring>

namespace aotps3::inflate {
namespace {

constexpr int kMaxBits = 15;
constexpr int kMaxLitLenSymbols = 288;
constexpr int kMaxDistSymbols = 30;
constexpr int kMaxCodeLengths = 19;

constexpr std::uint16_t kLengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,
                                           15, 17, 19, 23, 27, 31, 35, 43, 51,  59,
                                           67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::uint8_t kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                           2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr std::uint16_t kDistBase[30] = {1,    2,    3,    4,    5,    7,     9,     13,
                                         17,   25,   33,   49,   65,   97,    129,   193,
                                         257,  385,  513,  769,  1025, 1537,  2049,  3073,
                                         4097, 6145, 8193, 12289, 16385, 24577};
constexpr std::uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                         6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
constexpr std::uint8_t kCodeLengthOrder[kMaxCodeLengths] = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                                            11, 4,  12, 3, 13, 2, 14, 1, 15};

struct Huffman {
    std::uint16_t count[kMaxBits + 1] = {};
    std::uint16_t symbol[kMaxLitLenSymbols] = {};
};

class BitReader {
public:
    BitReader(const std::uint8_t* data, std::size_t len) : data_(data), len_(len) {}

    /// Returns the next `need` bits, least significant first, or -1 at the end.
    int bits(int need) {
        std::uint32_t value = 0;
        for (int i = 0; i < need; ++i) {
            if (bit_count_ == 0) {
                if (pos_ >= len_) {
                    failed_ = true;
                    return -1;
                }
                buffer_ = data_[pos_++];
                bit_count_ = 8;
            }
            value |= static_cast<std::uint32_t>(buffer_ & 1u) << i;
            buffer_ = static_cast<std::uint8_t>(buffer_ >> 1);
            --bit_count_;
        }
        return static_cast<int>(value);
    }

    /// Drops the bits up to the next byte boundary.
    void align() {
        bit_count_ = 0;
        buffer_ = 0;
    }

    bool copy_stored(std::uint8_t* out, std::size_t& out_pos, std::size_t out_cap,
                     std::size_t count) {
        if (pos_ + count > len_ || count > out_cap - out_pos) {
            failed_ = true;
            return false;
        }
        std::memcpy(out + out_pos, data_ + pos_, count);
        pos_ += count;
        out_pos += count;
        return true;
    }

    [[nodiscard]] bool failed() const { return failed_; }

private:
    const std::uint8_t* data_;
    std::size_t len_;
    std::size_t pos_ = 0;
    std::uint8_t buffer_ = 0;
    int bit_count_ = 0;
    bool failed_ = false;
};

/// Builds the canonical code table of RFC 1951 §3.2.2.
bool build(Huffman* h, const std::uint8_t* lengths, int count) {
    std::memset(h->count, 0, sizeof h->count);
    for (int i = 0; i < count; ++i) {
        ++h->count[lengths[i]];
    }
    if (h->count[0] == count) {
        return true; // no codes at all; only valid for the distance tree
    }

    int left = 1;
    for (int len = 1; len <= kMaxBits; ++len) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) {
            return false; // over-subscribed code
        }
    }

    std::uint16_t offsets[kMaxBits + 2] = {};
    for (int len = 1; len <= kMaxBits; ++len) {
        offsets[len + 1] = static_cast<std::uint16_t>(offsets[len] + h->count[len]);
    }
    for (int i = 0; i < count; ++i) {
        if (lengths[i] != 0) {
            h->symbol[offsets[lengths[i]]++] = static_cast<std::uint16_t>(i);
        }
    }
    return true;
}

int decode(BitReader* reader, const Huffman& h) {
    int code = 0;
    int first = 0;
    int index = 0;
    for (int len = 1; len <= kMaxBits; ++len) {
        const int bit = reader->bits(1);
        if (bit < 0) {
            return -1;
        }
        code |= bit;
        const int count = h.count[len];
        if (code - first < count) {
            return h.symbol[index + (code - first)];
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

std::uint32_t adler32(const std::uint8_t* data, std::size_t len) {
    std::uint32_t a = 1;
    std::uint32_t b = 0;
    for (std::size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

} // namespace

bool zlib_decompress(const std::uint8_t* in, std::size_t in_len, std::uint8_t* out,
                     std::size_t out_cap, std::size_t* out_len) noexcept {
    if (in == nullptr || in_len < 6 || out == nullptr || out_len == nullptr) {
        return false;
    }
    if (out_cap == 0) {
        return false;
    }

    // RFC 1950 header: CM = 8 (deflate), CINFO <= 7, FCHECK makes CMF*256+FLG
    // a multiple of 31, and no preset dictionary.
    const std::uint8_t cmf = in[0];
    const std::uint8_t flg = in[1];
    if ((cmf & 0x0Fu) != 8 || (cmf >> 4) > 7 ||
        ((static_cast<unsigned>(cmf) << 8) + flg) % 31 != 0 || (flg & 0x20u) != 0) {
        return false;
    }

    // The trailer is the last four bytes and is not part of the bit stream.
    const std::size_t deflate_len = in_len - 4;
    BitReader reader(in + 2, deflate_len - 2);

    Huffman litlen;
    Huffman dist;
    std::uint8_t lengths[kMaxLitLenSymbols + kMaxDistSymbols] = {};

    // Fixed tables, built the first time a fixed block appears.
    Huffman fixed_litlen;
    Huffman fixed_dist;
    bool fixed_ready = false;

    std::size_t out_pos = 0;
    bool last = false;
    while (!last) {
        last = reader.bits(1) == 1;
        const int type = reader.bits(2);
        if (type < 0) {
            return false;
        }

        if (type == 0) {
            reader.align();
            const int len_low = reader.bits(8);
            const int len_high = reader.bits(8);
            const int nlen_low = reader.bits(8);
            const int nlen_high = reader.bits(8);
            if (len_low < 0 || len_high < 0 || nlen_low < 0 || nlen_high < 0) {
                return false;
            }
            const std::uint16_t count = static_cast<std::uint16_t>(len_low | (len_high << 8));
            const std::uint16_t complement =
                static_cast<std::uint16_t>(nlen_low | (nlen_high << 8));
            if (static_cast<std::uint16_t>(~count) != complement) {
                return false;
            }
            if (!reader.copy_stored(out, out_pos, out_cap, count)) {
                return false;
            }
            continue;
        }

        if (type == 3) {
            return false;
        }

        if (type == 1) {
            if (!fixed_ready) {
                std::uint8_t lit_lengths[kMaxLitLenSymbols];
                for (int i = 0; i < 144; ++i) lit_lengths[i] = 8;
                for (int i = 144; i < 256; ++i) lit_lengths[i] = 9;
                for (int i = 256; i < 280; ++i) lit_lengths[i] = 7;
                for (int i = 280; i < 288; ++i) lit_lengths[i] = 8;
                std::uint8_t dist_lengths[kMaxDistSymbols];
                for (int i = 0; i < kMaxDistSymbols; ++i) dist_lengths[i] = 5;
                if (!build(&fixed_litlen, lit_lengths, kMaxLitLenSymbols) ||
                    !build(&fixed_dist, dist_lengths, kMaxDistSymbols)) {
                    return false;
                }
                fixed_ready = true;
            }
            litlen = fixed_litlen;
            dist = fixed_dist;
        } else {
            const int hlit = reader.bits(5);
            const int hdist = reader.bits(5);
            const int hclen = reader.bits(4);
            if (hlit < 0 || hdist < 0 || hclen < 0) {
                return false;
            }
            const int lit_count = hlit + 257;
            const int dist_count = hdist + 1;
            const int code_count = hclen + 4;
            if (lit_count > 286 || dist_count > kMaxDistSymbols) {
                return false;
            }

            std::uint8_t code_lengths[kMaxCodeLengths] = {};
            for (int i = 0; i < code_count; ++i) {
                const int value = reader.bits(3);
                if (value < 0) {
                    return false;
                }
                code_lengths[kCodeLengthOrder[i]] = static_cast<std::uint8_t>(value);
            }

            Huffman code_table;
            if (!build(&code_table, code_lengths, kMaxCodeLengths)) {
                return false;
            }

            int index = 0;
            while (index < lit_count + dist_count) {
                const int symbol = decode(&reader, code_table);
                if (symbol < 0) {
                    return false;
                }
                if (symbol < 16) {
                    lengths[index++] = static_cast<std::uint8_t>(symbol);
                } else {
                    int repeat = 0;
                    std::uint8_t value = 0;
                    if (symbol == 16) {
                        if (index == 0) {
                            return false;
                        }
                        value = lengths[index - 1];
                        const int extra = reader.bits(2);
                        if (extra < 0) {
                            return false;
                        }
                        repeat = 3 + extra;
                    } else if (symbol == 17) {
                        const int extra = reader.bits(3);
                        if (extra < 0) {
                            return false;
                        }
                        repeat = 3 + extra;
                    } else {
                        const int extra = reader.bits(7);
                        if (extra < 0) {
                            return false;
                        }
                        repeat = 11 + extra;
                    }
                    if (index + repeat > lit_count + dist_count) {
                        return false;
                    }
                    for (int i = 0; i < repeat; ++i) {
                        lengths[index++] = value;
                    }
                }
            }

            if (!build(&litlen, lengths, lit_count) ||
                !build(&dist, lengths + lit_count, dist_count)) {
                return false;
            }
            if (litlen.count[0] == lit_count) {
                return false;
            }
        }

        for (;;) {
            const int symbol = decode(&reader, litlen);
            if (symbol < 0) {
                return false;
            }
            if (symbol < 256) {
                if (out_pos >= out_cap) {
                    return false;
                }
                out[out_pos++] = static_cast<std::uint8_t>(symbol);
                continue;
            }
            if (symbol == 256) {
                break;
            }
            const int length_index = symbol - 257;
            if (length_index >= 29) {
                return false;
            }
            const int extra = reader.bits(kLengthExtra[length_index]);
            if (extra < 0) {
                return false;
            }
            const std::size_t length =
                static_cast<std::size_t>(kLengthBase[length_index]) + static_cast<std::size_t>(extra);

            const int dist_symbol = decode(&reader, dist);
            if (dist_symbol < 0 || dist_symbol >= kMaxDistSymbols) {
                return false;
            }
            const int dist_extra = reader.bits(kDistExtra[dist_symbol]);
            if (dist_extra < 0) {
                return false;
            }
            const std::size_t distance = static_cast<std::size_t>(kDistBase[dist_symbol]) +
                                         static_cast<std::size_t>(dist_extra);
            if (distance > out_pos || length > out_cap - out_pos) {
                return false;
            }
            for (std::size_t i = 0; i < length; ++i) {
                out[out_pos] = out[out_pos - distance];
                ++out_pos;
            }
        }
    }

    const std::uint32_t expected = (static_cast<std::uint32_t>(in[in_len - 4]) << 24) |
                                   (static_cast<std::uint32_t>(in[in_len - 3]) << 16) |
                                   (static_cast<std::uint32_t>(in[in_len - 2]) << 8) |
                                   static_cast<std::uint32_t>(in[in_len - 1]);
    if (reader.failed() || adler32(out, out_pos) != expected) {
        return false;
    }
    *out_len = out_pos;
    return true;
}

} // namespace aotps3::inflate
