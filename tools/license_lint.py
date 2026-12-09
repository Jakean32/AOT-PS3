#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
"""SPDX and third-party lint.

Plan P0.2/P0.3: every file that carries code or build logic must state its
licence and copyright. Licences are cheap to add now and expensive to reconstruct
later, so the check is stricter than a warning: it fails the build.
"""

from __future__ import annotations

import subprocess
import sys

LICENSE_TAG = "SPDX-License-Identifier:"
COPYRIGHT_TAG = "SPDX-FileCopyrightText:"

# Source and build files must be tagged.
SUFFIXES = (
    ".c",
    ".cc",
    ".cpp",
    ".h",
    ".hpp",
    ".cmake",
    ".py",
    ".sh",
    ".yml",
    ".yaml",
)

# Exact names that must be tagged too.
NAMES = ("CMakeLists.txt", "CMakePresets.json")

# Files that cannot carry a comment, or that are licences and prose by nature.
EXEMPT = {
    "LICENSE",
    ".gitignore",
    "README.md",
    "CONTRIBUTING.md",
}

# JSON has no comments; CMakePresets.json is covered by its CMake entry points.
EXEMPT_SUFFIXES = (".json", ".md", ".toml")


def tracked_files() -> list[str]:
    result = subprocess.run(
        ["git", "ls-files"], capture_output=True, text=True, check=True
    )
    return [line for line in result.stdout.splitlines() if line]


def needs_tag(path: str) -> bool:
    if path in EXEMPT:
        return False
    if path.endswith(EXEMPT_SUFFIXES):
        return False
    return path.endswith(SUFFIXES) or path.rsplit("/", 1)[-1] in NAMES


def main() -> int:
    failures: list[str] = []
    checked = 0
    for path in tracked_files():
        if not needs_tag(path):
            continue
        checked += 1
        try:
            with open(path, encoding="utf-8") as handle:
                head = "".join(handle.readline() for _ in range(8))
        except (OSError, UnicodeDecodeError) as error:
            failures.append(f"{path}: cannot read ({error})")
            continue
        if LICENSE_TAG not in head:
            failures.append(f"{path}: missing {LICENSE_TAG}")
        if COPYRIGHT_TAG not in head:
            failures.append(f"{path}: missing {COPYRIGHT_TAG}")

    if failures:
        print(f"license-lint: {len(failures)} problem(s) in {checked} file(s)", file=sys.stderr)
        for failure in failures:
            print(f"  {failure}", file=sys.stderr)
        return 1

    print(f"license-lint: {checked} file(s) tagged correctly")
    return 0


if __name__ == "__main__":
    sys.exit(main())
