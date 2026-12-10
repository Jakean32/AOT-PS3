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
#include <filesystem>
#include <fstream>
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
    bool decrypted = false;
    elf::Info elf;
    ppu::Stats stats;
    std::string blocker;
};

struct Analysis {
    Plan plan;
    std::vector<std::uint8_t> code_image; ///< the image the analyser reads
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
    text += "Decryption: " + std::string(plan.decrypted ? "done with your keys" : "not used") +
            "\n";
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

/// Parses the ELF image and classifies its code. Leaves a blocker on failure.
void analyse_elf(const std::vector<std::uint8_t>& image, Plan* plan) {
    std::string error;
    const elf::Status status = elf::parse(image.data(), image.size(), &plan->elf, &error);
    if (status != elf::Status::ok) {
        plan->blocker = std::string(elf::status_string(status)) +
                        (error.empty() ? std::string() : " (" + error + ")");
        return;
    }

    for (const elf::Segment& segment : plan->elf.segments) {
        if (!segment.executable()) {
            continue;
        }
        const ppu::Stats part =
            ppu::decode(image.data() + segment.offset, static_cast<std::size_t>(segment.filesz));
        plan->stats.instructions += part.instructions;
        plan->stats.decoded += part.decoded;
        plan->stats.unknown += part.unknown;
        plan->stats.calls += part.calls;
        plan->stats.branches += part.branches;
        plan->stats.syscalls += part.syscalls;
        plan->stats.loads += part.loads;
        plan->stats.stores += part.stores;
        plan->stats.vector += part.vector;
        plan->stats.float_ops += part.float_ops;
        plan->code_bytes += segment.filesz;
    }
    if (plan->elf.functions.empty()) {
        plan->blocker = "the image has no usable .opd function descriptors";
    }
}

Analysis analyse_image(const std::vector<std::uint8_t>& image, const std::string& source,
                       const disc::Info* disc_info, const firmware::Keys& keys, bool have_keys) {
    Analysis analysis;
    Plan& plan = analysis.plan;
    analysis.code_image = image;
    plan.source = source;
    if (disc_info != nullptr) {
        plan.title_id = disc_info->title_id;
        plan.title = disc_info->title;
    }

    if (elf::looks_like_self(image.data(), image.size())) {
        firmware::SelfInfo self;
        std::string error;
        const firmware::Status inspect =
            firmware::inspect_self(image.data(), image.size(), &self, &error);
        if (inspect != firmware::Status::ok) {
            plan.image_kind = "SELF (header unreadable)";
            plan.blocker = std::string("The SELF header cannot be read: ") +
                           firmware::status_string(inspect) +
                           (error.empty() ? std::string() : " (" + error + ")");
            return analysis;
        }
        plan.self_segments = static_cast<std::uint32_t>(self.segments.size());
        plan.image_kind = self.is_debug() ? "SELF (debug, plaintext)" : "SELF (encrypted)";

        if (!self.is_debug()) {
            if (!have_keys) {
                plan.blocker =
                    "EBOOT.BIN is an encrypted SELF. Load your own keys file first\n"
                    "(the 'erk' and 'riv' values of your firmware keys). With your\n"
                    "keys loaded, the app decrypts the image on the phone.";
                return analysis;
            }
            std::vector<std::uint8_t> decrypted;
            const firmware::Status unwrapped =
                firmware::unwrap_self(image.data(), image.size(), keys, &decrypted, &error);
            if (unwrapped != firmware::Status::ok) {
                plan.image_kind = "SELF (decryption failed)";
                plan.blocker = std::string("The SELF container did not decrypt: ") +
                               firmware::status_string(unwrapped) +
                               (error.empty() ? std::string() : " (" + error + ")");
                return analysis;
            }
            plan.decrypted = true;
            analysis.code_image = std::move(decrypted);
        }

        if (!elf::looks_like_elf(analysis.code_image.data(), analysis.code_image.size())) {
            plan.image_kind = "SELF (no ELF inside)";
            plan.blocker = "the container decrypted, but its payload is not an ELF image";
            return analysis;
        }
        analyse_elf(analysis.code_image, &plan);
        if (plan.decrypted) {
            plan.image_kind = "SELF, decrypted to ELF64 PowerPC";
        }
        return analysis;
    }

    if (!elf::looks_like_elf(image.data(), image.size())) {
        plan.image_kind = "unknown";
        plan.blocker = "the file is neither an ELF image nor a SELF container";
        return analysis;
    }

    plan.image_kind = "ELF64 PowerPC";
    analyse_elf(image, &plan);
    return analysis;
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
    result.decrypted = plan.decrypted;
    result.ok = plan.blocker.empty() && !plan.elf.functions.empty();
    return result;
}

} // namespace

