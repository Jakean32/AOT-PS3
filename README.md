# AOT-PS3

**An ahead-of-time (AOT) recompiler for PlayStation 3 titles — Android first.**

AOT-PS3 turns a PS3 game's Cell code (PPU + SPU) into native ARM64 machine code *before*
it runs, links it against a hand-written PS3 system-library runtime, and ships it as an
Android application. Anything that cannot exist at compile time — runtime-generated code,
dynamically loaded PRX modules, unforeseen SPU overlays, PS3 system calls — is handled by a
**dynamic fallback engine modelled on RPCS3's approach** (HLE for system libraries, LLVM-based
JIT for code the AOT pass could not see).

> **Status: design phase with a pre-release app.** The plan, the architecture and a
> phone-side front end exist. There is no translator yet, so no game runs.
> See [docs/PLAN.md](docs/PLAN.md) and [docs/PRERELEASE.md](docs/PRERELEASE.md).

| | |
|---|---|
| **Target** | Android 10+ (API 29), `arm64-v8a` only |
| **Guest** | PS3 / Cell Broadband Engine (PPU + 6 usable SPEs + RSX) |
| **Host** | ARM64 Android, Vulkan 1.1+ |
| **Language** | C++20 runtime, Kotlin/Compose UI, Python/Rust build-time tools |
| **License** | GPL-2.0-only (see [License](#license) — this is a deliberate, load-bearing choice) |

---

## Table of contents

- [Why AOT instead of emulation](#why-aot-instead-of-emulation)
- [What "faster than emulation" actually means](#what-faster-than-emulation-actually-means)
- [Scope and honest constraints](#scope-and-honest-constraints)
- [Architecture](#architecture)
- [The pipeline](#the-pipeline)
- [AOT vs. runtime fallback (the RPCS3-shaped hole)](#aot-vs-runtime-fallback-the-rpcs3-shaped-hole)
- [Android-first design](#android-first-design)
- [Planned commands](#planned-commands)
- [Repository layout](#repository-layout)
- [Roadmap](#roadmap)
- [Documentation](#documentation)
- [Prior art and credits](#prior-art-and-credits)
- [Legal notice](#legal-notice)
- [License](#license)

---

## Why AOT instead of emulation

An emulator does its translation work at runtime. RPCS3 — and every Android PS3 project built
on it, such as RPCSX and ARMSX3 — keeps the guest's PowerPC and SPU code in a JIT, compiles it
in 4 KB–64 KB blocks as execution reaches it, and re-translates when a block is invalidated.
That is the correct design for a general-purpose emulator, and it is why those projects run
thousands of titles. It also carries costs that never go away:

| Emulator cost | What it looks like on a phone | What AOT removes |
|---|---|---|
| JIT translation on first touch | 1–20 ms hitches, shader-compile stutter, "first 30 seconds are bad" | Everything is compiled at install time |
| Translation unit boundaries | No cross-block register allocation, no inlining, no LTO | Whole-program clang `-O2 -flto`, real register allocation |
| Generic code generation | Values live in a context struct, reloaded constantly | Hot guest registers pinned to ARM64 callee-saved registers |
| Runtime indirection | Indirect call → block lookup → dispatch each time | Closed-world devirtualisation, direct `bl`, switch jump tables |
| Mutable code cache | RWX / dual-mapped pages, TLB churn, W^X workarounds | Read-only `.so` mapped by the linker, shared between processes |
| Per-run warmup | Pipeline and shader caches rebuilt per device, per game | Shaders lifted to SPIR-V at build time, shipped in the package |
| Battery / thermal | Continuous recompilation burns CPU the game needs | No compiler threads competing with the frame |

On a phone this matters more than on a desktop: RPCSX needs a Snapdragon 8 Gen 2 or newer and
still lands around 20–30 fps on lighter titles, and sustained clocks — not peak clocks — decide
whether a title is playable. Removing the JIT removes work from exactly the resource that is
scarce.

## What "faster than emulation" actually means

AOT-PS3 is **not** a drop-in replacement for an emulator. The honest performance model:

**Where AOT wins (CPU side, measured per title):**

- **PPU/SPU throughput:** 1.3–2.2× over a JIT executing the same guest code on the same
  device, from cross-function optimisation, pinned registers, direct calls and no
  block-dispatch. This is the range achieved by the N64/Xbox 360 static-recomp family;
  it has to be re-measured per title here.
- **Frame-time consistency:** first-touch JIT hitches go to zero for covered code. P99 frame
  time is the metric we hold ourselves to, not averages.
- **Memory:** no code cache, no JIT metadata, no dual mapping. Typically 50–150 MB saved.
- **Cold start:** a game's code is already in the page cache as executable pages.

**Where AOT does not win:**

- **The GPU is still emulated.** RSX is an NVIDIA NV47-class GPU. We translate its command
  stream at runtime and its shaders ahead of time, but we are still reproducing hardware that
  no phone contains. On mobile, many titles are GPU-bound; AOT cannot fix that.
- **Per-title work is real.** A new game is a new build with its own overlay and SPU-image
  inventory. This is a *compiler + per-title packaging* project, not a universal runtime.
- **Unseen code still needs the fallback JIT**, which is a real RPCS3-derived JIT — so a
  fraction of the emulator cost remains for that fraction of execution. We measure and publish
  that fraction ("AOT coverage").

Target, stated as a number so it can be falsified: **RPCSX-equivalent or better frame time on
the same device, with ≥ 95 % of guest instructions executed as AOT code, on the titles in the
supported list.** See [docs/PLAN.md § KPIs](docs/PLAN.md#2-kpis-and-measurement).

## Scope and honest constraints

In scope, first release:

- One Android target: `arm64-v8a`, Vulkan 1.1+, Android 10+.
- Single-player, offline, disc-based and PSN-PKG-based titles from the supported list.
- PPU + SPU AOT recompilation, PS3 system libraries via HLE, RSX via a Vulkan backend.
- Per-title build pipeline producing an installable APK/AAB.

Explicitly out of scope for v1:

- x86-64/desktop hosts, macOS, Linux, Windows (a later port; the design keeps the runtime
  platform-abstracted).
- Online play, PSN connectivity beyond the minimum a title requires to boot, trophies sync.
- Firmware execution (we HLE, we do not boot `PS3UPDAT.PUP`).
- Running arbitrary/unknown games without a per-title build.
- Shipping any Sony code, keys, firmware, or game data.

## Architecture

```
                     BUILD TIME (host: Linux x86-64 / Windows)          RUN TIME (Android arm64)
 ┌───────────────────────────────────────────────────────────┐   ┌────────────────────────────────┐
 │  game disc / PKG                                          │   │  AotPs3.apk                    │
 │      │                                                    │   │   ├─ libaotps3rt.so           │
 │      ▼                                                    │   │   ├─ libfallback_jit.so        │
 │  decrypt (user's own keys) ──► EBOOT.elf + PRX + SPU imgs  │   │   ├─ libaotps3_vk.so (RSX)     │
 │      │                                                    │   │   └─ assets/game/              │
 │      ├─► elf/prx loader ──► segments, OPD table, TOC, NIDs │   │        ├─ libgame_ppu.so  ◄────┼── read-only,
 │      ├─► ppu_disasm/lifter ──► C++ (one fn per guest fn)   │   │        ├─ libgame_spu.so       │    linker-mapped
 │      ├─► spu_disasm/lifter ──► C++ per SPU image           │   │        ├─ shaders/*.spv        │
 │      ├─► shader lifter ──► SPIR-V + pipeline metadata      │   │        ├─ pipeline.bin         │
 │      ├─► coverage analysis ──► coverage map, gaps list     │   │        └─ manifest.json        │
 │      └─► packer ──► game.aotpkg ───────────────────────────┼──►│                                │
 │                                                            │   │  Kotlin UI ─► JNI ─► runtime   │
 │  clang (NDK r28+) -O2 -flto -march=armv8.2-a ──► .so       │   │  runtime: memory, threads,     │
 └───────────────────────────────────────────────────────────┘   │  HLE, RSX/Vulkan, fallback JIT │
                                                                  └────────────────────────────────┘
```

Four layers:

1. **Build-time compiler (`aotc`)** — decrypt/load, analyse, lift PPU and SPU to C++, lift
   shaders to SPIR-V, prove coverage, emit ARM64 shared objects with the NDK clang.
2. **Guest runtime (`libaotps3rt`)** — 256 MB XDR address space with big-endian accessors,
   PPU/SPU contexts, thread and synchronisation primitives mapped onto Android, AOT code
   registration and dispatch, and the `lv2` syscall surface.
3. **HLE layer (`hle/`)** — `cellGcmSys`, `cellSpurs`, `cellFs`, `cellPad`, `cellAudio`,
   `cellSysutil`, `cellSaveData`, `sys_net`, … implemented as native C++ with the PS3 ABI.
   This is *the* answer for "the commands of the PS3 that cannot be compiled AOT": a system
   call is not compiled, it is replaced.
4. **Fallback engine (`fallback/`)** — an LLVM-based PPU/SPU JIT derived from RPCS3's
   recompilers, brought up for ARM64. Used only for code the AOT pass could not see, and
   always reported as coverage loss.

## The pipeline

For a title `GAMEID`:

1. **Acquire & decrypt (user side).** The user supplies their own disc image or PKG and their
   own keys. AOT-PS3 ships *no* keys. The phone app decrypts a SELF with a keys file the user
   loads, so no PC and no separate decryption tool is needed; the host `aotc` consumes the
   result.
2. **Load & inventory.** Parse ELF/SELF/PRX, `PT_LOAD` segments, `.opd` function descriptors
   (the authoritative function list), TOC, and the `proc_prx_param` import table
   (`library` + `NID` + stub address).
3. **Find code.** Function boundaries from `.opd`, plus call-graph traversal, jump-table
   recovery, and (optionally) symbols from prototype/debug builds. Unreferenced code is still
   lifted and reachable via the address registry.
4. **Lift PPU.** PowerPC 64-bit + VMX → C++: one function per guest function, guest state in a
   `ppu_ctx`, direct calls for `bl`, devirtualised dispatch for `bctrl`/`bctr`, tail-call
   trampolines for `b`/`bi` chains, `sc` → `lv2_syscall`, import stubs → `ps3_hle_call(nid)`.
5. **Lift SPU.** Each SPU image (`cellSpurs` kernel, policy modules, job binaries, extracted
   from PRX segments or found at runtime) → C++ with 128×128-bit register file, 256 KB local
   store, MFC DMA and channels. `image_id` disambiguates overlapping local-store addresses.
6. **Lift shaders.** RSX vertex/fragment program microcode → SPIR-V, with a variant cache keyed
   by the pipeline state hash, plus a pre-built `VkPipelineCache` seed.
7. **Prove coverage.** Static reachability + a recorded reference run produce a coverage report:
   every guest function either `AOT`, `HLE`, `FALLBACK-REQUIRED` or `UNREACHED`. Anything in
   `FALLBACK-REQUIRED` is visible in the UI at runtime as a counter, never hidden.
8. **Compile.** Split the lift into translation units (a 14,000-function EBOOT is ~80–90 MB of
   C++), compile with `-O2 -flto=thin`, link into `libgame_ppu.so` + `libgame_spu.so`, strip and
   page-align for 16 KB.
9. **Pack.** `game.aotpkg` (zip): manifest, `.so` files, SPIR-V, pipeline seed, patch metadata,
   optional symbol map. Then into an APK/AAB.

## AOT vs. runtime fallback (the RPCS3-shaped hole)

The request that defines this project is: *compile everything that can be compiled; for what
cannot, use RPCS3's solution.* Concretely:

| Guest construct | AOT? | Strategy |
|---|---|---|
| `EBOOT.BIN` PPU code | ✅ | Lifted to C++, compiled to ARM64 |
| Statically imported PRX libraries | ✅ | Lifted, or HLE if it is a system library |
| Guest `sys_ppu_thread` entry points | ✅ | Lifted; the address registry resolves the entry OPD |
| SPU images present in the ELF/PRX at build time | ✅ | Lifted per image, dispatched by `image_id` |
| Shaders (RSX vertex/fragment microcode) | ✅ | Lifted to SPIR-V at build time |
| `lv2` syscalls (`sys_*`) | — | **HLE**: native C++ implementations, no guest code executes |
| System libraries (`cellGcmSys`, `cellSpurs`, `cellFs`, `cellPad`, `cellAudio`, …) | — | **HLE**, RPCS3's model: replace, don't emulate |
| Firmware modules (if a title links one we do not HLE) | ⚠️ | HLE first; otherwise fallback JIT over the real module |
| PRX loaded at runtime (`sys_prx_load_module`) | ❌ | **Fallback JIT**, then promote to AOT if the hash is known |
| Overlays copied into guest memory then executed | ⚠️ | Hash-match against a known-overlay table → AOT; else JIT |
| Self-modifying / generated code (script VMs, in-game JITs) | ❌ | **Fallback JIT** + write-protect tracing to detect invalidation |
| SPU jobs loaded by SPURS after boot | ⚠️ | AOT when hash-known (the normal case for a fixed title), else JIT |
| RSX command buffers | ❌ (not code) | Interpreted by the RSX command processor at runtime — cheap, and the shaders inside them are already AOT |
| Save data, trophies, PSN calls | — | HLE |

The fallback engine is **RPCS3's architecture, ported**: its PPU/SPU LLVM recompilers, already
upstreamed for ARM64 in December 2024, plus its HLE call conventions. It runs in a separate
thread pool, its translations are cached per title, and every invocation increments a coverage
counter shown in the performance overlay.

## Android-first design

The platform choice is not cosmetic; it drives the design.

- **AOT is the natural fit for modern Android.** Apps target API 34+ must place all
  dynamically-loaded files read-only, and Android discourages W^X executable memory. A recompiled
  `.so` is exactly a read-only, linker-mapped, per-ABI executable — the shape Android wants.
  The fallback JIT is the exception, and is isolated in its own library with dual-mapped
  `memfd` allocations.
- **16 KB pages.** All shipped `.so` files, including generated ones, are built with
  16 KB-aligned segments (Android 15+ devices; Google Play requires it for apps targeting
  API 35+). The virtual memory manager is page-size agnostic.
- **One ABI.** `arm64-v8a` only. No x86 translation layer, no 32-bit path, no fat APKs.
- **Big-core scheduling.** 6 virtual SPUs + 1 PPU + 1 RSX thread is 8 runnable threads on a
  1+3+4 CPU. `sched_setaffinity` and thread priorities are set explicitly; the fallback JIT is
  deprioritised so it can never steal the frame thread.
- **GPU reality.** Vulkan 1.1 floor, Adreno 7xx/8xx primary, Mali secondary. Custom driver
  loading (Turnip-style, from app-private storage) is supported through a pluggable Vulkan
  loader hook. Shader ISA is portable; pipeline caches are per-device by nature and are warmed
  on first run from pre-baked SPIR-V, not compiled from scratch.
- **Distribution.** Because Google Play forbids downloading executable code, every AOT artifact
  is packaged inside the APK/AAB. Large titles use Play Asset Delivery for *data* only; the
  `.so` files ship in the base or a split APK. Sideloaded per-title APKs are the supported path
  for anything Play will not accept.

Details: [docs/ANDROID.md](docs/ANDROID.md).

## Building

The build skeleton exists (plan item P0.1): CMake presets, the NDK toolchain wrapper, and the
build-identity library shared by the compiler and the engine. Requirements: CMake ≥ 3.27, Ninja,
and for the Android presets NDK r28+ (`ANDROID_NDK_HOME`) — host tools build with any C++20
compiler.

```bash
cmake --preset host-release && cmake --build --preset host-release
ctest --preset host-release
./build/host-release/aotc/aotc version          # aotc 0.1.0 | build: 0.1.0 (host-x86_64)

cmake --preset android-arm64-release            # arm64-v8a, API 29, 16 KB pages
cmake --build --preset android-arm64-release
```

The Android presets refuse anything else: `arm64-v8a` only, API ≥ 29, and 16 KB-aligned
segments (enforced in `CMakeLists.txt`, not just documented). `-DAOTPS3_ARM_ARCH=armv8.2-a` opts
into a newer baseline for a known device.

### Pre-release APK (0.3.0-prerelease)

`android/build_apk.sh` builds and signs the installable APK without Gradle. It needs NDK r28+,
SDK platform 35, build-tools 35.x, JDK 17+ and CMake.

```bash
ANDROID_NDK_HOME=... ANDROID_SDK_ROOT=... JAVA_HOME=... ./android/build_apk.sh
adb install -r dist/aotps3-prerelease-0.3.0.apk
```

You can also let GitHub build and publish it. The
[Android pre-release workflow](.github/workflows/android-release.yml) builds the APK and
publishes it as a GitHub pre-release, so no PC is needed:

- Push to `main`, or start the workflow by hand. The release tag comes from the app version
  (`v0.3.0-prerelease`).
- Push a `v*` tag to publish that tag instead.
- Every run keeps the APK as a workflow artifact too.

Signing: the workflow uses the secrets `ANDROID_KEYSTORE_BASE64` (your keystore, base64),
`ANDROID_KEYSTORE_PASS`, `ANDROID_KEY_ALIAS` and `ANDROID_KEY_PASS` when they exist. With the
same key, a new APK updates an older install. Without them, each run makes a throwaway debug
key and Android rejects the update.

Everything below happens **on the phone, with no PC**:

- **Keys.** Load a text file with the `erk` (32 bytes) and `riv` (16 bytes) of your own firmware
  keyset. The app copies it into its private storage and uses it only there. No key material is
  in the repository or in the APK.
- **SELF decryption.** Decrypts the metadata block with AES-256-CBC (ERK/RIV), the metadata table
  with AES-128-CTR, and every encrypted section with AES-128-CTR under its own key and IV.
  Compressed sections are inflated by the app's own zlib decoder. The result is a plain ELF.
- **Firmware install.** Opens a PS3 update package (`.PUP`), writes every segment to
  `files/firmware/`, and decrypts each SELF module in it to a `.elf`. The listing button shows
  the package version, segments, published names and digest presence.
- **Disc.** Opens a PS3 ISO, reads `PS3_GAME/PARAM.SFO`, and pulls `EBOOT.BIN` out of the
  ISO9660 tree, then decrypts and analyses it.
- **Crypto.** SHA-1, SHA-256, HMAC-SHA1, AES-128-CBC, AES-256-CBC and AES-128-CTR live in
  `runtime/crypto/`, tested against the FIPS and NIST vectors.
- **Compiler front end.** Parses the decrypted image (ELF64 big-endian PowerPC), walks the
  `.opd` function descriptors, finds each function, and classifies every instruction word.
- **Output.** Writes `<TITLE_ID>.aotpkg` (schema v1) to the app's files directory with
  `analysis/report.json`, `analysis/functions.txt` and `analysis/README.txt`.

What it does **not** do: translate PPU or SPU code to ARM64, provide the system libraries, draw
RSX graphics, or play a game. Decryption is necessary to run a title and far from sufficient.
The pack carries no executable payload and says so in its own report. Details:
[docs/PRERELEASE.md](docs/PRERELEASE.md).

## Planned commands

```bash
# Host: analyse a title and report what AOT can and cannot cover (no code emitted)
aotc inspect --elf EBOOT.elf --prx-dir ./prx --out build/inspect

# Host: full AOT build (PPU + SPU + shaders) into a pack
aotc build games/blus30123.toml --out build/blus30123 --target android-arm64 \
     --jobs 16 --lto thin

# Host: verify AOT coverage against a recorded reference run
aotc coverage --pack build/blus30123/game.aotpkg --trace traces/blus30123.run

# Host: package an installable app
aotc package --pack build/blus30123/game.aotpkg --out dist/AOT-PS3-BLUS30123.apk

# Device: run a pack inside the existing app shell (developer workflow)
adb push build/blus30123/game.aotpkg /sdcard/Android/data/dev.aotps3/files/
adb shell am start -n dev.aotps3/.MainActivity --es pack game.aotpkg
```

## Repository layout

```
aotc/            host-side compiler: loader, disassemblers, lifters, shader lift, packer
  loader/        ELF/SELF/PRX parsing, OPD, TOC, NID import tables
  ppu/           PowerPC64 + VMX disassembler and lifter
  spu/           SPU disassembler and lifter
  rsx/           NV47 command method tables + shader lifter -> SPIR-V
  analysis/      function discovery, call graph, jump tables, coverage
  emit/          C++ emission, TU splitting, NDK build orchestration
runtime/         guest runtime (C++20, NDK)
  mem/           256 MB big-endian virtual memory, page-size agnostic
  ppu/           ppu_ctx, dispatch registry, tail-call trampolines, ABI bridge
  spu/           spu_ctx, local store, MFC/DMA engine, channels, SPURS
  thread/        guest threads/events/mutex/cond on Android primitives
  fs/            guest filesystem mapping, save data containers
hle/             HLE system libraries (cell*, sys_*, lv2) — the "can't AOT" answer
rsx/             RSX command processor + Vulkan backend + presentation
fallback/        RPCS3-derived LLVM PPU/SPU JIT (GPL-2.0), coverage instrumented
android/         Kotlin app: library UI, settings, per-title config, input, audio, overlay
tools/           NID generator, overlay hasher, pipeline-cache tooling, trace tools
tests/           unit tests, golden traces, per-title regression manifests
docs/            PLAN, ARCHITECTURE, ANDROID, LEGAL, THIRD_PARTY
```

## Roadmap

| Milestone | What is true when it is done | Target |
|---|---|---|
| **M0 — Foundations** | Repo, CI, licensing, artifact formats, CI builds a hello-world PPU lift | 2027 Q1 |
| **M1 — PPU AOT, headless** | A lifted ELF runs its own startup code to the first unimplemented import, on Android arm64, deterministically | 2027 Q2 |
| **M2 — HLE core** | A minimal retail title boots to its first frame of *rendered* output | 2027 Q3 |
| **M3 — SPU AOT + SPURS** | A title with real SPU work runs its SPU jobs as AOT code | 2027 Q4 |
| **M4 — RSX AOT shaders** | Full Vulkan pipeline, pre-baked SPIR-V, playable frame rate on one Tier-A title | 2028 Q1 |
| **M5 — Fallback engine** | Runtime-loaded PRX and generated code execute correctly; coverage counter live | 2028 Q1 |
| **M6 — Perf pass** | PGO/LTO, register pinning, frame-time P99 targets met on reference hardware | 2028 Q2 |
| **M7 — Packaging & UX** | Signed APKs, per-title packs, library UI, save data, controller support | 2028 Q3 |
| **M8 — Supported list v1** | 5–10 titles pass the regression gate; published device matrix | 2028 Q4 |

Phase-level work packages, effort estimates, exit criteria and the risk register:
**[docs/PLAN.md](docs/PLAN.md)**.

## Documentation

| Document | Contents |
|---|---|
| [docs/PLAN.md](docs/PLAN.md) | The detailed plan: KPIs, phases, work packages, estimates, risks, release criteria |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Cell model, lifters, ABI, dispatch, SPU/MFC, RSX, fallback engine, caching |
| [docs/ANDROID.md](docs/ANDROID.md) | ABI, NDK, 16 KB pages, exec memory, packaging, drivers, audio/input, profiling |
| [docs/LEGAL.md](docs/LEGAL.md) | Licence choice and why, GPL-2.0 obligations, clean-room rules, no-keys policy |
| [docs/THIRD_PARTY.md](docs/THIRD_PARTY.md) | Every third-party component, its licence, and how it is used |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Build, test, clean-room and sign-off rules |

## Prior art and credits

AOT-PS3 stands on a decade of work by other people. Design ideas are drawn from, and credited to:

- **RPCS3** (GPL-2.0-only) — the only PS3 emulator; its PPU/SPU LLVM recompilers (ARM64 since
  Dec 2024), HLE module design and RSX command processor are the reference for our fallback
  engine, HLE layer and RSX work.
- **ps3recomp** (MIT) and **AnyPS3** — open static-recompilation toolkits for PS3 that
  demonstrate the PPU/SPU lift, OPD function table, NID bridge and SPU-per-image model.
- **N64Recomp**, **UnleashedRecomp**, **ReXGlue**, **PS2Recomp**, **burnout3** — the static
  recompilation family whose pipeline shape (disassemble → lift → link runtime → ship native)
  this project follows.
- **RPCSX** and **ARMSX3** — the Android ARM64 RPCS3 lineage that defines the performance bar
  we have to beat.
- **Mesa / Turnip**, **Vulkan**, **FFmpeg**, **Android NDK** — platform foundation.

AOT-PS3 is not affiliated with, endorsed by, or supported by Sony Interactive Entertainment,
NVIDIA, the RPCS3 team, or any of the projects above.

## Legal notice

AOT-PS3 is an interoperability and preservation project. It ships **no** Sony code, firmware,
keys, decryption secrets, or game data. You must own the console, the disc, and the required
keys. Decryption of your own media is your responsibility and may be unlawful in your
jurisdiction; the project does not provide keys or bypasses. "PlayStation" and "PS3" are
trademarks of Sony Interactive Entertainment Inc.; they are used descriptively only.
See [docs/LEGAL.md](docs/LEGAL.md).

## License

**GPL-2.0-only.** See [LICENSE](LICENSE).

This is not a default. AOT-PS3's fallback engine and parts of its HLE layer are derived from
RPCS3, which is licensed GPL-2.0-only and cannot be relicensed. Any project that reuses that code
must ship under GPL-2.0-only and must offer complete corresponding source. The full reasoning,
including the GPLv2/Apache-2.0 interaction and how the Android front end is kept separable, is
in [docs/LEGAL.md](docs/LEGAL.md#3-why-gpl-20-only).
