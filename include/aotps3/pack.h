// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

/// `game.aotpkg` v1: the build output of `aotc` and the input of the app.
///
/// The container is a ZIP archive with stored (uncompressed) entries, written
/// deterministically: sorted names, fixed timestamps, no extra fields. Two
/// builds of the same pack produce identical bytes.
///
/// Contents (see docs/ARCHITECTURE.md §5):
///   manifest.json          this header as JSON, always the first entry
///   ppu/*.so               AOT PPU code
///   spu/*                  AOT SPU code and image inventory
///   shaders/*              SPIR-V variants
///   pipeline.bin           pipeline cache seed
///   patches/*.toml         per-title runtime patches
///   COVERAGE.json          predicted AOT/HLE/JIT split and known gaps
///
/// Integrity: every entry carries its ZIP CRC-32. manifest.json also carries
/// `payload_crc32`, a CRC-32 over the sorted (name, data) pairs, so a partial or
/// reordered rewrite is caught even if a per-entry CRC were recomputed.
///
/// The v1 writer is deliberately simple: stored entries only, no data
/// descriptors, no ZIP64. A pack above 2 GiB is refused, not half-written.

namespace aotps3::pack {

inline constexpr std::uint32_t kSchemaVersion = 1;
inline constexpr const char* kManifestEntry = "manifest.json";
inline constexpr const char* kAbi = "arm64-v8a";
inline constexpr std::uint64_t kMaxEntryBytes = std::uint64_t{1} << 31;
inline constexpr std::uint32_t kMaxEntries = 4096;

struct Manifest {
    std::uint32_t schema = kSchemaVersion;
    std::string title_id;    ///< e.g. "BLUS30123"
    std::string title;
    std::string toolchain_id; ///< aotps3::toolchain_id() of the build that wrote it
    std::string abi = kAbi;
    std::string created;      ///< ISO-8601 UTC, from SOURCE_DATE_EPOCH when set
    std::uint32_t entry_count = 0;
    std::uint32_t payload_crc32 = 0;
};

struct Entry {
    std::string name; ///< forward slashes, relative, no ".." segment
    std::vector<std::uint8_t> data;
};

struct Pack {
    Manifest manifest;
    std::vector<Entry> entries; ///< payload only; manifest.json is not repeated here

    const Entry* find(std::string_view name) const noexcept;
};

enum class Status {
    ok,
    io_error,          ///< file could not be read or written
    bad_format,        ///< not a v1 pack, truncated, or entry names are invalid
    bad_checksum,      ///< CRC mismatch
    unsupported,       ///< valid ZIP, but compressed or otherwise outside v1
    invalid_pack,      ///< manifest is missing or a field is out of range
    toolchain_mismatch ///< pack was built by another engine build
};

const char* status_string(Status status) noexcept;

/// CRC-32 (IEEE 802.3, reflected), chainable: pass the previous result as seed.
std::uint32_t crc32(const std::uint8_t* data, std::size_t len, std::uint32_t seed = 0) noexcept;

/// Writes a complete pack. Fills `entry_count` and `payload_crc32` itself and
/// sorts the entries by name. On failure no file is left behind.
Status write_pack(const std::filesystem::path& path, Manifest manifest, std::vector<Entry> entries,
                  std::string* error = nullptr);

/// Reads and fully validates a pack (structure, CRCs, manifest fields).
/// `out` may be null to validate without keeping the contents.
Status read_pack(const std::filesystem::path& path, Pack* out, std::string* error = nullptr);

/// read_pack plus an exact match of the manifest's toolchain id. A pack from a
/// different engine build must refuse to load, not crash at a random guest PC.
Status verify_pack(const std::filesystem::path& path, std::string_view expected_toolchain_id,
                   Pack* out, std::string* error = nullptr);

/// True when `name` is a safe, relative archive path.
bool is_valid_entry_name(std::string_view name) noexcept;

/// True when `title_id` has the console's shape: uppercase letters, digits,
/// '_' or '-', one to sixteen of them (e.g. "BLUS30123").
bool is_valid_title_id(std::string_view title_id) noexcept;

/// Renders a fixed-width ISO-8601 UTC timestamp; `SOURCE_DATE_EPOCH` when set,
/// otherwise 1980-01-01T00:00:00Z so builds stay reproducible.
std::string build_timestamp() noexcept;

} // namespace aotps3::pack
