// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// SHA-1, SHA-256, HMAC-SHA1 and AES-128-CBC decryption. No keys live here, and
// no table is copied from another implementation: the AES S-box is derived at
// run time from the GF(2^8) inverse, which keeps the file small and auditable.

#include "aotps3/crypto.h"

#include <cstring>
#include <string>

namespace aotps3::crypto {
namespace {

inline std::uint32_t rotr(std::uint32_t value, unsigned bits) noexcept {
    return (value >> bits) | (value << (32u - bits));
}

inline std::uint32_t rotl(std::uint32_t value, unsigned bits) noexcept {
    return (value << bits) | (value >> (32u - bits));
}

inline std::uint32_t load_be32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

inline void store_be32(std::uint8_t* p, std::uint32_t value) noexcept {
    p[0] = static_cast<std::uint8_t>(value >> 24);
    p[1] = static_cast<std::uint8_t>(value >> 16);
    p[2] = static_cast<std::uint8_t>(value >> 8);
    p[3] = static_cast<std::uint8_t>(value);
}

/// Appends the Merkle-Damgard padding and returns the total block count.
template <typename State>
std::size_t pad(State* state, std::uint8_t* tail, std::size_t tail_cap) noexcept {
    const std::uint64_t bits = state->bytes * 8u;
    const std::size_t pad_len = (state->used < 56) ? (56 - state->used) : (120 - state->used);
    std::memset(tail, 0, pad_len);
    tail[0] = 0x80;
    for (int i = 0; i < 8; ++i) {
        tail[pad_len + static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>(bits >> (56 - 8 * i));
    }
    (void)tail_cap;
    return pad_len + 8;
}

// --- SHA-1 -------------------------------------------------------------------

void sha1_block(Sha1* state, const std::uint8_t* block) noexcept {
    std::uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
        w[i] = load_be32(block + 4 * i);
    }
    for (int i = 16; i < 80; ++i) {
        w[i] = rotl(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    std::uint32_t a = state->h[0];
    std::uint32_t b = state->h[1];
    std::uint32_t c = state->h[2];
    std::uint32_t d = state->h[3];
    std::uint32_t e = state->h[4];

    for (int i = 0; i < 80; ++i) {
        std::uint32_t f = 0;
        std::uint32_t k = 0;
        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5A827999u;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        const std::uint32_t temp = rotl(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rotl(b, 30);
        b = a;
        a = temp;
    }

    state->h[0] += a;
    state->h[1] += b;
    state->h[2] += c;
    state->h[3] += d;
    state->h[4] += e;
}

// --- SHA-256 -----------------------------------------------------------------

constexpr std::uint32_t kSha256K[64] = {
    0x428A2F98u, 0x71374491u, 0xB5C0FBCFu, 0xE9B5DBA5u, 0x3956C25Bu, 0x59F111F1u, 0x923F82A4u,
    0xAB1C5ED5u, 0xD807AA98u, 0x12835B01u, 0x243185BEu, 0x550C7DC3u, 0x72BE5D74u, 0x80DEB1FEu,
    0x9BDC06A7u, 0xC19BF174u, 0xE49B69C1u, 0xEFBE4786u, 0x0FC19DC6u, 0x240CA1CCu, 0x2DE92C6Fu,
    0x4A7484AAu, 0x5CB0A9DCu, 0x76F988DAu, 0x983E5152u, 0xA831C66Du, 0xB00327C8u, 0xBF597FC7u,
    0xC6E00BF3u, 0xD5A79147u, 0x06CA6351u, 0x14292967u, 0x27B70A85u, 0x2E1B2138u, 0x4D2C6DFCu,
    0x53380D13u, 0x650A7354u, 0x766A0ABBu, 0x81C2C92Eu, 0x92722C85u, 0xA2BFE8A1u, 0xA81A664Bu,
    0xC24B8B70u, 0xC76C51A3u, 0xD192E819u, 0xD6990624u, 0xF40E3585u, 0x106AA070u, 0x19A4C116u,
    0x1E376C08u, 0x2748774Cu, 0x34B0BCB5u, 0x391C0CB3u, 0x4ED8AA4Au, 0x5B9CCA4Fu, 0x682E6FF3u,
    0x748F82EEu, 0x78A5636Fu, 0x84C87814u, 0x8CC70208u, 0x90BEFFFAu, 0xA4506CEBu, 0xBEF9A3F7u,
    0xC67178F2u};

void sha256_block(Sha256* state, const std::uint8_t* block) noexcept {
    std::uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
        w[i] = load_be32(block + 4 * i);
    }
    for (int i = 16; i < 64; ++i) {
        const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    std::uint32_t a = state->h[0];
    std::uint32_t b = state->h[1];
    std::uint32_t c = state->h[2];
    std::uint32_t d = state->h[3];
    std::uint32_t e = state->h[4];
    std::uint32_t f = state->h[5];
    std::uint32_t g = state->h[6];
    std::uint32_t h = state->h[7];

    for (int i = 0; i < 64; ++i) {
        const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const std::uint32_t ch = (e & f) ^ (~e & g);
        const std::uint32_t t1 = h + s1 + ch + kSha256K[i] + w[i];
        const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const std::uint32_t t2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    state->h[0] += a;
    state->h[1] += b;
    state->h[2] += c;
    state->h[3] += d;
    state->h[4] += e;
    state->h[5] += f;
    state->h[6] += g;
    state->h[7] += h;
}

// --- AES ---------------------------------------------------------------------

struct AesTables {
    std::uint8_t sbox[256];
    std::uint8_t inv[256];

    AesTables() noexcept {
        std::uint8_t exp[256];
        std::uint8_t log[256];
        std::uint8_t value = 1;
        for (int i = 0; i < 255; ++i) {
            exp[i] = value;
            log[value] = static_cast<std::uint8_t>(i);
            // Multiply by the generator 3: x ^ xtime(x).
            const std::uint8_t doubled = static_cast<std::uint8_t>(
                static_cast<std::uint8_t>(value << 1) ^ ((value & 0x80u) != 0 ? 0x1Bu : 0x00u));
            value = static_cast<std::uint8_t>(value ^ doubled);
        }
        exp[255] = exp[0];

        std::uint8_t inverse[256];
        inverse[0] = 0;
        for (int i = 1; i < 256; ++i) {
            const std::uint8_t index = log[static_cast<std::uint8_t>(i)];
            inverse[i] = exp[static_cast<std::uint8_t>(255u - static_cast<unsigned>(index))];
        }
        // Affine part: b ^ rotl(b,1) ^ rotl(b,2) ^ rotl(b,3) ^ rotl(b,4) ^ 0x63.
        for (int i = 0; i < 256; ++i) {
            const std::uint8_t b = inverse[i];
            std::uint8_t rotated = b;
            std::uint8_t value_acc = b;
            for (int bit = 0; bit < 4; ++bit) {
                rotated = static_cast<std::uint8_t>(
                    static_cast<std::uint8_t>(rotated << 1) |
                    static_cast<std::uint8_t>(rotated >> 7));
                value_acc = static_cast<std::uint8_t>(value_acc ^ rotated);
            }
            const std::uint8_t s = static_cast<std::uint8_t>(value_acc ^ 0x63u);
            sbox[i] = s;
            inv[s] = static_cast<std::uint8_t>(i);
        }
    }
};

const AesTables& aes_tables() noexcept {
    static const AesTables tables;
    return tables;
}

inline std::uint8_t xtime(std::uint8_t value) noexcept {
    return static_cast<std::uint8_t>(
        static_cast<std::uint8_t>(value << 1) ^ ((value & 0x80u) != 0 ? 0x1Bu : 0x00u));
}

inline std::uint8_t gmul(std::uint8_t a, std::uint8_t b) noexcept {
    std::uint8_t result = 0;
    for (int i = 0; i < 8; ++i) {
        if ((b & 1u) != 0) {
            result = static_cast<std::uint8_t>(result ^ a);
        }
        a = xtime(a);
        b = static_cast<std::uint8_t>(b >> 1);
    }
    return result;
}

/// FIPS 197 key expansion for 128- and 256-bit keys. `round_keys` holds
/// 16 * (rounds + 1) bytes: 176 for AES-128, 240 for AES-256.
void aes_expand(const std::uint8_t* key, int key_bytes, std::uint8_t* round_keys) noexcept {
    const AesTables& t = aes_tables();
    const int rounds = key_bytes / 4 + 6;
    const int total = 16 * (rounds + 1);
    std::uint8_t rcon = 1;
    std::memcpy(round_keys, key, static_cast<std::size_t>(key_bytes));
    for (int i = key_bytes; i < total; i += 4) {
        std::uint8_t temp[4] = {round_keys[i - 4], round_keys[i - 3], round_keys[i - 2],
                                round_keys[i - 1]};
        if (i % key_bytes == 0) {
            const std::uint8_t first = temp[0];
            temp[0] = static_cast<std::uint8_t>(t.sbox[temp[1]] ^ rcon);
            temp[1] = t.sbox[temp[2]];
            temp[2] = t.sbox[temp[3]];
            temp[3] = t.sbox[first];
            rcon = xtime(rcon);
        } else if (key_bytes == 32 && i % key_bytes == 16) {
            for (int j = 0; j < 4; ++j) {
                temp[j] = t.sbox[temp[j]];
            }
        }
        for (int j = 0; j < 4; ++j) {
            round_keys[i + j] = static_cast<std::uint8_t>(round_keys[i - key_bytes + j] ^ temp[j]);
        }
    }
}

void sub_bytes(std::uint8_t s[16]) noexcept {
    const AesTables& t = aes_tables();
    for (int i = 0; i < 16; ++i) {
        s[i] = t.sbox[s[i]];
    }
}

void shift_rows(std::uint8_t s[16]) noexcept {
    std::uint8_t out[16];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out[r + 4 * c] = s[r + 4 * ((c + r) % 4)];
        }
    }
    std::memcpy(s, out, 16);
}

void mix_columns(std::uint8_t s[16]) noexcept {
    for (int c = 0; c < 4; ++c) {
        std::uint8_t* column = s + 4 * c;
        const std::uint8_t a0 = column[0];
        const std::uint8_t a1 = column[1];
        const std::uint8_t a2 = column[2];
        const std::uint8_t a3 = column[3];
        column[0] = static_cast<std::uint8_t>(gmul(a0, 2) ^ gmul(a1, 3) ^ a2 ^ a3);
        column[1] = static_cast<std::uint8_t>(a0 ^ gmul(a1, 2) ^ gmul(a2, 3) ^ a3);
        column[2] = static_cast<std::uint8_t>(a0 ^ a1 ^ gmul(a2, 2) ^ gmul(a3, 3));
        column[3] = static_cast<std::uint8_t>(gmul(a0, 3) ^ a1 ^ a2 ^ gmul(a3, 2));
    }
}

void add_round_key(std::uint8_t state[16], const std::uint8_t* round_key) noexcept {
    for (int i = 0; i < 16; ++i) {
        state[i] = static_cast<std::uint8_t>(state[i] ^ round_key[i]);
    }
}

void inv_shift_rows(std::uint8_t s[16]) noexcept {
    std::uint8_t out[16];
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out[r + 4 * c] = s[r + 4 * ((c - r + 4) % 4)];
        }
    }
    std::memcpy(s, out, 16);
}

void inv_sub_bytes(std::uint8_t s[16]) noexcept {
    const AesTables& t = aes_tables();
    for (int i = 0; i < 16; ++i) {
        s[i] = t.inv[s[i]];
    }
}

void inv_mix_columns(std::uint8_t s[16]) noexcept {
    for (int c = 0; c < 4; ++c) {
        std::uint8_t* column = s + 4 * c;
        const std::uint8_t a0 = column[0];
        const std::uint8_t a1 = column[1];
        const std::uint8_t a2 = column[2];
        const std::uint8_t a3 = column[3];
        column[0] = static_cast<std::uint8_t>(gmul(a0, 14) ^ gmul(a1, 11) ^ gmul(a2, 13) ^ gmul(a3, 9));
        column[1] = static_cast<std::uint8_t>(gmul(a0, 9) ^ gmul(a1, 14) ^ gmul(a2, 11) ^ gmul(a3, 13));
        column[2] = static_cast<std::uint8_t>(gmul(a0, 13) ^ gmul(a1, 9) ^ gmul(a2, 14) ^ gmul(a3, 11));
        column[3] = static_cast<std::uint8_t>(gmul(a0, 11) ^ gmul(a1, 13) ^ gmul(a2, 9) ^ gmul(a3, 14));
    }
}

void encrypt_block(const std::uint8_t* round_keys, int rounds, const std::uint8_t in[16],
                   std::uint8_t out[16]) noexcept {
    std::uint8_t state[16];
    std::memcpy(state, in, 16);
    add_round_key(state, round_keys);
    for (int round = 1; round < rounds; ++round) {
        sub_bytes(state);
        shift_rows(state);
        mix_columns(state);
        add_round_key(state, round_keys + 16 * round);
    }
    sub_bytes(state);
    shift_rows(state);
    add_round_key(state, round_keys + 16 * rounds);
    std::memcpy(out, state, 16);
}

void decrypt_block(const std::uint8_t* round_keys, int rounds, const std::uint8_t in[16],
                   std::uint8_t out[16]) noexcept {
    std::uint8_t state[16];
    std::memcpy(state, in, 16);
    add_round_key(state, round_keys + 16 * rounds);
    for (int round = rounds - 1; round >= 1; --round) {
        inv_shift_rows(state);
        inv_sub_bytes(state);
        add_round_key(state, round_keys + 16 * round);
        inv_mix_columns(state);
    }
    inv_shift_rows(state);
    inv_sub_bytes(state);
    add_round_key(state, round_keys);
    std::memcpy(out, state, 16);
}

} // namespace

void sha1_init(Sha1* state) noexcept { *state = Sha1{}; }

void sha1_update(Sha1* state, const void* data, std::size_t len) noexcept {
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    state->bytes += len;
    while (len > 0) {
        const std::size_t take = (len < (64 - state->used)) ? len : (64 - state->used);
        std::memcpy(state->block + state->used, bytes, take);
        state->used += take;
        bytes += take;
        len -= take;
        if (state->used == 64) {
            sha1_block(state, state->block);
            state->used = 0;
        }
    }
}

void sha1_final(Sha1* state, std::uint8_t out[20]) noexcept {
    std::uint8_t tail[128];
    const std::size_t pad_len = pad(state, tail, sizeof tail);
    sha1_update(state, tail, pad_len);
    for (int i = 0; i < 5; ++i) {
        store_be32(out + 4 * i, state->h[i]);
    }
}

void sha256_init(Sha256* state) noexcept { *state = Sha256{}; }

void sha256_update(Sha256* state, const void* data, std::size_t len) noexcept {
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    state->bytes += len;
    while (len > 0) {
        const std::size_t take = (len < (64 - state->used)) ? len : (64 - state->used);
        std::memcpy(state->block + state->used, bytes, take);
        state->used += take;
        bytes += take;
        len -= take;
        if (state->used == 64) {
            sha256_block(state, state->block);
            state->used = 0;
        }
    }
}

void sha256_final(Sha256* state, std::uint8_t out[32]) noexcept {
    std::uint8_t tail[128];
    const std::size_t pad_len = pad(state, tail, sizeof tail);
    sha256_update(state, tail, pad_len);
    for (int i = 0; i < 8; ++i) {
        store_be32(out + 4 * i, state->h[i]);
    }
}

void hmac_sha1(const std::uint8_t* key, std::size_t key_len, const std::uint8_t* data,
               std::size_t data_len, std::uint8_t out[20]) noexcept {
    std::uint8_t normalized[64] = {};
    if (key_len > 64) {
        Sha1 hashed{};
        sha1_update(&hashed, key, key_len);
        sha1_final(&hashed, normalized);
    } else if (key_len > 0) {
        std::memcpy(normalized, key, key_len);
    }

    std::uint8_t pad[64];
    Sha1 inner{};
    for (int i = 0; i < 64; ++i) {
        pad[i] = static_cast<std::uint8_t>(normalized[i] ^ 0x36u);
    }
    sha1_update(&inner, pad, 64);
    sha1_update(&inner, data, data_len);
    std::uint8_t inner_digest[20];
    sha1_final(&inner, inner_digest);

    Sha1 outer{};
    for (int i = 0; i < 64; ++i) {
        pad[i] = static_cast<std::uint8_t>(normalized[i] ^ 0x5Cu);
    }
    sha1_update(&outer, pad, 64);
    sha1_update(&outer, inner_digest, 20);
    sha1_final(&outer, out);
}

namespace {

struct CbcBuffers {
    std::uint8_t round_keys[240] = {};
    std::uint8_t previous[16] = {};
};

} // namespace

bool aes128_cbc_decrypt(const std::uint8_t key[16], const std::uint8_t iv[16],
                        const std::uint8_t* in, std::size_t len, std::uint8_t* out) noexcept {
    if (key == nullptr || iv == nullptr || in == nullptr || out == nullptr || len == 0 ||
        (len % 16) != 0) {
        return false;
    }
    CbcBuffers buffers;
    aes_expand(key, 16, buffers.round_keys);
    std::memcpy(buffers.previous, iv, 16);
    for (std::size_t offset = 0; offset < len; offset += 16) {
        // Read the ciphertext block before writing, because `in` and `out`
        // may be the same buffer and the block is the next IV.
        std::uint8_t cipher[16];
        std::memcpy(cipher, in + offset, 16);
        std::uint8_t plain[16];
        decrypt_block(buffers.round_keys, 10, cipher, plain);
        for (int i = 0; i < 16; ++i) {
            out[offset + static_cast<std::size_t>(i)] =
                static_cast<std::uint8_t>(plain[i] ^ buffers.previous[i]);
        }
        std::memcpy(buffers.previous, cipher, 16);
    }
    return true;
}

bool aes256_cbc_decrypt(const std::uint8_t key[32], const std::uint8_t iv[16],
                        const std::uint8_t* in, std::size_t len, std::uint8_t* out) noexcept {
    if (key == nullptr || iv == nullptr || in == nullptr || out == nullptr || len == 0 ||
        (len % 16) != 0) {
        return false;
    }
    CbcBuffers buffers;
    aes_expand(key, 32, buffers.round_keys);
    std::memcpy(buffers.previous, iv, 16);
    for (std::size_t offset = 0; offset < len; offset += 16) {
        std::uint8_t cipher[16];
        std::memcpy(cipher, in + offset, 16);
        std::uint8_t plain[16];
        decrypt_block(buffers.round_keys, 14, cipher, plain);
        for (int i = 0; i < 16; ++i) {
            out[offset + static_cast<std::size_t>(i)] =
                static_cast<std::uint8_t>(plain[i] ^ buffers.previous[i]);
        }
        std::memcpy(buffers.previous, cipher, 16);
    }
    return true;
}

bool aes128_cbc_encrypt(const std::uint8_t key[16], const std::uint8_t iv[16],
                        const std::uint8_t* in, std::size_t len, std::uint8_t* out) noexcept {
    if (key == nullptr || iv == nullptr || in == nullptr || out == nullptr || len == 0 ||
        (len % 16) != 0) {
        return false;
    }
    CbcBuffers buffers;
    aes_expand(key, 16, buffers.round_keys);
    std::memcpy(buffers.previous, iv, 16);
    for (std::size_t offset = 0; offset < len; offset += 16) {
        std::uint8_t block[16];
        for (int i = 0; i < 16; ++i) {
            block[i] = static_cast<std::uint8_t>(in[offset + static_cast<std::size_t>(i)] ^
                                                 buffers.previous[i]);
        }
        encrypt_block(buffers.round_keys, 10, block, buffers.previous);
        std::memcpy(out + offset, buffers.previous, 16);
    }
    return true;
}

bool aes256_cbc_encrypt(const std::uint8_t key[32], const std::uint8_t iv[16],
                        const std::uint8_t* in, std::size_t len, std::uint8_t* out) noexcept {
    if (key == nullptr || iv == nullptr || in == nullptr || out == nullptr || len == 0 ||
        (len % 16) != 0) {
        return false;
    }
    CbcBuffers buffers;
    aes_expand(key, 32, buffers.round_keys);
    std::memcpy(buffers.previous, iv, 16);
    for (std::size_t offset = 0; offset < len; offset += 16) {
        std::uint8_t block[16];
        for (int i = 0; i < 16; ++i) {
            block[i] = static_cast<std::uint8_t>(in[offset + static_cast<std::size_t>(i)] ^
                                                 buffers.previous[i]);
        }
        encrypt_block(buffers.round_keys, 14, block, buffers.previous);
        std::memcpy(out + offset, buffers.previous, 16);
    }
    return true;
}

bool aes128_ctr_crypt(const std::uint8_t key[16], const std::uint8_t iv[16],
                      const std::uint8_t* in, std::size_t len, std::uint8_t* out) noexcept {
    if (key == nullptr || iv == nullptr || in == nullptr || out == nullptr || len == 0) {
        return false;
    }
    std::uint8_t round_keys[176];
    aes_expand(key, 16, round_keys);

    std::uint8_t counter[16];
    std::memcpy(counter, iv, 16);

    std::size_t offset = 0;
    while (offset < len) {
        std::uint8_t stream[16];
        encrypt_block(round_keys, 10, counter, stream);

        // The counter is one big-endian 128-bit number; carry from the last byte.
        for (int i = 15; i >= 0; --i) {
            counter[i] = static_cast<std::uint8_t>(counter[i] + 1u);
            if (counter[i] != 0) {
                break;
            }
        }

        const std::size_t take = (len - offset < 16) ? (len - offset) : 16;
        for (std::size_t i = 0; i < take; ++i) {
            out[offset + i] = static_cast<std::uint8_t>(in[offset + i] ^ stream[i]);
        }
        offset += take;
    }
    return true;
}

std::string hex(const std::uint8_t* data, std::size_t len) {
    static const char kDigits[] = "0123456789abcdef";
    std::string text;
    text.reserve(len * 2);
    for (std::size_t i = 0; i < len; ++i) {
        text.push_back(kDigits[data[i] >> 4]);
        text.push_back(kDigits[data[i] & 0x0Fu]);
    }
    return text;
}

} // namespace aotps3::crypto
