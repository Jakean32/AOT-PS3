// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// ELF64 reader and `.opd` function discovery (plan P1.1, P1.2, partially).
//
// Strict on purpose: the file is user-supplied input, so every table is bounds
// checked before it is used, and a file that does not look like a 64-bit
// big-endian PowerPC image is refused instead of guessed at.

#include "aotps3/elf.h"

#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace aotps3::elf {
namespace {

constexpr std::uint16_t kMachinePpc64 = 21;
constexpr std::uint16_t kElfClass64 = 2;
constexpr std::uint16_t kElfDataBig = 2;
constexpr std::uint32_t kPtLoad = 1;
constexpr std::uint64_t kProgramHeaderBytes = 56;
constexpr std::uint64_t kOpdEntryBytes = 8;
constexpr std::uint64_t kMaxProgramHeaders = 96;
constexpr std::uint64_t kMaxFunctions = 200000;

std::uint16_t be16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}

std::uint32_t be32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

std::uint64_t be64(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint64_t>(be32(p)) << 32) | static_cast<std::uint64_t>(be32(p + 4));
}

Status fail(Status status, std::string* error, const char* what) {
    if (error != nullptr) {
        *error = what;
    }
    return status;
}

} // namespace

const char* status_string(Status status) noexcept {
    switch (status) {
    case Status::ok: return "ok";
    case Status::not_elf: return "not an ELF image";
    case Status::bad_header: return "the ELF header is malformed";
    case Status::truncated: return "the ELF image is truncated";
    case Status::not_ppu64: return "not a 64-bit big-endian PowerPC image";
    }
    return "unknown";
}

bool looks_like_self(const std::uint8_t* data, std::size_t len) noexcept {
    return data != nullptr && len >= 4 && std::memcmp(data, "SCE\0", 4) == 0;
}

bool looks_like_elf(const std::uint8_t* data, std::size_t len) noexcept {
    return data != nullptr && len >= 4 && data[0] == 0x7F && data[1] == 'E' && data[2] == 'L' &&
           data[3] == 'F';
}

bool vaddr_to_offset(const std::vector<Segment>& segments, std::uint64_t vaddr,
                     std::uint64_t* out_offset) noexcept {
    for (const Segment& segment : segments) {
        if (vaddr >= segment.vaddr && vaddr < segment.vaddr + segment.filesz) {
            if (out_offset != nullptr) {
                *out_offset = segment.offset + (vaddr - segment.vaddr);
            }
            return true;
        }
    }
    return false;
}

Status parse(const std::uint8_t* data, std::size_t len, Info* out, std::string* error) {
    if (out == nullptr) {
        return fail(Status::bad_header, error, "no output buffer");
    }
    *out = Info{};
    if (!looks_like_elf(data, len) || len < 64) {
        return fail(Status::not_elf, error, "no ELF signature or header");
    }
    if (data[4] != kElfClass64 || data[5] != kElfDataBig || data[6] != 1) {
        return fail(Status::not_ppu64, error, "class, byte order or version mismatch");
    }

    const std::uint16_t machine = be16(data + 18);
    if (machine != kMachinePpc64) {
        return fail(Status::not_ppu64, error, "ELF machine is not PowerPC64");
    }

    out->machine = machine;
    out->type = be16(data + 16);
    out->entry = be64(data + 24);
    const std::uint64_t phoff = be64(data + 32);
    const std::uint16_t phentsize = be16(data + 54);
    const std::uint16_t phnum = be16(data + 56);
    if (phentsize < kProgramHeaderBytes || phnum == 0 || phnum > kMaxProgramHeaders) {
        return fail(Status::bad_header, error, "program header table is unusable");
    }
    if (phoff > len || static_cast<std::uint64_t>(phentsize) * phnum > len - phoff) {
        return fail(Status::truncated, error, "program header table runs past the buffer");
    }

    for (std::uint16_t i = 0; i < phnum; ++i) {
        const std::uint8_t* ph = data + phoff + static_cast<std::uint64_t>(phentsize) * i;
        if (be32(ph) != kPtLoad) {
            continue;
        }
        Segment segment;
        segment.flags = be32(ph + 4);
        segment.offset = be64(ph + 8);
        segment.vaddr = be64(ph + 16);
        segment.filesz = be64(ph + 32);
        segment.memsz = be64(ph + 40);
        if (segment.offset > len || segment.filesz > len - segment.offset) {
            return fail(Status::truncated, error, "a loadable segment runs past the buffer");
        }
        out->segments.push_back(segment);
    }
    if (out->segments.empty()) {
        return fail(Status::bad_header, error, "no PT_LOAD segments");
    }

    // The entry point is a function descriptor in `.opd`, so `e_entry` gives the
    // table its start address. Walk forward while the descriptors stay in one
    // readable segment, which is how stripped PS3 images keep the table alive.
    std::uint64_t offset = 0;
    const Segment* opd_segment = nullptr;
    if (!vaddr_to_offset(out->segments, out->entry, &offset)) {
        return Status::ok; // no usable descriptor table; the ELF is still readable
    }
    for (const Segment& segment : out->segments) {
        if (out->entry >= segment.vaddr && out->entry < segment.vaddr + segment.filesz) {
            opd_segment = &segment;
            break;
        }
    }
    if (opd_segment == nullptr) {
        return Status::ok;
    }

    std::set<std::uint32_t> seen;
    std::uint64_t cursor = offset;
    const std::uint64_t segment_end = opd_segment->offset + opd_segment->filesz;
    std::uint32_t first_toc = 0;
    while (cursor + kOpdEntryBytes <= segment_end && out->functions.size() < kMaxFunctions) {
        const std::uint32_t address = be32(data + cursor);
        const std::uint32_t toc = be32(data + cursor + 4);
        if (address == 0) {
            break;
        }
        bool in_code = false;
        for (const Segment& segment : out->segments) {
            if (!segment.executable()) {
                continue;
            }
            if (address >= segment.vaddr && address + 4 <= segment.vaddr + segment.filesz) {
                in_code = true;
                break;
            }
        }
        if (!in_code) {
            break;
        }
        if (out->functions.empty()) {
            first_toc = toc;
        } else if (toc != first_toc) {
            out->toc_consistent = false;
        }
        if (seen.insert(address).second) {
            out->functions.push_back(Function{address, toc});
        }
        cursor += kOpdEntryBytes;
    }
    out->opd_bytes = cursor - offset;
    return Status::ok;
}

} // namespace aotps3::elf
