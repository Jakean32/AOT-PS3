// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

/// Front end of the on-device compiler: a PS3 ELF image.
///
/// This is the part of the pipeline that can run before any translation exists:
/// read the program headers, find the executable segments, walk the `.opd`
/// function descriptor table that `e_entry` points into, and hand the function
/// list to the decoder. Nothing here emits machine code.
///
/// PS3 PPU descriptors are 8 bytes: a 32-bit entry address and a 32-bit TOC
/// pointer (`r2`). `e_entry` points at the descriptor, not at the code.

namespace aotps3::elf {

enum class Status {
    ok,
    not_elf,      ///< no ELF signature
    bad_header,   ///< ELF signature, but the header fields are not usable
    truncated,    ///< a segment or table runs past the buffer
    not_ppu64     ///< a valid ELF, but not a 64-bit big-endian PowerPC image
};

const char* status_string(Status status) noexcept;

struct Segment {
    std::uint64_t vaddr = 0;
    std::uint64_t offset = 0;
    std::uint64_t filesz = 0;
    std::uint64_t memsz = 0;
    std::uint32_t flags = 0;

    [[nodiscard]] bool executable() const noexcept { return (flags & 0x1u) != 0; }
    [[nodiscard]] bool writable() const noexcept { return (flags & 0x2u) != 0; }
};

struct Function {
    std::uint32_t address = 0;
    std::uint32_t toc = 0;
};

struct Info {
    std::uint16_t machine = 0;
    std::uint16_t type = 0;
    std::uint64_t entry = 0;
    std::vector<Segment> segments;
    std::vector<Function> functions; ///< from `.opd`, de-duplicated by address
    std::uint64_t opd_bytes = 0;     ///< descriptors read
    bool toc_consistent = true;      ///< all descriptors share one TOC
};

/// Parses an ELF64 big-endian PPU image held in memory.
Status parse(const std::uint8_t* data, std::size_t len, Info* out, std::string* error = nullptr);

/// Maps a guest virtual address to a file offset inside `segments`.
/// Returns false when no loadable segment covers it.
bool vaddr_to_offset(const std::vector<Segment>& segments, std::uint64_t vaddr,
                     std::uint64_t* out_offset) noexcept;

/// True when `data` starts with a SELF signature ("SCE\0") rather than ELF.
bool looks_like_self(const std::uint8_t* data, std::size_t len) noexcept;

/// True when `data` starts with an ELF signature.
bool looks_like_elf(const std::uint8_t* data, std::size_t len) noexcept;

} // namespace aotps3::elf
