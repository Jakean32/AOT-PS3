// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// aotc - the AOT-PS3 build-time compiler.
//
// This is the development skeleton (plan item P0.1): argument dispatch and
// build identity only. Subcommands are added with their phases:
//   P1  inspect, lift      P3  spu        P4  shaders
//   P7  build, package     P5  coverage

#include <cstdio>
#include <cstring>

#include "aotps3/version.h"

namespace {

void print_usage(std::FILE* out) {
    std::fprintf(out,
        "aotc - AOT-PS3 build-time compiler\n"
        "\n"
        "usage: aotc <command> [options]\n"
        "\n"
        "commands:\n"
        "  version        print version and build identity\n"
        "  help           print this help\n"
        "\n"
        "planned (not implemented yet):\n"
        "  inspect        analyse an EBOOT/PRX set and report AOT coverage\n"
        "  build          lift PPU/SPU/shaders and compile ARM64 shared objects\n"
        "  coverage       diff a run's coverage against a pack's predictions\n"
        "  package        assemble an installable APK/AAB for one title\n"
        "\n"
        "Note: aotc never decrypts media and ships no keys. It consumes an\n"
        "already-decrypted EBOOT.elf that you produced from your own disc.\n");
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

    std::fprintf(stderr, "aotc: unknown command '%s'\n\n", command);
    print_usage(stderr);
    return 2;
}
