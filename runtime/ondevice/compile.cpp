// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// The on-device build driver. The same code runs on the host and on Android;
// the only difference is who calls it. A test can therefore exercise the whole
// front end against a synthetic image without a phone.

#include "aotps3/ondevice.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "aotps3/disc.h"
#include "aotps3/elf.h"
#include "aotps3/firmware.h"
#include "aotps3/pack.h"
#include "aotps3/ppu.h"
#include "aotps3/version.h"

namespace aotps3::ondevice {
namespace {

constexpr std::uint64_t kMaxImageBytes = std::uint64_t{512} << 20;
constexpr std::uint32_t kMaxFunctionsPerFile = 4096;

/// Loads the whole descriptor into memory. The limit is deliberate: the front
/// end analyses one EBOOT, not a 40 GB disc.
bool read_all_fd(int fd, std::vector<std::uint8_t>* out, std::string* error) {
    struct stat st {};
    if (::fstat(fd, &st) != 0 || st.st_size <= 0) {
        *error = "cannot size the file";
        return false;
    }
    const auto size = static_cast<std::uint64_t>(st.st_size);
    if (size > kMaxImageBytes) {
        *error = "the file is larger than the 512 MB working limit";
        return false;
    }
    out->resize(static_cast<std::size_t>(size));
    std::size_t done = 0;
    while (done < out->size()) {
        const ssize_t n =
            ::pread(fd, out->data() + done, out->size() - done, static_cast<off_t>(done));
        if (n <= 0) {
            *error = "cannot read the file";
            return false;
        }
        done += static_cast<std::size_t>(n);
    }
    return true;
}

std::string json_string(const std::string& value) {
    std::string out = "\"";
    for (const char ch : value) {
        const auto c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(ch);
        } else if (c < 0x20) {
            char buffer[8];
            std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
            out += buffer;
        } else {
            out.push_back(ch);
        }
    }
    out.push_back('"');
    return out;
}

std::string human_bytes(std::uint64_t bytes) {
    static const char* const units[] = {"B", "KB", "MB", "GB"};
    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < sizeof units / sizeof units[0]) {
        value /= 1024.0;
        ++unit;
    }
    char text[64];
    std::snprintf(text, sizeof text, unit == 0 ? "%.0f %s" : "%.1f %s", value, units[unit]);
    return text;
}

struct Plan {
    std::string title_id = "UNKNOWN";
    std::string title;
    std::string source;
    std::string image_kind = "unknown";
    std::uint64_t code_bytes = 0;
    std::uint32_t self_segments = 0;
    elf::Info elf;
    ppu::Stats stats;
    std::string blocker;
};

std::string report_json(const Plan& plan) {
    std::string out;
    out += "{\n";
    out += "  \"schema\": 1,\n";
    out += "  \"kind\": " + json_string("aotps3.analysis") + ",\n";
    out += "  \"toolchain_id\": " + json_string(aotps3::toolchain_id()) + ",\n";
    out += "  \"title_id\": " + json_string(plan.title_id) + ",\n";
    out += "  \"title\": " + json_string(plan.title) + ",\n";
    out += "  \"source\": " + json_string(plan.source) + ",\n";
    out += "  \"image_kind\": " + json_string(plan.image_kind) + ",\n";
    out += "  \"code_bytes\": " + std::to_string(plan.code_bytes) + ",\n";
    out += "  \"self_segments\": " + std::to_string(plan.self_segments) + ",\n";
    out += "  \"elf_segments\": " + std::to_string(plan.elf.segments.size()) + ",\n";
    out += "  \"functions\": " + std::to_string(plan.elf.functions.size()) + ",\n";
    out += "  \"toc_consistent\": " +
           std::string(plan.elf.toc_consistent ? "true" : "false") + ",\n";
    out += "  \"instructions\": " + std::to_string(plan.stats.instructions) + ",\n";
    out += "  \"instructions_decoded\": " + std::to_string(plan.stats.decoded) + ",\n";
    out += "  \"instructions_unknown\": " + std::to_string(plan.stats.unknown) + ",\n";
    out += "  \"calls\": " + std::to_string(plan.stats.calls) + ",\n";
    out += "  \"syscalls\": " + std::to_string(plan.stats.syscalls) + ",\n";
    out += "  \"vector\": " + std::to_string(plan.stats.vector) + ",\n";
    out += "  \"translator\": " + json_string("not implemented in this prerelease") + ",\n";
    out += "  \"executable_payload\": false,\n";
    out += "  \"note\": " + json_string("Analysis only. No PPU code was translated to ARM64.") +
           "\n";
    out += "}\n";
    return out;
}

