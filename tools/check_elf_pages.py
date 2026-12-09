#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
"""ELF page-size check for shipped shared objects.

Plan P0.3: Android 15+ devices can run 16 KB kernels, and Google Play requires
16 KB alignment for apps targeting API 35+. A 4 KB-aligned .so still installs and
then crashes on those devices, which is the worst failure mode: use a CI gate.

Every PT_LOAD segment must be aligned to at least 16384 bytes.
"""

from __future__ import annotations

import struct
import sys

PT_LOAD = 1
MIN_ALIGN = 16384


def check(path: str) -> list[str]:
    with open(path, "rb") as handle:
        data = handle.read()

    if len(data) < 64 or data[:4] != b"\x7fELF":
        return [f"{path}: not an ELF file"]
    if data[4] != 2:
        return [f"{path}: not ELF64"]
    if data[5] != 1:
        return [f"{path}: not little-endian; Android arm64 is LE"]

    (phoff,) = struct.unpack_from("<Q", data, 32)
    phentsize, phnum = struct.unpack_from("<HH", data, 54)
    if phnum == 0:
        return [f"{path}: no program headers"]
    if phentsize < 56:
        return [f"{path}: unexpected program header size {phentsize}"]

    problems: list[str] = []
    loads = 0
    for index in range(phnum):
        offset = phoff + index * phentsize
        if offset + 56 > len(data):
            problems.append(f"{path}: program header {index} is out of bounds")
            break
        (p_type,) = struct.unpack_from("<I", data, offset)
        if p_type != PT_LOAD:
            continue
        loads += 1
        (p_align,) = struct.unpack_from("<Q", data, offset + 48)
        if p_align < MIN_ALIGN:
            problems.append(
                f"{path}: PT_LOAD {index} has p_align {p_align:#x} "
                f"(need at least {MIN_ALIGN:#x})"
            )

    if loads == 0:
        problems.append(f"{path}: no PT_LOAD segments")
    elif not problems:
        print(f"{path}: {loads} load segment(s), 16 KB aligned")
    return problems


def main(argv: list[str]) -> int:
    if len(argv) < 2:
        print("usage: check_elf_pages.py <file.so>...", file=sys.stderr)
        return 2

    problems: list[str] = []
    for path in argv[1:]:
        try:
            problems.extend(check(path))
        except OSError as error:
            problems.append(f"{path}: {error}")

    if problems:
        for problem in problems:
            print(f"page-check: {problem}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
