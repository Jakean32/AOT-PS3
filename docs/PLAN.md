# AOT-PS3 — Detailed Engineering Plan

Version 0.1 · 2026-12-08 · Status: proposal for review

This is the implementation plan for AOT-PS3: a compiler that turns PlayStation 3 titles into
native Android ARM64 applications with no runtime CPU emulation, falling back to RPCS3-style
dynamic translation only for code that cannot exist at compile time.

Related: [../README.md](../README.md) · [ARCHITECTURE.md](ARCHITECTURE.md) ·
[ANDROID.md](ANDROID.md) · [LEGAL.md](LEGAL.md) · [THIRD_PARTY.md](THIRD_PARTY.md)

---

## 1. Objectives

### 1.1 Primary objective

Produce installable Android applications that run supported PS3 titles **at a lower frame time
and a lower variance in frame time than RPCS3-derived emulation on identical hardware**, by
moving all possible translation work from run time to build time.

### 1.2 Secondary objectives

1. Keep the runtime honest: report exactly how much guest execution was AOT code, HLE, or
   fallback JIT, per title, at all times.
2. Make adding a title a *build* (a config file and a coverage report), not a source-code fork.
3. Keep the platform layer swappable so a second host (Windows/Linux x86-64) is a port, not a
   rewrite.
4. Stay clean: no Sony binaries, keys or game data in the repository or in any artifact.

### 1.3 Non-objectives (v1)

- A general-purpose emulator. AOT-PS3 does not run unknown titles.
- Bit-exact hardware timing or cycle accuracy. We aim for *sufficient* accuracy per title,
  proven by the regression gate.
- PSN, online multiplayer, trophy sync, remote play.
- Firmware boot. We HLE system modules.
- Non-Android platforms, non-ARM64 hosts, 32-bit ABIs.

---

## 2. KPIs and measurement

Every claim is measured on named hardware with named traces. Numbers are published with the
tool, the device build fingerprint, thermals, and the trace used.

| KPI | Definition | v1 target | How measured |
|---|---|---|---|
| **AOT coverage** | % of executed guest instructions that are AOT code, not HLE or JIT | ≥ 95 % (Tier A), ≥ 85 % (Tier B) | runtime counters, per function |
| **Frame time (median)** | CPU frame submit time, 300-frame window, steady state | ≥ RPCSX baseline − 15 % | in-engine profiler + Perfetto |
| **Frame time (P99)** | 99th percentile frame time | ≤ 1.15 × median, no JIT hitches | Perfetto FrameTimeline |
| **First-touch hitches** | frames > 25 % over median in first 60 s | 0 for AOT-covered code | frame histogram |
| **Cold start** | process start → first presented frame | ≤ RPCSX − 30 % | `am start -W` + logs |
| **Resident memory** | RSS after 10 min gameplay | ≤ RPCSX − 100 MB | `dumpsys meminfo` |
| **Sustained performance** | fps in minute 20 ÷ fps in minute 1, 25 °C ambient | ≥ 0.85 | scripted play session |
| **Compatibility** | titles passing regression gate | 5–10 by M8 | gate report |

### 2.1 Measurement discipline

- **Baseline is fixed.** RPCSX (and ARMSX3 where it runs the title) at pinned settings, same
  device, same disc revision, same scene, airplane mode, 25 °C ambient, 30-minute cooldown
  between runs. Baselines are recorded once per release and versioned in `tests/baselines/`.
- **Traces, not vibes.** Every perf claim attaches a Perfetto trace file (trimmed to 5 s) and a
  `simpleperf` report. A change without a trace is not a perf change.
- **Thermal honesty.** Results include battery temperature at start and end; runs that throttle
  before the measurement window are discarded and re-run.
- **Statistical reporting.** 5 runs per configuration; report median and P99, not best.

---

## 3. Ground rules

These are enforced from commit one; retrofitting them is expensive.

1. **No guest data in the repo.** No ELFs, PKGs, keys, SPU blobs, shaders, textures or
   reference captures. Test fixtures are synthetic or generated. Real-title tests run from a
   user-supplied path via environment variable.
