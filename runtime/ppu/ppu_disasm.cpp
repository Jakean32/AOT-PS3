// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// PPU instruction classifier. The table covers the primary opcodes of the
// PowerPC64 + VMX instruction set that PS3 titles use; instructions in the
// extended (opcode 31/19/59/63) space are counted and named where the extended
// opcode is known, and reported as unknown otherwise.

#include "aotps3/ppu.h"

#include <cstddef>
#include <cstring>

namespace aotps3::ppu {
namespace {

constexpr const char* kPrimary[64] = {
    "illegal",   // 0
    "illegal",   // 1
    "tdi",       // 2
    "twi",       // 3
    "vmx",       // 4  (vector, extended)
    "illegal",   // 5
    "illegal",   // 6
    "mulli",     // 7
    "subfic",    // 8
    "dozi",      // 9
    "cmpli",     // 10
    "cmpi",      // 11
    "addic",     // 12
    "addic.",    // 13
    "addi",      // 14
    "addis",     // 15
    "bc",        // 16
    "sc",        // 17
    "b",         // 18
    "illegal",   // 19 (extended)
    "rlwimi",    // 20
    "rlwinm",    // 21
    "rlmi",      // 22
    "rlwnm",     // 23
    "ori",       // 24
    "oris",      // 25
    "xori",      // 26
    "xoris",     // 27
    "andi.",     // 28
    "andis.",    // 29
    "illegal",   // 30
    "illegal",   // 31 (extended)
    "lwz",       // 32
    "lwzu",      // 33
    "lbz",       // 34
    "lbzu",      // 35
    "stw",       // 36
    "stwu",      // 37
    "stb",       // 38
    "stbu",      // 39
    "lhz",       // 40
    "lhzu",      // 41
    "lha",       // 42
    "lhau",      // 43
    "sth",       // 44
    "sthu",      // 45
    "lmw",       // 46
    "stmw",      // 47
    "lfs",       // 48
    "lfsu",      // 49
    "lfd",       // 50
    "lfdu",      // 51
    "stfs",      // 52
    "stfsu",     // 53
    "stfd",      // 54
    "stfdu",     // 55
    "ld",        // 56 (PS3: 64-bit load)
    "ldu",       // 57
    "lwa",       // 58
    "fd",        // 59 (floating point, extended)
    "illegal",   // 60
    "illegal",   // 61
    "std",       // 62
    "stdu",      // 63
};

bool is_load(std::uint32_t op) noexcept {
    switch (op) {
    case 32: case 33: case 34: case 35: case 40: case 41: case 42: case 43:
    case 46: case 48: case 49: case 50: case 51: case 56: case 57: case 58:
        return true;
    default:
        return false;
    }
}

bool is_store(std::uint32_t op) noexcept {
    switch (op) {
    case 36: case 37: case 38: case 39: case 44: case 45: case 47:
    case 52: case 53: case 54: case 55: case 62: case 63:
        return true;
    default:
        return false;
    }
}

/// Extended opcode names for opcode 31 (XO form), the densest space.
const char* xo31(std::uint32_t xo) noexcept {
    switch (xo) {
    case 0: return "cmp";
    case 4: return "tw";
    case 19: return "mfcr";
    case 20: return "lwarx";
    case 23: return "lwzx";
    case 24: return "slw";
    case 26: return "cntlzw";
    case 28: return "and";
    case 55: return "lwzux";
    case 83: return "mfmsr";
    case 87: return "lbzx";
    case 104: return "neg";
    case 124: return "nor";
    case 144: return "mtcrf";
    case 146: return "mtmsr";
    case 151: return "stwx";
    case 183: return "stwux";
    case 210: return "mtsr";
    case 215: return "stbx";
    case 247: return "stbux";
    case 266: return "add";
    case 300: return "xor";
    case 339: return "mfspr";
    case 371: return "mftb";
    case 407: return "sthx";
    case 444: return "or";
    case 459: return "divwu";
    case 467: return "mtspr";
    case 491: return "divw";
    case 535: return "sthux";
    case 792: return "sraw";
    case 824: return "srawi";
    case 854: return "eieio";
    case 922: return "extsh";
    case 954: return "extsb";
    case 986: return "extsw";
    case 1014: return "dcbz";
    default: return nullptr;
    }
}

/// Extended opcodes for opcode 19 (branch and system).
const char* xo19(std::uint32_t xo) noexcept {
    switch (xo) {
    case 0: return "mcrf";
    case 16: return "bclr";
    case 33: return "crnor";
    case 50: return "rfi";
    case 129: return "crand";
    case 193: return "crxor";
    case 225: return "crnand";
    case 257: return "crandc";
    case 289: return "creqv";
    case 417: return "crorc";
    case 449: return "cror";
    case 528: return "bcctr";
    default: return nullptr;
    }
}

} // namespace

const char* name(std::uint32_t instruction) noexcept {
    const std::uint32_t op = instruction >> 26;
    if (op >= 64) {
        return nullptr;
    }
    if (op == 31) {
        const std::uint32_t xo = (instruction >> 1) & 0x3FFu;
        const char* extended = xo31(xo);
        return extended != nullptr ? extended : nullptr;
    }
    if (op == 19) {
        const std::uint32_t xo = (instruction >> 1) & 0x3FFu;
        const char* extended = xo19(xo);
        return extended != nullptr ? extended : nullptr;
    }
    if (op == 4) {
        return "vmx";
    }
    if (op == 59) {
        return "fpu";
    }
    if (op == 63) {
        return "fpu";
    }
    const char* text = kPrimary[op];
    if (std::strcmp(text, "illegal") == 0) {
        return nullptr;
    }
    return text;
}

Stats decode(const std::uint8_t* data, std::size_t len) noexcept {
    Stats stats;
    if (data == nullptr) {
        return stats;
    }
    const std::size_t count = len / 4;
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint8_t* p = data + 4 * i;
        const std::uint32_t instruction = (static_cast<std::uint32_t>(p[0]) << 24) |
                                          (static_cast<std::uint32_t>(p[1]) << 16) |
                                          (static_cast<std::uint32_t>(p[2]) << 8) |
                                          static_cast<std::uint32_t>(p[3]);
        const std::uint32_t op = instruction >> 26;
        ++stats.instructions;
        if (name(instruction) != nullptr) {
            ++stats.decoded;
        } else {
            ++stats.unknown;
        }

        if (op == 18) {
            ++stats.calls;
        } else if (op == 16) {
            ++stats.branches;
        } else if (op == 19) {
            const std::uint32_t xo = (instruction >> 1) & 0x3FFu;
            if (xo == 16 || xo == 528) {
                ++stats.calls;
            } else {
                ++stats.branches;
            }
        } else if (op == 17) {
            ++stats.syscalls;
        } else if (op == 4) {
            ++stats.vector;
        } else if (op == 59 || op == 63) {
            ++stats.float_ops;
        } else if (is_load(op)) {
            ++stats.loads;
        } else if (is_store(op)) {
            ++stats.stores;
        }
    }
    return stats;
}

} // namespace aotps3::ppu
