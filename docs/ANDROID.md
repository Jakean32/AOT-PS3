# AOT-PS3 — Android Platform Plan

Everything specific to shipping this on Android. The rest of the design is portable; this file
is not.

Up: [../README.md](../README.md) · Plan: [PLAN.md](PLAN.md) · Architecture: [ARCHITECTURE.md](ARCHITECTURE.md)

---

## 1. Supported configuration

| | Minimum | Recommended |
|---|---|---|
| OS | Android 10 (API 29) | Android 14+ (API 34+) |
| ABI | `arm64-v8a` | `arm64-v8a` |
| CPU | ARMv8.0-A, 8 cores | Snapdragon 8 Gen 2 / Dimensity 9200+ class |
| RAM | 8 GB | 12 GB |
| GPU | Vulkan 1.1 | Adreno 740+, Vulkan 1.3 |
| Storage | ~4 GB per title pack | — |

Reference devices for KPI measurement: one Snapdragon 8 Gen 2 handheld, one Snapdragon 8 Gen 3
phone, one Snapdragon 8 Elite handheld (Adreno 830), one Mali-G720 device for the fallback path.
Two devices are mandatory for any "supported" claim.

## 2. Toolchain and build

- **NDK r28+**, clang from the NDK, `ANDROID_PLATFORM=android-29`, baseline `-march=armv8-a`
  (a v8.2 binary refuses to start on the many Cortex-A53/A55 devices still in use), with
  per-device/title opt-in to `armv8.2-a` and runtime feature dispatch (`+dotprod`, `+fp16`,
  `+i8mm` where the SoC has them). Implemented in `cmake/toolchain-android.cmake`
  (`AOTPS3_ARM_ARCH`).
- CMake presets: `android-arm64-release`, `android-arm64-relwithdebinfo` (perf work),
  `host-release` (tools). Generated code is compiled with the *same* NDK clang as the runtime so
  ABI drift is impossible.
- Gradle: Kotlin DSL, version catalog, Compose UI, `externalNativeBuild` for the runtime,
  `abiFilters("arm64-v8a")`, `android.bundle.enableUncompressedNativeLibs`.
- **16 KB pages:** every `.so` (runtime, generated code, fallback JIT) is linked with
  `-Wl,-z,max-page-size=16384`; the loader and VMM treat the page size as a runtime value read
  from the kernel, never a constant. CI checks ELF `p_align` on every shipped library.
- **Symbol handling:** release builds ship stripped `.so` plus a separate `symbols.map` inside
  the pack (optional), so crash reports are still useful without leaking debug info in the APK.

## 3. Executable memory and the AOT advantage

Android has been tightening dynamic code execution for years, and this is precisely why AOT is
the right shape for the platform:

- Apps targeting **API 34+** must have every dynamically loaded file marked **read-only** before
  it is written, and the platform discourages loading code from outside the APK.
- Writable-and-executable mappings are restricted and behave differently across OEM kernels.
- Android 15+ devices increasingly run **16 KB kernels**, which breaks libraries built for 4 KB.

AOT code is a normal, read-only, linker-mapped `.so`: it needs none of the workarounds. The only
component that needs dynamic code is the fallback JIT, and it is isolated:

- its own `.so`, loaded once;
- code pages from `memfd_create` with a dual mapping (`rw` alias + `rx` view);
- never in the same library as the AOT runtime, so the AOT path stays clean;
- capped by a size budget and a translation cache per title.

## 4. Packaging and distribution

### 4.1 Constraint

Google Play's Device and Network Abuse policy forbids **downloading executable code** (dex, JAR,
`.so`) from anywhere other than Play. That rules out the obvious design — "app downloads a
recompiled game library" — for Play distribution. Therefore:

### 4.2 Chosen model

| Channel | What ships |
|---|---|
| **Play (shell app)** | The engine APK: runtime, fallback JIT, RSX, UI. No game code. |
| **Play (per-title APK/AAB)** | Engine + that title's AOT pack inside the APK. This is what is actually distributed for a supported game. |
| **Sideload / self-build** | Engine APK + user-built pack dropped into app-private storage. Full functionality, no policy question. |

Design consequences:

- The pack is a build input to the **app**, not a runtime download. `aotc package` produces a
  ready APK/AAB for a title.
- Only **data** (updates, compatibility metadata, per-title config, optional HD texture packs)
  may use Play Asset Delivery or network delivery. Never code.