namespace {

struct UserKeys {
    firmware::Keys keys;
    bool loaded = false;
    std::string note;
};

UserKeys load_user_keys(const std::string& path) {
    UserKeys out;
    if (path.empty()) {
        out.note = "Keys: none loaded; an encrypted SELF cannot be read.";
        return out;
    }
    std::string error;
    const firmware::Status status = firmware::load_keys_file(path, &out.keys, &error);
    if (status != firmware::Status::ok) {
        out.note = "Keys: " + std::string(firmware::status_string(status)) +
                   (error.empty() ? std::string() : " (" + error + ")");
        return out;
    }
    out.loaded = true;
    out.note = "Keys: loaded from " + path;
    return out;
}

bool read_file(const std::string& path, std::vector<std::uint8_t>* out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return false;
    }
    const std::streamsize size = in.tellg();
    if (size <= 0 || static_cast<std::uint64_t>(size) > kMaxImageBytes) {
        return false;
    }
    out->resize(static_cast<std::size_t>(size));
    in.seekg(0, std::ios::beg);
    in.read(reinterpret_cast<char*>(out->data()), size);
    return in.good();
}

} // namespace

Result build_from_iso_fd(int fd, const std::string& out_dir, const std::string& keys_path) {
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

    const UserKeys user = load_user_keys(keys_path);
    const Analysis analysis =
        analyse_image(eboot, "EBOOT.BIN from the disc image", &info, user.keys, user.loaded);
    result = finish(analysis.plan, analysis.code_image, out_dir);
    result.text = user.note + "\n" + result.text;
    return result;
}

Result build_from_elf_fd(int fd, const std::string& out_dir, const std::string& keys_path) {
    Result result;
    std::vector<std::uint8_t> image;
    std::string error;
    if (!read_all_fd(fd, &image, &error)) {
        result.text = "Cannot read this file: " + error;
        return result;
    }
    const UserKeys user = load_user_keys(keys_path);
    const Analysis analysis =
        analyse_image(image, "file opened by the user", nullptr, user.keys, user.loaded);
    result = finish(analysis.plan, analysis.code_image, out_dir);
    result.text = user.note + "\n" + result.text;
    return result;
}

Result install_firmware_fd(int fd, const std::string& out_dir, const std::string& keys_path) {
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

    const UserKeys user = load_user_keys(keys_path);
    const std::string dir = out_dir + "/firmware";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec && !std::filesystem::is_directory(dir, ec)) {
        result.text = "Cannot create " + dir;
        return result;
    }

    std::string text = "PS3 firmware package\n\n" + user.note + "\n\n";
    std::uint32_t decrypted = 0;
    char line[200];
    for (std::size_t i = 0; i < pup.segments.size(); ++i) {
        const firmware::Segment& segment = pup.segments[i];
        const char* name = firmware::segment_name(segment.id);
        std::snprintf(line, sizeof line, "%08llx",
                      static_cast<unsigned long long>(segment.id));
        const std::string base = dir + "/" + line;
        const std::string bin = base + ".bin";
        const firmware::Status wrote =
            firmware::extract_pup_segment_fd(fd, pup, i, bin, &error);
        if (wrote != firmware::Status::ok) {
            text += "segment " + std::string(line) + ": " + firmware::status_string(wrote) +
                    "\n";
            continue;
        }
        ++result.files_written;
        std::snprintf(line, sizeof line, "%10llu bytes  %s",
                      static_cast<unsigned long long>(segment.size),
                      name != nullptr ? name : "unknown segment");
        text += "wrote " + std::string(line) + "\n";

        std::vector<std::uint8_t> payload;
        if (!read_file(bin, &payload)) {
            continue;
        }
        if (payload.size() < 4 || std::memcmp(payload.data(), "SCE\0", 4) != 0) {
            continue;
        }
        if (!user.loaded) {
            text += "  it is an encrypted SELF; load a keys file to decrypt it\n";
            continue;
        }
        std::vector<std::uint8_t> elf;
        const firmware::Status unwrapped =
            firmware::unwrap_self(payload.data(), payload.size(), user.keys, &elf, &error);
        if (unwrapped != firmware::Status::ok) {
            text += "  SELF not decrypted: " + std::string(firmware::status_string(unwrapped)) +
                    (error.empty() ? std::string() : " (" + error + ")") + "\n";
            continue;
        }
        const std::string elf_path = base + ".elf";
        std::ofstream out(elf_path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(elf.data()),
                  static_cast<std::streamsize>(elf.size()));
        if (!out.good()) {
            text += "  cannot write " + elf_path + "\n";
            continue;
        }
        ++result.files_written;
        ++decrypted;
        text += "  decrypted to " + elf_path + " (" + human_bytes(elf.size()) + ")\n";
    }

    if (decrypted > 0) {
        result.decrypted = true;
    }
    text += "\n" + std::to_string(result.files_written) + " files in " + dir + "\n";
    if (decrypted == 0) {
        text += "No module was decrypted. The segments are stored as they are;\n";
        text += "without your own keys the app cannot open an encrypted SELF.\n";
    }
    result.text = text;
    result.ok = result.files_written > 0;
    return result;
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
    text += "\nThis app ships no Sony keys. Install this package with a keys\n";
    text += "file loaded to extract and decrypt its SELF modules.\n";
    result.text = text;
    result.ok = true;
    return result;
}

} // namespace aotps3::ondevice
