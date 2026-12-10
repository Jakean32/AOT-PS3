// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// Firmware containers. Every fixture is built to the published layout and
// encrypted with a key made up for the test, because the real ones are Sony's
// and this repository must not contain them.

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

void put_be16(std::uint8_t* p, std::uint16_t value) {
    p[0] = static_cast<std::uint8_t>(value >> 8);
    p[1] = static_cast<std::uint8_t>(value);
}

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
};

/// One PUP with two plaintext segments and a digest for each.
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

// --- an encrypted SELF built to the real layout ------------------------------

constexpr std::uint32_t kProgIdOffset = 0x70;
constexpr std::uint32_t kEhdrOffset = 0x90;
constexpr std::uint32_t kPhdrOffset = 0xD0;
constexpr std::uint32_t kSegTableOffset = 0x140;
constexpr std::uint32_t kMetaOffset = 0x180;                       // relative to 0x20
constexpr std::uint32_t kMetaInfo = 0x20 + kMetaOffset;            // 0x1A0
constexpr std::uint32_t kMetaTable = kMetaInfo + 0x40;             // 0x1E0
constexpr std::uint32_t kHeaderLength = kMetaTable + 0x20 + 2 * 0x30 + 2 * 0x10;
constexpr std::uint32_t kData0 = kHeaderLength;
constexpr std::uint32_t kData0Size = 0x20;
constexpr std::uint32_t kData1 = kData0 + kData0Size;
constexpr std::uint32_t kData1Size = 23; // the zlib stream below is 23 bytes

// zlib.compress(b"Hello, AOT-PS3!", 9); the plaintext is 15 bytes.
const std::uint8_t kZlib15[23] = {0x78, 0xda, 0xf3, 0x48, 0xcd, 0xc9, 0xc9, 0xd7, 0x51, 0x70,
                                  0xf4, 0x0f, 0xd1, 0x0d, 0x08, 0x36, 0x56, 0x04, 0x00, 0x25,
                                  0xc0, 0x04, 0x49};

