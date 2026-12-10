// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// SELF container reader and decrypter.
//
// The layout and the decryption steps follow the published PS3 documentation
// and the same order RPCS3 uses:
//
//   1. the 0x40-byte metadata block is AES-256-CBC ciphertext under the
//      keyset's 32-byte ERK and 16-byte RIV;
//   2. the metadata table (header, section headers, key table) is then
//      AES-128-CTR ciphertext under the key and IV inside that block;
//   3. each data section with `encrypted == 3` is AES-128-CTR ciphertext under
//      a key and an IV taken from the decrypted key table;
//   4. the plaintext ELF header, program headers and section headers are
//      already in the container, and a compressed section is a zlib stream.
//
// The keys are the user's. This file contains no key material, and no code
// from another implementation: only the format is shared.

#include "aotps3/firmware.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "aotps3/crypto.h"
#include "aotps3/inflate.h"

namespace aotps3::firmware {
namespace {

constexpr std::uint64_t kSceHeader = 0x20;
constexpr std::uint64_t kExtHeader = 0x50;
constexpr std::uint64_t kMetaInfo = 0x40;
constexpr std::uint64_t kMetaHeader = 0x20;
constexpr std::uint64_t kMetaSection = 0x30;
constexpr std::uint64_t kSegmentEntry = 0x20;
constexpr std::uint64_t kMaxSelfEntries = 256;
constexpr std::uint64_t kMaxSections = 512;
constexpr std::uint64_t kMaxKeys = 512;
constexpr std::uint64_t kMaxElfBytes = std::uint64_t{512} << 20;

std::uint32_t be32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

std::uint16_t be16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>((static_cast<unsigned>(p[0]) << 8) |
                                      static_cast<unsigned>(p[1]));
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

bool in_bounds(std::uint64_t offset, std::uint64_t size, std::size_t len) noexcept {
    return offset <= len && size <= len - offset;
}

struct MetaSection {
    std::uint64_t data_offset = 0;
    std::uint64_t data_size = 0;
    std::uint32_t type = 0;
    std::uint32_t program_idx = 0;
    std::uint32_t encrypted = 0;
    std::uint32_t key_idx = 0;
    std::uint32_t iv_idx = 0;
    std::uint32_t compressed = 0;
};

void parse_meta_section(const std::uint8_t* p, MetaSection* out) noexcept {
    out->data_offset = be64(p);
    out->data_size = be64(p + 0x08);
    out->type = be32(p + 0x10);
    out->program_idx = be32(p + 0x14);
    // 0x18 is "hashed", 0x1C is "sha1_idx".
    out->encrypted = be32(p + 0x20);
    out->key_idx = be32(p + 0x24);
    out->iv_idx = be32(p + 0x28);
    out->compressed = be32(p + 0x2C);
}

int hex_nibble(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool hex_bytes(std::string_view text, std::uint8_t* out, std::size_t len) {
    if (text.size() != len * 2) {
        return false;
    }
    for (std::size_t i = 0; i < len; ++i) {
        const int hi = hex_nibble(text[i * 2]);
        const int lo = hex_nibble(text[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return true;
}

std::string trim(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t' || text[begin] == '\r')) {
        ++begin;
    }
    while (end > begin &&
           (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\r')) {
        --end;
    }
    return std::string(text.substr(begin, end - begin));
}

} // namespace

Status inspect_self(const std::uint8_t* data, std::size_t len, SelfInfo* out,
                    std::string* error) {
    if (out == nullptr) {
        return fail(Status::io_error, error, "no output buffer");
    }
    *out = SelfInfo{};
    if (data == nullptr || len < kSceHeader + kExtHeader) {
        return fail(Status::not_self, error, "buffer is too small for a SELF header");
    }
    if (std::memcmp(data, "SCE\0", 4) != 0) {
        return fail(Status::not_self, error, "expected SCE at offset 0");
    }

    out->version = be32(data + 0x04);
    out->flags = (static_cast<std::uint32_t>(data[0x08]) << 8) | data[0x09];
    out->header_type = (static_cast<std::uint32_t>(data[0x0A]) << 8) | data[0x0B];
    out->metadata_offset = be32(data + 0x0C);
    out->header_length = be64(data + 0x10);
    out->data_length = be64(data + 0x18);

    if (out->header_length > len || out->header_length < kSceHeader + kExtHeader) {
        return fail(Status::bad_self, error, "the header size is outside the file");
    }
    if (out->metadata_offset >= out->header_length) {
        return fail(Status::bad_self, error, "the metadata offset is outside the header");
    }

    const std::uint8_t* ext = data + kSceHeader;
    const std::uint64_t prog_id_offset = be64(ext + 0x08);
    const std::uint64_t ehdr_offset = be64(ext + 0x10);
    const std::uint64_t phdr_offset = be64(ext + 0x18);
    const std::uint64_t seg_ext_offset = be64(ext + 0x28);

    if (!in_bounds(prog_id_offset, 0x20, len) || !in_bounds(ehdr_offset, 0x40, len)) {
        return fail(Status::bad_self, error, "the program header or ELF header is outside the file");
    }

    // Program identification header: authority, vendor, program type at +0x0C,
    // SCE version at +0x10.
    out->program_type = be32(data + prog_id_offset + 0x0C);
    out->sce_version = be64(data + prog_id_offset + 0x10);

    const std::uint8_t* ehdr = data + ehdr_offset;
    out->elf64 = ehdr[0x04] == 2;
    out->program_headers = be16(ehdr + (out->elf64 ? 0x38 : 0x2C));
    const std::uint64_t phdr_entry = out->elf64 ? 0x38 : 0x20;
    if (out->program_headers > kMaxSelfEntries) {
        return fail(Status::bad_self, error, "implausible program-header count");
    }
    if (out->program_headers > 0 &&
        !in_bounds(phdr_offset, out->program_headers * phdr_entry, len)) {
        return fail(Status::bad_self, error, "the program header table is outside the file");
    }

    if (out->program_headers > 0) {
        if (!in_bounds(seg_ext_offset, out->program_headers * kSegmentEntry, len)) {
            return fail(Status::bad_self, error, "the segment table is outside the file");
        }
        out->segments.reserve(out->program_headers);
        for (std::uint32_t i = 0; i < out->program_headers; ++i) {
            const std::uint8_t* entry = data + seg_ext_offset + kSegmentEntry * i;
            SelfSegment segment;
            segment.offset = be64(entry);
            segment.size = be64(entry + 0x08);
            segment.compression = be32(entry + 0x10);
            segment.encryption = be64(entry + 0x18);
            if (segment.size > 0 && !in_bounds(segment.offset, segment.size, len)) {
                out->segments.clear();
                return fail(Status::bad_self, error, "a segment runs past the end of the file");
            }
            out->segments.push_back(segment);
        }
    }
    return Status::ok;
}

Status parse_keys(std::string_view text, Keys* out, std::string* error) {
    if (out == nullptr) {
        return fail(Status::io_error, error, "no output buffer");
    }
    Keys keys;
    bool have_erk = false;
    bool have_riv = false;

    std::size_t pos = 0;
    while (pos <= text.size()) {
        const std::size_t end = text.find('\n', pos);
        const std::string line = trim(
            text.substr(pos, end == std::string_view::npos ? std::string_view::npos : end - pos));
        pos = (end == std::string_view::npos) ? text.size() + 1 : end + 1;

        if (line.empty() || line[0] == '#') {
            continue;
        }
        const std::size_t equals = line.find('=');
        if (equals == std::string::npos) {
            if (error != nullptr) {
                *error = "expected 'name = value' in the keys file: " + line;
            }
            return Status::bad_self;
        }
        const std::string name = trim(std::string_view(line).substr(0, equals));
        const std::string value = trim(std::string_view(line).substr(equals + 1));

        if (name == "erk") {
            if (!hex_bytes(value, keys.erk, sizeof keys.erk)) {
                return fail(Status::bad_self, error, "erk must be 64 hex digits");
            }
            have_erk = true;
        } else if (name == "riv") {
            if (!hex_bytes(value, keys.riv, sizeof keys.riv)) {
                return fail(Status::bad_self, error, "riv must be 32 hex digits");
            }
            have_riv = true;
        }
        // Any other name belongs to a tool this app does not use. Ignoring it
        // lets one file serve several tools without the app misreading it.
    }

    if (!have_erk || !have_riv) {
        return fail(Status::bad_self, error, "the keys file needs both 'erk' and 'riv'");
    }
    keys.have_self_keys = true;
    *out = keys;
    return Status::ok;
}

Status load_keys_file(const std::string& path, Keys* out, std::string* error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return fail(Status::io_error, error, "cannot open the keys file");
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in.good() && !in.eof()) {
        return fail(Status::io_error, error, "cannot read the keys file");
    }
    if (text.size() > 65536) {
        return fail(Status::bad_self, error, "the keys file is too large");
    }
    return parse_keys(text, out, error);
}

Status unwrap_self(const std::uint8_t* data, std::size_t len, const Keys& keys,
                   std::vector<std::uint8_t>* out_elf, std::string* error) {
    if (out_elf == nullptr) {
        return fail(Status::io_error, error, "no output buffer");
    }

    SelfInfo self;
    Status status = inspect_self(data, len, &self, error);
    if (status != Status::ok) {
        return status;
    }

    const std::uint8_t* ext = data + kSceHeader;
    const std::uint64_t ehdr_offset = be64(ext + 0x10);
    const std::uint64_t phdr_offset = be64(ext + 0x18);
    const std::uint64_t shdr_offset = be64(ext + 0x20);

    const std::uint8_t* ehdr = data + ehdr_offset;
    if (!self.elf64) {
        return fail(Status::bad_self, error,
                    "a 32-bit SELF is not supported; PS3 executables are ELF64");
    }
    const std::uint64_t ehdr_size = be16(ehdr + 0x34);
    const std::uint64_t phdr_size = be16(ehdr + 0x36);
    const std::uint64_t phnum = be16(ehdr + 0x38);
    const std::uint64_t shdr_size = be16(ehdr + 0x3A);
    const std::uint64_t shnum = be16(ehdr + 0x3C);
    constexpr std::uint64_t ehsize = 64;
    constexpr std::uint64_t min_phentsize = 56;
    constexpr std::uint64_t min_shentsize = 64;

    if (ehdr_size != ehsize || (phnum > 0 && phdr_size < min_phentsize) ||
        (shnum > 0 && shdr_size < min_shentsize)) {
        return fail(Status::bad_self, error, "the embedded ELF header table sizes are invalid");
    }
    if (phnum > kMaxSelfEntries || shnum > 512) {
        return fail(Status::bad_self, error, "implausible ELF table counts");
    }

    // Program header offsets and file sizes: where each section's data goes.
    std::vector<std::uint64_t> ph_offset(static_cast<std::size_t>(phnum), 0);
    std::vector<std::uint64_t> ph_filesz(static_cast<std::size_t>(phnum), 0);
    for (std::uint64_t i = 0; i < phnum; ++i) {
        const std::uint64_t at = phdr_offset + phdr_size * i;
        if (!in_bounds(at, min_phentsize, len)) {
            return fail(Status::bad_self, error, "a program header is outside the file");
        }
        const std::uint8_t* ph = data + at;
        ph_offset[i] = be64(ph + 0x08);
        ph_filesz[i] = be64(ph + 0x20);
    }

    std::vector<MetaSection> sections;
    std::vector<std::uint8_t> key_table;
    std::uint32_t key_count = 0;

    if (self.is_debug()) {
        // A debug SELF stores its segments in the clear and has no metadata.
        sections.resize(self.segments.size());
        for (std::size_t i = 0; i < self.segments.size(); ++i) {
            sections[i].data_offset = self.segments[i].offset;
            sections[i].data_size = self.segments[i].size;
            sections[i].type = 2;
            sections[i].program_idx = static_cast<std::uint32_t>(i);
            sections[i].compressed = self.segments[i].compression;
        }
    } else {
        if (!keys.have_self_keys) {
            return fail(Status::bad_self, error,
                        "this SELF is encrypted and no keys are loaded; add a keys file with "
                        "'erk' and 'riv'");
        }

        // 1. Metadata block: AES-256-CBC under ERK/RIV.
        const std::uint64_t meta_info_offset = kSceHeader + self.metadata_offset;
        const std::uint64_t table_offset = meta_info_offset + kMetaInfo;
        if (!in_bounds(meta_info_offset, kMetaInfo, len) ||
            self.header_length < table_offset + kMetaHeader ||
            self.header_length > len) {
            return fail(Status::bad_self, error, "the metadata block is outside the header");
        }

        std::uint8_t meta_info[kMetaInfo];
        std::memcpy(meta_info, data + meta_info_offset, kMetaInfo);
        if (!crypto::aes256_cbc_decrypt(keys.erk, keys.riv, meta_info, kMetaInfo, meta_info)) {
            return fail(Status::bad_self, error, "the metadata block could not be decrypted");
        }
        if (meta_info[0x10] != 0 || meta_info[0x30] != 0) {
            return fail(Status::bad_self, error,
                        "the metadata did not decrypt with these keys (padding is not zero)");
        }

        // 2. Metadata table: AES-128-CTR under the key and IV just found.
        const std::uint64_t table_size = self.header_length - table_offset;
        if (table_size > (std::uint64_t{1} << 24)) {
            return fail(Status::too_large, error, "the metadata table is unreasonably large");
        }
        std::vector<std::uint8_t> table(static_cast<std::size_t>(table_size));
        if (!crypto::aes128_ctr_crypt(meta_info, meta_info + 0x20,
                                      data + table_offset,
                                      table.size(), table.data())) {
            return fail(Status::bad_self, error, "the metadata table could not be decrypted");
        }

        if (table.size() < kMetaHeader) {
            return fail(Status::bad_self, error, "the metadata header is truncated");
        }
        const std::uint32_t section_count = be32(table.data() + 0x0C);
        key_count = be32(table.data() + 0x10);
        if (section_count > kMaxSections || key_count > kMaxKeys) {
            return fail(Status::bad_self, error, "implausible metadata counts");
        }
        const std::uint64_t sections_end =
            kMetaHeader + kMetaSection * static_cast<std::uint64_t>(section_count);
        const std::uint64_t keys_end = sections_end + 16ull * key_count;
        if (sections_end > table.size() || keys_end > table.size()) {
            return fail(Status::bad_self, error, "the metadata table is truncated");
        }

        sections.resize(section_count);
        for (std::uint32_t i = 0; i < section_count; ++i) {
            parse_meta_section(table.data() + kMetaHeader + kMetaSection * i, &sections[i]);
        }
        key_table.assign(table.begin() + static_cast<std::ptrdiff_t>(sections_end),
                         table.begin() + static_cast<std::ptrdiff_t>(keys_end));
    }

    // 3. Output ELF: header, program headers and section headers are copied as
    //    they are; section data is written where its program header says.
    std::uint64_t total = ehsize;
    if (phnum > 0) {
        total = std::max(total, phdr_offset + phdr_size * phnum);
    }
    if (shnum > 0 && shdr_offset > 0) {
        total = std::max(total, shdr_offset + shdr_size * shnum);
    }

    std::vector<std::vector<std::uint8_t>> payload(sections.size());
    for (std::size_t i = 0; i < sections.size(); ++i) {
        const MetaSection& section = sections[i];
        if (section.type != 2) {
            continue;
        }
        if (section.program_idx >= phnum) {
            return fail(Status::bad_self, error, "a section points past the program header table");
        }
        if (section.data_size > kMaxElfBytes || !in_bounds(section.data_offset, section.data_size, len)) {
            return fail(Status::too_large, error, "a section runs past the end of the file");
        }

        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(section.data_size));
        std::memcpy(bytes.data(), data + section.data_offset, bytes.size());

        if (!self.is_debug() && section.encrypted == 3) {
            if (section.key_idx >= key_count || section.iv_idx >= key_count) {
                return fail(Status::bad_self, error, "a section key index is out of range");
            }
            const std::uint8_t* key = key_table.data() + 16 * section.key_idx;
            const std::uint8_t* iv = key_table.data() + 16 * section.iv_idx;
            if (!crypto::aes128_ctr_crypt(key, iv, bytes.data(), bytes.size(), bytes.data())) {
                return fail(Status::bad_self, error, "a section could not be decrypted");
            }
        }

        const std::uint64_t filesz = ph_filesz[section.program_idx];
        if (section.compressed == 2) {
            if (filesz == 0 || filesz > kMaxElfBytes) {
                return fail(Status::too_large, error, "a compressed section has no output size");
            }
            std::vector<std::uint8_t> plain(static_cast<std::size_t>(filesz));
            std::size_t written = 0;
            if (!inflate::zlib_decompress(bytes.data(), bytes.size(), plain.data(), plain.size(),
                                          &written) ||
                written != plain.size()) {
                return fail(Status::bad_self, error, "a compressed section is not a valid zlib stream");
            }
            payload[i] = std::move(plain);
        } else {
            payload[i] = std::move(bytes);
        }
        total = std::max(total, ph_offset[section.program_idx] +
                                    static_cast<std::uint64_t>(payload[i].size()));
    }
    if (total > kMaxElfBytes) {
        return fail(Status::too_large, error, "the decrypted image is larger than 512 MB");
    }

    std::vector<std::uint8_t> elf(static_cast<std::size_t>(total), 0);
    std::memcpy(elf.data(), ehdr, static_cast<std::size_t>(ehsize));
    if (phnum > 0) {
        std::memcpy(elf.data() + phdr_offset, data + phdr_offset,
                    static_cast<std::size_t>(phdr_size * phnum));
    }
    if (shnum > 0 && shdr_offset > 0) {
        std::memcpy(elf.data() + shdr_offset, data + shdr_offset,
                    static_cast<std::size_t>(shdr_size * shnum));
    }
    for (std::size_t i = 0; i < sections.size(); ++i) {
        if (payload[i].empty()) {
            continue;
        }
        std::uint8_t* at = elf.data() + ph_offset[sections[i].program_idx];
        if (at + payload[i].size() > elf.data() + elf.size()) {
            return fail(Status::bad_self, error, "a section does not fit in the output image");
        }
        std::memcpy(at, payload[i].data(), payload[i].size());
    }

    *out_elf = std::move(elf);
    return Status::ok;
}

Status extract_pup_segment_fd(int fd, const PupInfo& pup, std::size_t index,
                              const std::string& out_path, std::string* error) {
    if (index >= pup.segments.size()) {
        return fail(Status::bad_pup, error, "segment index out of range");
    }
    const Segment& segment = pup.segments[index];
    if (segment.size > (std::uint64_t{1} << 31)) {
        return fail(Status::too_large, error, "segment is too large to extract");
    }

    const int out = ::open(out_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (out < 0) {
        return fail(Status::io_error, error, "cannot create the output file");
    }

    constexpr std::size_t kChunk = 1 << 16;
    std::vector<std::uint8_t> buffer(kChunk);
    std::uint64_t done = 0;
    while (done < segment.size) {
        const std::size_t want = static_cast<std::size_t>(
            (segment.size - done < kChunk) ? (segment.size - done) : kChunk);
        const ssize_t got = ::pread(fd, buffer.data(), want, static_cast<off_t>(segment.offset + done));
        if (got <= 0) {
            ::close(out);
            return fail(Status::io_error, error, "cannot read the segment");
        }
        std::size_t written = 0;
        while (written < static_cast<std::size_t>(got)) {
            const ssize_t n = ::write(out, buffer.data() + written,
                                      static_cast<std::size_t>(got) - written);
            if (n <= 0) {
                ::close(out);
                return fail(Status::io_error, error, "cannot write the segment");
            }
            written += static_cast<std::size_t>(n);
        }
        done += static_cast<std::uint64_t>(got);
    }
    ::close(out);
    return Status::ok;
}

} // namespace aotps3::firmware
