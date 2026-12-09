// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstdint>
#include <string>

/// The on-device compiler front end.
///
/// This is what runs inside the APK, on the phone, with no PC: it opens the
/// disc, finds `EBOOT.BIN`, recognises a SELF or an ELF, parses the image, walks
/// the function table, classifies every instruction, and writes a `game.aotpkg`
/// v1 with the analysis inside.
///
/// It does **not** translate PPU code to ARM64 yet. The pack it writes has no
/// executable payload, and the report says so in plain words. That is the honest
/// state of the prerelease: the front end is real, the back end is not written.

namespace aotps3::ondevice {

struct Result {
    bool ok = false;
    std::string text;      ///< lines for the UI, always filled
    std::string pack_path; ///< empty when no pack was written
    std::uint32_t functions = 0;
    std::uint64_t instructions = 0;
    std::uint64_t decoded = 0;
    bool wrote_pack = false;
};

/// Builds an analysis pack from a disc image descriptor. `out_dir` is a
/// writable directory (the app's files directory on Android).
Result build_from_iso_fd(int fd, const std::string& out_dir);

/// Builds an analysis pack from an already extracted EBOOT.ELF descriptor.
Result build_from_elf_fd(int fd, const std::string& out_dir);

/// Reads a PS3 update package and describes it. No pack is written.
Result inspect_firmware_fd(int fd);

} // namespace aotps3::ondevice
