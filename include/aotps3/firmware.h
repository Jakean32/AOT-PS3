// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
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

struct SelfSegment {
    std::uint64_t offset = 0;
    std::uint64_t size = 0;
    bool encrypted = false;
    bool compressed = false;
};

struct SelfInfo {
    std::uint32_t version = 0;
    std::uint32_t header_type = 0;
    std::uint32_t header_length = 0;
    std::uint64_t data_length = 0;
    std::vector<SelfSegment> segments;
};

/// Reads a SELF structure from a memory buffer. Structure only: the segments
/// stay encrypted unless the caller decrypted them elsewhere.
Status inspect_self(const std::uint8_t* data, std::size_t len, SelfInfo* out,
                    std::string* error = nullptr);

} // namespace aotps3::firmware
