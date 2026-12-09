// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// `game.aotpkg` v1 reader and writer (plan P0.4).
//
// The container is a ZIP with stored entries. We write it by hand for three
// reasons: no third-party dependency, deterministic bytes, and full control over
// what a valid pack is. The reader is strict on purpose: a pack is untrusted
// input from the app's point of view, even when `aotc` wrote it.

#include "aotps3/pack.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <set>
#include <string>
#include <system_error>
#include <vector>

namespace aotps3::pack {
namespace {

constexpr std::uint32_t kLocalSig = 0x04034B50u;
constexpr std::uint32_t kCentralSig = 0x02014B50u;
constexpr std::uint32_t kEndSig = 0x06054B50u;

constexpr std::uint16_t kVersionNeeded = 20; // 2.0: stored entries, UTF-8 names
constexpr std::uint16_t kFlagUtf8 = 0x0800;
constexpr std::uint16_t kDosTime = 0x0000;     // 00:00:00
constexpr std::uint16_t kDosDate = 0x0021;     // 1980-01-01
constexpr std::uint64_t kMaxArchiveBytes = std::uint64_t{0x7FFFFFFF}; // no ZIP64 in v1
constexpr std::size_t kMaxNameBytes = 512;
constexpr std::uint16_t kMaxComment = 0xFFFF;

// --- little-endian helpers (ZIP is little-endian) ----------------------------

void append16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
}

void append32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFu));
}

void append_bytes(std::vector<std::uint8_t>& out, const void* data, std::size_t len) {
    if (len == 0) {
        return;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    out.insert(out.end(), bytes, bytes + len);
}

std::uint16_t read16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[0]) |
                                      static_cast<std::uint16_t>(static_cast<std::uint16_t>(p[1]) << 8));
}

std::uint32_t read32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

// --- error reporting ---------------------------------------------------------

Status fail(Status status, std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return status;
}

// --- JSON --------------------------------------------------------------------

std::string json_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[7];
                std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(ch);
            }
            break;
        }
    }
    return out;
}

std::string manifest_json(const Manifest& manifest) {
    char crc[9];
    std::snprintf(crc, sizeof crc, "%08x", static_cast<unsigned>(manifest.payload_crc32));

    std::string out;
    out.reserve(400);
    out += "{\n";
    out += "  \"schema\": " + std::to_string(manifest.schema) + ",\n";
    out += "  \"title_id\": \"" + json_escape(manifest.title_id) + "\",\n";
    out += "  \"title\": \"" + json_escape(manifest.title) + "\",\n";
    out += "  \"toolchain_id\": \"" + json_escape(manifest.toolchain_id) + "\",\n";
    out += "  \"abi\": \"" + json_escape(manifest.abi) + "\",\n";
    out += "  \"created\": \"" + json_escape(manifest.created) + "\",\n";
    out += "  \"entry_count\": " + std::to_string(manifest.entry_count) + ",\n";
    out += "  \"payload_crc32\": \"" + std::string(crc) + "\"\n";
    out += "}\n";
    return out;
}

/// A scanner for the flat object subset that manifest v1 uses: string, number,
/// boolean, null. Arrays and nested objects are rejected rather than ignored,
/// because silently dropping a field is how a pack stops being what it says.
class Scanner {
public:
    explicit Scanner(std::string_view text) : text_(text) {}

