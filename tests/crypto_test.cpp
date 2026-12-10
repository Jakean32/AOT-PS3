// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// Primitives used by the firmware path. Vectors are from the specifications:
// FIPS 180-4 ("abc"), FIPS 197 appendix C.1, NIST SP 800-38A F.2.1, and RFC 2202
// for HMAC-SHA1.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "aotps3/crypto.h"
#include "check.h"

namespace {

using aotps3::crypto::hex;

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

std::string sha1_of(const char* text) {
    aotps3::crypto::Sha1 state;
    aotps3::crypto::sha1_update(&state, text, std::strlen(text));
    std::uint8_t out[20];
    aotps3::crypto::sha1_final(&state, out);
    return hex(out, sizeof out);
}

std::string sha256_of(const char* text) {
    aotps3::crypto::Sha256 state;
    aotps3::crypto::sha256_update(&state, text, std::strlen(text));
    std::uint8_t out[32];
    aotps3::crypto::sha256_final(&state, out);
    return hex(out, sizeof out);
}

} // namespace

int main() {
    // FIPS 180-4 examples.
    test::expect(sha1_of("abc") == "a9993e364706816aba3e25717850c26c9cd0d89d",
                 "SHA-1 matches the FIPS 180-4 example");
    test::expect(sha256_of("abc") ==
                     "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                 "SHA-256 matches the FIPS 180-4 example");
    test::expect(sha256_of("") ==
                     "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
                 "SHA-256 of the empty string matches");

    // A long input crosses the block boundary and the length padding.
    {
        std::string big(1000, 'a');
        aotps3::crypto::Sha256 state;
        aotps3::crypto::sha256_update(&state, big.data(), big.size());
        std::uint8_t out[32];
        aotps3::crypto::sha256_final(&state, out);
        test::expect(hex(out, sizeof out) ==
                         "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3",
                     "SHA-256 of 1000 'a' matches");
    }

    // RFC 2202 test case 1 (key 0x0b * 20, data "Hi There").
    {
        std::uint8_t key[20];
        std::memset(key, 0x0b, sizeof key);
        std::uint8_t mac[20];
        aotps3::crypto::hmac_sha1(key, sizeof key,
                                 reinterpret_cast<const std::uint8_t*>("Hi There"), 8, mac);
        test::expect(hex(mac, sizeof mac) == "b617318655057264e28bc0b6fb378c8ef146be00",
                     "HMAC-SHA1 matches RFC 2202 case 1");
    }

    // FIPS 197 C.1: AES-128 single block, via the CBC path with a zero IV is
    // not an ECB test, so the NIST CBC vector below covers the cipher instead.
    {
        const auto key = from_hex("2b7e151628aed2a6abf7158809cf4f3c");
        const auto iv = from_hex("000102030405060708090a0b0c0d0e0f");
        const auto cipher = from_hex(
            "7649abac8119b246cee98e9b12e9197d"
            "5086cb9b507219ee95db113a917678b2");
        const auto expected = from_hex(
            "6bc1bee22e409f96e93d7e117393172a"
            "ae2d8a571e03ac9c9eb76fac45af8e51");
        std::vector<std::uint8_t> plain(cipher.size());
        test::expect(aotps3::crypto::aes128_cbc_decrypt(key.data(), iv.data(), cipher.data(),
                                                        cipher.size(), plain.data()),
                     "AES-128-CBC decrypt accepts a two-block input");
        test::expect(plain == expected, "AES-128-CBC matches NIST SP 800-38A F.2.1");
    }

    // FIPS 197 + NIST SP 800-38A F.2.5: AES-256-CBC, two blocks.
    {
        const auto key = from_hex(
            "603deb1015ca71be2b73aef0857d7781"
            "1f352c073b6108d72d9810a30914dff4");
        const auto iv = from_hex("000102030405060708090a0b0c0d0e0f");
        const auto cipher = from_hex(
            "f58c4c04d6e5f1ba779eabfb5f7bfbd6"
            "9cfc4e967edb808d679f777bc6702c7d");
        const auto expected = from_hex(
            "6bc1bee22e409f96e93d7e117393172a"
            "ae2d8a571e03ac9c9eb76fac45af8e51");
        std::vector<std::uint8_t> plain(cipher.size());
        test::expect(aotps3::crypto::aes256_cbc_decrypt(key.data(), iv.data(), cipher.data(),
                                                        cipher.size(), plain.data()),
                     "AES-256-CBC accepts a two-block input");
        test::expect(plain == expected, "AES-256-CBC matches NIST SP 800-38A F.2.5");

        // The encryption path the test fixtures use must invert the above.
        std::vector<std::uint8_t> round(cipher.size());
        test::expect(aotps3::crypto::aes256_cbc_encrypt(key.data(), iv.data(), plain.data(),
                                                        plain.size(), round.data()) &&
                         round == cipher,
                     "AES-256-CBC encryption inverts decryption");
    }

    // NIST SP 800-38A F.5.1: AES-128-CTR, first block.
    {
        const auto key = from_hex("2b7e151628aed2a6abf7158809cf4f3c");
        const auto counter = from_hex("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff");
        const auto plain = from_hex("6bc1bee22e409f96e93d7e117393172a");
        const auto expected = from_hex("874d6191b620e3261bef6864990db6ce");
        std::vector<std::uint8_t> cipher(plain.size());
        test::expect(aotps3::crypto::aes128_ctr_crypt(key.data(), counter.data(), plain.data(),
                                                      plain.size(), cipher.data()),
                     "AES-128-CTR accepts a one-block input");
        test::expect(cipher == expected, "AES-128-CTR matches NIST SP 800-38A F.5.1");

        std::vector<std::uint8_t> back(plain.size());
        test::expect(aotps3::crypto::aes128_ctr_crypt(key.data(), counter.data(), cipher.data(),
                                                      cipher.size(), back.data()) &&
                         back == plain,
                     "AES-128-CTR is its own inverse");
    }

    // A partial last block and the CBC encryption guard.
    {
        const auto key = from_hex("2b7e151628aed2a6abf7158809cf4f3c");
        const auto iv = from_hex("000102030405060708090a0b0c0d0e0f");
        const std::vector<std::uint8_t> plain(37, 0x5A);
        std::vector<std::uint8_t> cipher(plain.size());
        std::vector<std::uint8_t> back(plain.size());
        test::expect(aotps3::crypto::aes128_ctr_crypt(key.data(), iv.data(), plain.data(),
                                                      plain.size(), cipher.data()) &&
                         aotps3::crypto::aes128_ctr_crypt(key.data(), iv.data(), cipher.data(),
                                                          cipher.size(), back.data()) &&
                         back == plain,
                     "AES-128-CTR handles a partial final block");
        test::expect(cipher != plain, "the CTR ciphertext is not the plaintext");

        std::uint8_t block[16] = {};
        test::expect(!aotps3::crypto::aes128_cbc_encrypt(key.data(), iv.data(), block, 8, block),
                     "AES-128-CBC encryption refuses a partial block");
        test::expect(!aotps3::crypto::aes256_cbc_decrypt(nullptr, iv.data(), block, 16, block),
                     "AES-256-CBC refuses a null key");
    }

    // Length and null guards.
    {
        std::uint8_t key[16] = {};
        std::uint8_t iv[16] = {};
        std::uint8_t block[8] = {};
        test::expect(!aotps3::crypto::aes128_cbc_decrypt(key, iv, block, sizeof block, block),
                     "AES-128-CBC refuses a partial block");
        test::expect(!aotps3::crypto::aes128_cbc_decrypt(key, iv, nullptr, 16, block),
                     "AES-128-CBC refuses a null input");
    }

    return test::finish("crypto.primitives");
}
