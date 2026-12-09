// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#include "aotps3/disc.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <string_view>
#include <vector>

namespace aotps3::disc {
namespace {

constexpr std::uint32_t kSectorSize = 2048;
constexpr std::uint32_t kFirstDescriptorSector = 16;
constexpr std::uint32_t kMaxDescriptors = 32;
constexpr std::uint32_t kMaxDirectoryBytes = 1u << 20;
constexpr std::uint32_t kMaxSfoBytes = 1u << 20;

bool read_exact(int fd, std::uint64_t offset, void* buffer, std::size_t length) {
    auto* out = static_cast<std::uint8_t*>(buffer);
    std::size_t done = 0;
    while (done < length) {
        const ssize_t n = ::pread(fd, out + done, length - done,
                                  static_cast<off_t>(offset + done));
        if (n <= 0) {
            return false;
        }
        done += static_cast<std::size_t>(n);
    }
    return true;
}

std::uint16_t be16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}

std::uint32_t be32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

std::uint16_t le16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[0]) |
                                      (static_cast<std::uint16_t>(p[1]) << 8));
}

std::uint32_t le32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

/// Looks up one name in a directory extent. ISO9660 names are upper case and
/// versioned with ";1", which the reader strips before comparing.
bool find_in_directory(int fd, std::uint32_t extent, std::uint32_t size, const char* name,
                       std::uint32_t* out_extent, std::uint32_t* out_size) {
    if (size == 0 || size > kMaxDirectoryBytes) {
        return false;
    }
    std::vector<std::uint8_t> directory(size);
    if (!read_exact(fd, static_cast<std::uint64_t>(extent) * kSectorSize, directory.data(),
                    directory.size())) {
        return false;
    }

    const std::size_t wanted = std::strlen(name);
    std::size_t pos = 0;
    while (pos + 33 <= directory.size()) {
        const std::uint8_t record_len = directory[pos];
        if (record_len == 0) {
            // A zero length ends the records in this sector; continue with the next.
            pos = (pos / kSectorSize + 1) * kSectorSize;
            continue;
        }
        if (pos + record_len > directory.size()) {
            break;
        }
        const std::size_t name_len = directory[pos + 32];
        if (name_len > 0 && pos + 33 + name_len <= directory.size()) {
            const char* entry = reinterpret_cast<const char*>(&directory[pos + 33]);
            std::size_t compare_len = name_len;
            for (std::size_t i = 0; i < name_len; ++i) {
                if (entry[i] == ';') {
                    compare_len = i;
                    break;
                }
            }
            if (compare_len == wanted && std::memcmp(entry, name, wanted) == 0) {
                *out_extent = le32(&directory[pos + 2]);
                *out_size = le32(&directory[pos + 10]);
                return *out_extent != 0;
            }
        }
        pos += record_len;
    }
    return false;
}

/// PS3 SFO files exist in both byte orders in the wild; the header is normally
/// little-endian but the implementations that read it are not consistent. Try
/// one order, then the other, and accept the first whose offsets make sense.
struct SfoReader {
    const std::vector<std::uint8_t>& bytes;
    bool little_endian;

    std::uint16_t u16(const std::uint8_t* p) const { return little_endian ? le16(p) : be16(p); }

    std::uint32_t u32(const std::uint8_t* p) const { return little_endian ? le32(p) : be32(p); }

    void field(std::size_t entry, std::uint32_t key_table, std::uint32_t data_table,
               Info* info) const {
        if (entry + 16 > bytes.size()) {
            return;
        }
        const std::uint32_t key_offset = u16(&bytes[entry]);
        const std::uint32_t data_len = u32(&bytes[entry + 4]);
        const std::uint32_t data_offset = u32(&bytes[entry + 12]);

        const std::size_t key_pos = static_cast<std::size_t>(key_table) + key_offset;
        const std::size_t data_pos = static_cast<std::size_t>(data_table) + data_offset;
        if (key_pos >= bytes.size() || data_pos > bytes.size() ||
            data_len > bytes.size() - data_pos) {
            return;
        }

        const char* key = reinterpret_cast<const char*>(bytes.data() + key_pos);
        const std::size_t key_space = bytes.size() - key_pos;
        const std::size_t key_len = strnlen(key, key_space);
        if (key_len == key_space) {
            return;
        }

        std::string value(reinterpret_cast<const char*>(bytes.data() + data_pos), data_len);
        while (!value.empty() && value.back() == '\0') {
            value.pop_back();
        }

        const std::string_view name(key, key_len);
        if (name == "TITLE_ID") {
            info->title_id = value;
        } else if (name == "TITLE") {
            info->title = value;
        } else if (name == "APP_VER") {
            info->app_version = value;
        } else if (name == "VERSION") {
            info->system_version = value;
        }
    }

