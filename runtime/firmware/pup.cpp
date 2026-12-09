// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// PUP and SELF structure readers. Read-only: the app can tell the user what a
// firmware update contains and whether a segment digest matches a key the user
// supplied. It never decrypts, because no Sony key exists in this project.

#include "aotps3/firmware.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <string>
#include <vector>

#include "aotps3/crypto.h"

namespace aotps3::firmware {
namespace {

constexpr std::uint64_t kPupHeaderBytes = 0x30;
constexpr std::uint64_t kPupSegmentEntry = 0x20;
constexpr std::uint64_t kPupDigestEntry = 0x20;
constexpr std::uint64_t kPupTableOffset = 0x30;
constexpr std::uint64_t kMaxSegments = 4096;
constexpr std::uint64_t kMaxSelfEntries = 64;
constexpr std::uint64_t kSelfHeaderBytes = 0x20;
constexpr std::uint64_t kSelfEntryBytes = 0x20;

bool read_exact(int fd, std::uint64_t offset, void* buffer, std::size_t length) {
    auto* out = static_cast<std::uint8_t*>(buffer);
    std::size_t done = 0;
    while (done < length) {
        const ssize_t n = ::pread(fd, out + done, length - done, static_cast<off_t>(offset + done));
        if (n <= 0) {
            return false;
        }
        done += static_cast<std::size_t>(n);
    }
    return true;
}

std::uint32_t be32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

std::uint32_t le32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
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
    case Status::io_error: return "the file could not be read";
    case Status::not_pup: return "not a PS3 update package (no SCEUF magic)";
    case Status::bad_pup: return "the update package header is malformed";
    case Status::not_self: return "not a SELF module (no SCE magic)";
    case Status::bad_self: return "the SELF header is malformed";
    case Status::too_large: return "a declared size is larger than the file or the limit";
    }
    return "unknown";
}

const char* segment_name(std::uint64_t id) noexcept {
    switch (id) {
    case 0x100: return "version.txt";
    case 0x101: return "license.xml";
    case 0x102: return "spu_tokens (updater data)";
    case 0x103: return "update_flags.txt";
    case 0x200: return "ps3swu.self";
    case 0x201: return "vsh.tar";
    case 0x300: return "pkg (system modules)";
    default: return nullptr;
    }
}

Status inspect_pup_fd(int fd, PupInfo* out, std::string* error) {
    if (out == nullptr) {
        return fail(Status::io_error, error, "no output buffer");
    }
    *out = PupInfo{};

    struct stat st {};
    if (::fstat(fd, &st) != 0 || st.st_size <= 0) {
        return fail(Status::io_error, error, "cannot size the file");
    }
    const auto file_size = static_cast<std::uint64_t>(st.st_size);

    std::uint8_t header[kPupHeaderBytes] {};
    if (!read_exact(fd, 0, header, sizeof header)) {
        return fail(Status::io_error, error, "cannot read the header");
    }
    if (std::memcmp(header, "SCEUF", 5) != 0) {
        return fail(Status::not_pup, error, "expected SCEUF at offset 0");
    }

    const std::uint64_t segments = be64(&header[0x18]);
    const std::uint64_t header_length = be64(&header[0x20]);
    const std::uint64_t data_length = be64(&header[0x28]);
    if (segments == 0 || segments > kMaxSegments) {
        return fail(Status::bad_pup, error, "implausible segment count");
    }
    if (header_length < kPupTableOffset + kPupSegmentEntry * segments ||
        header_length > file_size) {
        return fail(Status::bad_pup, error, "header length does not match the segment table");
    }
    if (data_length > file_size || header_length + data_length > file_size) {
        return fail(Status::too_large, error, "data length runs past the end of the file");
    }

    out->package_version = be64(&header[0x08]);
    out->image_version = be64(&header[0x10]);
    out->header_length = header_length;
    out->data_length = data_length;

    std::vector<std::uint8_t> table(static_cast<std::size_t>(kPupSegmentEntry * segments));
    if (!read_exact(fd, kPupTableOffset, table.data(), table.size())) {
        return fail(Status::io_error, error, "cannot read the segment table");
    }

    out->segments.reserve(static_cast<std::size_t>(segments));
    for (std::uint64_t i = 0; i < segments; ++i) {
        const std::uint8_t* entry = table.data() + kPupSegmentEntry * i;
        Segment segment;
        segment.id = be64(entry);
        segment.offset = be64(entry + 0x08);
        segment.size = be64(entry + 0x10);
        segment.sign_algorithm = be32(entry + 0x18);
        if (segment.offset > file_size || segment.size > file_size - segment.offset) {
            return fail(Status::too_large, error, "a segment runs past the end of the file");
        }
        out->segments.push_back(segment);
    }

    // The digest table follows the segment table; a digest entry has the same
    // id plus a 20-byte HMAC-SHA1 value. Match by id so a reordered table still
    // reports the truth.
    const std::uint64_t digest_offset = kPupTableOffset + kPupSegmentEntry * segments;
    std::vector<std::uint8_t> digests(static_cast<std::size_t>(kPupDigestEntry * segments));
    if (digest_offset + digests.size() > header_length) {
        return Status::ok; // no digest table claimed: segments stay unmarked
    }
    if (!read_exact(fd, digest_offset, digests.data(), digests.size())) {
        return Status::ok;
    }
    for (Segment& segment : out->segments) {
        for (std::uint64_t i = 0; i < segments; ++i) {
            const std::uint8_t* entry = digests.data() + kPupDigestEntry * i;
            if (be64(entry) == segment.id) {
                bool nonzero = false;
                for (int byte = 0; byte < 20; ++byte) {
                    if (entry[8 + static_cast<std::size_t>(byte)] != 0) {
                        nonzero = true;
                        break;
                    }
                }
                segment.digest_present = nonzero;
                break;
            }
        }
    }
    return Status::ok;
}