    void skip_ws() {
        while (pos_ < text_.size()) {
            const char c = text_[pos_];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
                break;
            }
            ++pos_;
        }
    }

    bool consume(char expected) {
        if (pos_ < text_.size() && text_[pos_] == expected) {
            ++pos_;
            return true;
        }
        return false;
    }

    bool read_string(std::string* out) {
        if (!consume('"')) {
            return false;
        }
        out->clear();
        while (pos_ < text_.size()) {
            const char c = text_[pos_++];
            if (c == '"') {
                return true;
            }
            if (c != '\\') {
                out->push_back(c);
                continue;
            }
            if (pos_ >= text_.size()) {
                return false;
            }
            const char esc = text_[pos_++];
            switch (esc) {
            case '"': out->push_back('"'); break;
            case '\\': out->push_back('\\'); break;
            case '/': out->push_back('/'); break;
            case 'b': out->push_back('\b'); break;
            case 'f': out->push_back('\f'); break;
            case 'n': out->push_back('\n'); break;
            case 'r': out->push_back('\r'); break;
            case 't': out->push_back('\t'); break;
            case 'u':
                // Manifest v1 has no non-ASCII requirement; refuse rather than
                // write a half-decoded string.
                return false;
            default:
                return false;
            }
        }
        return false;
    }

    bool read_number(std::uint32_t* out) {
        std::uint64_t value = 0;
        std::size_t digits = 0;
        while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') {
            if (digits >= 10) {
                return false;
            }
            value = value * 10 + static_cast<std::uint64_t>(text_[pos_] - '0');
            if (value > 0xFFFFFFFFu) {
                return false;
            }
            ++pos_;
            ++digits;
        }
        if (digits == 0) {
            return false;
        }
        *out = static_cast<std::uint32_t>(value);
        return true;
    }

    bool read_literal(std::string_view literal) {
        if (text_.substr(pos_, literal.size()) != literal) {
            return false;
        }
        pos_ += literal.size();
        return true;
    }

    [[nodiscard]] std::size_t position() const { return pos_; }

private:
    std::string_view text_;
    std::size_t pos_ = 0;
};

