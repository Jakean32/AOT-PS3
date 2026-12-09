// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// Firmware containers. The PUP fixture is built to the published layout; the
// digest check uses a key made up for the test, because the real one is Sony's
// and this repository must not contain it.

#include <fcntl.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "aotps3/crypto.h"
#include "aotps3/firmware.h"
#include "check.h"

namespace {

namespace fs = std::filesystem;

void put_be32(std::uint8_t* p, std::uint32_t value) {
    p[0] = static_cast<std::uint8_t>(value >> 24);
    p[1] = static_cast<std::uint8_t>(value >> 16);
    p[2] = static_cast<std::uint8_t>(value >> 8);
    p[3] = static_cast<std::uint8_t>(value);
}

void put_be64(std::uint8_t* p, std::uint64_t value) {
    put_be32(p, static_cast<std::uint32_t>(value >> 32));
    put_be32(p + 4, static_cast<std::uint32_t>(value));
}

struct Fixture {
    std::vector<std::uint8_t> bytes;
    std::uint64_t first_id = 0x100;
};

/// One segment of three bytes, then one of eleven, both with a digest entry.
Fixture make_pup(const std::uint8_t* key, std::size_t key_len) {
    const std::uint8_t data0[3] = {'0', '1', '\n'};
    const std::uint8_t data1[11] = {'h', 'e', 'l', 'l', 'o', ' ', 'w', 'o', 'r', 'l', 'd'};
    const std::uint64_t segments = 2;
    const std::uint64_t header_length = 0x30 + 0x20 * segments * 2 + 0x14 + 0x0C;
    const std::uint64_t data_length = sizeof data0 + sizeof data1;

    Fixture fixture;
    fixture.bytes.assign(static_cast<std::size_t>(header_length + data_length), 0);
    std::uint8_t* base = fixture.bytes.data();

    std::memcpy(base, "SCEUF", 5);
    put_be64(base + 0x08, 1);
    put_be64(base + 0x10, 58071);
    put_be64(base + 0x18, segments);
    put_be64(base + 0x20, header_length);
    put_be64(base + 0x28, data_length);

    put_be64(base + 0x30, 0x100);
    put_be64(base + 0x30 + 0x08, header_length);
    put_be64(base + 0x30 + 0x10, sizeof data0);
    put_be32(base + 0x30 + 0x18, 1);

    put_be64(base + 0x50, 0x101);
    put_be64(base + 0x50 + 0x08, header_length + sizeof data0);
    put_be64(base + 0x50 + 0x10, sizeof data1);
    put_be32(base + 0x50 + 0x18, 1);

    const std::uint64_t digest_table = 0x30 + 0x20 * segments;
    std::uint8_t mac[20];
    aotps3::crypto::hmac_sha1(key, key_len, data0, sizeof data0, mac);
    put_be64(base + digest_table, 0x100);
    std::memcpy(base + digest_table + 8, mac, 20);
    aotps3::crypto::hmac_sha1(key, key_len, data1, sizeof data1, mac);
    put_be64(base + digest_table + 0x20, 0x101);
    std::memcpy(base + digest_table + 0x20 + 8, mac, 20);

    std::memcpy(base + header_length, data0, sizeof data0);
    std::memcpy(base + header_length + sizeof data0, data1, sizeof data1);
    return fixture;
}

int open_temp(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
    }
    return ::open(path.c_str(), O_RDONLY);
}

