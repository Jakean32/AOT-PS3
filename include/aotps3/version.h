// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

/// Build identity shared by the host tools, the engine and the Android app.
///
/// The value of `toolchain_id()` is copied into every pack manifest. A pack
/// built by a different engine must refuse to load instead of crashing at a
/// random guest PC, so this string is part of the ABI contract, not decoration.

#define AOTPS3_VERSION_MAJOR 0
#define AOTPS3_VERSION_MINOR 3
#define AOTPS3_VERSION_PATCH 0
#define AOTPS3_VERSION_TAG "-prerelease"

namespace aotps3 {

/// "0.1.0"
const char* version_string() noexcept;

/// "0.1.0 (android-arm64, NDK 28.2.13676358)" or the host equivalent.
const char* build_id() noexcept;

/// Stable identifier embedded in pack manifests; safe to compare for equality.
const char* toolchain_id() noexcept;

/// True when this build targets the Android guest runtime (as opposed to the
/// host-side compiler, which never ships).
constexpr bool is_engine() noexcept {
#ifdef __ANDROID__
    return true;
#else
    return false;
#endif
}

} // namespace aotps3
