// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// Build identity must be stable and non-empty: pack manifests carry the
// toolchain id and refuse to load a pack from a different engine.

#include <cstdio>
#include <cstring>
#include <string_view>

#include "aotps3/version.h"

namespace {

int failures = 0;

void expect(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

} // namespace

int main() {
    const std::string_view version{aotps3::version_string()};
    const std::string_view build{aotps3::build_id()};
    const std::string_view toolchain{aotps3::toolchain_id()};

    expect(!version.empty(), "version_string() is empty");
    expect(version == "0.3.0-prerelease", "version_string() matches the project version");
    expect(!build.empty(), "build_id() is empty");
    expect(build.find(version) != std::string_view::npos,
           "build_id() contains the version");
    expect(build.front() == '0', "build_id() starts with the version, not a target name");
    expect(toolchain == build, "toolchain_id() is the build id");

    if (failures == 0) {
        std::printf("ok: %s | %s\n", version.data(), build.data());
        return 0;
    }
    return 1;
}
