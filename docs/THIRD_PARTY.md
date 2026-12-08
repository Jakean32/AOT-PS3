# Third-party components

Every third-party component the project uses, its licence, and how it enters the build. The
licence audit job (`ci/license-lint`) checks SPDX identifiers against this table and fails on an
unlisted dependency.

Licence compatibility rules: [LEGAL.md §4](LEGAL.md#4-apache-20-and-the-android-stack-a-known-tension).

## Linked into the native engine (`runtime/`, `hle/`, `rsx/`, `fallback/`)

Permitted licences here: GPL-2.0-only, MIT, BSD-2/3, Zlib, public domain.

| Component | Licence | Use | Notes |
|---|---|---|---|
| **RPCS3** (PPU/SPU LLVM recompilers, selected HLE modules) | GPL-2.0-only | `fallback/`, `hle/vendor/rpcs3/` | Vendored subset, provenance header per file, quarterly rebase tracked |
| **stb_image**, **stb_truetype** | MIT / public domain | `cellPngDec`, `cellJpgDec`, `cellFont` | Header-only |
| **xxHash** | BSD-2-Clause | Content hashing for packs, overlays, SPU images | |
| **fmt** | MIT | Logging/formatting | Header-only mode |
| **zlib** | Zlib | Decompression of pack payloads | |
| **KissFFT**-class small FFT (if needed) | BSD-3-Clause | `cellAudio` resampling / SPU reverb helpers | Only if a title needs it |

## Android application layer (`android/`)

Apache-2.0 is tolerated **here only**, as a separately built artifact (see LEGAL.md §4).

| Component | Licence | Use |
|---|---|---|
| Kotlin stdlib, KotlinX coroutines | Apache-2.0 | App language/runtime |
| AndroidX (core, activity, lifecycle, documentfile) | Apache-2.0 | App plumbing, SAF import |
| Jetpack Compose (UI, Material 3) | Apache-2.0 | UI |
| Android Gradle Plugin / Gradle | Apache-2.0 / Apache-2.0 | Build only |

Deliberately **not** used: **Oboe** (Apache-2.0) — audio goes through AAudio from the NDK
directly, which is a platform API and adds no linked dependency.

## Build-time / developer tooling (not shipped)

| Component | Licence | Use |
|---|---|---|
| Android NDK (clang, lld) | Apache-2.0 with LLVM exceptions | The compiler itself; output is not a derivative work |
| CMake, Ninja | BSD-3-Clause / Apache-2.0 | Build system |
| Python 3 stdlib | PSF-2.0 | Host tools |
| `spirv-val` / `SPIRV-Tools` | Apache-2.0 | Dev-time shader validation only, never linked |
| `SPIRV-Cross` | Apache-2.0 | Optional dev-time inspection only |
| `glslang` | BSD-3-Clause (Khronos) | Optional dev-time cross-check of emitted SPIR-V |
| clang-format / clang-tidy | Apache-2.0 w/ LLVM exceptions | Formatting/lint |
| Catch2 | BSL-1.0 | Unit tests |
| `reuse` | Apache-2.0 | Licence lint |

## Runtime-loaded, not distributed by us

| Component | Licence | Use |
|---|---|---|
| **Mesa / Turnip** Vulkan driver | MIT | Optional user-supplied custom driver loaded from app-private storage. Never bundled. |
| **Vulkan loader / ICD** on the device | Apache-2.0 (Khronos) | Platform component, used through its public API |
| **Vulkan headers** (`vulkan/*.h`) | Apache-2.0 (Khronos) | Compile-time interface declarations, vendored unmodified with notice |
| **FFmpeg** (optional, if media decode is enabled) | LGPL-2.1-or-later | `cellVdec`/`cellAdec` support. Dynamic linking only; no `--enable-gpl` components. LGPL-2.1 permits use in a GPL-2.0 work. |

## Prior art (design reference only — no code vendored)

| Project | Licence | What we take |
|---|---|---|
| **ps3recomp** | MIT | Pipeline shape, OPD/import inventory approach, SPU per-image model |
| **AnyPS3** | see upstream | Confirmation that PPU/SPU AOT + LV2 runtime is viable on modern hosts |
| **N64Recomp / UnleashedRecomp / ReXGlue** | MIT / see upstream | Static-recompilation architecture, runtime-linking model |
| **RPCSX / ARMSX3** | GPL-2.0 | Performance baseline on Android ARM64 |
| **burnout3** | see upstream | Proof of the "recompile + runtime + native replacement" model for a 7th-gen console |

## Adding a dependency

1. Check its licence against the rules above for the layer you are adding it to.
2. Add a row here **in the same PR**.
3. Add the SPDX identifier and a `LICENSES/<id>.txt` file if it is a new licence.
4. If it is Apache-2.0 and you want it in the native engine: stop. Propose an alternative or a
   process boundary instead.

Licence identifiers follow SPDX. When in doubt, prefer MIT/BSD/Zlib/public domain; this project
cannot absorb a licence that adds restrictions, because GPLv2 §6 forbids distributing the combined
work under them.
