// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// ELF front end. The fixture is a hand-built 64-bit big-endian PowerPC image
// with one executable segment, two .opd descriptors and three instructions.

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "aotps3/elf.h"
#include "aotps3/ppu.h"
#include "check.h"

namespace {

void put_be16(std::uint8_t* p, std::uint16_t value) {
    p[0] = static_cast<std::uint8_t>(value >> 8);
    p[1] = static_cast<std::uint8_t>(value);
}

void put_be32(std::uint8_t* p, std::uint32_t value) {
    p[0] = static_cast<std::uint8_t>(value >> 24);
    p[1] = static_cast<std::uint8_t>(value >> 16);
    p[2] = static_cast<std::uint8_t>(value >> 8);
    p[3] = static_cast<std::uint8_t>(value);
}

void put_be64(std::uint8_t* p, std::uint64_t value) {
    put_be32(p, static_cast<std::uint32_t>(value >> 32));
    put_be32(p + 4, static_cast<std::uint32_t>(value));
}

constexpr std::uint64_t kSegmentOffset = 0x1000;
constexpr std::uint64_t kSegmentVaddr = 0x10000;
constexpr std::uint64_t kSegmentSize = 0x100;

std::vector<std::uint8_t> make_elf() {
    std::vector<std::uint8_t> image(static_cast<std::size_t>(kSegmentOffset + kSegmentSize), 0);
    std::uint8_t* base = image.data();

    base[0] = 0x7F;
    base[1] = 'E';
    base[2] = 'L';
    base[3] = 'F';
    base[4] = 2; // 64-bit
    base[5] = 2; // big-endian
    base[6] = 1;
    put_be16(base + 16, 2);  // ET_EXEC
    put_be16(base + 18, 21); // PowerPC64
    put_be32(base + 20, 1);
    put_be64(base + 24, kSegmentVaddr); // entry is a .opd descriptor
    put_be64(base + 32, 64);            // program headers
    put_be16(base + 52, 64);
    put_be16(base + 54, 56);
    put_be16(base + 56, 1);

    std::uint8_t* ph = base + 64;
    put_be32(ph, 1); // PT_LOAD
    put_be32(ph + 4, 5);
    put_be64(ph + 8, kSegmentOffset);
    put_be64(ph + 16, kSegmentVaddr);
    put_be64(ph + 24, kSegmentVaddr);
    put_be64(ph + 32, kSegmentSize);
    put_be64(ph + 40, kSegmentSize);
    put_be64(ph + 48, 0x1000);

    std::uint8_t* opd = base + kSegmentOffset;
    put_be32(opd, 0x10040);
    put_be32(opd + 4, 0x20000);
    put_be32(opd + 8, 0x10050);
    put_be32(opd + 12, 0x20000);

    std::uint8_t* code = base + kSegmentOffset + 0x40;
    put_be32(code, 0x7C0802A6);      // mflr r0
    put_be32(code + 4, 0x44000002);  // sc
    put_be32(code + 8, 0x4E800020);  // blr

    return image;
}

} // namespace

int main() {
    const std::vector<std::uint8_t> image = make_elf();

    test::expect(aotps3::elf::looks_like_elf(image.data(), image.size()),
                 "the ELF signature is recognised");
    test::expect(!aotps3::elf::looks_like_self(image.data(), image.size()),
                 "an ELF is not mistaken for a SELF");

    aotps3::elf::Info info;
    std::string error;
    const auto status = aotps3::elf::parse(image.data(), image.size(), &info, &error);
    test::expect(status == aotps3::elf::Status::ok, "a PPU ELF is accepted");
    if (status != aotps3::elf::Status::ok) {
        std::fprintf(stderr, "  %s (%s)\n", aotps3::elf::status_string(status), error.c_str());
    }
    test::expect(info.segments.size() == 1, "one loadable segment is found");
    test::expect(!info.segments.empty() && info.segments[0].executable(),
                 "the segment is executable");
    test::expect(info.functions.size() == 2, "both .opd descriptors are found");
    if (info.functions.size() == 2) {
        test::expect(info.functions[0].address == 0x10040, "the first entry address is read");
        test::expect(info.functions[0].toc == 0x20000, "the TOC pointer is read");
        test::expect(info.functions[1].address == 0x10050, "the second entry address is read");
    }
    test::expect(info.toc_consistent, "a shared TOC is reported as consistent");

    std::uint64_t offset = 0;
    test::expect(aotps3::elf::vaddr_to_offset(info.segments, 0x10040, &offset) &&
                     offset == kSegmentOffset + 0x40,
                 "a virtual address maps to its file offset");

    // The decoder sees the whole executable segment and counts the syscall.
    {
        const std::size_t len = static_cast<std::size_t>(info.segments[0].filesz);
        const auto stats = aotps3::ppu::decode(image.data() + info.segments[0].offset, len);
        test::expect(stats.instructions == len / 4, "every word of the segment is walked");
        test::expect(stats.syscalls == 1, "the sc instruction is counted as a syscall");
        test::expect(stats.calls == 1, "the blr instruction is counted as a call");
        test::expect(stats.unknown + stats.decoded == stats.instructions,
                     "every word is either named or reported as unknown");
    }

    test::expect(aotps3::ppu::name(0x60000000) != nullptr &&
                     std::strcmp(aotps3::ppu::name(0x60000000), "ori") == 0,
                 "a primary opcode has its mnemonic");
    test::expect(aotps3::ppu::name(0x7C0802A6) != nullptr &&
                     std::strcmp(aotps3::ppu::name(0x7C0802A6), "mfspr") == 0,
                 "an extended opcode has its mnemonic");

    // Refusals.
    {
        std::vector<std::uint8_t> bad = image;
        bad[18] = 0;
        bad[19] = 3; // EM_386
        aotps3::elf::Info other;
        test::expect(aotps3::elf::parse(bad.data(), bad.size(), &other, &error) ==
                         aotps3::elf::Status::not_ppu64,
                     "a non-PowerPC ELF is refused");
        test::expect(aotps3::elf::parse(image.data(), 32, &other, &error) ==
                         aotps3::elf::Status::not_elf,
                     "a short buffer is refused");
    }

    return test::finish("elf.frontend");
}
