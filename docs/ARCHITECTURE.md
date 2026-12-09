# AOT-PS3 — Architecture

How the compiler and runtime are built, and why each decision is where it is.

Up: [../README.md](../README.md) · Plan: [PLAN.md](PLAN.md) · Android: [ANDROID.md](ANDROID.md)

---

## 1. The guest: Cell Broadband Engine

| Part | Spec | Recompilation implication |
|---|---|---|
| **PPU** | 1× PowerPC 64-bit core, 2-way SMT, VMX (Altivec), 32 GPR / 32 FPR / 32 VR, big-endian, 32-bit ABI (PPC64 ELFv1 with 8-byte function descriptors in `.opd`) | Our main target: a normal RISC lifter, plus VMX → NEON |
| **SPE** | 6 usable SPUs (8 on devkits), each 128×128-bit registers, 256 KB local store, no cache, no MMU, DMA-only access to main memory | Entirely separate ISA; a second lifter; local store becomes a buffer |
| **XDR** | 256 MB main memory shared by PPU and SPUs | One 256 MB guest mapping; SPU traffic goes through the DMA engine |
| **RSX** | NVIDIA NV47-derived GPU, 256 MB GDDR3, 256 MB accessible from XDR, command FIFO in XDR, NV4x-class vertex/fragment program microcode | Command stream parsed at runtime; *shaders* AOT-compiled to SPIR-V |
| **System** | `lv2` microkernel + `cell*` user libraries, linked by NID (32-bit hash of the export name) | HLE: replaced by native code, never executed |

Two properties set the whole design. First, **functions are address-taken values** on PS3: a
function pointer is an OPD address (an 8-byte `{entry, toc}` descriptor), so indirect calls must
resolve OPD → entry through a table. Second, **the SPU has no address space**, so "calling" into
an SPU job is fundamentally a DMA + channel protocol, not a call — which is why SPU support is a
runtime subsystem, not just a lifter.

## 2. Build-time pipeline

```
EBOOT.elf ─┐
PRX/*.sprx ─┤
SPU imgs   ─┴─► LOADER ─► ANALYSIS ─► LIFTERS ─► EMIT ─► CLANG ─► PACK
```

### 2.1 Loader

- Parse ELF64 big-endian, `PT_LOAD` segments (`vaddr`, `filesz`, `memsz`; `memsz > filesz` ⇒ BSS).
  Retail `EBOOT.BIN` is `ET_EXEC` with a fixed load address and **no relocations**.
- Locate `.opd` by finding the section that contains `e_entry` (section names are usually
  stripped). This yields the authoritative function-entry table *and* the module TOC (`r2`).
  Heuristic prologue scanning is only a fallback for code the OPD does not list.
- Parse `proc_prx_param` (segment type `0x60000002`, magic `0x1b434cec`) → `libstub` table →
  `(library, NID, stub_addr)` per import. PRX `ET_DYN` modules additionally need their
  relocation tables.
- Inventory SPU images: ELF segments with the SPU machine type, plus blobs referenced by
  `cellSpurs` kernels and policy modules.

### 2.2 Analysis

- **Call graph** from direct `bl` operands; **indirect targets** from OPD tables, jump-table
  recovery (switch patterns on PPC64: `lwzx`/`ldx` + `mtctr` + `bctr`), and vtable-shaped
  constant arrays.
- **Reachability** from the entry point and from every registered entry OPD.
- **Confidence scoring** per function boundary; low-confidence regions are lifted anyway and
  flagged, because missing a function is a runtime failure while over-lifting is only wasted
  bytes.
- **Overlay detection:** writes into executable regions during the reference run → candidate
  overlays; each is hashed and either matched to a known lift or marked fallback-required.
- **Output:** `.functions.json`, `.image.json`, `.imports.json`, `.coverage.json`.

### 2.3 PPU lifter

Each guest function becomes one C++ function with a single `ppu_ctx*` parameter:

```c
// generated
AOT_HOT void fn_00102340(ppu_ctx* c) {
  c->gpr[3] = c->gpr[4];                      // or: register allocated (P6.2)
  c->lr = 0x00102350;
  fn_00101F80(c); DRAIN_TAILCALL(c);          // bl -> direct call
  ...
  AOT_RETURN(c);                               // blr / bi $r0
}
```

Design points:

- **Guest state lives in `ppu_ctx`** — `gpr[32]`, `fpr[32]`, `vr[32]`, `cr`, `lr`, `ctr`, `xer`,
  `fpscr`, `vrsave`, plus `reserve` (lwarx/stwcx) and `srr0`-style trap state. Memory access goes
  through big-endian accessors with alignment and reservation handling.
