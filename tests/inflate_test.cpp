// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// The zlib decoder used for compressed SELF sections. The streams are produced
// by zlib 1.3 at maximum compression, so the test does not depend on our own
// encoder being correct.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "aotps3/inflate.h"
#include "check.h"

namespace {

std::vector<std::uint8_t> from_hex(const char* text) {
    std::vector<std::uint8_t> bytes;
    const std::size_t len = std::strlen(text);
    for (std::size_t i = 0; i + 1 < len; i += 2) {
        const auto nibble = [](char c) -> unsigned {
            if (c >= '0' && c <= '9') return static_cast<unsigned>(c - '0');
            if (c >= 'a' && c <= 'f') return static_cast<unsigned>(c - 'a') + 10u;
            return static_cast<unsigned>(c - 'A') + 10u;
        };
        bytes.push_back(static_cast<std::uint8_t>((nibble(text[i]) << 4) | nibble(text[i + 1])));
    }
    return bytes;
}

bool inflate_equals(const std::vector<std::uint8_t>& compressed, const std::string& expected,
                    std::vector<std::uint8_t>* out) {
    out->assign(expected.size() + 64, 0);
    std::size_t written = 0;
    if (!aotps3::inflate::zlib_decompress(compressed.data(), compressed.size(), out->data(),
                                          out->size(), &written)) {
        return false;
    }
    return written == expected.size() &&
           std::memcmp(out->data(), expected.data(), expected.size()) == 0;
}

} // namespace

int main() {
    std::vector<std::uint8_t> out;

    // A stored/fixed block with a short literal.
    test::expect(inflate_equals(from_hex("78daf348cdc9c9d75170f40fd10d083656040025c00449"),
                                "Hello, AOT-PS3!", &out),
                 "a short zlib stream decompresses");

    // A dynamic Huffman block with back-references.
    {
        std::string expected;
        for (int i = 0; i < 20; ++i) {
            expected += "The quick brown fox jumps over the lazy dog. ";
        }
        test::expect(
            inflate_equals(from_hex("78da0bc94855282ccd4cce56482aca2fcf5348cbaf50c82acd2d2856"
                                    "c82f4b2d5228014ae72456552aa4e4a7eb29848c2a1e553caa98da8a0147"
                                    "a5431c"),
                           expected, &out),
            "a repetitive stream with back-references decompresses");
    }

    // Every byte value, three times: exercises the length and distance tables.
    {
        std::string expected;
        for (int round = 0; round < 3; ++round) {
            for (int byte = 0; byte < 256; ++byte) {
                expected.push_back(static_cast<char>(byte));
            }
        }
        const char* stream =
            "78da6360646266616563e7e0e4e2e6e1e5e3171014121611151397909492969195935750"
            "545256515553d7d0d4d2d6d1d5d33730343236313533b7b0b4b2b6b1b5b37770747276"
            "717573f7f0f4f2f6f1f5f30f080c0a0e090d0b8f888c8a8e898d8b4f484c4a4e494d4b"
            "cfc8cccacec9cdcb2f282c2a2e292d2bafa8acaaaea9adab6f686c6a6e696d6befe8ecea"
            "eee9edeb9f3071d2e42953a74d9f3173d6ec3973e7cd5fb070d1e2254b972d5fb172d5"
            "ea356bd7addfb071d3e62d5bb76ddfb173d7ee3d7bf7ed3f70f0d0e123478f1d3f71f2d"
            "4e93367cf9dbf70f1d2e52b57af5dbf71f3d6ed3b77efdd7ff0f0d1e3274f9f3d7ff1f2"
            "d5eb376fdfbdfff0f1d3e72f5fbf7dfff1f3d7ef3f7ffffd6718f5ff88f63f00a0627e90";
        test::expect(inflate_equals(from_hex(stream), expected, &out),
                     "a dynamic stream of all byte values decompresses");
    }

    // Failure paths: bad header, truncated stream, wrong output size, bad CRC.
    {
        const auto good = from_hex("78daf348cdc9c9d75170f40fd10d083656040025c00449");
        std::vector<std::uint8_t> buffer(64, 0);
        std::size_t written = 0;
        test::expect(!aotps3::inflate::zlib_decompress(good.data(), good.size(), buffer.data(), 5,
                                                       &written),
                     "a too-small output buffer is refused");

        std::vector<std::uint8_t> broken = good;
        broken[0] = 0x79; // CMF no longer says deflate
        test::expect(!aotps3::inflate::zlib_decompress(broken.data(), broken.size(), buffer.data(),
                                                       buffer.size(), &written),
                     "a bad zlib header is refused");

        std::vector<std::uint8_t> crc_bad = good;
        crc_bad.back() = static_cast<std::uint8_t>(crc_bad.back() ^ 0xFF);
        test::expect(!aotps3::inflate::zlib_decompress(crc_bad.data(), crc_bad.size(),
                                                       buffer.data(), buffer.size(), &written),
                     "a bad Adler-32 is refused");

        test::expect(!aotps3::inflate::zlib_decompress(good.data(), 8, buffer.data(),
                                                       buffer.size(), &written),
                     "a truncated stream is refused");
        test::expect(!aotps3::inflate::zlib_decompress(nullptr, 0, buffer.data(), buffer.size(),
                                                       &written),
                     "a null input is refused");
    }

    return test::finish("inflate.zlib");
}
