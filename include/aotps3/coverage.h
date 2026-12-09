// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#pragma once

#include <cstdint>
#include <string>
#include <vector>

/// Coverage accounting (plan P0.6, used by P5.6).
///
/// The runtime never hides a fallback. Every transition into non-AOT execution
/// increments a counter with a reason, and the counters are dumped as JSON so
/// `aotc coverage` can turn them into a per-function backlog. The format is
/// deliberately plain: a schema version, totals, and a list of records.

namespace aotps3::coverage {

inline constexpr std::uint32_t kSchemaVersion = 1;

enum class Reason : std::uint8_t {
    aot = 0,        ///< executed AOT code
    hle = 1,        ///< executed a native HLE implementation
    unlifted = 2,   ///< reached the fallback JIT because a function was not lifted
    dynamic_prx = 3,///< module loaded at run time and lifted on demand
    overlay = 4,    ///< overlay copied into guest memory and executed
    self_modifying = 5 ///< code changed after translation
};

const char* reason_name(Reason reason) noexcept;

struct Record {
    std::string function; ///< "fn_0x00123ABC" or the NID for HLE
    Reason reason = Reason::aot;
    std::uint64_t instructions = 0; ///< guest instructions attributed
    std::uint64_t calls = 0;
};

struct Report {
    std::uint32_t schema = kSchemaVersion;
    std::string title_id;
    std::string toolchain_id;
    std::vector<Record> records;
};

struct Totals {
    std::uint64_t instructions = 0;
    std::uint64_t aot_instructions = 0;
    std::uint64_t hle_instructions = 0;
    std::uint64_t jit_instructions = 0;
};

Totals summarise(const Report& report) noexcept;

/// AOT share of executed instructions in [0, 1]; 0 when nothing ran.
double aot_ratio(const Report& report) noexcept;

/// Serialises a report as deterministic JSON (records sorted by function name).
std::string to_json(const Report& report);

/// Parses a report. Unknown fields are rejected; a mismatch of schema fails.
bool from_json(std::string_view text, Report* report, std::string* error = nullptr);

} // namespace aotps3::coverage
