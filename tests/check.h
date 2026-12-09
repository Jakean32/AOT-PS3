// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// Minimal assertion helpers. Test binaries are plain executables with a
// non-zero exit status on failure; CTest does not need more than that.

#pragma once

#include <cstdio>

namespace test {

inline int failures = 0;

inline void expect(bool condition, const char* what) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

inline int finish(const char* name) {
    if (failures == 0) {
        std::printf("ok: %s\n", name);
        return 0;
    }
    std::fprintf(stderr, "%d failure(s) in %s\n", failures, name);
    return 1;
}

} // namespace test