std::string function_list(const Plan& plan, const std::vector<std::uint8_t>& image) {
    std::string out;
    char line[96];
    std::snprintf(line, sizeof line, "# %zu functions\n", plan.elf.functions.size());
    out += line;
    std::uint32_t emitted = 0;
    for (const elf::Function& function : plan.elf.functions) {
        if (emitted >= kMaxFunctionsPerFile) {
            out += "# list truncated\n";
            break;
        }
        std::uint64_t offset = 0;
        if (!elf::vaddr_to_offset(plan.elf.segments, function.address, &offset)) {
            continue;
        }
        std::snprintf(line, sizeof line, "%08x %08x", function.address, function.toc);
        out += line;
        if (offset + 4 <= image.size()) {
            const std::uint32_t word = (static_cast<std::uint32_t>(image[offset]) << 24) |
                                       (static_cast<std::uint32_t>(image[offset + 1]) << 16) |
                                       (static_cast<std::uint32_t>(image[offset + 2]) << 8) |
                                       static_cast<std::uint32_t>(image[offset + 3]);
            const char* mnemonic = ppu::name(word);
            out += "  ";
            out += mnemonic != nullptr ? mnemonic : "unknown";
        }
        out.push_back('\n');
        ++emitted;
    }
    return out;
}

/// Writes the analysis pack. Returns the path, or the error text on failure.
std::string write_analysis_pack(const Plan& plan, const std::vector<std::uint8_t>& image,
                                const std::string& out_dir, bool* written) {
    *written = false;
    pack::Manifest manifest;
    manifest.title_id = plan.title_id;
    manifest.title = plan.title.empty() ? plan.title_id : plan.title;
    manifest.toolchain_id = aotps3::toolchain_id();

    std::vector<pack::Entry> entries;

    pack::Entry report;
    report.name = "analysis/report.json";
    const std::string json = report_json(plan);
    report.data.assign(json.begin(), json.end());
    entries.push_back(std::move(report));

    pack::Entry functions;
    functions.name = "analysis/functions.txt";
    const std::string list = function_list(plan, image);
    functions.data.assign(list.begin(), list.end());
    entries.push_back(std::move(functions));

    pack::Entry notice;
    notice.name = "analysis/README.txt";
    const char* text =
        "This pack contains analysis only.\n"
        "No PPU or SPU code was translated, and nothing here can run.\n"
        "It exists so the phone-side front end can be exercised end to end\n"
        "and so a later build has a place to put the translated code.\n";
    notice.data.assign(text, text + std::strlen(text));
    entries.push_back(std::move(notice));

    const std::string path = out_dir + "/" + manifest.title_id + ".aotpkg";
    std::string error;
    const pack::Status status = pack::write_pack(path, manifest, std::move(entries), &error);
    if (status != pack::Status::ok) {
        return "pack not written: " + std::string(pack::status_string(status)) +
               (error.empty() ? std::string() : " (" + error + ")");
    }
    *written = true;
    return path;
}

void describe(const Plan& plan, const std::string& pack_note, Result* result) {
    result->functions = static_cast<std::uint32_t>(plan.elf.functions.size());
    result->instructions = plan.stats.instructions;
    result->decoded = plan.stats.decoded;

    std::string text;
    if (!plan.title_id.empty()) {
        text += "ID:        " + plan.title_id + "\n";
    }
    if (!plan.title.empty()) {
        text += "Title:     " + plan.title + "\n";
    }
    text += "Input:     " + plan.image_kind + "\n";
    if (plan.self_segments > 0) {
        text += "SELF:      " + std::to_string(plan.self_segments) + " control entries\n";
    }
    if (!plan.elf.segments.empty()) {
        text += "Segments:  " + std::to_string(plan.elf.segments.size()) + " loadable\n";
        text += "Code:      " + human_bytes(plan.code_bytes) + "\n";
        text += "Functions: " + std::to_string(plan.elf.functions.size()) + " from .opd\n";
        text += "Words:     " + std::to_string(plan.stats.instructions) + " decoded, " +
                std::to_string(plan.stats.unknown) + " unknown\n";
        text += "Calls:     " + std::to_string(plan.stats.calls) + ", syscalls " +
                std::to_string(plan.stats.syscalls) + ", vector " +
                std::to_string(plan.stats.vector) + "\n";
    }
    text += "\n" + pack_note + "\n";
    if (!plan.blocker.empty()) {
        text += "\nCannot analyse the code:\n" + plan.blocker + "\n";
    }
    text += "\nThe compiler back end is not in this prerelease.\n";
    text += "No ARM64 code was produced, and the game cannot run.\n";
    result->text = text;
}

