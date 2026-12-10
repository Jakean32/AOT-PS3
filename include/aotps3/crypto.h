// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

/// The few cryptographic primitives the firmware path needs.
///
/// PS3 firmware updates (`.PUP`) carry per-segment HMAC-SHA1 digests, and the
/// modules inside them are AES-128-CBC encrypted SELF files. The algorithms are
/// public; the *keys* are not, and this project ships none. Everything here is
/// a plain implementation with no key material, so the app can verify and read
/// a container that the user supplies, and only decrypts when the user also
/// supplies their own key.
///
/// Written from the specifications (FIPS 180-4, FIPS 197, RFC 2104) to keep the
/// licence clean and the dependency list empty.

namespace aotps3::crypto {

/// Streaming SHA-1 (FIPS 180-4).
struct Sha1 {
    std::uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    std::uint64_t bytes = 0;
    std::uint8_t block[64] = {};
    std::size_t used = 0;
};

void sha1_init(Sha1* state) noexcept;
void sha1_update(Sha1* state, const void* data, std::size_t len) noexcept;
void sha1_final(Sha1* state, std::uint8_t out[20]) noexcept;

/// Streaming SHA-256 (FIPS 180-4).
struct Sha256 {
    std::uint32_t h[8] = {0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
                          0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u};
    std::uint64_t bytes = 0;
    std::uint8_t block[64] = {};
    std::size_t used = 0;
};

void sha256_init(Sha256* state) noexcept;
void sha256_update(Sha256* state, const void* data, std::size_t len) noexcept;
void sha256_final(Sha256* state, std::uint8_t out[32]) noexcept;

/// HMAC-SHA1 (RFC 2104), used by the PUP digest table and by SELF signatures.
void hmac_sha1(const std::uint8_t* key, std::size_t key_len, const std::uint8_t* data,
               std::size_t data_len, std::uint8_t out[20]) noexcept;

/// True when a 16-byte AES-128 key can be expanded. Kept for symmetry; a key is
/// always 16 bytes, so this only guards callers that compute a length.
constexpr bool valid_aes128_key_len(std::size_t len) noexcept { return len == 16; }

/// AES-128-CBC decryption (FIPS 197 + NIST SP 800-38A). `len` must be a
/// non-zero multiple of 16. Returns false on a bad length or a null buffer.
/// `in` and `out` may be the same buffer.
bool aes128_cbc_decrypt(const std::uint8_t key[16], const std::uint8_t iv[16],
                        const std::uint8_t* in, std::size_t len, std::uint8_t* out) noexcept;

/// AES-256-CBC decryption. Used for the SELF metadata block, which is encrypted
/// with the 32-byte ERK and the 16-byte RIV of the title's keyset.
bool aes256_cbc_decrypt(const std::uint8_t key[32], const std::uint8_t iv[16],
                        const std::uint8_t* in, std::size_t len, std::uint8_t* out) noexcept;

/// AES-128-CTR (NIST SP 800-38A F.5). The counter starts at `iv` and counts up
/// as one big-endian 128-bit number. Encryption and decryption are the same
/// operation. `in` and `out` may be the same buffer. Used for every SELF data
/// section and for the encrypted metadata table.
bool aes128_ctr_crypt(const std::uint8_t key[16], const std::uint8_t iv[16],
                      const std::uint8_t* in, std::size_t len, std::uint8_t* out) noexcept;

/// AES-128-CBC encryption and AES-256-CBC encryption. Only the tests and the
/// fixture builders need them; the app only ever decrypts.
bool aes128_cbc_encrypt(const std::uint8_t key[16], const std::uint8_t iv[16],
                        const std::uint8_t* in, std::size_t len, std::uint8_t* out) noexcept;
bool aes256_cbc_encrypt(const std::uint8_t key[32], const std::uint8_t iv[16],
                        const std::uint8_t* in, std::size_t len, std::uint8_t* out) noexcept;

/// Lowercase hex, no separators: "9f86d081...". `len` bytes -> 2*len chars.
std::string hex(const std::uint8_t* data, std::size_t len);

} // namespace aotps3::crypto