/// SELF fixture: header 0x20, two control entries, then the data.
std::vector<std::uint8_t> make_self() {
    const std::uint32_t metadata_offset = 0x20;
    const std::uint32_t entries = 2;
    const std::uint32_t header_length = metadata_offset + 0x20 * entries;
    std::vector<std::uint8_t> bytes(header_length + 0x40, 0);
    std::uint8_t* base = bytes.data();

    std::memcpy(base, "SCE\0", 4);
    put_be32(base + 0x04, 3);
    put_be32(base + 0x08, 0x00020001u);
    base[0x0A] = 0x00;
    base[0x0B] = 0x03; // self header
    put_be32(base + 0x0C, metadata_offset);
    put_be32(base + 0x10, header_length);
    put_be64(base + 0x14, 0x40);

    put_be64(base + metadata_offset, header_length);
    put_be64(base + metadata_offset + 0x08, 0x20);
    put_be32(base + metadata_offset + 0x10, 1); // compressed
    put_be32(base + metadata_offset + 0x1C, 1); // encrypted

    put_be64(base + metadata_offset + 0x20, header_length + 0x20);
    put_be64(base + metadata_offset + 0x28, 0x20);
    return bytes;
}

} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / "aotps3_firmware_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    const std::uint8_t key[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    const Fixture fixture = make_pup(key, sizeof key);
    const fs::path pup_path = dir / "PS3UPDAT.PUP";
    const int fd = open_temp(pup_path, fixture.bytes);
    test::expect(fd >= 0, "the fixture opens");

    aotps3::firmware::PupInfo pup;
    std::string error;
    const auto status = aotps3::firmware::inspect_pup_fd(fd, &pup, &error);
    test::expect(status == aotps3::firmware::Status::ok, "a PUP is accepted");
    if (status != aotps3::firmware::Status::ok) {
        std::fprintf(stderr, "  %s (%s)\n", aotps3::firmware::status_string(status),
                     error.c_str());
    }
    test::expect(pup.package_version == 1, "the package version is read");
    test::expect(pup.image_version == 58071, "the image version is read");
    test::expect(pup.segments.size() == 2, "both segments are listed");
    test::expect(pup.segments[0].id == 0x100 && pup.segments[1].id == 0x101,
                 "the segment ids are read");
    test::expect(pup.segments[1].offset == pup.header_length + 3,
                 "the segment offsets are read");
    test::expect(pup.segments[0].digest_present && pup.segments[1].digest_present,
                 "both digest entries are found");
    test::expect(std::string(aotps3::firmware::segment_name(0x100)) == "version.txt",
                 "a known segment id has a name");

    if (status == aotps3::firmware::Status::ok) {
        const auto good = aotps3::firmware::verify_segment_digest_fd(
            fd, pup, 0, key, sizeof key, &error);
        test::expect(good == aotps3::firmware::Status::ok, "a correct digest verifies");
        const std::uint8_t wrong_key[16] = {16, 15, 14, 13, 12, 11, 10, 9,
                                            8, 7, 6, 5, 4, 3, 2, 1};
        const auto bad = aotps3::firmware::verify_segment_digest_fd(
            fd, pup, 0, wrong_key, sizeof wrong_key, &error);
        test::expect(bad == aotps3::firmware::Status::bad_pup, "a wrong key fails the digest");
        const auto missing = aotps3::firmware::verify_segment_digest_fd(fd, pup, 0, nullptr, 0,
                                                                        &error);
        test::expect(missing == aotps3::firmware::Status::bad_pup,
                     "no key means no verification, not a silent pass");
    }
    ::close(fd);

    // A non-PUP file is refused.
    {
        const fs::path junk_path = dir / "junk.bin";
        const std::vector<std::uint8_t> junk(256, 0x5A);
        const int junk_fd = open_temp(junk_path, junk);
        aotps3::firmware::PupInfo other;
        test::expect(aotps3::firmware::inspect_pup_fd(junk_fd, &other, &error) ==
                         aotps3::firmware::Status::not_pup,
                     "a file without SCEUF is refused");
        ::close(junk_fd);
    }

    // A truncated segment table is refused, not half-read.
    {
        std::vector<std::uint8_t> broken = fixture.bytes;
        put_be64(&broken[0x18], 4000); // more segments than the header can hold
        const fs::path broken_path = dir / "broken.pup";
        const int broken_fd = open_temp(broken_path, broken);
        aotps3::firmware::PupInfo other;
        test::expect(aotps3::firmware::inspect_pup_fd(broken_fd, &other, &error) ==
                         aotps3::firmware::Status::bad_pup,
                     "an impossible segment count is refused");
        ::close(broken_fd);
    }

    // SELF structure.
    {
        const std::vector<std::uint8_t> self = make_self();
        aotps3::firmware::SelfInfo info;
        const auto self_status =
            aotps3::firmware::inspect_self(self.data(), self.size(), &info, &error);
        test::expect(self_status == aotps3::firmware::Status::ok, "a SELF header is accepted");
        test::expect(info.version == 3, "the SELF version is read");
        test::expect(info.header_type == 3, "the SELF header type is read");
        test::expect(info.segments.size() == 2, "both control entries are listed");
        if (!info.segments.empty()) {
            test::expect(info.segments[0].encrypted && info.segments[0].compressed,
                         "the encrypted and compressed flags are read");
        }
        test::expect(aotps3::firmware::inspect_self(self.data(), 8, &info, &error) ==
                         aotps3::firmware::Status::not_self,
                     "a short buffer is refused");
    }

    fs::remove_all(dir, ec);
    return test::finish("firmware.containers");
}
