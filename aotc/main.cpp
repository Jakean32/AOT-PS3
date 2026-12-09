// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// aotc - the AOT-PS3 build-time compiler.
//
// Implemented so far: version/help (P0.1), pack (P0.4), coverage summary (P0.6).
// Subcommands are added with their phases:
//   P1  inspect, lift      P3  spu        P4  shaders
//   P7  build, package     P5  coverage diff

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "aotps3/coverage.h"
#include "aotps3/pack.h"
#include "aotps3/version.h"

namespace {

void print_usage(std::FILE* out) {
    std::fprintf(out,
        "aotc - AOT-PS3 build-time compiler\n"
        "\n"
        "usage: aotc <command> [options]\n"
        "\n"
        "commands:\n"
        "  version                 print version and build identity\n"
        "  pack info <file>        validate a pack and print its manifest\n"
        "  pack create --out <f> --title-id <ID> [--title <name>]\n"
        "              [--file <name>=<path>]...\n"
        "                          build a pack from files\n"
        "  coverage summary <file> print AOT/HLE/JIT totals from a run\n"
        "  help                    print this help\n"
        "\n"
        "planned (not implemented yet):\n"
        "  inspect        analyse an EBOOT/PRX set and report AOT coverage\n"
        "  build          lift PPU/SPU/shaders and compile ARM64 shared objects\n"
        "  coverage diff  diff a run's coverage against a pack's predictions\n"
        "  package        assemble an installable APK/AAB for one title\n"
        "\n"
        "Note: aotc never decrypts media and ships no keys. It consumes an\n"
        "already-decrypted EBOOT.elf that you produced from your own disc.\n");
}

void print_pack_usage(std::FILE* out) {
    std::fprintf(out,
        "usage: aotc pack <info|create> [options]\n"
        "\n"
        "  aotc pack info game.aotpkg\n"
        "  aotc pack create --out game.aotpkg --title-id BLUS30123 \\\n"
        "      --title \"My Title\" --file ppu/libgame_ppu.so=build/libgame_ppu.so\n");
}

/// Reads a small file into memory. Packs are capped, so a plain stream read is
/// enough; a file above the v1 limit is refused by the size check.
bool read_file(const char* path, std::vector<std::uint8_t>* out, std::string* error) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        *error = std::string("cannot open ") + path;
        return false;
    }
    const std::streamsize size = in.tellg();
    if (size < 0) {
        *error = std::string("cannot size ") + path;
        return false;
    }
    if (static_cast<std::uint64_t>(size) > aotps3::pack::kMaxEntryBytes) {
        *error = std::string("file is too large for a v1 entry: ") + path;
        return false;
    }
    out->resize(static_cast<std::size_t>(size));
    in.seekg(0, std::ios::beg);
    in.read(reinterpret_cast<char*>(out->data()), size);
    if (!in.good() && !in.eof()) {
        *error = std::string("cannot read ") + path;
        return false;
    }
    return true;
}

int pack_info(const char* path) {
    aotps3::pack::Pack pack;
    std::string error;
    const aotps3::pack::Status status = aotps3::pack::read_pack(path, &pack, &error);
    if (status != aotps3::pack::Status::ok) {
        std::fprintf(stderr, "aotc: %s: %s: %s\n", path, aotps3::pack::status_string(status),
                     error.c_str());
        return 1;
    }

    const auto& m = pack.manifest;
    std::printf("%s\n", path);
    std::printf("  schema:        %u\n", static_cast<unsigned>(m.schema));
    std::printf("  title id:      %s\n", m.title_id.c_str());
    std::printf("  title:         %s\n", m.title.c_str());
    std::printf("  abi:           %s\n", m.abi.c_str());
    std::printf("  toolchain id:  %s\n", m.toolchain_id.c_str());
    std::printf("  created:       %s\n", m.created.c_str());
    std::printf("  payload crc32: %08x\n", static_cast<unsigned>(m.payload_crc32));
    std::printf("  entries:       %zu payload (+ manifest.json)\n", pack.entries.size());
    std::uint64_t total = 0;
    for (const auto& entry : pack.entries) {
        total += entry.data.size();
        std::printf("    %-40s %10zu bytes\n", entry.name.c_str(), entry.data.size());
    }
    std::printf("  payload size:  %llu bytes\n", static_cast<unsigned long long>(total));
    return 0;
}