    bool parse(Info* info) const {
        if (bytes.size() < 20 || bytes[0] != 0 || bytes[1] != 'P' || bytes[2] != 'S' ||
            bytes[3] != 'F') {
            return false;
        }
        const std::uint32_t key_table = u32(&bytes[8]);
        const std::uint32_t data_table = u32(&bytes[12]);
        const std::uint32_t count = u32(&bytes[16]);
        if (count == 0 || count > 64 || key_table >= bytes.size() || data_table > bytes.size()) {
            return false;
        }
        *info = Info{};
        for (std::uint32_t i = 0; i < count; ++i) {
            field(20 + static_cast<std::size_t>(i) * 16, key_table, data_table, info);
        }
        return !info->title_id.empty();
    }
};

bool parse_sfo(const std::vector<std::uint8_t>& bytes, Info* info) {
    // Only the text fields come from the SFO; the image facts are already set.
    Info parsed;
    if (SfoReader{bytes, true}.parse(&parsed) || SfoReader{bytes, false}.parse(&parsed)) {
        info->title_id = parsed.title_id;
        info->title = parsed.title;
        info->app_version = parsed.app_version;
        info->system_version = parsed.system_version;
        return true;
    }
    return false;
}

} // namespace

const char* status_string(Status status) noexcept {
    switch (status) {
    case Status::ok: return "ok";
    case Status::io_error: return "the image could not be read";
    case Status::not_iso9660: return "not an ISO9660 image";
    case Status::not_ps3_disc: return "ISO9660, but no PS3_GAME directory";
    case Status::bad_sfo: return "PS3_GAME/PARAM.SFO is missing or malformed";
    }
    return "unknown";
}

Status probe_iso_fd(int fd, Info* out, std::string* error) {
    if (out == nullptr) {
        return Status::io_error;
    }
    *out = Info{};

    struct stat st {};
    if (::fstat(fd, &st) != 0) {
        if (error != nullptr) *error = "fstat failed";
        return Status::io_error;
    }
    if (st.st_size < 0) {
        if (error != nullptr) *error = "negative file size";
        return Status::io_error;
    }
    out->image_bytes = static_cast<std::uint64_t>(st.st_size);

    // The descriptor set starts at sector 16: a boot record, then the primary
    // volume descriptor, then a terminator. Anything else is not our disc.
    std::uint8_t pvd[kSectorSize] {};
    bool found_pvd = false;
    for (std::uint32_t i = 0; i < kMaxDescriptors; ++i) {
        const std::uint64_t offset =
            static_cast<std::uint64_t>(kFirstDescriptorSector + i) * kSectorSize;
        if (!read_exact(fd, offset, pvd, sizeof pvd)) {
            if (error != nullptr) *error = "image is too short for a volume descriptor";
            return Status::not_iso9660;
        }
        if (std::memcmp(&pvd[1], "CD001", 5) != 0) {
            if (error != nullptr) *error = "missing CD001 signature";
            return Status::not_iso9660;
        }
        if (pvd[0] == 1) {
            found_pvd = true;
            break;
        }
        if (pvd[0] == 255) {
            break;
        }
    }
    if (!found_pvd) {
        if (error != nullptr) *error = "no primary volume descriptor";
        return Status::not_iso9660;
    }

    // The root directory record sits at byte 156 of the primary descriptor.
    const std::uint32_t root_extent = le32(&pvd[156 + 2]);
    const std::uint32_t root_size = le32(&pvd[156 + 10]);

    std::uint32_t game_extent = 0;
    std::uint32_t game_size = 0;
    if (!find_in_directory(fd, root_extent, root_size, "PS3_GAME", &game_extent, &game_size)) {
        if (error != nullptr) *error = "no PS3_GAME directory in the root directory";
        return Status::not_ps3_disc;
    }

    std::uint32_t unused_extent = 0;
    std::uint32_t unused_size = 0;
    out->has_disc_sfb =
        find_in_directory(fd, root_extent, root_size, "PS3_DISC.SFB", &unused_extent, &unused_size);

    std::uint32_t sfo_extent = 0;
    std::uint32_t sfo_size = 0;
    if (!find_in_directory(fd, game_extent, game_size, "PARAM.SFO", &sfo_extent, &sfo_size)) {
        if (error != nullptr) *error = "no PARAM.SFO in PS3_GAME";
        return Status::bad_sfo;
    }
    if (sfo_size < 20 || sfo_size > kMaxSfoBytes) {
        if (error != nullptr) *error = "PARAM.SFO has an implausible size";
        return Status::bad_sfo;
    }

    std::vector<std::uint8_t> sfo(sfo_size);
    if (!read_exact(fd, static_cast<std::uint64_t>(sfo_extent) * kSectorSize, sfo.data(),
                    sfo.size())) {
        if (error != nullptr) *error = "cannot read PARAM.SFO";
        return Status::io_error;
    }
    if (!parse_sfo(sfo, out)) {
        if (error != nullptr) *error = "PARAM.SFO has no TITLE_ID";
        return Status::bad_sfo;
    }
    return Status::ok;
}