- **Register pinning:** the context pointer lives in `x28` (`-ffixed-x28`), so the lifter can emit
  direct `ldr/str` relative to it instead of a TLS load. Per-function profile-guided pinning of
  the hottest guest GPRs/FPRs into `x19–x27`, `d8–d15` is a second-pass optimisation (P6.2).
- **Calls:** `bl` → direct C call when the target is in this image; `bctrl`/`bctr` → 
  `aot_dispatch(c, c->ctr)` where `ctr` is already OPD-resolved. Closed-world mode emits a
  `switch` over target addresses so clang produces a jump table (one indirect branch, no hash
  lookup).
- **Tail calls** (`b` to another function, `bi $r0` returns, cross-fragment jumps) go through a
  TLS `trampoline` slot with an iterative loop in the dispatcher, so long guest call chains do
  not become deep host stacks.
- **Traps, `sc`, `isync`/`sync`, `lwsync`:** `sc` → `lv2_syscall(c)`; fences map to C11 atomics
  with acquire/release (never `seq_cst` everywhere); `tw*` → explicit check + guest exception.
- **VMX:** `vaddubm`/`vsubuwm`/`vperm`/`vsel`/`vsum*` map to NEON; `vperm` (arbitrary byte
  permute) is `vqtbl1q_u8`-class when the index register is in range, otherwise a table lookup;
  `vmsum*` use `vdotq`-style decomposition. Saturating ops use NEON `sq*`/`uq*`.
- **FP:** PS3 FP is IEEE-754 double with single-precision ops on doubles, plus non-standard
  flush/rounding behaviour. Compiled with `-ffp-contract=off` and a per-title tolerance profile;
  fast-math only where the title is proven to tolerate it.
- **Emitted C++ is boring on purpose:** no macros with hidden control flow, no gotos across
  scopes, `-Wall -Werror` clean, so compiler diagnostics point at real lifter bugs.

### 2.4 SPU lifter

- One C++ function per SPU function, one *shared* `spu_ctx` per virtual SPU, one 256 KB
  `local_store` buffer. Registers are `__m128i`-equivalent (`uint8x16_t` semantics via a wrapper
  type) held in a struct and, where profitable, in NEON registers.
- `image_id` is carried in the context so multiple images that overlap in local-store addresses
  (SPURS kernel + policy module + job) resolve to the right lifted functions.
- Instruction mapping highlights:

| SPU | ARM64 |
|---|---|
| `a`, `sf`, `addx`, `and`, `or`, `xor` | NEON integer ops on 16 bytes |
| `shufb` (arbitrary byte shuffle with zero/0x80 lanes) | `tbl` + mask blend, or precomputed control tables |
| `mpy`, `mpyu`, `mpys`, `mpyh*` | `umull`/`smull`/`umlal` lanes + `uzp`/`trn` |
| `rotqby`/`rotqbyi`/`rotqmbii` | `ext`/`tbl` |
| `fsmbi`, `il*`, `ceq*`, `clz`, `cntb` | lane-wise NEON, or integer fallback for rare forms |
| `brsl`, `brasl`, `bi`, `br` | direct call / dispatcher / tail-call slot |
| `rdch`/`wrch` | channel dispatch (mailbox, signal, tag status, event) |
| `mfc`/`dma` | MFC engine call, never a raw pointer dereference |

- SPU code has no stack; `brsl` writes LR into a register, and the lifter models that directly.

### 2.5 Shader lifter (RSX → SPIR-V)

- RSX executes NV4x-class **vertex program** and **fragment program** microcode. We decode it at
  build time, canonicalise by (program hash, state hash), and emit SPIR-V.
- Variants are keyed by the pipeline state that participates in translation (texture formats,
  fog/alpha-test modes, MRT count, point-sprite, etc.). The cache is content-addressed, so a
  variant compiled once is never compiled again on any device.
- The shipped `pipeline.bin` seeds a per-device `VkPipelineCache`; vendor-specific pipeline
  binaries are not portable, so the *seed* is the SPIR-V and the fast path is pipeline creation
  from cache on first run of a title, not mid-game.
- A runtime fallback compiles unseen variants through the same lifter (linked into the app) so a
  new shader is a hitch, not a crash — and it is reported as a coverage miss.

### 2.6 Emit and compile

- The lift is split into translation units of roughly 2,000 functions, each with an explicit
  registration table; a 14,000-function EBOOT is ~80–90 MB of C++, which clang will not take in a
  single invocation.
