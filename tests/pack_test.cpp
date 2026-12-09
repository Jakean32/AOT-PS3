// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// Pack v1: round-trip, deterministic bytes, CRC rejection, toolchain gating and
// unsafe names. Everything runs in a temporary directory and is removed again.

#include "aotps3/pack.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "aotps3/version.h"
#include "check.h"

namespace {

namespace fs = std::filesystem;
namespace pack = aotps3::pack;

fs::path make_work_dir() {
    const fs::path dir = fs::temp_directory_path() / "aotps3_pack_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

bool read_file(const fs::path& path, std::vector<std::uint8_t>* out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return false;
    }
    const std::streamsize size = in.tellg();
    out->resize(static_cast<std::size_t>(size));
    in.seekg(0, std::ios::beg);
    in.read(reinterpret_cast<char*>(out->data()), size);
    return in.good();
}

bool write_file(const fs::path& path, const std::vector<std::uint8_t>& data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    return out.good();
}

pack::Manifest make_manifest() {
    pack::Manifest manifest;
    manifest.title_id = "BLUS30123";
    manifest.title = "Synthetic Test Title";
    manifest.toolchain_id = aotps3::toolchain_id();
    manifest.created = "2026-12-09T00:00:00Z";
    return manifest;
}

std::vector<pack::Entry> make_entries() {
    std::vector<pack::Entry> entries;
    entries.push_back({"ppu/libgame_ppu.so",
                       {0x7F, 0x45, 0x4C, 0x46, 0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02}});
    const std::string coverage = "{\"schema\": 1}\n";
    entries.push_back({"COVERAGE.json", std::vector<std::uint8_t>(coverage.begin(), coverage.end())});
    return entries;
}

void test_round_trip(const fs::path& dir) {
    const fs::path path = dir / "game.aotpkg";
    std::string error;

    const pack::Status written = pack::write_pack(path, make_manifest(), make_entries(), &error);
    test::expect(written == pack::Status::ok, "write_pack succeeds");
    if (written != pack::Status::ok) {
        std::fprintf(stderr, "  write error: %s\n", error.c_str());
        return;
    }
    test::expect(fs::exists(path), "the pack file exists");
    test::expect(!fs::exists(path.string() + ".tmp"), "no temporary file is left behind");

    pack::Pack read;
    const pack::Status status = pack::read_pack(path, &read, &error);
    test::expect(status == pack::Status::ok, "read_pack succeeds");
    if (status != pack::Status::ok) {
        std::fprintf(stderr, "  read error: %s\n", error.c_str());
        return;
    }

    test::expect(read.manifest.schema == pack::kSchemaVersion, "schema is v1");
    test::expect(read.manifest.title_id == "BLUS30123", "title id round-trips");
    test::expect(read.manifest.toolchain_id == aotps3::toolchain_id(), "toolchain id round-trips");
    test::expect(read.manifest.abi == "arm64-v8a", "abi is arm64-v8a");
    test::expect(read.manifest.entry_count == 3, "entry_count includes manifest.json");
    test::expect(read.entries.size() == 2, "payload entries exclude manifest.json");

    const pack::Entry* ppu = read.find("ppu/libgame_ppu.so");
    test::expect(ppu != nullptr, "an entry can be found by name");
    if (ppu != nullptr) {
        test::expect(ppu->data.size() == 10, "entry data length round-trips");
        test::expect(ppu->data.size() >= 2 && ppu->data[0] == 0x7F && ppu->data[1] == 0x45,
                     "entry data round-trips");
    }
    test::expect(read.find("missing") == nullptr, "find() returns null for a missing entry");

    // Determinism: the same inputs produce identical bytes.
    const fs::path second = dir / "game2.aotpkg";
    test::expect(pack::write_pack(second, make_manifest(), make_entries(), &error) == pack::Status::ok,
                 "a second write succeeds");
    std::vector<std::uint8_t> a;
    std::vector<std::uint8_t> b;
    test::expect(read_file(path, &a) && read_file(second, &b), "both packs can be read back");
    test::expect(a == b, "pack output is byte-identical across runs");

    test::expect(pack::verify_pack(path, aotps3::toolchain_id(), nullptr, &error) ==
                     pack::Status::ok,
                 "verify_pack accepts the matching toolchain id");
    error.clear();
    test::expect(pack::verify_pack(path, "0.0.0 (other)", nullptr, &error) ==
                     pack::Status::toolchain_mismatch,
                 "verify_pack rejects another toolchain id");
    test::expect(!error.empty(), "a toolchain mismatch reports a reason");
}

void test_corruption(const fs::path& dir) {
    const fs::path path = dir / "game.aotpkg";
    std::vector<std::uint8_t> bytes;
    if (!read_file(path, &bytes)) {
        test::expect(false, "corruption fixture can be read");
        return;
    }

    // Flip a byte inside the first entry's payload; the per-entry CRC must catch it.
    const std::uint8_t needle[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    bool flipped = false;
    for (std::size_t i = 0; i + sizeof needle <= bytes.size(); ++i) {
        bool match = true;
        for (std::size_t j = 0; j < sizeof needle; ++j) {
            match = match && bytes[i + j] == needle[j];
        }
        if (match) {
            bytes[i] ^= 0xFFu;
            flipped = true;
            break;
        }
    }
    test::expect(flipped, "the payload marker is present");

    const fs::path corrupt = dir / "corrupt.aotpkg";
    test::expect(write_file(corrupt, bytes), "the corrupt pack is written");
    std::string error;
    test::expect(pack::read_pack(corrupt, nullptr, &error) == pack::Status::bad_checksum,
                 "a modified payload fails its checksum");
    test::expect(!error.empty(), "a checksum failure reports a reason");

    // A truncated file is a format error, not a crash.
    std::vector<std::uint8_t> truncated(bytes.begin(), bytes.begin() + 30);
    const fs::path cut = dir / "truncated.aotpkg";
    test::expect(write_file(cut, truncated), "the truncated pack is written");
    test::expect(pack::read_pack(cut, nullptr, &error) == pack::Status::bad_format,
                 "a truncated pack is rejected");
}

void test_rejections(const fs::path& dir) {
    std::string error;
    std::vector<pack::Entry> entries;
    entries.push_back({"../escape.so", {1, 2, 3}});
    test::expect(pack::write_pack(dir / "unsafe.aotpkg", make_manifest(), entries, &error) ==
                     pack::Status::invalid_pack,
                 "a path traversal name is rejected");
    test::expect(!fs::exists(dir / "unsafe.aotpkg"), "a rejected pack writes no file");

    entries.clear();
    entries.push_back({"manifest.json", {1, 2, 3}});
    test::expect(pack::write_pack(dir / "reserved.aotpkg", make_manifest(), entries, &error) ==
                     pack::Status::invalid_pack,
                 "manifest.json cannot be supplied by hand");

    entries.clear();
    entries.push_back({"a.so", {1}});
    entries.push_back({"a.so", {2}});
    test::expect(pack::write_pack(dir / "duplicate.aotpkg", make_manifest(), entries, &error) ==
                     pack::Status::invalid_pack,
                 "duplicate names are rejected");

    pack::Manifest bad_id = make_manifest();
    bad_id.title_id = "blus30123";
    test::expect(pack::write_pack(dir / "badid.aotpkg", bad_id, {}, &error) ==
                     pack::Status::invalid_pack,
                 "a lowercase title id is rejected");
    test::expect(pack::is_valid_title_id("BLUS30123"), "a normal title id is valid");
    test::expect(!pack::is_valid_title_id("BLUS 30123"), "a title id with a space is invalid");
    test::expect(!pack::is_valid_title_id(std::string(17, 'A')), "a 17-character title id is invalid");

    test::expect(!pack::is_valid_entry_name(""), "an empty name is invalid");
    test::expect(!pack::is_valid_entry_name("/abs.so"), "an absolute name is invalid");
    test::expect(!pack::is_valid_entry_name("a/../b"), "a '..' segment is invalid");
    test::expect(!pack::is_valid_entry_name("a//b"), "an empty segment is invalid");
    test::expect(!pack::is_valid_entry_name("a\\b"), "a backslash is invalid");
    test::expect(pack::is_valid_entry_name("ppu/libgame_ppu.so"), "a normal name is valid");
}

} // namespace

int main() {
    const fs::path dir = make_work_dir();
    if (!fs::exists(dir)) {
        std::fprintf(stderr, "cannot create a temporary directory\n");
        return 1;
    }

    test_round_trip(dir);
    test_corruption(dir);
    test_rejections(dir);

    std::error_code ec;
    fs::remove_all(dir, ec);

    return test::finish("pack.v1");
}