Status verify_segment_digest_fd(int fd, const PupInfo& pup, std::size_t index,
                               const std::uint8_t* key, std::size_t key_len,
                               std::string* error) {
    if (key == nullptr || key_len == 0) {
        return fail(Status::bad_pup, error, "no digest key was supplied");
    }
    if (index >= pup.segments.size()) {
        return fail(Status::bad_pup, error, "segment index out of range");
    }
    const Segment& segment = pup.segments[index];

    // Re-read the digest table entry for this segment.
    const std::uint64_t count = pup.segments.size();
    std::vector<std::uint8_t> digests(static_cast<std::size_t>(kPupDigestEntry * count));
    const std::uint64_t digest_offset = kPupTableOffset + kPupSegmentEntry * count;
    if (!read_exact(fd, digest_offset, digests.data(), digests.size())) {
        return fail(Status::io_error, error, "cannot read the digest table");
    }

    std::uint8_t expected[20] = {};
    bool found = false;
    for (std::uint64_t i = 0; i < count; ++i) {
        const std::uint8_t* entry = digests.data() + kPupDigestEntry * i;
        if (be64(entry) == segment.id) {
            std::memcpy(expected, entry + 8, 20);
            found = true;
            break;
        }
    }
    if (!found) {
        return fail(Status::bad_pup, error, "no digest for this segment");
    }

    if (segment.size > (std::uint64_t{1} << 31)) {
        return fail(Status::too_large, error, "segment is too large to hash in one buffer");
    }
    std::vector<std::uint8_t> data(static_cast<std::size_t>(segment.size));
    if (!data.empty() && !read_exact(fd, segment.offset, data.data(), data.size())) {
        return fail(Status::io_error, error, "cannot read the segment");
    }

    std::uint8_t actual[20];
    crypto::hmac_sha1(key, key_len, data.data(), data.size(), actual);
    if (std::memcmp(actual, expected, 20) != 0) {
        if (error != nullptr) {
            *error = "digest mismatch: expected " + crypto::hex(expected, 20) + ", got " +
                     crypto::hex(actual, 20);
        }
        return Status::bad_pup;
    }
    return Status::ok;
}

Status inspect_self(const std::uint8_t* data, std::size_t len, SelfInfo* out,
                    std::string* error) {
    if (out == nullptr) {
        return fail(Status::io_error, error, "no output buffer");
    }
    *out = SelfInfo{};
    if (data == nullptr || len < kSelfHeaderBytes) {
        return fail(Status::not_self, error, "buffer is too small for a SELF header");
    }
    if (std::memcmp(data, "SCE\0", 4) != 0) {
        return fail(Status::not_self, error, "expected SCE at offset 0");
    }

    out->version = be32(data + 0x04);
    out->header_type = static_cast<std::uint32_t>((static_cast<unsigned>(data[0x0A]) << 8) |
                                                  static_cast<unsigned>(data[0x0B]));
    const std::uint32_t metadata_offset = be32(data + 0x0C);
    out->header_length = be32(data + 0x10);
    out->data_length = be64(data + 0x14);

    if (out->header_length > len || metadata_offset >= out->header_length ||
        metadata_offset < kSelfHeaderBytes) {
        return fail(Status::bad_self, error, "header offsets are out of range");
    }

    const std::uint64_t available = out->header_length - metadata_offset;
    std::uint64_t count = available / kSelfEntryBytes;
    if (count > kMaxSelfEntries) {
        count = kMaxSelfEntries;
    }
    if (out->data_length > len) {
        return fail(Status::too_large, error, "data length runs past the buffer");
    }

    out->segments.reserve(static_cast<std::size_t>(count));
    for (std::uint64_t i = 0; i < count; ++i) {
        const std::uint8_t* entry = data + metadata_offset + kSelfEntryBytes * i;
        SelfSegment segment;
        segment.offset = be64(entry);
        segment.size = be64(entry + 0x08);
        const std::uint32_t compressed = be32(entry + 0x10);
        segment.encrypted = le32(entry + 0x1C) != 0 || be32(entry + 0x1C) != 0;
        segment.compressed = compressed != 0;
        if (segment.offset > len || segment.size > len - segment.offset) {
            out->segments.clear();
            return fail(Status::bad_self, error, "a control entry runs past the buffer");
        }
        out->segments.push_back(segment);
    }
    return Status::ok;
}

} // namespace aotps3::firmware