- Pack size: a 40–120 MB `libgame_*.so` per title fits the 200 MB base limit; larger titles use
  split APKs (Play's per-split limits) or an install-time asset pack for *data* only.
- Sideloading is a first-class workflow with `adb push` + a developer-mode import, so the project
  is usable without commercial distribution.

## 5. GPU and drivers

- **Targets:** Adreno 7xx/8xx first (largest install base among handhelds), Mali-G7xx as a
  correctness-and-fallback target, Xclipse as opportunistic.
- **Vulkan baseline:** 1.1 with explicit feature probing; nothing above 1.1 is required.
- **Custom drivers:** the app supports loading an alternate Vulkan driver from app-private
  storage (Turnip-style, `libvulkan_*.so` + JSON manifest), the mechanism used by other Android
  emulators. The loader hook is abstracted behind `VulkanLoader` so the app also runs on the
  stock driver with no special handling.
- **Shader portability:** SPIR-V is portable; `VkPipelineCache` blobs are not. We ship SPIR-V,
  warm the pipeline cache on first run, and never create a pipeline inside a gameplay frame
  beyond the first N frames.
- **Adreno/Turnip quirks** get a per-vendor capability profile (`gpu/quirks.toml`): format
  support, `maxPerStageDescriptor*`, subpass limitations, MSAA sample-count sets, store-op
  behaviour.
- **Presentation:** `SurfaceView` + `VK_KHR_android_surface`, swapchain mode chosen from the
  display's supported modes; refresh-rate matching for 60/90/120 Hz panels; frame pacing driven
  by `Choreographer`-equivalent timestamps on the native side.

## 6. Audio, input, storage

| Area | Approach |
|---|---|
| Audio | AAudio directly from the NDK (low latency, no extra dependency). Guest audio blocks are mixed by a dedicated thread into the stream; latency target ≤ 40 ms, configurable. |
| Input | Android `InputDevice` / `GameController` → guest `cellPad` structures; app-level mapping profiles per controller family (Xbox, DualSense, 8BitDo, touch overlays). |
| Vibration | `VibratorManager` / `InputDevice` vibrator for `cellPad` actuator commands. |
| Storage | App-private storage for packs and saves; scoped storage for user-chosen ROM paths (SAF tree URI), copied into app-private space on first use when direct access is unavailable. |
| Saves | PS3 `PARAM.SFO`-compatible container, exportable as a file, importable back. |

## 7. Threading, affinity and thermal policy

The guest wants 8 runnable threads: 1 PPU (with 2-way SMT modelled as one thread), 6 SPUs, 1 RSX.
A phone has 1 prime + 3 performance + 4 efficiency cores, and it throttles.

- Guest PPU and RSX threads are preferred on the prime/performance cluster; SPU threads on the
  performance cluster; the fallback JIT pool on efficiency cores at the lowest usable priority.
- Affinity is set explicitly per profile (`balanced`, `cool`, `max`), and the app exposes the
  profile because the right answer differs by SoC and by user tolerance for heat.
- Frame limiter and vsync are separate settings: many titles are happiest at 30 fps while the
  display runs at 120 Hz.
- The perf harness records a 20-minute thermal curve; the sustained-fps ratio is a release KPI.

## 8. Profiling on device

| Tool | Use |
|---|---|
| Perfetto (system trace) | frame timeline, scheduler, CPU idle, thermal, GPU work |
| `simpleperf` | per-function hotspots in AOT code (`fn_<vaddr>` symbols) |
| App overlay | AOT/HLE/JIT split, SPU channel stalls, GPU-bound indicator, frame-time histogram |
| `dumpsys meminfo`, `gfxinfo` | memory, jank counters |
| Snapdragon Profiler / Arm Streamline | GPU counters, bandwidth, shader cost (per-vendor) |
| `vk_layer` / validation (debug builds) | correct API use; never shipped |

Rule: a performance change lands with a trace, a `simpleperf` diff, and a KPI table update.

## 9. App architecture

```
android/
  app/            Compose UI: library, per-title settings, overlay, logs
  engine/         JNI facade: pack install/verify, session lifecycle, config, telemetry
  input/          controller mapping, touch overlay, profiles
  storage/        pack store, save store, SAF import
  nativebridge/   C ABI headers shared with runtime/ (stable, versioned)
```

- **Session lifecycle:** `createSession(packPath, config)` → `start` → `pause/resume` →
  `stop` → `destroy`. The native side never owns an Activity.
- **Config is data:** per-title settings live in `config.toml` inside the pack; user overrides are
  layered on top and survive pack updates.
- **Crash path:** native signal handler writes a minidump + last-N-frames ring buffer (guest PC,
  current guest function, last 32 HLE NIDs) into app-private storage; the app offers export.
- **No network requirement** at runtime. The app works offline, permanently.

## 10. Android-specific risks and mitigations

| Risk | Mitigation |
|---|---|
| OEM kernel kills long-running native threads | foreground service during play, wake lock scoped to the session |
| Scoped storage blocks disc paths | SAF import into app-private space, with progress and size checks |
| Thermal throttling ruins the experience | affinity profiles, frame limiter, thermal-curve KPI, honest device tiers |
| 16 KB page regression on a shipped `.so` | CI ELF check on every artifact, emulator test on a 16 KB system image |
| Play rejection for "downloading code" | packs are inside the APK; network is data-only; sideload path documented |
| GPU driver bugs vary by vendor build | per-vendor quirks file, validation layer in debug, capability probing |
| Audio glitches under CPU load | AAudio with a dedicated high-priority thread; SPU/RSX never on that core |
| Pack/compiler version mismatch | `toolchain id` in manifest, verified before load |
