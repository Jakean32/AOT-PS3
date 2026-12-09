// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/// Read-only inspection of a user-supplied PS3 disc image.
///
/// The app needs one fact before anything else: which title is in this ISO. The
/// answer lives in `PS3_GAME/PARAM.SFO` on the ISO9660 filesystem, so this
/// module reads the volume descriptors, walks two directories and parses one
/// SFO. It never mounts, never writes and never touches the game data.
///
/// The probe takes a file descriptor instead of a path because Android hands
/// out `content://` URIs: the app opens the document, duplicates the descriptor
/// and passes the integer to the engine.

namespace aotps3::disc {

enum class Status {
    ok,
    io_error,      ///< the descriptor could not be read
    not_iso9660,   ///< no ISO9660 primary volume descriptor
    not_ps3_disc,  ///< ISO9660, but no PS3_GAME directory
    bad_sfo        ///< PS3_GAME exists, but PARAM.SFO is missing or malformed
};

const char* status_string(Status status) noexcept;

struct Info {
    std::string title_id;      ///< "BLUS30123"
    std::string title;         ///< "Demon's Souls"
    std::string app_version;   ///< "01.00"
    std::string system_version;///< "01.0000"
    std::uint64_t image_bytes = 0;
    bool has_disc_sfb = false; ///< PS3_DISC.SFB at the root
};

/// Probes `fd` (any seekable descriptor, position independent: only pread is
/// used). On success fills `out`; on failure sets `error` when it is not null.
Status probe_iso_fd(int fd, Info* out, std::string* error = nullptr);

/// Reads one file out of the ISO9660 tree, for example
/// "PS3_GAME/USRDIR/EBOOT.BIN". Path components are upper case, as ISO9660
/// stores them; a trailing ";1" version suffix is accepted. The file is read
/// with pread into `out`. Files above `max_bytes` are refused (`io_error`).
Status extract_file_fd(int fd, std::string_view path, std::vector<std::uint8_t>* out,
                       std::string* error = nullptr,
                       std::uint64_t max_bytes = std::uint64_t{512} << 20);

} // namespace aotps3::disc