bool parse_hex_crc(std::string_view text, std::uint32_t* out) {
    if (text.size() != 8) {
        return false;
    }
    std::uint32_t value = 0;
    for (const char ch : text) {
        std::uint32_t digit = 0;
        if (ch >= '0' && ch <= '9') {
            digit = static_cast<std::uint32_t>(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            digit = static_cast<std::uint32_t>(ch - 'a') + 10;
        } else if (ch >= 'A' && ch <= 'F') {
            digit = static_cast<std::uint32_t>(ch - 'A') + 10;
        } else {
            return false;
        }
        value = (value << 4) | digit;
    }
    *out = value;
    return true;
}

bool parse_manifest(std::string_view text, Manifest* manifest, std::string* error) {
    Scanner scanner(text);
    const auto bad = [&](const char* what) {
        if (error != nullptr) {
            *error = std::string("manifest.json: ") + what;
        }
        return false;
    };

    scanner.skip_ws();
    if (!scanner.consume('{')) {
        return bad("expected a JSON object");
    }

    bool have_schema = false;
    bool have_count = false;

    scanner.skip_ws();
    if (scanner.consume('}')) {
        return bad("object is empty");
    }

    for (;;) {
        scanner.skip_ws();
        std::string key;
        if (!scanner.read_string(&key)) {
            return bad("expected a key");
        }
        scanner.skip_ws();
        if (!scanner.consume(':')) {
            return bad("expected ':'");
        }
        scanner.skip_ws();

        auto read_text = [&](std::string* out) {
            if (!scanner.read_string(out)) {
                return bad("expected a string value");
            }
            return true;
        };

        if (key == "schema") {
            std::uint32_t value = 0;
            if (!scanner.read_number(&value)) {
                return bad("schema must be a number");
            }
            manifest->schema = value;
            have_schema = true;
        } else if (key == "entry_count") {
            std::uint32_t value = 0;
            if (!scanner.read_number(&value)) {
                return bad("entry_count must be a number");
            }
            manifest->entry_count = value;
            have_count = true;
        } else if (key == "title_id") {
            if (!read_text(&manifest->title_id)) return false;
        } else if (key == "title") {
            if (!read_text(&manifest->title)) return false;
        } else if (key == "toolchain_id") {
            if (!read_text(&manifest->toolchain_id)) return false;
        } else if (key == "abi") {
            if (!read_text(&manifest->abi)) return false;
        } else if (key == "created") {
            if (!read_text(&manifest->created)) return false;
        } else if (key == "payload_crc32") {
            std::string value;
            if (!read_text(&value)) return false;
            if (!parse_hex_crc(value, &manifest->payload_crc32)) {
                return bad("payload_crc32 must be 8 hex digits");
            }
        } else {
            return bad("unknown field (v1 rejects unknown fields)");
        }

        scanner.skip_ws();
        if (scanner.consume(',')) {
            continue;
        }
        if (scanner.consume('}')) {
            break;
        }
        return bad("expected ',' or '}'");
    }

    scanner.skip_ws();
    if (scanner.position() != text.size()) {
        return bad("trailing bytes after the object");
    }
    if (!have_schema || !have_count) {
        return bad("schema and entry_count are required");
    }
    if (manifest->schema != kSchemaVersion) {
        if (error != nullptr) {
            *error = "manifest.json: unsupported schema " + std::to_string(manifest->schema) +
                     " (this build reads schema " + std::to_string(kSchemaVersion) + ")";
        }
        return false;
    }
    if (manifest->abi != kAbi) {
        return bad("abi must be \"arm64-v8a\"");
    }
    if (manifest->toolchain_id.empty()) {
        return bad("toolchain_id is required");
    }
    if (!is_valid_title_id(manifest->title_id)) {
        return bad("title_id must be 1-16 uppercase letters, digits, '_' or '-'");
    }
    return true;
}

// --- archive model -----------------------------------------------------------

struct ArchiveEntry {
    std::string name;
    std::uint32_t crc = 0;
    std::uint32_t size = 0;
    std::uint32_t offset = 0;
    std::vector<std::uint8_t> data;
};

std::uint32_t payload_crc(const std::vector<Entry>& entries) {
    std::uint32_t crc = 0;
    for (const Entry& entry : entries) {
        crc = crc32(reinterpret_cast<const std::uint8_t*>(entry.name.data()), entry.name.size(), crc);
        crc = crc32(entry.data.data(), entry.data.size(), crc);
    }
    return crc;
}

std::vector<std::uint8_t> build_archive(const std::string& manifest_text,
                                        const std::vector<Entry>& payload) {
    std::vector<ArchiveEntry> all;
    all.reserve(payload.size() + 1);
    all.push_back(ArchiveEntry{kManifestEntry, 0, 0, 0,
                               std::vector<std::uint8_t>(manifest_text.begin(), manifest_text.end())});
    for (const Entry& entry : payload) {
        all.push_back(ArchiveEntry{entry.name, 0, 0, 0, entry.data});
    }

    std::vector<std::uint8_t> out;
    out.reserve(manifest_text.size() + 256);

    for (ArchiveEntry& entry : all) {
        entry.crc = crc32(entry.data.data(), entry.data.size());
        entry.size = static_cast<std::uint32_t>(entry.data.size());
        entry.offset = static_cast<std::uint32_t>(out.size());
        const auto name_len = static_cast<std::uint16_t>(entry.name.size());

        append32(out, kLocalSig);
        append16(out, kVersionNeeded);
        append16(out, kFlagUtf8);
        append16(out, 0); // stored
        append16(out, kDosTime);
        append16(out, kDosDate);
        append32(out, entry.crc);
        append32(out, entry.size);
        append32(out, entry.size);
        append16(out, name_len);
        append16(out, 0); // extra length
        append_bytes(out, entry.name.data(), entry.name.size());
        append_bytes(out, entry.data.data(), entry.data.size());
    }

    const std::uint32_t directory_offset = static_cast<std::uint32_t>(out.size());
    for (const ArchiveEntry& entry : all) {
        append32(out, kCentralSig);
        append16(out, kVersionNeeded); // version made by (MS-DOS / 2.0)
        append16(out, kVersionNeeded); // version needed
        append16(out, kFlagUtf8);
        append16(out, 0);
        append16(out, kDosTime);
        append16(out, kDosDate);
        append32(out, entry.crc);
        append32(out, entry.size);
        append32(out, entry.size);
        append16(out, static_cast<std::uint16_t>(entry.name.size()));
        append16(out, 0); // extra
        append16(out, 0); // comment
        append16(out, 0); // disk
        append16(out, 0); // internal attrs
        append32(out, 0); // external attrs
        append32(out, entry.offset);
        append_bytes(out, entry.name.data(), entry.name.size());
    }
    const std::uint32_t directory_size = static_cast<std::uint32_t>(out.size()) - directory_offset;

    append32(out, kEndSig);
    append16(out, 0); // this disk
    append16(out, 0); // directory disk
    append16(out, static_cast<std::uint16_t>(all.size()));
    append16(out, static_cast<std::uint16_t>(all.size()));
    append32(out, directory_size);
    append32(out, directory_offset);
    append16(out, 0); // comment length

    return out;
}

} // namespace

std::uint32_t crc32(const std::uint8_t* data, std::size_t len, std::uint32_t seed) noexcept {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit) {
                c = (c & 1u) != 0 ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[i] = c;
        }
        return t;
    }();

    std::uint32_t c = ~seed;
    for (std::size_t i = 0; i < len; ++i) {
        c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    }
    return ~c;
}

