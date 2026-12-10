// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// The on-device driver, run on the host: it must produce the same analysis pack
// the phone produces, so the phone path is testable without a device.

#include <fcntl.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "aotps3/ondevice.h"
#include "aotps3/pack.h"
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

std::vector<std::uint8_t> make_elf() {
    constexpr std::uint64_t offset = 0x1000;
    constexpr std::uint64_t vaddr = 0x10000;
    constexpr std::uint64_t size = 0x80;
    std::vector<std::uint8_t> image(static_cast<std::size_t>(offset + size), 0);
    std::uint8_t* base = image.data();

    base[0] = 0x7F;
    base[1] = 'E';
    base[2] = 'L';
    base[3] = 'F';
    base[4] = 2;
    base[5] = 2;
    base[6] = 1;
    put_be16(base + 16, 2);
    put_be16(base + 18, 21);
    put_be32(base + 20, 1);
    put_be64(base + 24, vaddr);
    put_be64(base + 32, 64);
    put_be16(base + 52, 64);
    put_be16(base + 54, 56);
    put_be16(base + 56, 1);

    std::uint8_t* ph = base + 64;
    put_be32(ph, 1);
    put_be32(ph + 4, 5);
    put_be64(ph + 8, offset);
    put_be64(ph + 16, vaddr);
    put_be64(ph + 24, vaddr);
    put_be64(ph + 32, size);
    put_be64(ph + 40, size);
    put_be64(ph + 48, 0x1000);

    std::uint8_t* opd = base + offset;
    put_be32(opd, 0x10030);
    put_be32(opd + 4, 0x30000);
    put_be32(opd + 8, 0x10040);
    put_be32(opd + 12, 0x30000);
    put_be32(base + offset + 0x30, 0x4E800020); // blr
    return image;
}

bool write_file(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    return out.good();
}

int open_ro(const fs::path& path) { return ::open(path.c_str(), O_RDONLY); }

} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / "aotps3_ondevice_test";
    const fs::path out = dir / "out";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(out, ec);

    const fs::path elf_path = dir / "EBOOT.elf";
    test::expect(write_file(elf_path, make_elf()), "the synthetic ELF is written");

    const int fd = open_ro(elf_path);
    test::expect(fd >= 0, "the ELF opens");
    const aotps3::ondevice::Result result =
        aotps3::ondevice::build_from_elf_fd(fd, out.string(), std::string());
    ::close(fd);

    test::expect(result.ok, "the driver analyses the image");
    test::expect(result.functions == 2, "two functions are reported");
    test::expect(result.wrote_pack, "an analysis pack is written");
    test::expect(result.text.find("cannot run") != std::string::npos,
                 "the report says the game cannot run");

    if (result.wrote_pack) {
        aotps3::pack::Pack pack;
        std::string error;
        const auto status = aotps3::pack::read_pack(result.pack_path, &pack, &error);
        test::expect(status == aotps3::pack::Status::ok, "the written pack validates");
        if (status == aotps3::pack::Status::ok) {
            test::expect(pack.manifest.title_id == "UNKNOWN", "the fallback title id is valid");
            const auto* report = pack.find("analysis/report.json");
            test::expect(report != nullptr, "the analysis report is inside the pack");
            if (report != nullptr) {
                const std::string json(report->data.begin(), report->data.end());
                test::expect(json.find("\"functions\": 2") != std::string::npos,
                             "the report counts the functions");
                test::expect(json.find("\"executable_payload\": false") != std::string::npos,
                             "the report denies an executable payload");
            }
            test::expect(pack.find("analysis/functions.txt") != nullptr,
                         "the function list is inside the pack");
        }
    }

    // A SELF container is recognised and refused with a reason, not analysed.
    {
        std::vector<std::uint8_t> self(0x40, 0);
        std::memcpy(self.data(), "SCE\0", 4);
        put_be32(self.data() + 0x04, 3);
        self[0x0B] = 3;
        put_be32(self.data() + 0x0C, 0x20);
        put_be32(self.data() + 0x10, 0x20);
        const fs::path self_path = dir / "EBOOT.BIN";
        test::expect(write_file(self_path, self), "the synthetic SELF is written");
        const int self_fd = open_ro(self_path);
        const auto self_result =
            aotps3::ondevice::build_from_elf_fd(self_fd, out.string(), std::string());
        ::close(self_fd);
        test::expect(!self_result.ok, "a SELF is not analysed as code");
        test::expect(self_result.text.find("SELF") != std::string::npos,
                     "the report names the SELF container");
    }

    fs::remove_all(dir, ec);
    return test::finish("ondevice.frontend");
}
