// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors

#include "aotps3/coverage.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace aotps3::coverage {
namespace {

std::string json_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[7];
                std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(ch);
            }
            break;
        }
    }
    return out;
}

bool is_jit(Reason reason) noexcept {
    return reason == Reason::unlifted || reason == Reason::dynamic_prx ||
           reason == Reason::overlay || reason == Reason::self_modifying;
}

} // namespace

const char* reason_name(Reason reason) noexcept {
    switch (reason) {
    case Reason::aot: return "aot";
    case Reason::hle: return "hle";
    case Reason::unlifted: return "unlifted";
    case Reason::dynamic_prx: return "dynamic-prx";
    case Reason::overlay: return "overlay";
    case Reason::self_modifying: return "smc";
    }
    return "unknown";
}

Totals summarise(const Report& report) noexcept {
    Totals totals;
    for (const Record& record : report.records) {
        totals.instructions += record.instructions;
        if (record.reason == Reason::aot) {
            totals.aot_instructions += record.instructions;
        } else if (record.reason == Reason::hle) {
            totals.hle_instructions += record.instructions;
        } else if (is_jit(record.reason)) {
            totals.jit_instructions += record.instructions;
        }
    }
    return totals;
}

double aot_ratio(const Report& report) noexcept {
    const Totals totals = summarise(report);
    if (totals.instructions == 0) {
        return 0.0;
    }
    return static_cast<double>(totals.aot_instructions) / static_cast<double>(totals.instructions);
}

std::string to_json(const Report& report) {
    Report sorted = report;
    std::sort(sorted.records.begin(), sorted.records.end(),
              [](const Record& a, const Record& b) { return a.function < b.function; });

    std::string out;
    out.reserve(256 + sorted.records.size() * 96);
    out += "{\n";
    out += "  \"schema\": " + std::to_string(sorted.schema) + ",\n";
    out += "  \"title_id\": \"" + json_escape(sorted.title_id) + "\",\n";
    out += "  \"toolchain_id\": \"" + json_escape(sorted.toolchain_id) + "\",\n";
    out += "  \"records\": [\n";
    for (std::size_t i = 0; i < sorted.records.size(); ++i) {
        const Record& record = sorted.records[i];
        out += "    {\"function\": \"" + json_escape(record.function) + "\", \"reason\": \"" +
               reason_name(record.reason) + "\", \"instructions\": " +
               std::to_string(record.instructions) + ", \"calls\": " +
               std::to_string(record.calls) + "}";
        out += (i + 1 == sorted.records.size()) ? "\n" : ",\n";
    }
    out += "  ]\n}\n";
    return out;
}

bool from_json(std::string_view text, Report* report, std::string* error) {
    // The coverage reader is intentionally minimal for P0.6: it accepts the
    // exact shape to_json writes. A tolerant parser here would hide format bugs
    // in the one place that is supposed to expose them.
    const auto fail = [&](const char* what) {
        if (error != nullptr) {
            *error = std::string("coverage.json: ") + what;
        }
        return false;
    };

    const std::size_t open = text.find('{');
    const std::size_t close = text.rfind('}');
    if (open == std::string_view::npos || close == std::string_view::npos || close <= open) {
        return fail("not a JSON object");
    }
    std::string_view body = text.substr(open + 1, close - open - 1);

    // Raw scalar token after "key": either a quoted string or a bare token.
    const auto scalar = [](std::string_view object, std::string_view key) -> std::string {
        const std::string needle = "\"" + std::string(key) + "\"";
        const std::size_t at = object.find(needle);
        if (at == std::string_view::npos) {
            return {};
        }
        const std::size_t colon = object.find(':', at + needle.size());
        if (colon == std::string_view::npos) {
            return {};
        }
        std::size_t cursor = colon + 1;
        while (cursor < object.size() && (object[cursor] == ' ' || object[cursor] == '\t')) {
            ++cursor;
        }
        if (cursor >= object.size()) {
            return {};
        }
        if (object[cursor] != '"') {
            const std::size_t end = object.find_first_of(",}", cursor);
            if (end == std::string_view::npos) {
                return {};
            }
            return std::string(object.substr(cursor, end - cursor));
        }
        ++cursor;
        std::string value;
        while (cursor < object.size() && object[cursor] != '"') {
            if (object[cursor] == '\\' && cursor + 1 < object.size()) {
                ++cursor;
                const char esc = object[cursor];
                value.push_back(esc == 'n' ? '\n' : esc == 't' ? '\t' : esc);
            } else {
                value.push_back(object[cursor]);
            }
            ++cursor;
        }
        return value;
    };

    const std::string schema_text = scalar(body, "schema");
    if (schema_text.empty()) {
        return fail("schema is missing");
    }
    Report parsed;
    parsed.schema = static_cast<std::uint32_t>(std::strtoul(schema_text.c_str(), nullptr, 10));
    if (parsed.schema != kSchemaVersion) {
        return fail("unsupported schema");
    }
    parsed.title_id = scalar(body, "title_id");
    if (parsed.title_id.empty()) {
        return fail("title_id is missing");
    }
    parsed.toolchain_id = scalar(body, "toolchain_id");
    if (parsed.toolchain_id.empty()) {
        return fail("toolchain_id is missing");
    }

    // Records are optional: an empty run still produces a valid report.
    std::size_t cursor = 0;
    for (;;) {
        const std::size_t at = body.find("\"function\"", cursor);
        if (at == std::string_view::npos) {
            break;
        }
        const std::size_t record_open = body.rfind('{', at);
        const std::size_t record_close = body.find('}', at);
        if (record_open == std::string_view::npos || record_close == std::string_view::npos) {
            return fail("truncated record");
        }
        const std::string_view record = body.substr(record_open, record_close - record_open + 1);

        Record entry;
        entry.function = scalar(record, "function");
        const std::string reason = scalar(record, "reason");
        const std::string instructions = scalar(record, "instructions");
        const std::string calls = scalar(record, "calls");
        if (entry.function.empty() || reason.empty()) {
            return fail("record is missing function or reason");
        }
        bool known = false;
        for (const Reason candidate : {Reason::aot, Reason::hle, Reason::unlifted,
                                       Reason::dynamic_prx, Reason::overlay,
                                       Reason::self_modifying}) {
            if (reason == reason_name(candidate)) {
                entry.reason = candidate;
                known = true;
                break;
            }
        }
        if (!known) {
            return fail("unknown reason");
        }
        entry.instructions = std::strtoull(instructions.c_str(), nullptr, 10);
        entry.calls = std::strtoull(calls.c_str(), nullptr, 10);
        parsed.records.push_back(std::move(entry));
        cursor = record_close + 1;
    }

    *report = std::move(parsed);
    return true;
}

} // namespace aotps3::coverage