int pack_create(int argc, char** argv) {
    aotps3::pack::Manifest manifest;
    manifest.toolchain_id = aotps3::toolchain_id();
    std::string out;
    std::vector<aotps3::pack::Entry> entries;
    std::string error;

    for (int i = 0; i < argc; ++i) {
        const std::string arg = argv[i];
        const auto value = [&](const char* name) -> const char* {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "aotc: %s needs a value\n", name);
                return nullptr;
            }
            return argv[++i];
        };
        if (arg == "--out") {
            const char* v = value("--out");
            if (v == nullptr) return 2;
            out = v;
        } else if (arg == "--title-id") {
            const char* v = value("--title-id");
            if (v == nullptr) return 2;
            manifest.title_id = v;
        } else if (arg == "--title") {
            const char* v = value("--title");
            if (v == nullptr) return 2;
            manifest.title = v;
        } else if (arg == "--created") {
            const char* v = value("--created");
            if (v == nullptr) return 2;
            manifest.created = v;
        } else if (arg == "--file") {
            const char* v = value("--file");
            if (v == nullptr) return 2;
            const std::string spec = v;
            const std::size_t eq = spec.find('=');
            if (eq == std::string::npos || eq == 0 || eq + 1 >= spec.size()) {
                std::fprintf(stderr, "aotc: --file wants <name>=<path>, got '%s'\n", v);
                return 2;
            }
            aotps3::pack::Entry entry;
            entry.name = spec.substr(0, eq);
            if (!read_file(spec.c_str() + eq + 1, &entry.data, &error)) {
                std::fprintf(stderr, "aotc: %s\n", error.c_str());
                return 1;
            }
            entries.push_back(std::move(entry));
        } else {
            std::fprintf(stderr, "aotc: unknown option '%s'\n", arg.c_str());
            print_pack_usage(stderr);
            return 2;
        }
    }

    if (out.empty() || manifest.title_id.empty()) {
        std::fprintf(stderr, "aotc: --out and --title-id are required\n");
        print_pack_usage(stderr);
        return 2;
    }
    if (manifest.title.empty()) {
        manifest.title = manifest.title_id;
    }

    const auto status = aotps3::pack::write_pack(out, manifest, std::move(entries), &error);
    if (status != aotps3::pack::Status::ok) {
        std::fprintf(stderr, "aotc: %s: %s: %s\n", out.c_str(),
                     aotps3::pack::status_string(status), error.c_str());
        return 1;
    }
    std::printf("wrote %s\n", out.c_str());
    return 0;
}

int pack_command(int argc, char** argv) {
    if (argc < 2) {
        print_pack_usage(stderr);
        return 2;
    }
    const char* sub = argv[0];
    if (std::strcmp(sub, "info") == 0) {
        if (argc != 2) {
            print_pack_usage(stderr);
            return 2;
        }
        return pack_info(argv[1]);
    }
    if (std::strcmp(sub, "create") == 0) {
        return pack_create(argc - 1, argv + 1);
    }
    std::fprintf(stderr, "aotc: unknown pack command '%s'\n", sub);
    print_pack_usage(stderr);
    return 2;
}

int coverage_summary(const char* path) {
    std::vector<std::uint8_t> bytes;
    std::string error;
    if (!read_file(path, &bytes, &error)) {
        std::fprintf(stderr, "aotc: %s\n", error.c_str());
        return 1;
    }
    const std::string text(bytes.begin(), bytes.end());

    aotps3::coverage::Report report;
    if (!aotps3::coverage::from_json(text, &report, &error)) {
        std::fprintf(stderr, "aotc: %s: %s\n", path, error.c_str());
        return 1;
    }
    const auto totals = aotps3::coverage::summarise(report);
    const double ratio = aotps3::coverage::aot_ratio(report);

    std::printf("%s (%s)\n", path, report.title_id.c_str());
    std::printf("  executed:   %llu instructions\n", static_cast<unsigned long long>(totals.instructions));
    std::printf("  AOT:        %llu\n", static_cast<unsigned long long>(totals.aot_instructions));
    std::printf("  HLE:        %llu\n", static_cast<unsigned long long>(totals.hle_instructions));
    std::printf("  fallback:   %llu\n", static_cast<unsigned long long>(totals.jit_instructions));
    std::printf("  AOT share:  %.1f %%\n", ratio * 100.0);

    for (const auto& record : report.records) {
        if (record.reason != aotps3::coverage::Reason::aot &&
            record.reason != aotps3::coverage::Reason::hle) {
            std::printf("  gap: %s (%s), %llu instructions\n", record.function.c_str(),
                        aotps3::coverage::reason_name(record.reason),
                        static_cast<unsigned long long>(record.instructions));
        }
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        print_usage(stderr);
        return 2;
    }

    const char* command = argv[1];

    if (std::strcmp(command, "version") == 0 || std::strcmp(command, "--version") == 0) {
        std::printf("aotc %s\n", aotps3::version_string());
        std::printf("build: %s\n", aotps3::build_id());
        std::printf("toolchain id: %s\n", aotps3::toolchain_id());
        std::printf("engine build: %s\n", aotps3::is_engine() ? "yes" : "no");
        return 0;
    }

    if (std::strcmp(command, "help") == 0 || std::strcmp(command, "--help") == 0 ||
        std::strcmp(command, "-h") == 0) {
        print_usage(stdout);
        return 0;
    }

    if (std::strcmp(command, "pack") == 0) {
        return pack_command(argc - 2, argv + 2);
    }

    if (std::strcmp(command, "coverage") == 0) {
        if (argc != 4 || std::strcmp(argv[2], "summary") != 0) {
            std::fprintf(stderr, "usage: aotc coverage summary <coverage.json>\n");
            return 2;
        }
        return coverage_summary(argv[3]);
    }

    std::fprintf(stderr, "aotc: unknown command '%s'\n\n", command);
    print_usage(stderr);
    return 2;
}
