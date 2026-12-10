// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#include "aotps3/version.h"

namespace aotps3 {
namespace {

// Version strings are compile-time constants: no allocation, no static init
// order, safe to call from a signal-adjacent crash path.
constexpr const char kVersion[] = "0.3.0" AOTPS3_VERSION_TAG;

#if defined(__ANDROID__)
constexpr const char kTarget[] = "android-arm64";
#elif defined(__aarch64__)
constexpr const char kTarget[] = "host-arm64";
#elif defined(__x86_64__)
constexpr const char kTarget[] = "host-x86_64";
#else
constexpr const char kTarget[] = "host-unknown";
#endif

#if defined(AOTPS3_NDK_REVISION)
constexpr const char kNdk[] = ", NDK " AOTPS3_NDK_REVISION;
#else
constexpr const char kNdk[] = "";
#endif

// Built once, at namespace scope in a single TU: trivially destructible, so it
// does not add an atexit hook to the engine.
struct BuildId {
    char text[96]{};
    constexpr BuildId() {
        int i = 0;
        for (const char* p = kVersion; *p != '\0' && i < 90; ++p) text[i++] = *p;
        text[i++] = ' ';
        text[i++] = '(';
        for (const char* p = kTarget; *p != '\0' && i < 90; ++p) text[i++] = *p;
        for (const char* p = kNdk; *p != '\0' && i < 90; ++p) text[i++] = *p;
        text[i++] = ')';
        text[i] = '\0';
    }
};

constexpr BuildId kBuildId{};

} // namespace

const char* version_string() noexcept { return kVersion; }

const char* build_id() noexcept { return kBuildId.text; }

const char* toolchain_id() noexcept { return kBuildId.text; }

} // namespace aotps3
