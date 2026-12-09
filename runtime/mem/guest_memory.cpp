// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#include "aotps3/mem.h"

#include <sys/mman.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "aotps3/be.h"

#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif

namespace aotps3 {
namespace {

std::size_t host_page_size() noexcept {
    const long value = ::sysconf(_SC_PAGESIZE);
    return value > 0 ? static_cast<std::size_t>(value) : std::size_t{4096};
}

std::size_t round_up(std::size_t value, std::size_t alignment) noexcept {
    return ((value + alignment - 1) / alignment) * alignment;
}

[[noreturn]] void die_with(const char* message) noexcept {
    std::fprintf(stderr, "aotps3: guest memory: %s\n", message);
    std::abort();
}

[[noreturn]] void fault(const char* what, std::uint32_t vaddr, std::size_t len) noexcept {
    std::fprintf(stderr,
                 "aotps3: guest memory fault in %s: address 0x%08X, %zu byte(s), "
                 "region is 0x%08X bytes\n",
                 what, static_cast<unsigned>(vaddr), len, static_cast<unsigned>(kGuestMemorySize));
    std::abort();
}

} // namespace

GuestMemory::GuestMemory(std::size_t size) : size_(size) {
    if (size_ < kGuestCommitGranule || size_ > kGuestMaxSize) {
        std::fprintf(stderr, "aotps3: guest memory: invalid size %zu\n", size_);
        std::abort();
    }
    const std::size_t granules = (size_ + kGuestCommitGranule - 1) / kGuestCommitGranule;
    committed_.assign((granules + 7) / 8, 0);
    reservation_size_ = round_up(size_, host_page_size()) + 2 * round_up(kGuestGuardSize, host_page_size());
}

GuestMemory::~GuestMemory() { unmap(); }

bool GuestMemory::map() noexcept {
    if (mapped()) {
        return true;
    }

    const std::size_t page = host_page_size();
    const std::size_t guard = round_up(kGuestGuardSize, page);
    const std::size_t body = round_up(size_, page);
    const std::size_t total = guard * 2 + body;

    void* p = ::mmap(nullptr, total, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) {
        std::fprintf(stderr, "aotps3: guest memory: mmap of %zu bytes failed\n", total);
        return false;
    }

    reservation_ = static_cast<std::uint8_t*>(p);
    base_ = reservation_ + guard;
    reservation_size_ = total;
    std::memset(committed_.data(), 0, committed_.size());
    return true;
}

void GuestMemory::unmap() noexcept {
    if (reservation_ == nullptr) {
        return;
    }
    ::munmap(reservation_, reservation_size_);
    reservation_ = nullptr;
    base_ = nullptr;
    reservation_size_ = 0;
}

bool GuestMemory::in_range(std::uint32_t vaddr, std::size_t len) const noexcept {
    return static_cast<std::uint64_t>(vaddr) + len <= size_;
}

void GuestMemory::check(std::uint32_t vaddr, std::size_t len, const char* what) const noexcept {
    if (!in_range(vaddr, len)) {
        fault(what, vaddr, len);
    }
    if (!mapped()) {
        die_with("access before map()");
    }
}

bool GuestMemory::is_committed(std::uint32_t vaddr) const noexcept {
    const std::size_t granule = vaddr / kGuestCommitGranule;
    return (committed_[granule / 8] >> (granule % 8)) != 0;
}

bool GuestMemory::commit_range(std::uint32_t vaddr, std::size_t len) noexcept {
    const std::size_t first = vaddr / kGuestCommitGranule;
    const std::size_t last = (static_cast<std::size_t>(vaddr) + len - 1) / kGuestCommitGranule;

    for (std::size_t granule = first; granule <= last; ++granule) {
        if (is_committed(static_cast<std::uint32_t>(granule * kGuestCommitGranule))) {
            continue;
        }
        const std::size_t offset = granule * kGuestCommitGranule;
        const std::size_t chunk = (size_ - offset) < kGuestCommitGranule ? (size_ - offset)
                                                                        : kGuestCommitGranule;
        if (::mprotect(base_ + offset, chunk, PROT_READ | PROT_WRITE) != 0) {
            std::fprintf(stderr, "aotps3: guest memory: commit at 0x%08zX failed\n", offset);
            return false;
        }
        committed_[granule / 8] = static_cast<std::uint8_t>(committed_[granule / 8] |
                                                            static_cast<std::uint8_t>(1u << (granule % 8)));
    }
    return true;
}

std::size_t GuestMemory::resident_bytes() const noexcept {
    std::size_t bytes = 0;
    for (std::size_t granule = 0; granule < committed_.size() * 8; ++granule) {
        if ((committed_[granule / 8] >> (granule % 8)) != 0) {
            const std::size_t offset = granule * kGuestCommitGranule;
            bytes += (size_ - offset) < kGuestCommitGranule ? (size_ - offset) : kGuestCommitGranule;
        }
    }
    return bytes;
}

const std::uint8_t* GuestMemory::read_view(std::uint32_t vaddr, std::size_t len) noexcept {
    if (len == 0) {
        return base_;
    }
    check(vaddr, len, "read");
    if (!commit_range(vaddr, len)) {
        die_with("commit failed");
    }
    return base_ + vaddr;
}

std::uint8_t* GuestMemory::write_view(std::uint32_t vaddr, std::size_t len) noexcept {
    if (len == 0) {
        return base_;
    }
    check(vaddr, len, "write");
    if (!commit_range(vaddr, len)) {
        die_with("commit failed");
    }
    return base_ + vaddr;
}

std::uint8_t GuestMemory::load8(std::uint32_t vaddr) const noexcept {
    check(vaddr, 1, "load8");
    return is_committed(vaddr) ? base_[vaddr] : std::uint8_t{0};
}

std::uint16_t GuestMemory::load16(std::uint32_t vaddr) const noexcept {
    check(vaddr, 2, "load16");
    if (!is_committed(vaddr) || !is_committed(vaddr + 1)) {
        return 0;
    }
    return be::load16(base_ + vaddr);
}

std::uint32_t GuestMemory::load32(std::uint32_t vaddr) const noexcept {
    check(vaddr, 4, "load32");
    if (!is_committed(vaddr) || !is_committed(vaddr + 3)) {
        return 0;
    }
    return be::load32(base_ + vaddr);
}

std::uint64_t GuestMemory::load64(std::uint32_t vaddr) const noexcept {
    check(vaddr, 8, "load64");
    if (!is_committed(vaddr) || !is_committed(vaddr + 7)) {
        return 0;
    }
    return be::load64(base_ + vaddr);
}

void GuestMemory::store8(std::uint32_t vaddr, std::uint8_t value) noexcept {
    check(vaddr, 1, "store8");
    if (!commit_range(vaddr, 1)) {
        die_with("commit failed");
    }
    base_[vaddr] = value;
}

void GuestMemory::store16(std::uint32_t vaddr, std::uint16_t value) noexcept {
    check(vaddr, 2, "store16");
    if (!commit_range(vaddr, 2)) {
        die_with("commit failed");
    }
    be::store16(base_ + vaddr, value);
}

void GuestMemory::store32(std::uint32_t vaddr, std::uint32_t value) noexcept {
    check(vaddr, 4, "store32");
    if (!commit_range(vaddr, 4)) {
        die_with("commit failed");
    }
    be::store32(base_ + vaddr, value);
}

void GuestMemory::store64(std::uint32_t vaddr, std::uint64_t value) noexcept {
    check(vaddr, 8, "store64");
    if (!commit_range(vaddr, 8)) {
        die_with("commit failed");
    }
    be::store64(base_ + vaddr, value);
}

void GuestMemory::load_bytes(std::uint32_t vaddr, void* dst, std::size_t len) noexcept {
    if (len == 0) {
        return;
    }
    const std::uint8_t* src = read_view(vaddr, len);
    std::memcpy(dst, src, len);
}

void GuestMemory::store_bytes(std::uint32_t vaddr, const void* src, std::size_t len) noexcept {
    if (len == 0) {
        return;
    }
    std::uint8_t* dst = write_view(vaddr, len);
    std::memcpy(dst, src, len);
}

} // namespace aotps3