Plan analyse_image(const std::vector<std::uint8_t>& image, const std::string& source,
                   const disc::Info* disc_info) {
    Plan plan;
    plan.source = source;
    if (disc_info != nullptr) {
        plan.title_id = disc_info->title_id;
        plan.title = disc_info->title;
    }

    if (elf::looks_like_self(image.data(), image.size())) {
        plan.image_kind = "SELF (encrypted or signed)";
        firmware::SelfInfo self;
        std::string error;
        if (firmware::inspect_self(image.data(), image.size(), &self, &error) ==
            firmware::Status::ok) {
            plan.self_segments = static_cast<std::uint32_t>(self.segments.size());
        }
        plan.blocker =
            "EBOOT.BIN is a SELF container. Its code is encrypted with keys that\n"
            "this project does not ship. Pick a decrypted EBOOT.ELF (use your own\n"
            "dump and your own keys), and the app will read it on the phone.";
        return plan;
    }

    if (!elf::looks_like_elf(image.data(), image.size())) {
        plan.image_kind = "unknown";
        plan.blocker = "the file is neither an ELF image nor a SELF container";
        return plan;
    }

    plan.image_kind = "ELF64 PowerPC";
    std::string error;
    const elf::Status status = elf::parse(image.data(), image.size(), &plan.elf, &error);
    if (status != elf::Status::ok) {
        plan.blocker = std::string(elf::status_string(status)) +
                       (error.empty() ? std::string() : " (" + error + ")");
        return plan;
    }

    for (const elf::Segment& segment : plan.elf.segments) {
        if (!segment.executable()) {
            continue;
        }
        const ppu::Stats part =
            ppu::decode(image.data() + segment.offset, static_cast<std::size_t>(segment.filesz));
        plan.stats.instructions += part.instructions;
        plan.stats.decoded += part.decoded;
        plan.stats.unknown += part.unknown;
        plan.stats.calls += part.calls;
        plan.stats.branches += part.branches;
        plan.stats.syscalls += part.syscalls;
        plan.stats.loads += part.loads;
        plan.stats.stores += part.stores;
        plan.stats.vector += part.vector;
        plan.stats.float_ops += part.float_ops;
        plan.code_bytes += segment.filesz;
    }
    if (plan.elf.functions.empty()) {
        plan.blocker = "the image has no usable .opd function descriptors";
    }
    return plan;
}

Result finish(Plan plan, const std::vector<std::uint8_t>& image, const std::string& out_dir) {
    Result result;
    bool written = false;
    std::string pack_note = "Analysis pack not written.";
    if (!out_dir.empty()) {
        const std::string path = write_analysis_pack(plan, image, out_dir, &written);
        if (written) {
            pack_note = "Analysis pack: " + path;
            result.pack_path = path;
            result.wrote_pack = true;
        } else {
            pack_note = path;
        }
    }
    describe(plan, pack_note, &result);
    result.ok = plan.blocker.empty() && !plan.elf.functions.empty();
    return result;
}

} // namespace

Result build_from_iso_fd(int fd, const std::string& out_dir) {
    Result result;
    disc::Info info;
    std::string error;
    const disc::Status status = disc::probe_iso_fd(fd, &info, &error);
    if (status != disc::Status::ok) {
        result.text = std::string("Cannot use this image.\n\n") + disc::status_string(status) +
                      (error.empty() ? std::string() : "\n(" + error + ")");
        return result;
    }

    std::vector<std::uint8_t> eboot;
    const disc::Status extracted =
        disc::extract_file_fd(fd, "PS3_GAME/USRDIR/EBOOT.BIN", &eboot, &error);
    if (extracted != disc::Status::ok) {
        result.text = "PS3 disc found: " + info.title_id + " (" + info.title + ")\n\n" +
                      "Cannot read PS3_GAME/USRDIR/EBOOT.BIN:\n" +
                      disc::status_string(extracted) +
                      (error.empty() ? std::string() : " (" + error + ")");
        return result;
    }

    return finish(analyse_image(eboot, "EBOOT.BIN from the disc image", &info), eboot, out_dir);
}

Result build_from_elf_fd(int fd, const std::string& out_dir) {
    Result result;
    std::vector<std::uint8_t> image;
    std::string error;
    if (!read_all_fd(fd, &image, &error)) {
        result.text = "Cannot read this file: " + error;
        return result;
    }
    return finish(analyse_image(image, "file opened by the user", nullptr), image, out_dir);
}

Result inspect_firmware_fd(int fd) {
    Result result;
    firmware::PupInfo pup;
    std::string error;
    const firmware::Status status = firmware::inspect_pup_fd(fd, &pup, &error);
    if (status != firmware::Status::ok) {
        result.text = std::string("Cannot read this firmware package.\n\n") +
                      firmware::status_string(status) +
                      (error.empty() ? std::string() : "\n(" + error + ")");
        return result;
    }

    char line[160];
    std::string text = "PS3 firmware package (PUP)\n\n";
    std::snprintf(line, sizeof line, "Package version: %llu\n",
                  static_cast<unsigned long long>(pup.package_version));
    text += line;
    std::snprintf(line, sizeof line, "Image version:   %llu\n",
                  static_cast<unsigned long long>(pup.image_version));
    text += line;
    text += "Segments:        " + std::to_string(pup.segments.size()) + "\n\n";
    for (const firmware::Segment& segment : pup.segments) {
        const char* name = firmware::segment_name(segment.id);
        std::snprintf(line, sizeof line, "%08llx  %10llu bytes  %s%s\n",
                      static_cast<unsigned long long>(segment.id),
                      static_cast<unsigned long long>(segment.size),
                      name != nullptr ? name : "unknown segment",
                      segment.digest_present ? "  [digest]" : "");
        text += line;
    }
    text += "\nThe segments stay encrypted. This app ships no Sony keys, so it\n";
    text += "cannot decrypt them. It reads and lists the package only.\n";
    result.text = text;
    result.ok = true;
    return result;
}

} // namespace aotps3::ondevice