const char* status_string(Status status) noexcept {
    switch (status) {
    case Status::ok: return "ok";
    case Status::io_error: return "I/O error";
    case Status::bad_format: return "not a valid aotpkg v1 archive";
    case Status::bad_checksum: return "checksum mismatch";
    case Status::unsupported: return "unsupported archive feature";
    case Status::invalid_pack: return "invalid manifest";
    case Status::toolchain_mismatch: return "pack was built by a different engine build";
    }
    return "unknown status";
}

bool is_valid_entry_name(std::string_view name) noexcept {
    if (name.empty() || name.size() > kMaxNameBytes) {
        return false;
    }
    if (name.front() == '/' || name.back() == '/') {
        return false;
    }
    if (name.find('\\') != std::string_view::npos) {
        return false;
    }
    std::size_t start = 0;
    while (start <= name.size()) {
        const std::size_t end = name.find('/', start);
        const std::string_view part =
            name.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        if (part.empty() || part == "." || part == "..") {
            return false;
        }
        for (const char ch : part) {
            const auto c = static_cast<unsigned char>(ch);
            if (c < 0x20 || c == 0x7F) {
                return false;
            }
        }
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    return true;
}

bool is_valid_title_id(std::string_view title_id) noexcept {
    if (title_id.empty() || title_id.size() > 16) {
        return false;
    }
    for (const char ch : title_id) {
        const bool ok =
            (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

const Entry* Pack::find(std::string_view name) const noexcept {
    for (const Entry& entry : entries) {
        if (entry.name == name) {
            return &entry;
        }
    }
    return nullptr;
}

std::string build_timestamp() noexcept {
    std::time_t stamp = 0;
    if (const char* env = std::getenv("SOURCE_DATE_EPOCH")) {
        char* end = nullptr;
        const long long value = std::strtoll(env, &end, 10);
        constexpr long long kYear9999 = 253402300799LL;
        if (end != nullptr && *end == '\0' && value >= 0 && value < kYear9999) {
            stamp = static_cast<std::time_t>(value);
        }
    }
    std::tm utc{};
#if defined(_WIN32)
    if (gmtime_s(&utc, &stamp) != 0) {
        return "1970-01-01T00:00:00Z";
    }
#else
    if (gmtime_r(&stamp, &utc) == nullptr) {
        return "1970-01-01T00:00:00Z";
    }
#endif
    char buf[32];
    if (std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &utc) == 0) {
        return "1970-01-01T00:00:00Z";
    }
    return buf;
}

Status write_pack(const std::filesystem::path& path, Manifest manifest,
                  std::vector<Entry> entries, std::string* error) {
    if (!is_valid_title_id(manifest.title_id)) {
        return fail(Status::invalid_pack, error,
                    "title_id must be 1-16 uppercase letters, digits, '_' or '-': '" +
                        manifest.title_id + "'");
    }
    if (manifest.toolchain_id.empty()) {
        return fail(Status::invalid_pack, error, "toolchain_id is required");
    }
    if (entries.size() + 1 > kMaxEntries) {
        return fail(Status::invalid_pack, error, "too many entries");
    }

    std::set<std::string> seen;
    for (Entry& entry : entries) {
        if (!is_valid_entry_name(entry.name)) {
            return fail(Status::invalid_pack, error, "invalid entry name: '" + entry.name + "'");
        }
        if (entry.name == kManifestEntry) {
            return fail(Status::invalid_pack, error, "manifest.json is written by the packer");
        }
        if (!seen.insert(entry.name).second) {
            return fail(Status::invalid_pack, error, "duplicate entry name: " + entry.name);
        }
        if (entry.data.size() > kMaxEntryBytes) {
            return fail(Status::invalid_pack, error, "entry too large: " + entry.name);
        }
    }
    std::sort(entries.begin(), entries.end(),
              [](const Entry& a, const Entry& b) { return a.name < b.name; });

    manifest.schema = kSchemaVersion;
    manifest.abi = std::string(kAbi);
    manifest.entry_count = static_cast<std::uint32_t>(entries.size() + 1);
    manifest.payload_crc32 = payload_crc(entries);
    if (manifest.created.empty()) {
        manifest.created = build_timestamp();
    }

    const std::string text = manifest_json(manifest);
    const std::vector<std::uint8_t> archive = build_archive(text, entries);
    if (archive.size() > kMaxArchiveBytes) {
        return fail(Status::unsupported, error, "archive exceeds the v1 size limit (no ZIP64)");
    }

    const std::filesystem::path temp = path.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return fail(Status::io_error, error, "cannot open " + temp.string() + " for writing");
        }
        out.write(reinterpret_cast<const char*>(archive.data()),
                  static_cast<std::streamsize>(archive.size()));
        if (!out.good()) {
            return fail(Status::io_error, error, "write failed: " + temp.string());
        }
    }

    std::error_code ec;
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return fail(Status::io_error, error, "cannot replace " + path.string());
    }
    return Status::ok;
}

