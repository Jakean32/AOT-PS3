// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// Disc probe: builds a tiny synthetic ISO9660 image with PS3_GAME/PARAM.SFO and
// checks that the probe finds the title id, and that it refuses images that are
// not PS3 discs. Synthetic only: no game data is ever needed or stored.

#include <fcntl.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "aotps3/disc.h"
#include "check.h"

namespace {

namespace fs = std::filesystem;

constexpr std::uint32_t kSector = 2048;

void put_le32(std::uint8_t* p, std::uint32_t value) {
    p[0] = static_cast<std::uint8_t>(value);
    p[1] = static_cast<std::uint8_t>(value >> 8);
    p[2] = static_cast<std::uint8_t>(value >> 16);
    p[3] = static_cast<std::uint8_t>(value >> 24);
}

std::vector<std::uint8_t> make_sfo() {
    struct Field {
        const char* key;
        const char* value;
    };
    const Field fields[] = {
        {"APP_VER", "01.00"},
        {"TITLE_ID", "BLUS30123"},
        {"TITLE", "Synthetic Test Title"},
        {"VERSION", "01.0000"},
    };

    const std::size_t count = sizeof fields / sizeof fields[0];
    const std::size_t header = 20;
    const std::size_t entry_table = header + count * 16;

    std::string keys;
    std::string data;
    std::vector<std::uint16_t> key_offsets;
    std::vector<std::uint32_t> data_offsets;
    for (const Field& field : fields) {
        key_offsets.push_back(static_cast<std::uint16_t>(keys.size()));
        keys += field.key;
        keys.push_back('\0');
        data_offsets.push_back(static_cast<std::uint32_t>(data.size()));
        data += field.value;
        data.push_back('\0');
    }

    std::vector<std::uint8_t> sfo(entry_table + keys.size() + data.size(), 0);
    sfo[0] = 0;
    sfo[1] = 'P';
    sfo[2] = 'S';
    sfo[3] = 'F';
    put_le32(&sfo[4], 0x00000101u);
    put_le32(&sfo[8], static_cast<std::uint32_t>(entry_table));
    put_le32(&sfo[12], static_cast<std::uint32_t>(entry_table + keys.size()));
    put_le32(&sfo[16], static_cast<std::uint32_t>(count));

    for (std::size_t i = 0; i < count; ++i) {
        std::uint8_t* entry = &sfo[header + i * 16];
        entry[0] = static_cast<std::uint8_t>(key_offsets[i]);
        entry[1] = static_cast<std::uint8_t>(key_offsets[i] >> 8);
        put_le32(entry + 4, static_cast<std::uint32_t>(std::strlen(fields[i].value) + 1));
        put_le32(entry + 12, data_offsets[i]);
    }
    std::memcpy(&sfo[entry_table], keys.data(), keys.size());
    std::memcpy(&sfo[entry_table + keys.size()], data.data(), data.size());
    return sfo;
}

std::vector<std::uint8_t> directory_record(const std::string& name, std::uint32_t extent,
                                           std::uint32_t size, bool is_dir) {
    std::vector<std::uint8_t> record(33 + name.size(), 0);
    put_le32(&record[2], extent);
    put_le32(&record[10], size);
    record[25] = is_dir ? 0x02 : 0x00;
    record[28] = 0x01;
    record[32] = static_cast<std::uint8_t>(name.size());
    std::memcpy(&record[33], name.data(), name.size());
    if (record.size() % 2 != 0) {
        record.push_back(0);
    }
    record[0] = static_cast<std::uint8_t>(record.size());
    return record;
}

void append_dir(std::vector<std::uint8_t>* image, std::uint32_t sector,
                const std::vector<std::vector<std::uint8_t>>& records) {
    std::size_t offset = static_cast<std::size_t>(sector) * kSector;
    for (const auto& record : records) {
        std::memcpy(image->data() + offset, record.data(), record.size());
        offset += record.size();
    }
}

/// Lays out: 16 = PVD, 20 = root, 21 = PS3_GAME, 22 = PARAM.SFO.
std::vector<std::uint8_t> make_iso(bool with_ps3_game) {
    const std::uint32_t last_sector = 22;
    std::vector<std::uint8_t> image(static_cast<std::size_t>(last_sector + 1) * kSector, 0);

    std::uint8_t* pvd = image.data() + 16 * kSector;
    pvd[0] = 1;
    std::memcpy(pvd + 1, "CD001", 5);
    pvd[6] = 1;
    const auto root_record = directory_record(std::string(1, '\0'), 20, kSector, true);
    std::memcpy(pvd + 156, root_record.data(), root_record.size());

    std::vector<std::vector<std::uint8_t>> root_records = {
        directory_record(std::string(1, '\0'), 20, kSector, true),
        directory_record(std::string(1, '\1'), 20, kSector, true)};
    if (with_ps3_game) {
        root_records.push_back(directory_record("PS3_GAME", 21, kSector, true));
    }
    append_dir(&image, 20, root_records);

    if (!with_ps3_game) {
        return image;
    }

    const auto sfo = make_sfo();
    append_dir(&image, 21,
               {directory_record(std::string(1, '\0'), 21, kSector, true),
                directory_record(std::string(1, '\1'), 20, kSector, true),
                directory_record("PARAM.SFO;1", 22, static_cast<std::uint32_t>(sfo.size()),
                                 false)});
    std::memcpy(image.data() + 22 * kSector, sfo.data(), sfo.size());
    return image;
}

void write_image(const fs::path& path, const std::vector<std::uint8_t>& image) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(image.data()),
              static_cast<std::streamsize>(image.size()));
}

aotps3::disc::Status probe(const fs::path& path, aotps3::disc::Info* info, std::string* error) {
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        return aotps3::disc::Status::io_error;
    }
    const aotps3::disc::Status status = aotps3::disc::probe_iso_fd(fd, info, error);
    ::close(fd);
    return status;
}

} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / "aotps3_disc_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    const fs::path good = dir / "good.iso";
    write_image(good, make_iso(true));

    aotps3::disc::Info info;
    std::string error;
    const aotps3::disc::Status good_status = probe(good, &info, &error);
    test::expect(good_status == aotps3::disc::Status::ok, "a PS3 ISO is accepted");
    if (good_status != aotps3::disc::Status::ok) {
        std::fprintf(stderr, "  probe failed: %s (%s)\n",
                     aotps3::disc::status_string(good_status), error.c_str());
    }
    test::expect(info.title_id == "BLUS30123", "the title id is read");
    test::expect(info.title == "Synthetic Test Title", "the title is read");
    test::expect(info.app_version == "01.00", "the app version is read");
    test::expect(info.system_version == "01.0000", "the system version is read");
    test::expect(info.image_bytes == fs::file_size(good), "the image size is reported");
    test::expect(!info.has_disc_sfb, "a missing PS3_DISC.SFB is reported as missing");

    const fs::path no_game = dir / "nogame.iso";
    write_image(no_game, make_iso(false));
    test::expect(probe(no_game, &info, &error) == aotps3::disc::Status::not_ps3_disc,
                 "an ISO without PS3_GAME is refused");

    const fs::path not_iso = dir / "notiso.iso";
    {
        std::vector<std::uint8_t> junk(64 * 1024, 0xAA);
        write_image(not_iso, junk);
    }
    test::expect(probe(not_iso, &info, &error) == aotps3::disc::Status::not_iso9660,
                 "a non-ISO image is refused");
    test::expect(!error.empty(), "a refusal gives a reason");

    fs::remove_all(dir, ec);
    return test::finish("disc.probe");
}
