// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

/// Guest memory core (plan P0.5).
///
/// Design rules, from docs/ARCHITECTURE.md §3.1:
///   * one contiguous 256 MB guest region, reserved PROT_NONE, committed lazily;
///   * guest address == base + vaddr, so a guest pointer is a host pointer plus
///     a constant;
///   * guard pages before and after the region, so an out-of-bounds guest
///     access faults instead of corrupting the host;
///   * all loads and stores go through big-endian accessors (include/aotps3/be.h);
///   * page-size agnostic: everything is expressed in host pages and 64 KB
///     commit granules, never in 4 KB assumptions.
///
/// Reads from memory that was never written return zero, as they do on the
/// console. The first write commits that granule. An address outside the
/// region is a hard fault: it is a lifter or HLE bug, and hiding it would move
/// the failure somewhere worse.

namespace aotps3 {

/// Size of the emulated XDR region: 256 MB, as on the console.
inline constexpr std::size_t kGuestMemorySize = std::size_t{256} * 1024 * 1024;

/// Commit granularity. Large enough that mprotect calls are rare, small enough
/// that a title that touches 3 MB does not commit 256 MB.
inline constexpr std::size_t kGuestCommitGranule = std::size_t{64} * 1024;

/// Guard size reserved before and after the guest region (rounded up to pages).
inline constexpr std::size_t kGuestGuardSize = std::size_t{64} * 1024;

/// Hard cap on a guest region size. Beyond this a 32-bit guest address cannot
/// index the region anyway.
inline constexpr std::size_t kGuestMaxSize = std::size_t{2} * 1024 * 1024 * 1024;

class GuestMemory {
public:
    /// Allocates bookkeeping only; call map() before any access.
    explicit GuestMemory(std::size_t size = kGuestMemorySize);
    ~GuestMemory();

    GuestMemory(const GuestMemory&) = delete;
    GuestMemory& operator=(const GuestMemory&) = delete;
    GuestMemory(GuestMemory&&) = delete;
    GuestMemory& operator=(GuestMemory&&) = delete;

    /// Reserve the region and its guard pages. Idempotent. False on failure.
    bool map() noexcept;

    /// Release the whole reservation. All host views become invalid.
    void unmap() noexcept;

    bool mapped() const noexcept { return reservation_ != nullptr; }

    /// Region size in bytes; guest virtual addresses are [0, size()).
    std::uint32_t size() const noexcept { return static_cast<std::uint32_t>(size_); }

    /// Bytes actually committed (writable). Used by the memory overlay.
    std::size_t resident_bytes() const noexcept;

    /// Bytes reserved, including both guard pages.
    std::size_t reserved_bytes() const noexcept { return reservation_size_; }

    /// True when [vaddr, vaddr + len) lies inside the guest region.
    bool in_range(std::uint32_t vaddr, std::size_t len) const noexcept;

    /// Host view for reading; commits the covered granules. Null if not mapped
    /// or the range is invalid (an invalid range is a hard fault).
    const std::uint8_t* read_view(std::uint32_t vaddr, std::size_t len) noexcept;

    /// Host view for writing; commits the covered granules.
    std::uint8_t* write_view(std::uint32_t vaddr, std::size_t len) noexcept;

    // Big-endian guest loads. Unaligned addresses are legal.
    std::uint8_t load8(std::uint32_t vaddr) const noexcept;
    std::uint16_t load16(std::uint32_t vaddr) const noexcept;
    std::uint32_t load32(std::uint32_t vaddr) const noexcept;
    std::uint64_t load64(std::uint32_t vaddr) const noexcept;

    // Big-endian guest stores. They commit the touched granules.
    void store8(std::uint32_t vaddr, std::uint8_t value) noexcept;
    void store16(std::uint32_t vaddr, std::uint16_t value) noexcept;
    void store32(std::uint32_t vaddr, std::uint32_t value) noexcept;
    void store64(std::uint32_t vaddr, std::uint64_t value) noexcept;

    /// Raw byte copies in guest order (DMA, memcpy, loaders).
    void load_bytes(std::uint32_t vaddr, void* dst, std::size_t len) noexcept;
    void store_bytes(std::uint32_t vaddr, const void* src, std::size_t len) noexcept;

private:
    bool is_committed(std::uint32_t vaddr) const noexcept;
    /// Commit every granule that [vaddr, vaddr + len) touches.
    bool commit_range(std::uint32_t vaddr, std::size_t len) noexcept;
    void check(std::uint32_t vaddr, std::size_t len, const char* what) const noexcept;

    std::size_t size_;
    std::uint8_t* reservation_ = nullptr;
    std::uint8_t* base_ = nullptr;
    std::size_t reservation_size_ = 0;
    /// Bitmap: one bit per commit granule.
    std::vector<std::uint8_t> committed_;
};

} // namespace aotps3