std::vector<std::uint8_t> make_self(const std::uint8_t erk[32], const std::uint8_t riv[16],
                                    const std::uint8_t key[16], const std::uint8_t iv[16]) {
    std::vector<std::uint8_t> bytes(kData1 + 0x40, 0);
    std::uint8_t* base = bytes.data();

    // SCE header.
    std::memcpy(base, "SCE\0", 4);
    put_be32(base + 0x04, 3);
    put_be16(base + 0x08, 0x0000); // flags: not a debug SELF
    put_be16(base + 0x0A, 1);
    put_be32(base + 0x0C, kMetaOffset);
    put_be64(base + 0x10, kHeaderLength);
    put_be64(base + 0x18, 0x40);

    // Extended header.
    put_be64(base + 0x20, 1);                // version
    put_be64(base + 0x28, kProgIdOffset);
    put_be64(base + 0x30, kEhdrOffset);
    put_be64(base + 0x38, kPhdrOffset);
    put_be64(base + 0x40, 0);                // section headers: none
    put_be64(base + 0x48, kSegTableOffset);
    put_be64(base + 0x50, 0);                // version header
    put_be64(base + 0x58, 0);                // supplemental headers
    put_be64(base + 0x60, 0);

    // Program identification header: 32-bit program type.
    put_be32(base + kProgIdOffset + 0x0C, 1);

    // ELF64 header.
    std::uint8_t* ehdr = base + kEhdrOffset;
    std::memcpy(ehdr, "\x7f" "ELF", 4);
    ehdr[4] = 2; // ELF64
    ehdr[5] = 2; // big endian
    ehdr[6] = 1;
    put_be16(ehdr + 0x10, 2);
    put_be16(ehdr + 0x12, 21);
    put_be32(ehdr + 0x14, 1);
    put_be64(ehdr + 0x20, kPhdrOffset);
    put_be16(ehdr + 0x34, 64);
    put_be16(ehdr + 0x36, 56);
    put_be16(ehdr + 0x38, 2);
    put_be16(ehdr + 0x3A, 64);
    put_be16(ehdr + 0x3C, 0);

    // Two program headers: where each section's plaintext belongs.
    std::uint8_t* ph = base + kPhdrOffset;
    const std::uint64_t offsets[2] = {0x300, 0x320};
    const std::uint64_t sizes[2] = {kData0Size, 15};
    for (int i = 0; i < 2; ++i) {
        std::uint8_t* entry = ph + 56 * i;
        put_be32(entry, 1);
        put_be32(entry + 4, 5);
        put_be64(entry + 0x08, offsets[i]);
        put_be64(entry + 0x10, 0x10000);
        put_be64(entry + 0x18, 0x10000);
        put_be64(entry + 0x20, sizes[i]);
        put_be64(entry + 0x28, sizes[i]);
        put_be64(entry + 0x30, 0x1000);
    }

    // Segment table: plain section, then a zlib-compressed one.
    std::uint8_t* seg = base + kSegTableOffset;
    put_be64(seg, kData0);
    put_be64(seg + 0x08, kData0Size);
    put_be32(seg + 0x10, 1);
    put_be64(seg + 0x18, 1);
    put_be64(seg + 0x20, kData1);
    put_be64(seg + 0x28, kData1Size);
    put_be32(seg + 0x30, 2);
    put_be64(seg + 0x38, 1);

    // Plain section and encrypted compressed section.
    for (std::uint32_t i = 0; i < kData0Size; ++i) {
        base[kData0 + i] = static_cast<std::uint8_t>(0xA0 + i);
    }
    std::memcpy(base + kData1, kZlib15, kData1Size);

    // Metadata block: key, zero padding, IV, zero padding.
    std::uint8_t meta_info[0x40] = {};
    std::memcpy(meta_info, key, 16);
    std::memcpy(meta_info + 0x20, iv, 16);
    aotps3::crypto::aes256_cbc_encrypt(erk, riv, meta_info, sizeof meta_info,
                                       base + kMetaInfo);

    // Metadata table: header, two section headers, two 16-byte key slots.
    std::vector<std::uint8_t> table(0x20 + 2 * 0x30 + 2 * 0x10, 0);
    put_be32(table.data() + 0x0C, 2); // section count
    put_be32(table.data() + 0x10, 2); // key count

    std::uint8_t* s0 = table.data() + 0x20;
    put_be64(s0, kData0);
    put_be64(s0 + 0x08, kData0Size);
    put_be32(s0 + 0x10, 2);
    put_be32(s0 + 0x14, 0);
    put_be32(s0 + 0x20, 3); // encrypted
    put_be32(s0 + 0x24, 0); // key index
    put_be32(s0 + 0x28, 1); // IV index
    put_be32(s0 + 0x2C, 1);

    std::uint8_t* s1 = s0 + 0x30;
    put_be64(s1, kData1);
    put_be64(s1 + 0x08, kData1Size);
    put_be32(s1 + 0x10, 2);
    put_be32(s1 + 0x14, 1);
    put_be32(s1 + 0x20, 3);
    put_be32(s1 + 0x24, 0);
    put_be32(s1 + 0x28, 1);
    put_be32(s1 + 0x2C, 2); // zlib

    std::memcpy(table.data() + 0x20 + 2 * 0x30, key, 16);
    std::memcpy(table.data() + 0x20 + 2 * 0x30 + 0x10, iv, 16);

    aotps3::crypto::aes128_ctr_crypt(key, iv, table.data(), table.size(), base + kMetaTable);

    // Section payloads, AES-128-CTR under the key table's key and IV.
    aotps3::crypto::aes128_ctr_crypt(key, iv, base + kData0, kData0Size, base + kData0);
    aotps3::crypto::aes128_ctr_crypt(key, iv, base + kData1, kData1Size, base + kData1);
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

        // A segment can be pulled out of the package byte for byte.
        const fs::path segment_path = dir / "0100.bin";
        test::expect(aotps3::firmware::extract_pup_segment_fd(fd, pup, 0, segment_path.string(),
                                                              &error) ==
                         aotps3::firmware::Status::ok,
                     "a PUP segment is extracted");
        std::ifstream extracted(segment_path, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(extracted)),
                            std::istreambuf_iterator<char>());
        test::expect(content == "01\n", "the extracted segment matches the package");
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

    // Keys files.
    {
        aotps3::firmware::Keys keys;
        const std::string text =
            "# my keys\n"
            "erk = 000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f\n"
            "riv = 202122232425262728292a2b2c2d2e2f\n"
            "pup_key = ignored by this app\n";
        test::expect(aotps3::firmware::parse_keys(text, &keys, &error) ==
                         aotps3::firmware::Status::ok,
                     "a keys file with erk and riv parses");
        test::expect(keys.have_self_keys && keys.erk[0] == 0 && keys.riv[0] == 0x20,
                     "the key bytes are read in order");
        test::expect(aotps3::firmware::parse_keys("erk = 00\n", &keys, &error) ==
                         aotps3::firmware::Status::bad_self,
                     "a short erk is refused");
        test::expect(aotps3::firmware::parse_keys("riv = nada\n", &keys, &error) ==
                         aotps3::firmware::Status::bad_self,
                     "non-hex text is refused");
        test::expect(aotps3::firmware::parse_keys("nothing\n", &keys, &error) ==
                         aotps3::firmware::Status::bad_self,
                     "a line without '=' is refused");
        const fs::path keys_path = dir / "keys.txt";
        {
            std::ofstream out(keys_path);
            out << "erk = "
                   "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f\n"
                   "riv = 202122232425262728292a2b2c2d2e2f\n";
        }
        test::expect(aotps3::firmware::load_keys_file(keys_path.string(), &keys, &error) ==
                         aotps3::firmware::Status::ok,
                     "a keys file loads from disk");
        test::expect(aotps3::firmware::load_keys_file((dir / "missing.txt").string(), &keys,
                                                      &error) ==
                         aotps3::firmware::Status::io_error,
                     "a missing keys file is reported");
    }

    // An encrypted SELF decrypts into an ELF, zlib section included.
    {
        std::uint8_t erk[32];
        std::uint8_t riv[16];
        for (int i = 0; i < 32; ++i) erk[i] = static_cast<std::uint8_t>(0x40 + i);
        for (int i = 0; i < 16; ++i) riv[i] = static_cast<std::uint8_t>(0x80 + i);
        const std::uint8_t data_key[16] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};
        const std::uint8_t data_iv[16] = {7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7};
        const std::vector<std::uint8_t> self =
            make_self(erk, riv, data_key, data_iv);

        aotps3::firmware::SelfInfo info;
        test::expect(aotps3::firmware::inspect_self(self.data(), self.size(), &info, &error) ==
                         aotps3::firmware::Status::ok,
                     "the synthetic encrypted SELF is accepted");
        test::expect(info.version == 3 && info.header_type == 1,
                     "the SELF header fields are read");
        test::expect(info.header_length == kHeaderLength, "the SELF header size is read");
        test::expect(info.segments.size() == 2, "both segment entries are listed");
        test::expect(info.program_headers == 2, "the program header count is read");
        if (info.segments.size() == 2) {
            test::expect(info.segments[0].encrypted() && !info.segments[0].compressed(),
                         "the first segment is encrypted and plain");
            test::expect(info.segments[1].compressed(),
                         "the second segment is marked compressed");
        }

        aotps3::firmware::Keys keys;
        test::expect(aotps3::firmware::parse_keys(
                         "erk = 404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f\n"
                         "riv = 808182838485868788898a8b8c8d8e8f\n",
                         &keys, &error) == aotps3::firmware::Status::ok,
                     "the test keyset parses");

        std::vector<std::uint8_t> elf;
        const auto unwrapped =
            aotps3::firmware::unwrap_self(self.data(), self.size(), keys, &elf, &error);
        test::expect(unwrapped == aotps3::firmware::Status::ok, "the SELF decrypts");
        if (unwrapped != aotps3::firmware::Status::ok) {
            std::fprintf(stderr, "  %s (%s)\n",
                         aotps3::firmware::status_string(unwrapped), error.c_str());
        }
        test::expect(elf.size() == 0x320 + 15, "the output ELF has the declared size");
        if (elf.size() == 0x320 + 15) {
            test::expect(std::memcmp(elf.data(), "\x7f" "ELF", 4) == 0,
                         "the output starts with an ELF header");
            test::expect(elf[0x300] == 0xA0 && elf[0x31F] == 0xBF,
                         "the first section is decrypted in place");
            test::expect(std::memcmp(elf.data() + 0x320, "Hello, AOT-PS3!", 15) == 0,
                         "the zlib section is inflated to the right bytes");
            // p_offset of the first program header is 0x300, big-endian at
            // 0xD0 + 0x08; p_filesz is 0x20 at 0xD0 + 0x20.
            const auto read64 = [](const std::vector<std::uint8_t>& v, std::size_t at) {
                std::uint64_t value = 0;
                for (int i = 0; i < 8; ++i) {
                    value = (value << 8) | v[at + static_cast<std::size_t>(i)];
                }
                return value;
            };
            test::expect(read64(elf, 0xD0 + 0x08) == 0x300 &&
                             read64(elf, 0xD0 + 0x20) == 0x20,
                         "the program header table is copied through");
        }

        // No keys: refused with a message, never a guess.
        aotps3::firmware::Keys none;
        elf.clear();
        test::expect(aotps3::firmware::unwrap_self(self.data(), self.size(), none, &elf, &error) ==
                         aotps3::firmware::Status::bad_self,
                     "a SELF without keys is refused");
        test::expect(error.find("keys") != std::string::npos,
                     "the refusal says that keys are needed");
        test::expect(elf.empty(), "a failed unwrap writes nothing");

        // Wrong keys: the padding check catches it.
        aotps3::firmware::Keys wrong = keys;
        wrong.erk[0] = static_cast<std::uint8_t>(wrong.erk[0] ^ 0xFF);
        test::expect(aotps3::firmware::unwrap_self(self.data(), self.size(), wrong, &elf, &error) ==
                         aotps3::firmware::Status::bad_self,
                     "wrong keys are refused");

        // A truncated container is refused.
        test::expect(aotps3::firmware::inspect_self(self.data(), 0x30, &info, &error) ==
                         aotps3::firmware::Status::not_self,
                     "a short buffer is refused");
        test::expect(aotps3::firmware::unwrap_self(self.data(), 0x100, keys, &elf, &error) !=
                         aotps3::firmware::Status::ok,
                     "a truncated SELF is refused");
    }

    fs::remove_all(dir, ec);
    return test::finish("firmware.containers");
}
