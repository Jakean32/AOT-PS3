// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// Guest memory: lazy commit, big-endian access, unaligned access, granule and
// region boundaries. The 256 MB default is not mapped here; a 1 MB region
// exercises the same code paths without committing a large reservation in CI.

#include "aotps3/mem.h"

#include <cstdint>

#include "check.h"

namespace {

constexpr std::uint32_t kSize = 1024 * 1024;

void test_reservation() {
    aotps3::GuestMemory mem(kSize);
    test::expect(!mem.mapped(), "a fresh region is not mapped");
    test::expect(mem.size() == kSize, "size is the requested size");
    test::expect(mem.map(), "map() succeeds");
    test::expect(mem.mapped(), "map() sets the mapped flag");
    test::expect(mem.reserved_bytes() >= kSize + 2 * aotps3::kGuestGuardSize,
                 "both guard pages are reserved");
    test::expect(mem.map(), "map() is idempotent");

    test::expect(mem.in_range(0, kSize), "the whole region is in range");
    test::expect(mem.in_range(kSize - 1, 1), "the last byte is in range");
    test::expect(!mem.in_range(kSize, 1), "one past the end is out of range");
    test::expect(!mem.in_range(0xFFFFFFF0u, 32), "wrapping ranges are rejected");
    test::expect(!mem.in_range(0, kSize + 1), "oversized ranges are rejected");

    mem.unmap();
    test::expect(!mem.mapped(), "unmap() clears the mapping");
}

void test_lazy_commit_and_endianness() {
    aotps3::GuestMemory mem(kSize);
    test::expect(mem.map(), "map() succeeds");

    test::expect(mem.load8(0x1000) == 0, "untouched memory reads as zero");
    test::expect(mem.load32(0x1000) == 0, "untouched words read as zero");
    test::expect(mem.load64(0x1000) == 0, "untouched doublewords read as zero");
    test::expect(mem.resident_bytes() == 0, "reads do not commit memory");

    mem.store32(0x40, 0x11223344u);
    test::expect(mem.resident_bytes() == aotps3::kGuestCommitGranule,
                 "a write commits exactly its granule");

    const std::uint8_t* bytes = mem.read_view(0x40, 4);
    test::expect(bytes != nullptr, "read_view returns a pointer");
    test::expect(bytes[0] == 0x11 && bytes[1] == 0x22 && bytes[2] == 0x33 && bytes[3] == 0x44,
                 "a 32-bit store is big-endian in guest memory");
    test::expect(mem.load32(0x40) == 0x11223344u, "load32 round-trips");

    mem.store64(0x48, 0x0102030405060708ull);
    test::expect(mem.load64(0x48) == 0x0102030405060708ull, "load64 round-trips");
    test::expect(mem.load8(0x48) == 0x01 && mem.load8(0x4F) == 0x08,
                 "a 64-bit store is big-endian");

    mem.store16(0x50, 0xBEEFu);
    test::expect(mem.load16(0x50) == 0xBEEFu, "load16 round-trips");
    test::expect(mem.load8(0x50) == 0xBE, "16-bit high byte comes first");

    mem.unmap();
}

void test_unaligned() {
    aotps3::GuestMemory mem(kSize);
    test::expect(mem.map(), "map() succeeds");

    mem.store32(0x101, 0xDEADBEEFu);
    test::expect(mem.load32(0x101) == 0xDEADBEEFu, "unaligned 32-bit load");
    test::expect(mem.load8(0x101) == 0xDE, "unaligned store keeps byte order");
    test::expect(mem.load8(0x104) == 0xEF, "unaligned store ends at the right byte");

    const std::uint8_t pattern[7] = {1, 2, 3, 4, 5, 6, 7};
    mem.store_bytes(0x203, pattern, sizeof pattern);
    std::uint8_t readback[7] = {};
    mem.load_bytes(0x203, readback, sizeof readback);
    for (std::size_t i = 0; i < sizeof pattern; ++i) {
        test::expect(readback[i] == pattern[i], "load_bytes/store_bytes round-trip");
    }

    mem.unmap();
}

void test_boundaries() {
    aotps3::GuestMemory mem(kSize);
    test::expect(mem.map(), "map() succeeds");

    // One 64-bit store across a granule boundary commits both granules.
    mem.store64(aotps3::kGuestCommitGranule - 4, 0xAABBCCDDEEFF0011ull);
    test::expect(mem.resident_bytes() == 2 * aotps3::kGuestCommitGranule,
                 "a store across a granule commits both granules");
    test::expect(mem.load64(aotps3::kGuestCommitGranule - 4) == 0xAABBCCDDEEFF0011ull,
                 "a store across a granule round-trips");

    mem.store32(kSize - 4, 0xCAFEBABEu);
    test::expect(mem.load32(kSize - 4) == 0xCAFEBABEu, "the last word is writable");

    // A granule-misaligned buffer of 300 bytes spans several granules.
    std::uint8_t buffer[300];
    for (std::size_t i = 0; i < sizeof buffer; ++i) {
        buffer[i] = static_cast<std::uint8_t>(i & 0xFFu);
    }
    mem.store_bytes(0xFF00, buffer, sizeof buffer);
    std::uint8_t readback[300] = {};
    mem.load_bytes(0xFF00, readback, sizeof readback);
    bool same = true;
    for (std::size_t i = 0; i < sizeof buffer; ++i) {
        same = same && (readback[i] == buffer[i]);
    }
    test::expect(same, "a multi-granule byte copy round-trips");

    mem.unmap();
}

} // namespace

int main() {
    test_reservation();
    test_lazy_commit_and_endianness();
    test_unaligned();
    test_boundaries();
    return test::finish("mem.guest_memory");
}