- The build is driven by `aotc emit` → NDK clang (`-O2`, `-flto=thin`, `-fvisibility=hidden`,
  `-march=armv8-a` baseline, `armv8.2-a+dotprod+fp16` opt-in per device/title with runtime feature
  checks), parallel across cores, cached by
  ccache keyed on the lifted TU hash.
- Cold code (unreachable-in-practice functions) can be emitted at `-O0` or into a separate
  "cold" `.so` that is loaded only if reached, keeping the hot library small.
- Deterministic output: sorted symbol names, fixed timestamps, `SOURCE_DATE_EPOCH`.

## 3. Guest runtime

### 3.1 Address space and memory

- One 256 MB guest region, reserved with `mmap(PROT_NONE)` and committed lazily in 2 MB chunks.
  Guest address == `guest_base + vaddr`.
- All guest loads/stores are **big-endian**: `__builtin_bswap16/32/64` fused into `ldr`+`rev`
  pairs by the backend; 16-byte vector loads use `tbl`-based byte reversal. Unaligned accesses are
  legal in the guest and must be handled (PPU allows them; some titles rely on them).
- Reservation (`lwarx`/`stwcx.`) uses a per-thread reservation record with a 32-byte granule,
  cleared by any store to the granule — modelled, not faked with plain atomics.
- RSX-visible memory: the command FIFO, tile/zcull regions and the VRAM window are carved out of
  the same region so guest-visible addresses stay coherent.

### 3.2 Threads

| Guest | Host |
|---|---|
| `sys_ppu_thread` | pthread, guest TLS in a per-thread block indexed by `sys_initialize_tls` |
| `sys_mutex`/`sys_cond`/`sys_semaphore`/`sys_rwlock` | futex-based primitives with PS3 error semantics (`EBUSY`, `ETIMEDOUT`, `EINVAL`) |
| `sys_event_queue`/`port`/flag | per-queue wait lists, priority-ordered delivery |
| SPU thread | one host thread per virtual SPU (6), pinned to big cores |
| RSX thread | dedicated thread running the FIFO walker and presentation |
| Fallback JIT | deprioritised pool, never pinned to the frame core |

Guest priorities map onto Android thread priorities (`android.os.Process.setThreadPriority` from
the framework side, `setpriority` where permitted). SPU threads busy-wait on channels; the
channel implementation uses `eventfd`/futex so a waiting SPU sleeps instead of burning a core.

### 3.3 HLE layer

- A flat NID → handler table. `NID = first 4 bytes of SHA-1(name + 16-byte PS3 suffix)`, read
  little-endian. Generated from our own HLE sources by `tools/nidgen`, so a NID can never drift
  from its implementation.
- Calls arrive from lifted import stubs: `ps3_hle_call(nid, c)`. The generic bridge marshals
  `r3..r10` → C arguments and the return value back to `r3`.
- **Pointer translation:** any API taking or returning a pointer needs a host↔guest translation
  wrapper, not the generic path. These wrappers are per-signature and hand-checked; they are the
  single largest source of subtle HLE bugs.
- Struct-heavy APIs (`cellGcmSys` config, `cellSaveData` param, `cellSpurs` attributes) get typed
  accessors generated from a description file, so BE layout is decoded once and tested.
- Unimplemented NIDs: log once with library+name, return a documented default, increment the
  coverage gap counter. Strict mode turns the gap into a build failure for the title gate.

### 3.4 SPU runtime

- **Local store:** 256 KB aligned buffer per virtual SPU; DMA moves bytes with BE semantics
  preserved (the store is guest-ordered memory, not host-ordered).
- **MFC:** `get`/`put` with tag groups, `barrier`, `list` transfers and completion counters.
  Transfers are queued per SPU and executed by the DMA engine on the SPU thread; completion
  signals through the tag-status channel and wakes the waiting SPU thread.
- **Channels:** mailbox (bidirectional 32-bit with count), signal-notify-1/2, event, tag-status,
  `MFC_WrTagMask`, reservation, `SPU_RdDec`, `SPU_WrOutIntrMbox`. Ordering is modelled per channel
  as the ISA specifies — this is where "it works on my title" bugs live, so it is conformance-tested.
- **SPURS:** workloads, tasks, job queues, event flags, policy modules, `cellSpursJq`. The SPURS
  kernel image itself is lifted as an SPU image; the *scheduling* surface is HLE. This split is
  what makes runtime-loaded jobs visible to the hash table.

### 3.5 Fallback engine

- Vendored RPCS3 PPU/SPU LLVM recompilers for ARM64, isolated in `libfallback_jit.so`.
- Shares `ppu_ctx`/`spu_ctx` layouts with AOT code, so the boundary is a call, not a context
  copy. AOT→JIT enters through the same dispatcher; JIT→AOT returns through the address registry.
