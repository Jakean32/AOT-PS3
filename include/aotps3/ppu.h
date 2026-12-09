// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

/// PPU instruction classification (plan P1.4, partial).
///
/// The first thing a compiler must know is what is in the code. This decoder
/// walks a code range, names each instruction by its primary opcode, and counts
/// the classes the lifter has to handle. It is a classifier, not a lifter: it
/// does not translate, and it says how many instructions it could not name
/// instead of hiding them.

namespace aotps3::ppu {

struct Stats {
    std::uint64_t instructions = 0; ///< 4-byte words walked
    std::uint64_t decoded = 0;      ///< named by the table
    std::uint64_t unknown = 0;      ///< no name (extended opcode space)
    std::uint64_t calls = 0;        ///< bl, bctrl, blr
    std::uint64_t branches = 0;     ///< b, bc, bclr, bcctr
    std::uint64_t syscalls = 0;     ///< sc
    std::uint64_t loads = 0;
    std::uint64_t stores = 0;
    std::uint64_t vector = 0;       ///< opcode 4 (Altivec)
    std::uint64_t float_ops = 0;    ///< opcode 59/63 and float compares
};

/// Decodes every 4-byte word in [data, data+len). `len` is rounded down to a
/// multiple of four. The buffer is guest code the caller already validated.
Stats decode(const std::uint8_t* data, std::size_t len) noexcept;

/// Mnemonic for an instruction word, or nullptr when the table has no name.
const char* name(std::uint32_t instruction) noexcept;

} // namespace aotps3::ppu
