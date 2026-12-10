// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstdint>
#include <string>

/// The on-device compiler front end.
///
/// This is what runs inside the APK, on the phone, with no PC: it opens the
/// disc, finds `EBOOT.BIN`, decrypts it when the user's keys are loaded,
/// recognises the ELF, parses the image, walks the function table, classifies
/// every instruction, and writes a `game.aotpkg` v1 with the analysis inside.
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
    bool decrypted = false; ///< true when a SELF was decrypted with the user's keys
    std::uint32_t files_written = 0;
};

/// Builds an analysis pack from a disc image descriptor. `out_dir` is a
/// writable directory (the app's files directory on Android). `keys_path` is
/// the user's keys file; an empty path means no decryption, and an encrypted
/// EBOOT then fails with a message that says why.
Result build_from_iso_fd(int fd, const std::string& out_dir, const std::string& keys_path);

/// Builds an analysis pack from an extracted EBOOT.ELF or EBOOT.BIN descriptor.
/// An encrypted SELF is decrypted first when `keys_path` names a keys file.
Result build_from_elf_fd(int fd, const std::string& out_dir, const std::string& keys_path);

/// Reads a PS3 update package and describes it. No pack is written.
Result inspect_firmware_fd(int fd);

/// Extracts a PS3 update package: every segment is written to
/// `<out_dir>/firmware/`, and each segment that is a SELF is decrypted into a
/// `.elf` next to it when `keys_path` names a keys file. This is the step that
/// turns an official `PS3UPDAT.PUP` into readable firmware modules.
Result install_firmware_fd(int fd, const std::string& out_dir, const std::string& keys_path);

} // namespace aotps3::ondevice
