// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstdint>
#include <cstring>

/// Big-endian accessors for guest memory.
///
/// The PS3 is big-endian. Guest memory keeps the guest's byte order, so a
/// 32-bit guest word is four bytes in big-endian order. These helpers read and
/// write that order on any host, aligned or not. The lifter is expected to fuse
/// `ldr` + `rev` where it can (plan P6.3); this layer is the portable truth.
///
/// All functions accept unaligned pointers: PPU code may use them.

namespace aotps3::be {

inline std::uint16_t load16(const void* p) noexcept {
    const auto* b = static_cast<const std::uint8_t*>(p);
    return static_cast<std::uint16_t>((static_cast<std::uint32_t>(b[0]) << 8) |
                                      static_cast<std::uint32_t>(b[1]));
}

inline std::uint32_t load32(const void* p) noexcept {
    const auto* b = static_cast<const std::uint8_t*>(p);
    return (static_cast<std::uint32_t>(b[0]) << 24) |
           (static_cast<std::uint32_t>(b[1]) << 16) |
           (static_cast<std::uint32_t>(b[2]) << 8) |
           static_cast<std::uint32_t>(b[3]);
}

inline std::uint64_t load64(const void* p) noexcept {
    const auto* b = static_cast<const std::uint8_t*>(p);
    return (static_cast<std::uint64_t>(b[0]) << 56) |
           (static_cast<std::uint64_t>(b[1]) << 48) |
           (static_cast<std::uint64_t>(b[2]) << 40) |
           (static_cast<std::uint64_t>(b[3]) << 32) |
           (static_cast<std::uint64_t>(b[4]) << 24) |
           (static_cast<std::uint64_t>(b[5]) << 16) |
           (static_cast<std::uint64_t>(b[6]) << 8) |
           static_cast<std::uint64_t>(b[7]);
}

inline void store16(void* p, std::uint16_t v) noexcept {
    auto* b = static_cast<std::uint8_t*>(p);
    b[0] = static_cast<std::uint8_t>(v >> 8);
    b[1] = static_cast<std::uint8_t>(v & 0xFFu);
}

inline void store32(void* p, std::uint32_t v) noexcept {
    auto* b = static_cast<std::uint8_t*>(p);
    b[0] = static_cast<std::uint8_t>(v >> 24);
    b[1] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    b[2] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    b[3] = static_cast<std::uint8_t>(v & 0xFFu);
}

inline void store64(void* p, std::uint64_t v) noexcept {
    auto* b = static_cast<std::uint8_t*>(p);
    for (int i = 0; i < 8; ++i) {
        b[i] = static_cast<std::uint8_t>((v >> (56 - 8 * i)) & 0xFFu);
    }
}

/// 16-byte guest vector (VMX/SPU style): plain byte copy. Byte order inside a
/// vector is defined by the instruction that consumes it, not by this helper.
inline void load16b(const void* p, std::uint8_t out[16]) noexcept {
    std::memcpy(out, p, 16);
}

inline void store16b(void* p, const std::uint8_t in[16]) noexcept {
    std::memcpy(p, in, 16);
}

/// Byte-swap helpers where the host's own order is the wrong one.
inline std::uint16_t swap16(std::uint16_t v) noexcept {
    return static_cast<std::uint16_t>((v >> 8) | (v << 8));
}

inline std::uint32_t swap32(std::uint32_t v) noexcept {
    return __builtin_bswap32(v);
}

inline std::uint64_t swap64(std::uint64_t v) noexcept {
    return __builtin_bswap64(v);
}

} // namespace aotps3::be