Status read_pack(const std::filesystem::path& path, Pack* out, std::string* error) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return fail(Status::io_error, error, "cannot open " + path.string());
    }
    const std::streamsize size = in.tellg();
    if (size <= 0) {
        return fail(Status::bad_format, error, "empty file");
    }
    if (static_cast<std::uint64_t>(size) > kMaxArchiveBytes) {
        return fail(Status::unsupported, error, "archive exceeds the v1 size limit (no ZIP64)");
    }
    std::vector<std::uint8_t> file(static_cast<std::size_t>(size));
    in.seekg(0, std::ios::beg);
    in.read(reinterpret_cast<char*>(file.data()), size);
    if (!in.good()) {
        return fail(Status::io_error, error, "read failed: " + path.string());
    }

    // End of central directory: scan back over the optional comment.
    constexpr std::size_t kEndSize = 22;
    if (file.size() < kEndSize) {
        return fail(Status::bad_format, error, "file is too small to be a ZIP archive");
    }
    const std::size_t window = file.size() > (kEndSize + kMaxComment) ? (kEndSize + kMaxComment)
                                                                      : file.size();
    const std::size_t scan_begin = file.size() - window;
    std::size_t end_offset = std::size_t{0} - 1;
    for (std::size_t i = file.size() - (kEndSize - 1); i > scan_begin;) {
        --i;
        if (read32(file.data() + i) == kEndSig) {
            end_offset = i;
            break;
        }
    }
    if (end_offset == std::size_t{0} - 1) {
        return fail(Status::bad_format, error, "no end-of-central-directory record");
    }
    if (end_offset + kEndSize > file.size()) {
        return fail(Status::bad_format, error, "truncated end-of-central-directory record");
    }

    const auto* end = file.data() + end_offset;
    const std::uint16_t disk = read16(end + 4);
    const std::uint16_t directory_disk = read16(end + 6);
    const std::uint16_t count = read16(end + 10);
    const std::uint32_t directory_size = read32(end + 12);
    const std::uint32_t directory_offset = read32(end + 16);
    const std::uint16_t comment_len = read16(end + 20);

    if (disk != 0 || directory_disk != 0) {
        return fail(Status::unsupported, error, "multi-disk archives are not supported");
    }
    if (comment_len != 0 || end_offset + kEndSize + comment_len != file.size()) {
        return fail(Status::bad_format, error, "archive comment or trailing data is not allowed");
    }
    if (count == 0 || count > kMaxEntries) {
        return fail(Status::bad_format, error, "invalid entry count");
    }
    if (static_cast<std::uint64_t>(directory_offset) + directory_size > end_offset) {
        return fail(Status::bad_format, error, "central directory is out of bounds");
    }

    struct Member {
        std::string name;
        std::uint32_t crc;
        std::uint32_t size;
        std::uint32_t local_offset;
    };
    std::vector<Member> members;
    members.reserve(count);

    std::size_t pos = directory_offset;
    for (std::uint16_t index = 0; index < count; ++index) {
        if (pos + 46 > end_offset || read32(file.data() + pos) != kCentralSig) {
            return fail(Status::bad_format, error, "bad central directory header");
        }
        const auto* hdr = file.data() + pos;
        const std::uint16_t flags = read16(hdr + 8);
        const std::uint16_t method = read16(hdr + 10);
        const std::uint32_t crc = read32(hdr + 16);
        const std::uint32_t comp_size = read32(hdr + 20);
        const std::uint32_t uncomp_size = read32(hdr + 24);
        const std::uint16_t name_len = read16(hdr + 28);
        const std::uint16_t extra_len = read16(hdr + 30);
        const std::uint16_t member_comment_len = read16(hdr + 32);
        const std::uint32_t local_offset = read32(hdr + 42);

        if (pos + 46 + name_len + extra_len + member_comment_len > end_offset) {
            return fail(Status::bad_format, error, "central directory entry overruns the archive");
        }
        if ((flags & 0x0001u) != 0) {
            return fail(Status::unsupported, error, "encrypted archives are not supported");
        }
        if (method != 0) {
            return fail(Status::unsupported, error, "only stored (uncompressed) entries are valid in v1");
        }
        if (comp_size != uncomp_size) {
            return fail(Status::bad_format, error, "stored entry has mismatched sizes");
        }

        Member member;
        member.name.assign(reinterpret_cast<const char*>(hdr + 46), name_len);
        member.crc = crc;
        member.size = uncomp_size;
        member.local_offset = local_offset;
        if (!is_valid_entry_name(member.name)) {
            return fail(Status::bad_format, error, "unsafe entry name: '" + member.name + "'");
        }
        members.push_back(std::move(member));

        pos += 46u + name_len + extra_len + member_comment_len;
    }
    if (pos != static_cast<std::size_t>(directory_offset) + directory_size) {
        return fail(Status::bad_format, error, "central directory size mismatch");
    }

    Pack pack;
    bool have_manifest = false;
    std::set<std::string> seen;

    for (const Member& member : members) {
        if (!seen.insert(member.name).second) {
            return fail(Status::bad_format, error, "duplicate entry name: " + member.name);
        }
        if (member.local_offset + 30 > file.size()) {
            return fail(Status::bad_format, error, "local header is out of bounds");
        }
        const auto* lh = file.data() + member.local_offset;
        if (read32(lh) != kLocalSig) {
            return fail(Status::bad_format, error, "bad local header for " + member.name);
        }
        if (read16(lh + 8) != 0) {
            return fail(Status::unsupported, error, "only stored (uncompressed) entries are valid in v1");
        }
        const std::uint16_t local_name_len = read16(lh + 26);
        const std::uint16_t local_extra_len = read16(lh + 28);
        const std::uint64_t data_offset = static_cast<std::uint64_t>(member.local_offset) + 30 +
                                          local_name_len + local_extra_len;
        if (data_offset + member.size > file.size()) {
            return fail(Status::bad_format, error, "entry data is truncated: " + member.name);
        }
        if (member.size > kMaxEntryBytes) {
            return fail(Status::unsupported, error, "entry is too large: " + member.name);
        }

        const auto* data = file.data() + data_offset;
        if (crc32(data, member.size) != member.crc) {
            return fail(Status::bad_checksum, error, "CRC-32 mismatch in " + member.name);
        }

        if (member.name == kManifestEntry) {
            const std::string_view text(reinterpret_cast<const char*>(data), member.size);
            if (!parse_manifest(text, &pack.manifest, error)) {
                return Status::invalid_pack;
            }
            have_manifest = true;
            continue;
        }

        Entry entry;
        entry.name = member.name;
        entry.data.assign(data, data + member.size);
        pack.entries.push_back(std::move(entry));
    }

    if (!have_manifest) {
        return fail(Status::invalid_pack, error, "manifest.json is missing");
    }
    if (pack.manifest.entry_count != members.size()) {
        return fail(Status::invalid_pack, error, "manifest entry_count does not match the archive");
    }
    if (pack.manifest.payload_crc32 != payload_crc(pack.entries)) {
        return fail(Status::bad_checksum, error, "payload checksum does not match the manifest");
    }

    if (out != nullptr) {
        *out = std::move(pack);
    }
    return Status::ok;
}

Status verify_pack(const std::filesystem::path& path, std::string_view expected_toolchain_id,
                   Pack* out, std::string* error) {
    Pack pack;
    Status status = read_pack(path, &pack, error);
    if (status != Status::ok) {
        return status;
    }
    if (pack.manifest.toolchain_id != expected_toolchain_id) {
        return fail(Status::toolchain_mismatch, error,
                    "pack toolchain id '" + pack.manifest.toolchain_id + "' does not match '" +
                        std::string(expected_toolchain_id) + "'");
    }
    if (out != nullptr) {
        *out = std::move(pack);
    }
    return Status::ok;
}

} // namespace aotps3::pack
