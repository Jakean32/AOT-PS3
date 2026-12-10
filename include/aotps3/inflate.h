// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstddef>
#include <cstdint>

/// A zlib/DEFLATE decoder (RFC 1950 and RFC 1951), written here so the app has
/// no extra dependency on the host or on the phone. Only decompression exists:
/// the app never needs to compress.
///
/// SELF modules store some program segments as a zlib stream
/// (`compression == 2`), and the module's own header states the exact
/// decompressed size, so `out_cap` is that size and a mismatch is an error.

namespace aotps3::inflate {

/// Decompresses one complete zlib stream into exactly `out_cap` bytes.
/// Returns false on a malformed stream, a short or long output, or a bad
/// Adler-32 checksum. On success `*out_len` is the number of bytes written.
bool zlib_decompress(const std::uint8_t* in, std::size_t in_len, std::uint8_t* out,
                     std::size_t out_cap, std::size_t* out_len) noexcept;

} // namespace aotps3::inflate