2. **Clean-room HLE.** Code derived from RPCS3 is clearly marked and GPL-2.0-only. New HLE
   modules are written from the documented API surface and observed behaviour, never by copying
   a disassembly of Sony code. See [LEGAL.md](LEGAL.md#5-clean-room-rules-for-hle).
3. **Coverage is visible.** Any code path that reaches the fallback JIT increments a counter and
   is listed in the overlay and in `aotc coverage` output. No silent interpreter.
4. **Determinism first.** The runtime supports a deterministic mode: fixed timestep, seeded
   RNG shims, injected input trace, frame hashing. If a bug is not reproducible, it is not
   fixed.
5. **16 KB pages from day one.** Every build path (including generated code) is page-size
   agnostic and 16 KB-aligned. Retrofitting this touches every linker script.
6. **One ABI.** `arm64-v8a`. No conditional 32-bit paths.

---

## 4. Phase plan

Effort is in person-weeks (pw) for a small team; ranges assume 2–4 engineers working in
parallel where the phase allows. Calendar targets assume 3 FTE.

```
2027  Q1        Q2        Q3        Q4        2028 Q1   Q2      Q3      Q4
P0 ██
P1   ████████
P2           ████████████
P3                       ██████████████
P4                                   ████████
P5                                   ████████████████
P6                                             ████████
P7                                                     ████████
P8                                                             ████████
P9                                                                     ████████
```

### P0 — Foundations (4–6 pw, 2027 Q1)

**Goal:** a boring, correct skeleton that every later phase extends.

| WP | Work | Deliverable |
|---|---|---|
| P0.1 | Repo scaffolding: CMake presets, NDK r28 toolchain file, `arm64-v8a` only, `-O2`/`-flto`, 16 KB link flags | `cmake/`, presets for host + android |
| P0.2 | Licensing pass: LICENSE, THIRD_PARTY, SPDX headers, `reuse`-style lint in CI | CI job `license-lint` |
| P0.3 | CI: Linux host build, Android build, unit tests, artifact size report, `clang-tidy` | green CI on a hello-world |
| P0.4 | Artifact format spec + reference implementation (`game.aotpkg` reader/writer, versioned, checksummed) | `aotc/pack/`, `docs/ARCHITECTURE.md#pack-format` |
| P0.5 | Guest memory core: 256 MB reservation, big-endian accessors, page-size agnostic, guard pages | `runtime/mem/` + tests |
| P0.6 | Trace/coverage format and the tool that summarises it | `tools/aotcov` |
| P0.7 | "Hello PPU" vertical slice: hand-written lift of a 20-instruction loop, executed on device | demo APK |

**Exit criteria:** CI green; "Hello PPU" runs on a physical Android device; artifact format
frozen at v1; licence lint passes; no third-party code without a row in THIRD_PARTY.md.

### P1 — PPU loader, disassembler, lifter, AOT runtime (16–22 pw, 2027 Q1–Q2)

**Goal:** a real retail EBOOT's own code runs natively, deterministically, to its first
unimplemented import.

| WP | Work | Notes |
|---|---|---|
| P1.1 | ELF/SELF/PRX parser: segments, sections, `proc_prx_param`, `libstub`/`libent` tables, relocations for `ET_DYN` PRX | `aotc/loader/` |
| P1.2 | OPD function table extraction (authoritative entry points), TOC/`r2` recovery, entry descriptor resolution | `.opd` located via `e_entry` even when sections are stripped |
| P1.3 | NID computation and a NID → (library, name) database generated from our own HLE sources | `tools/nidgen`, deterministic, tested against known values |
| P1.4 | PPU disassembler: PowerPC64 + VMX + PS3 extensions, full opcode coverage, round-trip tested | fuzz + curated corpus |
| P1.5 | Function discovery: OPD + call graph + jump-table recovery + prologue heuristics; produce a function map with confidence | `aotc/analysis/` |
| P1.6 | PPU lifter: one C++ function per guest function; `bl`→direct call, `bctrl`/`bctr`→dispatch, `b`/`bi`→tail trampoline, `sc`→syscall, imports→HLE call | generated code must compile under `-Wall -Werror` |
| P1.7 | ABI: `ppu_ctx` layout, guest context pointer in a fixed register (`-ffixed-x28`), TLS fallback, stack model, alignment, red zone | measured, not assumed |
| P1.8 | Dispatch: address → function registry (open addressing), plus closed-world switch dispatch for devirtualisation | |
| P1.9 | TU splitting + parallel compile orchestration (a 14 k-function lift is 80–90 MB of C++) | `aotc/emit/`, ccache, `-flto=thin` |
| P1.10 | Runtime boot path: load image, zero BSS, register code, set `r1`/`r2`, dispatch entry | `ppu_run()` |
| P1.11 | Deterministic mode + guest thread model (creation, join, TLS) on Android pthreads | |
| P1.12 | Differential fuzzer: random instruction sequences, lifted vs reference interpreter | catches lifter bugs early |

**Exit criteria:** on a developer's own test title, the lifted image executes ≥ 5 M guest
instructions before stopping at an unhandled import; the stop point is identical over 10 runs;
the same binary runs unchanged on two ARM64 devices; ≥ 99 % of the title's static instruction
bytes are decoded without a `/*TODO*/` marker; lifter differential fuzzer is clean for 24 h.

**Risks addressed here:** lifter correctness, function discovery, TU scaling, ABI performance.

### P2 — HLE core, lv2 surface, first boot to first frame (20–28 pw, 2027 Q2–Q3)

**Goal:** replace the "commands of the PS3 that cannot be compiled" with native code, until a
title boots and draws.

| WP | Work | Notes |
|---|---|---|
| P2.1 | HLE dispatch framework: NID table, PPC integer/pointer ABI marshal, host↔guest pointer translation, structure marshalling helpers | pointer wrappers are the classic bug source |
| P2.2 | lv2 kernel: `sys_ppu_thread`, `sys_mutex`, `sys_cond`, `sys_semaphore`, `sys_event*`, `sys_timer`, `sys_memory`, `sys_mmapper`, `sys_interrupt`, `sys_process*` | behavioural spec per call, with tests |
| P2.3 | `sys_fs` / `cellFs` guest filesystem: mapping, real I/O on scoped storage, `PARAM.SFO`, `PARAM.PBP` | Android scoped storage rules |
| P2.4 | `cellSysutil`, `cellGame`, `cellSaveData`, `cellMsgDialog` (no-op UI where acceptable) | save data must be real and portable |
| P2.5 | `cellGcmSys` control path: context init, FIFO setup, flip handlers, timestamps, zcull/tile regions | graphics path stubbed until P4 |
| P2.6 | `cellPad`, `cellKb`, `cellMouse` on Android `InputDevice`/`GameController` | deadzone, mapping profiles |
| P2.7 | `cellAudio` on AAudio: mixing thread, ports, blocks, resampling | latency target ≤ 40 ms |
| P2.8 | `cellSysmodule`, `cellRtc`, `cellL10n`, `cellFont` (stb_truetype), `cellPngDec`/`cellJpgDec` | image/font paths are surprisingly load-bearing |
| P2.9 | Unimplemented-call policy: log once, return a documented default, count as coverage gap; strict mode fails the build | never silently no-op |

**Exit criteria:** a retail title reaches its main loop; with a null graphics backend it
produces a stable, non-crashing 60 iterations/second loop; every import it touches is either
HLE-implemented or explicitly listed as a gap; the HLE unit-test suite is ≥ 80 % line coverage
of the HLE layer.

### P3 — SPU lifter, MFC, channels, SPURS (18–24 pw, 2027 Q4)

**Goal:** the six SPEs run AOT code, not a JIT.

| WP | Work | Notes |
|---|---|---|
| P3.1 | SPU disassembler (full ISA, prefixed instructions, all 4-byte forms) | different ISA from PPU entirely |
| P3.2 | SPU image extraction: PRX/ELF segments, `cellSpurs`-embedded images, self-contained job binaries | `extract_spu_images` equivalent |
| P3.3 | SPU lifter: 128×128-bit register file → NEON; `shufb`→`tbl`, `mpy`/`mpyu`→`umull`/`smull` pairs, saturating ops→NEON `sq*`, FP model | per-image `image_id` |
| P3.4 | Local store model: 256 KB aligned buffer per virtual SPU, big-endian semantics preserved | |
| P3.5 | MFC/DMA engine: `get`/`put`, tag groups, barriers, list transfers, completion semantics | `memcpy` + futex/eventfd signalling |
| P3.6 | Channels: mailbox (SPU→PPU, PPU→SPU), signal-notify, event, tag-status, reservation, `rdch`/`wrch` | ordering guarantees tested |
| P3.7 | SPU threads: one host thread per virtual SPU, affinity to big cores, priority model | 6 SPEs, not 8 |
| P3.8 | `cellSpurs` HLE: workloads, tasks, job queues, event flags, policy modules, `cellSpursJq` | the hardest HLE module; schedule it with slack |
| P3.9 | SPU job hash table: identify runtime-loaded SPU images by content hash → promote to AOT when known | turns "unknown job" into "AOT job" |
| P3.10 | SPU conformance suite: per-instruction golden vectors (including `shufb`, FP round modes, saturating edge cases) | thousands of vectors, generated + curated |

**Exit criteria:** all SPU images a test title links at build time execute as AOT code;
`cellSpurs` workloads complete with correct results; DMA stress test (10⁶ transfers, 6 SPUs,
random tag groups) is clean under TSan; SPU conformance suite ≥ 99.5 % pass.

### P4 — RSX and Vulkan (22–30 pw, 2027 Q4–2028 Q1)

**Goal:** the frame actually renders, at a frame time competitive with the emulator baseline.

| WP | Work | Notes |
|---|---|---|
| P4.1 | RSX method tables (NV47/NV4097 surface): state, vertex arrays, textures, surfaces, reports, waits | generated tables, not hand-coded switches |
| P4.2 | Command processor: FIFO walker, ring buffer, callbacks, `cellGcmSys` command buffer submission, flip and vblank path | |
| P4.3 | Shader lifter: RSX vertex/fragment microcode → SPIR-V, with a state-hash variant cache and AOT of all statically discoverable programs | the biggest perf win after the CPU |
| P4.4 | Vulkan backend: device/queue selection, render passes, pipelines, descriptor sets, memory heaps, formats, DXT/BC fallbacks | Vulkan 1.1 floor, 1.3 opportunistic |
| P4.5 | Presentation: `VK_KHR_android_surface`, swapchain modes, refresh-rate matching (60/90/120), frame pacing | |
| P4.6 | Pipeline cache strategy: pre-baked SPIR-V + per-device `VkPipelineCache` warm start; no pipeline creation inside a frame | eliminates shader stutter |
| P4.7 | Texture/copy paths: XDR↔VRAM transfers, swizzled layouts, `cellGcmSys` tile/zcull regions | |
| P4.8 | GPU capability tiers: Adreno-first, Mali-safe fallbacks, feature detection and degrade paths | |
| P4.9 | On-device shader stats: hits/misses of the variant cache, reported as a coverage metric | |

**Exit criteria:** a Tier-A title renders correct frames for a 10-minute scripted session;
frame-time P99 ≤ 1.15 × median; zero pipeline compilations after the first 60 frames; visual
comparison against reference captures passes the reviewer checklist (geometry, texturing,
blending, post effects, HUD stability).

### P5 — Fallback engine (RPCS3-derived JIT) (16–20 pw, 2028 Q1)

**Goal:** make the *un-AOT-able* correct, and visible.

| WP | Work | Notes |
|---|---|---|
| P5.1 | Import RPCS3's PPU/SPU LLVM recompilers (ARM64 upstream since Dec 2024) into `fallback/`, with provenance headers and GPL-2.0-only notices | smallest possible diff, tracked against upstream |
| P5.2 | Isolation: separate `.so`, own threads, dual-mapped `memfd` code pages, per-title translation cache | blocked from frame thread |
| P5.3 | Bridging: AOT→JIT and JIT→AOT calls, shared `ppu_ctx`/`spu_ctx` layout, no state copying | must be branch-cheap |
| P5.4 | Runtime module loading: `sys_prx_load_module` path — load, lift-on-demand, hash, promote to AOT if known | |
| P5.5 | Overlay and generated-code handling: write-protect tracing, invalidation, hash-match table for known overlays | |
| P5.6 | Coverage accounting: every JIT entry attributed to a function, a reason (`unlifted`, `dynamic-prx`, `overlay`, `smc`) and a duration | drives the title porting backlog |
| P5.7 | Upstream sync process: documented patch queue, quarterly rebase, CI that builds the vendored tree | keeps the debt visible |

**Exit criteria:** a title that loads a PRX at runtime completes its loading path and runs
correctly; coverage report shows < 5 % JIT execution for Tier A; JIT threads never preempt the
frame thread beyond 1 ms in a 5 s trace.

### P6 — Performance engineering (12–18 pw, 2028 Q2)

**Goal:** turn correctness into speed, with evidence.

| WP | Work | Expected effect |
|---|---|---|
| P6.1 | Profile-guided optimisation: instrumented run → per-function hotness → second compile with `-O3`, hot/cold splitting, function reordering | 5–15 % CPU |
| P6.2 | Profile-guided register allocation: from observed register pressure, pin the hottest guest GPRs/FPRs to ARM64 callee-saved registers per function | 5–20 % on hot functions |
| P6.3 | Big-endian access optimisation: `ldr`+`rev` fusion, NEON `tbl` for 16-byte swaps, hoisting swaps out of inner loops with tiled shadow buffers | 5–15 % (this is an unavoidable tax; measure it) |
| P6.4 | Dispatch optimisation: closed-world switch tables, hot-edge inlining, indirect-branch prediction hints | 3–10 % |
| P6.5 | FP model tuning: safe fast-math where the title tolerates it, per-title flag | per title |
| P6.6 | Memory: XDR layout, huge-page friendly allocation, prefetch hints, cache-line padding for SPU mailboxes | latency, not throughput |
| P6.7 | Threading: affinity, priority, futex tuning, SPU thread pooling, DMA offload | jitter |
| P6.8 | LTO/PGO/BOLT-style post-link layout; build-time budget management | startup |
| P6.9 | Perf harness in CI on a fixed device: frame time, P99, coverage, memory, thermal curve | regression detection |

**Exit criteria:** all KPI targets met for the Tier-A title on the reference device; a
before/after trace pair for each optimisation is committed; no optimisation lands without a
regression-gate run.

### P7 — Packaging, UX, distribution (10–14 pw, 2028 Q3)

| WP | Work |
|---|---|
| P7.1 | `aotc package`: APK/AAB assembly, split APKs per ABI/density, Play Asset Delivery for data-only payloads |
| P7.2 | Kotlin app: library (installed title packs), per-title settings, controller mapping, save management, performance overlay |
| P7.3 | Runtime settings that matter: resolution scale, anisotropic filtering, frame limit, vblank, audio latency, CPU affinity profile |
| P7.4 | Save data: container format, export/import, cloud-free backup |
| P7.5 | Crash handling: minidump, last-N-frames ring buffer, guest PC + coverage attribution in the report |
| P7.6 | Developer mode: pack sideload over `adb`, logcat channels, remote console, replay capture |
| P7.7 | Documentation: user install guide, per-title notes template, troubleshooting |

**Exit criteria:** a signed APK installs on a clean device, imports a pack, plays, saves,
resumes, and produces a crash report with guest attribution when forced to fail.

### P8 — Compatibility campaign (continuous from M2; gate at 2028 Q4)

**Goal:** 5–10 titles that pass, not 2,500 that "boot".

Per title, a 6–8 pw cycle in steady state:

1. `aotc inspect` → import list, SPU image inventory, overlay candidates, function map.
2. Build, boot, capture the first fatal gap. Fix in priority order: missing HLE > lifter bug >
   RSX state > timing.
3. Record a 3-minute reference run (input trace + frame hashes + subsystem counters).
4. Add the title to `tests/titles/<GAMEID>/manifest.toml` with its regression expectations.
5. Perf pass; then freeze.

Title selection for v1 favours: single-threaded-heavy PPU code, modest SPU usage, RSX without
heavy post-processing, no online dependency, no custom anti-tamper.

**Exit criteria for "supported":** 30-minute scripted session with no crash, no visual
regression against the reference, AOT coverage ≥ target, frame-time KPIs met, saves round-trip,
and no unimplemented import reached twice.

### P9 — Release engineering (6–8 pw, 2028 Q4)

| WP | Work |
|---|---|
| P9.1 | Reproducible builds (pinned NDK, pinned clang, `SOURCE_DATE_EPOCH`), SBOM, checksums |
| P9.2 | Signing, update channel, versioning of the compiler and of the artifact format |
| P9.3 | Source-offer mechanism satisfying GPL-2.0 §3 (download page + written offer text) |
| P9.4 | Release checklist, supported-device matrix, known-issues document |
| P9.5 | Security review: no keys in artifacts, no exec of downloaded code (Play policy), pack signature verification |

**Exit criteria:** v1.0 tag; every artifact traceable to a commit; source offer live; supported
list published; licence audit clean.

---

## 5. Work breakdown by component (effort summary)

| Component | First needed | Effort (pw) | Difficulty |
|---|---|---|---|
| Host tooling (loader, disasm, analysis, emit, pack) | P1 | 30–40 | High |
| PPU lifter | P1 | 12–18 | High |
| SPU lifter | P3 | 16–22 | Very high |
| HLE layer (kernel + system libs) | P2 | 45–60 | Very high (breadth) |
| RSX + Vulkan | P4 | 30–40 | Very high |
| Fallback JIT integration | P5 | 16–20 | Medium (integration), high (maintenance) |
| Android app + platform | P0, P7 | 20–26 | Medium |
| Perf engineering | P6 | 12–18 | High |
| QA / regression gate / title campaign | P2+ | 20+ | Medium |
| **Total to v1.0 (3 FTE)** | | **~190–250 pw** | |

Reality check: the HLE breadth alone is a multi-year effort if built from scratch. Reusing
RPCS3's HLE layer (permitted under GPL-2.0) is not an optimisation, it is the plan's
precondition. Without it, scope must shrink to 1–2 hand-picked titles.

---

## 6. Risk register

Likelihood × impact, with the mitigation that is actually in this plan.

| # | Risk | L | I | Mitigation |
|---|---|---|---|---|
| R1 | **GPU-bound titles** make AOT gains invisible on mobile | High | High | Measure CPU vs GPU bound per title before promising anything; publish only titles where CPU is the bottleneck; keep the emulation baseline in the UI for comparison |
| R2 | **HLE breadth** is enormous; titles call obscure APIs | High | High | Reuse RPCS3's HLE (GPL-2.0); per-title gap reports; policy of "log, default, count" instead of crashing |
| R3 | **Lifter miscompiles** silently — wrong results, not crashes | Medium | Very high | Differential fuzzing against a reference interpreter; frame hashing in the gate; per-instruction golden vectors |
| R4 | **Per-title cost** makes the model unscalable | High | Medium | Config-driven titles, no forks; hash-matched overlay/SPU databases; automation from `inspect` to gate |
| R5 | **Licence entanglement** (GPL-2.0 + Apache-2.0 deps + Play) | Medium | High | GPL-2.0-only chosen up front; dependency rules (MIT/BSD/Zlib preferred, Apache avoided in linked code); separable front end; documented in LEGAL.md |
| R6 | **Google Play rejects** the app (downloading code / IP complaints) | Medium | High | All executables inside the APK; sideload path is first-class; no Sony assets anywhere; clear interoperability framing |
| R7 | **Android platform changes** (exec memory, page size, scoped storage) | Medium | Medium | AOT-first design; 16 KB from day one; no dependence on W^X beyond the isolated JIT |
| R8 | **Thermal throttling** destroys sustained performance | High | Medium | Affinity and priority policy; frame limiter; measure a 20-minute curve as a KPI |
| R9 | **Big-endian tax** and unaligned access costs | High | Medium | `rev`-fused accessors, tiled shadow buffers, measured per title (P6.3) |
| R10 | **Timing-dependent game logic** (frame-rate coupling, spin loops) | High | Medium | Deterministic mode, virtual clock, per-title timing patches; accept per-title hacks in `patches/` |
| R11 | **Toolchain scale**: 90 MB of generated C++ per title, hour-long builds | High | Medium | TU splitting, `-flto=thin`, ccache, per-title incremental builds, C backend for cold code |
| R12 | **Legal exposure** (decryption, DMCA, trademarks) | Medium | High | No keys, no firmware, no game data; user supplies media; documented in LEGAL.md; jurisdiction notes |
| R13 | **Fallback JIT drift** from upstream RPCS3 | Medium | Medium | Quarterly rebase, patch-queue CI, provenance headers |
| R14 | **Small team / bus factor** on SPU and RSX | High | High | Write the specs (ARCHITECTURE.md), keep the conformance suites green, pair on the hard modules |
| R15 | **Over-promising "faster than emulation"** | Medium | High | KPIs are per-title and published with traces; README states the limits in the first screen |

---

## 7. Testing strategy

| Layer | Method | Gate |
|---|---|---|
| Instructions | Per-opcode golden vectors (PPU, SPU), generated + curated | 100 % decode, ≥ 99.5 % semantic |
| Lifter | Differential fuzz: lifted code vs reference interpreter, millions of random programs | 24 h clean |
| HLE | Unit tests per call with marshalling fixtures; pointer-translation tests | ≥ 80 % line coverage |
| SPU/DMA | Stress: 6 SPUs × 10⁶ transfers, random tags/barriers, TSan | clean |
| RSX | Command-stream replay with state dumps; SPIR-V validation (`spirv-val`); frame hashing | hash match vs reference |
| Runtime | Deterministic replay: input trace + fixed timestep + frame hash | bit-identical frames across runs |
| Perf | Fixed-device harness, 5 runs, median/P99, thermal curve | no regression > 3 % |
| Title gate | 3-minute scripted run per title, crash/visual/coverage assertions | pass/fail per title |

**Regression gate mechanics:** a shared-runtime change must pass (a) unit + fuzz smoke,
(b) the three smallest title gates, (c) a perf check on the reference device. Failure modes are
classified (real break vs. measurement artefact) before anything is reverted; a flaky gate is
fixed, not ignored.

---

## 8. Release criteria (v1.0)

1. 5–10 titles in the supported list, each passing the full gate on at least two devices.
2. KPI table green for those titles, with published traces.
3. No unimplemented import reached twice without a tracked issue.
4. Licence audit clean: SPDX on every file, THIRD_PARTY complete, source offer live.
5. No Sony code, keys, firmware or game data in any artifact (verified by a scan job).
6. Reproducible build verified: same commit → identical `.so` hashes.
7. Crash reporting and a documented recovery path for corrupt packs.
8. Documentation: README, plan, architecture, Android guide, legal, per-title notes.

---

## 9. Decision log

| # | Decision | Rationale | Reversible? |
|---|---|---|---|
| D1 | Android/ARM64 only for v1 | Single ABI, single GPU story, clear perf target | Yes (runtime is platform-abstracted) |
| D2 | Lift to C++ then compile with clang, not emit machine code directly | Compiler wins (LTO/PGO/regalloc) far outweigh hand-emitted code; debuggable output | No (foundational) |
| D3 | GPL-2.0-only | Required to reuse RPCS3's JIT and HLE | No |
| D4 | Fallback JIT derived from RPCS3, not written fresh | Years of correctness work; ARM64 support already upstream | Yes, in principle |
| D5 | Shaders AOT to SPIR-V, command stream interpreted | Shader compile is the stutter source; command parsing is cheap | Partly |
| D6 | Packs ship inside the APK | Google Play forbids downloading executable code | Only if sideload-only |
| D7 | Big-endian guest memory preserved, not byte-swapped in place | DMA/memcpy and overlay semantics depend on byte order | No |
| D8 | Coverage always visible (overlay + report) | Prevents "silently an emulator" drift | No |
| D9 | 16 KB page support from day one | Play requirement for API 35+; retrofitting is expensive | No |
| D10 | Per-title builds, no universal runtime claim | Honest model; matches prior art (N64Recomp family) | No |

---

## 10. Immediate next steps (first four weeks)

1. Approve D1–D5 with the team; record any changes in the decision log.
2. Land P0.1–P0.3: presets, NDK toolchain, CI, licence lint.
3. Freeze the `game.aotpkg` v1 schema and write its reference reader/writer.
4. Build the "Hello PPU" slice (P0.7) and run it on a physical ARM64 device.
5. Pick the P1 test title: single-player, modest SPU use, RSX without heavy post-processing,
   and one you legally own — that choice drives the whole P1 schedule.
