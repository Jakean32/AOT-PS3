# Contributing to AOT-PS3

Thanks for helping. Read [docs/PLAN.md](docs/PLAN.md) §3 (ground rules) and
[docs/LEGAL.md](docs/LEGAL.md) before your first PR — they are short and they decide whether a
change can be merged at all.

---

## Ground rules

1. **GPL-2.0-only.** Sign off every commit (`git commit -s`). No CLA.
2. **No game data, keys, firmware, or Sony binaries.** Ever. Test fixtures are synthetic or
   generated.
3. **No unattributed derivation.** Anything inspired by RPCS3 carries its notice and a
   provenance header. See [docs/LEGAL.md §5](docs/LEGAL.md#5-clean-room-rules-for-hle).
4. **Coverage must stay visible.** If your change makes something fall back to the JIT, the
   coverage counter must say so.
5. **No silent stubs.** An unimplemented HLE call logs, returns a documented default and counts
   as a gap. It does not "return 0 and hope".

## Development setup

```bash
# host tools + unit tests (x86-64 Linux or macOS)
cmake --preset host-release
cmake --build --preset host-release --parallel
ctest --preset host-release

# android runtime + app
export ANDROID_NDK_HOME=$HOME/Android/Sdk/ndk/28.x
cmake --preset android-arm64-relwithdebinfo
cmake --build --preset android-arm64-relwithdebinfo --parallel
cd android && ./gradlew :app:assembleDebug
```

Requirements: CMake ≥ 3.27, Ninja, Python ≥ 3.11, NDK r28+ (pinned in `cmake/toolchain-android.cmake`),
JDK 17, Android SDK 35+.

## Code style

- **C++20**, `clang-format` (LLVM base, project overrides in `.clang-format`), `clang-tidy` clean
  for the configured checks. No exceptions across the guest boundary; no RTTI in the engine.
- **Naming:** guest-derived symbols keep `fn_<vaddr>` form. Host types use `snake_case` for
  types in the engine, `PascalCase` never. Runtime units are explicit in names (`_bytes`,
  `_us`) — the guest mixes them constantly.
- **Comments explain the guest behaviour**, not the C++ statement. "PS3 leaves the low 32 bits
  undefined here" is a useful comment; "increment i" is not.
- **Every file starts with** an SPDX header:

```cpp
// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
```

## Generated code

The lifter's output is code you must be able to debug:

- one guest function per C++ function, named `fn_<vaddr>`;
- `-Wall -Werror` clean;
- no hidden control flow in emitted macros (`goto` across scopes, `longjmp`);
- deterministic output (sorted, no timestamps) so diffs are meaningful.

Lifter changes need a unit test with a minimal guest program plus its expected behaviour, and a
differential fuzz run against the reference interpreter.

## Testing expectations

| Change | Required |
|---|---|
| Lifter / disassembler | unit test + differential fuzz smoke (≥ 10 M instructions) |
| HLE module | unit tests for marshalling, pointer translation and error codes |
| SPU / DMA / channels | stress test under TSan, plus the SPU conformance vectors |
| Runtime core | deterministic replay test (frame hash must not change) |
| RSX / shaders | `spirv-val` clean; frame-hash comparison on the smallest test title |
| Performance | a Perfetto trace pair and a KPI table update — no trace, no merge |

## Adding a title

A title is a config, not a fork:

1. `aotc inspect` → commit `tests/titles/<GAMEID>/analysis.json` (no game data).
2. Write `tests/titles/<GAMEID>/manifest.toml`: config, expected coverage, known gaps.
3. Record a reference run (input trace + frame hashes) on your own hardware and commit only the
   trace and hashes, never the game.
4. Fix gaps in priority order: missing HLE → lifter bug → RSX state → timing.
5. Perf pass, then add to the supported list.

## Commit and PR

- One logical change per PR. Include the *why* in the message, not a restatement of the diff.
- Run `ci/check.sh` locally (format, lint, tests, licence lint, ELF page-size check).
- Perf PRs include before/after numbers from the same device, same scene, same thermal state.
- Describe what you did **not** verify. An honest limitation is worth more than an optimistic
  claim.

## Reporting bugs

Include: device model, SoC, GPU + driver version, Android version and build fingerprint, app
version, pack `toolchain id`, the coverage overlay reading, and the last 200 lines of the log.
If it is a rendering bug, include the frame hash and the scene description.

**Do not attach game files, keys or firmware to an issue.** Logs and traces only.