Status extract_file_fd(int fd, std::string_view path, std::vector<std::uint8_t>* out,
                       std::string* error, std::uint64_t max_bytes) {
    if (out == nullptr) {
        return Status::io_error;
    }
    out->clear();
    if (path.empty()) {
        if (error != nullptr) *error = "empty path";
        return Status::io_error;
    }

    // The volume descriptor is read again rather than cached: one pread of a
    // sector is cheaper than a handle whose lifetime must be managed.
    std::uint8_t pvd[kSectorSize] {};
    bool found_pvd = false;
    for (std::uint32_t i = 0; i < kMaxDescriptors; ++i) {
        const std::uint64_t offset =
            static_cast<std::uint64_t>(kFirstDescriptorSector + i) * kSectorSize;
        if (!read_exact(fd, offset, pvd, sizeof pvd)) {
            if (error != nullptr) *error = "cannot read a volume descriptor";
            return Status::not_iso9660;
        }
        if (std::memcmp(&pvd[1], "CD001", 5) != 0) {
            if (error != nullptr) *error = "missing CD001 signature";
            return Status::not_iso9660;
        }
        if (pvd[0] == 1) {
            found_pvd = true;
            break;
        }
        if (pvd[0] == 255) {
            break;
        }
    }
    if (!found_pvd) {
        if (error != nullptr) *error = "no primary volume descriptor";
        return Status::not_iso9660;
    }

    std::uint32_t extent = le32(&pvd[156 + 2]);
    std::uint32_t directory_size = le32(&pvd[156 + 10]);

    std::size_t start = 0;
    for (;;) {
        const std::size_t end = path.find('/', start);
        const std::string_view part = path.substr(
            start, end == std::string_view::npos ? std::string_view::npos : end - start);
        if (part.empty()) {
            if (error != nullptr) *error = "empty path component";
            return Status::io_error;
        }
        const std::string component(part);

        std::uint32_t next_extent = 0;
        std::uint32_t next_size = 0;
        if (!find_in_directory(fd, extent, directory_size, component.c_str(), &next_extent,
                               &next_size)) {
            if (error != nullptr) *error = "no " + std::string(part) + " on the disc";
            return Status::io_error;
        }
        if (end == std::string_view::npos) {
            if (next_size == 0) {
                if (error != nullptr) *error = "the file is empty";
                return Status::io_error;
            }
            if (next_size > max_bytes) {
                if (error != nullptr) *error = "the file is larger than the working limit";
                return Status::io_error;
            }
            out->resize(next_size);
            if (!read_exact(fd, static_cast<std::uint64_t>(next_extent) * kSectorSize, out->data(),
                            out->size())) {
                out->clear();
                if (error != nullptr) *error = "cannot read " + std::string(part);
                return Status::io_error;
            }
            return Status::ok;
        }
        extent = next_extent;
        directory_size = next_size;
        start = end + 1;
    }
}

} // namespace aotps3::disc