- Code pages are dual-mapped (`memfd_create` + `PROT_EXEC` alias), keeping the main library
  read-only and the JIT's W^X workaround contained.
- Every translation records `(guest_pc, reason, duration)`. The overlay shows
  `AOT / HLE / JIT` as percentages; `aotc coverage` turns it into a per-function backlog.

## 4. RSX and presentation

```
guest code ──► cellGcmSys (HLE) ──► FIFO in XDR ──► RSX command processor ──► Vulkan
                 state/refs                              │
                                                         ├─ shader variant lookup (AOT SPIR-V)
                                                         ├─ pipeline cache (pre-seeded)
                                                         └─ draw / blit / flip
```

- The command processor walks the FIFO exactly as the guest wrote it: NV4097-class method
  packets, jump/call/return in the FIFO, reference registers, semaphore acquire/release, report
  writes.
- State tracking is table-driven; each method updates a compact state block. Draw calls snapshot
  the state, resolve the shader variant by hash, and emit Vulkan commands.
- Vulkan specifics: one device, 2–3 frames in flight, `VK_KHR_android_surface` swapchain with the
  display's refresh mode, subpasses mapped from PS3 render targets, `VK_EXT_robustness2` optional,
  format fallbacks for DXT/BC when the GPU lacks them (decode on upload, cache the result).
- Presentation timing: guest vblank is modelled by the flip handler; the frame limiter and vsync
  mode are runtime settings because titles differ in what they expect.

## 5. Pack format (`game.aotpkg`, v1)

```
manifest.json          # schema, title id, disc hash, toolchain id, feature flags, ABIs, sizes
ppu/libgame_ppu.so     # AOT PPU code + registration tables
ppu/libgame_ppu_cold.so# optional cold partition
spu/libgame_spu.so     # AOT SPU code (+ per-image dispatch tables)
spu/images.json        # image inventory + content hashes
shaders/*.spv          # canonical shader variants
shaders/variants.json  # state-hash -> spv mapping
pipeline.bin           # pipeline cache seed (portable part only)
patches/*.toml         # per-title runtime patches (timing, HLE quirks)
symbols.map            # optional, stripped for release
COVERAGE.json          # predicted AOT/HLE/JIT split + known gaps
```

The pack is signed; the app verifies signature and `toolchain id` before loading, so a pack built
by an incompatible compiler version refuses to run instead of crashing.

### 5.1 v1 container rules

Implemented in `aotc/pack/pack.cpp`; tests in `tests/pack_test.cpp`.

- **Container:** ZIP, stored entries only (no compression, no ZIP64, no encryption, no
  multi-disk, no archive comment). A pack is capped below 2 GiB.
- **Determinism:** entries are written in name order, `manifest.json` first, with a fixed DOS
  timestamp and no extra fields. The same inputs produce identical bytes.
- **Names:** relative, forward slashes, no `.`/`..` segment, no backslash, no control characters.
  A pack may not carry `manifest.json` as a payload entry.
- **Integrity:** each entry has its ZIP CRC-32. `manifest.json` also stores `payload_crc32`, a
  CRC-32 over the sorted `(name, data)` pairs, so a reordered or partially rewritten archive is
  caught even if a per-entry CRC were recomputed.
- **Manifest:** flat JSON object, schema 1, fields `schema`, `title_id`, `title`, `toolchain_id`,
  `abi` (must be `arm64-v8a`), `created` (ISO-8601 UTC, from `SOURCE_DATE_EPOCH` when set),
  `entry_count` (includes `manifest.json`) and `payload_crc32` (8 hex digits). Unknown fields are
  rejected: a v1 reader never silently drops something it does not understand.
- **Load gate:** `aotps3::pack::verify_pack` compares the manifest `toolchain_id` with
  `aotps3::toolchain_id()`. A mismatch is a clean refusal, not a crash.

## 6. Consistency rules that keep this debuggable

1. **One guest function = one host function**, named `fn_<vaddr>`. Panic traces and profiles then
   read like guest addresses with no symbol translation.
2. **Guest PC is recoverable everywhere:** the dispatcher records the current function per
   thread; every HLE call can report `(caller function, call site, NID)`.
3. **Every optimisation is a flag** (`--pin-regs`, `--closed-world`, `--fast-math=<profile>`), so a
   regression can be bisected by turning one off.
4. **The interpreter is the oracle.** A slow reference interpreter exists for tests and for
   differential fuzzing; it never ships as a silent fallback.
