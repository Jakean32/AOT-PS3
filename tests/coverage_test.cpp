// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// Coverage accounting: totals, the AOT ratio, and JSON round-trip. The ratio is
// the number the project publishes, so it is tested like an API.

#include "aotps3/coverage.h"

#include <cstdio>
#include <string>

#include "check.h"

namespace {

namespace cov = aotps3::coverage;

cov::Report make_report() {
    cov::Report report;
    report.title_id = "BLUS30123";
    report.toolchain_id = "0.1.0 (host-x86_64)";
    report.records.push_back({"fn_0x00100000", cov::Reason::aot, 900000, 120});
    report.records.push_back({"fn_0x00123400", cov::Reason::hle, 50000, 300});
    report.records.push_back({"fn_0x00190000", cov::Reason::unlifted, 30000, 3});
    report.records.push_back({"fn_0x001A0000", cov::Reason::overlay, 20000, 1});
    return report;
}

void test_totals() {
    const cov::Report report = make_report();
    const cov::Totals totals = cov::summarise(report);
    test::expect(totals.instructions == 1000000, "totals sum every record");
    test::expect(totals.aot_instructions == 900000, "AOT instructions are counted apart");
    test::expect(totals.hle_instructions == 50000, "HLE instructions are counted apart");
    test::expect(totals.jit_instructions == 50000, "all fallback reasons count as JIT");

    const double ratio = cov::aot_ratio(report);
    test::expect(ratio > 0.899 && ratio < 0.901, "aot_ratio is AOT/executed");

    cov::Report empty;
    test::expect(cov::summarise(empty).instructions == 0, "an empty report has no totals");
    test::expect(cov::aot_ratio(empty) == 0.0, "an empty report has ratio 0, not NaN");
}

void test_json_round_trip() {
    const cov::Report report = make_report();
    const std::string json = cov::to_json(report);
    test::expect(json.find("\"schema\": 1") != std::string::npos, "JSON carries the schema");
    test::expect(json.find("\"reason\": \"dynamic-prx\"") == std::string::npos,
                 "reasons that did not occur are absent");

    cov::Report parsed;
    std::string error;
    test::expect(cov::from_json(json, &parsed, &error), "coverage JSON parses");
    test::expect(parsed.title_id == report.title_id, "title id round-trips");
    test::expect(parsed.records.size() == report.records.size(), "all records round-trip");

    const cov::Totals before = cov::summarise(report);
    const cov::Totals after = cov::summarise(parsed);
    test::expect(before.instructions == after.instructions, "instruction totals round-trip");
    test::expect(before.jit_instructions == after.jit_instructions, "JIT totals round-trip");

    test::expect(!cov::from_json("{\"schema\": 1}", &parsed, &error), "a report without ids fails");
    test::expect(!cov::from_json("not json", &parsed, &error), "non-JSON input fails");
    test::expect(!error.empty(), "a parse failure reports a reason");
}

} // namespace

int main() {
    test_totals();
    test_json_round_trip();
    return test::finish("coverage.accounting");
}
