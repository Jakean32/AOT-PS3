// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/// PS3 firmware containers: the update package (`.PUP`) and the SELF module.
///
/// Both formats are public structure and private keys. This module reads the
/// structure: it never decrypts, never unpacks and never writes. The digest
/// check below uses a key that the caller must supply, because the project
/// ships no Sony key material (see docs/LEGAL.md).
///
/// Layouts follow the published PS3 developer wiki description:
///   PUP  header 0x30 (magic "SCEUF\0\0\0", big-endian u64 fields), then a
///        0x20-byte segment table, a 0x20-byte digest table, a 0x14 header
///        digest and 0x0C padding.
///   SELF header 0x20 (magic "SCE\0", version, key revision, header type,
///        metadata offset, header length, data length), then 0x20-byte
///        control entries.

namespace aotps3::firmware {

enum class Status {
    ok,
    io_error,     ///< the file could not be read
    not_pup,      ///< no "SCEUF" magic
    bad_pup,      ///< magic is right, the header or tables are not
    not_self,     ///< no "SCE" magic
    bad_self,     ///< magic is right, the header is not
    too_large     ///< a declared size exceeds the file or the limit
};

const char* status_string(Status status) noexcept;

struct Segment {
    std::uint64_t id = 0;
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    std::uint32_t sign_algorithm = 0;
    bool digest_present = false;
};

struct PupInfo {
    std::uint64_t package_version = 0;
    std::uint64_t image_version = 0;
    std::uint64_t header_length = 0;
    std::uint64_t data_length = 0;
    std::vector<Segment> segments;
};

/// Reads the PUP header and both tables from `fd`. No decryption.
Status inspect_pup_fd(int fd, PupInfo* out, std::string* error = nullptr);

/// Published name of a PUP segment id, or nullptr when unknown.
const char* segment_name(std::uint64_t id) noexcept;

/// Checks one segment against its HMAC-SHA1 entry in the digest table.
/// `key` is the caller's own PUP digest key; the project supplies none.
/// Returns Status::ok when the digest matches, Status::bad_pup when it does not.
Status verify_segment_digest_fd(int fd, const PupInfo& pup, std::size_t index,
                               const std::uint8_t* key, std::size_t key_len,
                               std::string* error = nullptr);

/// One entry of the segment table. The layout follows the published SELF
/// description and RPCS3's reader: stored offset, stored size, compression
/// (1 = plain, 2 = zlib), one unused word, then the encryption status
/// (0 = not requested, 1 = encrypted, 2 = encryption requested).
struct SelfSegment {
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    std::uint32_t compression = 1;
    std::uint64_t encryption = 0;

    [[nodiscard]] bool compressed() const noexcept { return compression == 2; }
    [[nodiscard]] bool encrypted() const noexcept { return encryption == 1 || encryption == 2; }
};

struct SelfInfo {
    std::uint32_t version = 0;
    std::uint32_t flags = 0;         ///< se_flags; bit 0x8000 marks a debug SELF
    std::uint32_t header_type = 0;   ///< se_type
    std::uint64_t metadata_offset = 0;
    std::uint64_t header_length = 0; ///< se_hsize
    std::uint64_t data_length = 0;   ///< se_esize
    std::uint32_t program_type = 0;  ///< from the program identification header
    std::uint64_t sce_version = 0;
    bool elf64 = true;
    std::uint32_t program_headers = 0;
    std::vector<SelfSegment> segments;

    [[nodiscard]] bool is_debug() const noexcept { return (flags & 0x8000u) != 0; }
};

/// Reads a SELF structure from a memory buffer. Structure only: the segments
/// stay encrypted unless the caller decrypts them.
Status inspect_self(const std::uint8_t* data, std::size_t len, SelfInfo* out,
                    std::string* error = nullptr);

/// The keys a user supplies for their own media. The app contains none.
///
/// `erk` (32 bytes) and `riv` (16 bytes) are the per-keyset values that decrypt
/// the SELF metadata block; they are the "ERK" and "RIV" columns of the public
/// keyset tables. The format the app reads is plain text:
///
///     # my keys
///     erk = 00112233...            (64 hex digits)
///     riv = 00112233...            (32 hex digits)
///
/// Nothing else is required, and a file with a missing or short value is
/// refused rather than half-used.
struct Keys {
    std::uint8_t erk[32] = {};
    std::uint8_t riv[16] = {};
    bool have_self_keys = false;
};

/// Parses the text above. Unknown keys are ignored so one file can hold more.
Status parse_keys(std::string_view text, Keys* out, std::string* error = nullptr);

/// Reads and parses a keys file. A missing file is `io_error`.
Status load_keys_file(const std::string& path, Keys* out, std::string* error = nullptr);

/// Decrypts a SELF container into a plain ELF image, the way RPCS3 does it:
/// the 0x40-byte metadata block with AES-256-CBC (ERK/RIV), the metadata table
/// with AES-128-CTR, and every encrypted section with AES-128-CTR under its own
/// key and IV. Compressed sections are inflated; the ELF header, program
/// headers and section headers are copied from the container.
///
/// Needs `keys.have_self_keys` unless the container is a debug SELF. Without
/// keys the function fails with `bad_self` and a message that says so; it never
/// guesses. `out_elf` is only replaced on success.
Status unwrap_self(const std::uint8_t* data, std::size_t len, const Keys& keys,
                   std::vector<std::uint8_t>* out_elf, std::string* error = nullptr);

/// Copies one PUP segment's stored bytes to a file. PUP segments are not
/// encrypted at this level: they hold SELF containers and tar data, which
/// `unwrap_self` handles afterwards.
Status extract_pup_segment_fd(int fd, const PupInfo& pup, std::size_t index,
                              const std::string& out_path, std::string* error = nullptr);

} // namespace aotps3::firmware
