# AOT-PS3 pre-release 0.3.0

This document describes exactly what the pre-release APK does, and what it does not do. Keep it
accurate: a prerelease that overstates itself is worse than no build at all.

Up: [../README.md](../README.md) · Plan: [PLAN.md](PLAN.md) · Architecture: [ARCHITECTURE.md](ARCHITECTURE.md)

---

## 1. Install

Two ways to get the APK:

- Download `aotps3-prerelease-0.3.0.apk` from the GitHub pre-release. The
  [Android pre-release workflow](../.github/workflows/android-release.yml) builds and publishes
  it on GitHub's machines, with no PC.
- Build it yourself with `android/build_apk.sh`, then install it:

```bash
adb install -r dist/aotps3-prerelease-0.3.0.apk
```

The workflow signs with the repository secrets when they exist: `ANDROID_KEYSTORE_BASE64`,
`ANDROID_KEYSTORE_PASS`, `ANDROID_KEY_ALIAS`, `ANDROID_KEY_PASS`. Without them it makes a
throwaway key, and Android refuses to update an earlier install.

- Package `dev.aotps3`, version code 3, version name `0.3.0-prerelease`.
- Android 10 (API 29) or newer, `arm64-v8a` only, 16 KB-aligned native libraries.
- Signed with the repository debug key. It is not a Play-ready build.
- Debug keystore: `dist/debug.keystore` (password `android`). Treat it as public.

## 2. The keys file

The app ships no key material. To decrypt your own SELF files, put the ERK and RIV of your
firmware keyset in a text file and load it with **Load your keys file**:

```
# my keys
erk = 00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff
riv = 00112233445566778899aabbccddeeff
```

`erk` is 32 bytes (64 hex digits), `riv` is 16 bytes (32 hex digits). Other lines are ignored,
so one file can serve several tools. A file without both values is refused. The file is copied
into the app's private storage (`/data/data/dev.aotps3/files/keys.txt`) and is used only there.

A SELF that carries a per-title licence (NPDRM) needs more than ERK/RIV. This build does not
implement the NPDRM layer, and it reports that instead of writing a broken image.

## 3. What the app does

Five buttons, all local, all offline:

| Button | Input | What happens |
|---|---|---|
| Load your keys file | A text file with `erk` and `riv` | Copies it into the app's private storage |
| Choose a PS3 ISO | A disc image you own | Reads `PS3_GAME/PARAM.SFO`, extracts `EBOOT.BIN`, decrypts it with your keys, analyses it, writes a pack |
| Choose EBOOT.BIN or EBOOT.ELF | A SELF or a plain ELF you produced | Decrypts a SELF when keys are loaded, then analyses the image |
| Install firmware (.PUP) | A firmware update file | Writes every segment to `files/firmware/` and decrypts each SELF module to `.elf` |
| List firmware contents (.PUP) | A firmware update file | Lists package version, segments, names and digest presence |

Output paths:

```
/data/data/dev.aotps3/files/<TITLE_ID>.aotpkg
/data/data/dev.aotps3/files/firmware/<segment-id>.bin
/data/data/dev.aotps3/files/firmware/<segment-id>.elf
```

The pack is a `game.aotpkg` v1 archive with three stored entries:

- `analysis/report.json` — title, image kind, decryption status, segment counts, function count,
  instruction counts (decoded and unknown), call and syscall counts, and
  `"executable_payload": false`.
- `analysis/functions.txt` — up to 4096 `.opd` descriptors, address, TOC and first mnemonic.
- `analysis/README.txt` — the same "analysis only" notice in plain words.

## 4. What is real

- **SELF decryption.** The metadata block (AES-256-CBC with ERK/RIV), the metadata table
  (AES-128-CTR), every encrypted section (AES-128-CTR, own key and IV), zlib-compressed sections,
  and the rebuild of a plain ELF from the container's own ELF header, program headers and section
  headers. The step order matches RPCS3's published implementation; no code was copied from it.
- **Firmware extraction.** PUP header and both tables, per-segment extraction to disk, and the
  decryption of every SELF module found in the package.
- **zlib decoder.** Written for this project, with stored, fixed and dynamic Huffman blocks and
  an Adler-32 check. Tested against streams made by zlib 1.3.
- **Crypto.** SHA-1, SHA-256, HMAC-SHA1, AES-128-CBC (both directions), AES-256-CBC (both
  directions) and AES-128-CTR, checked against FIPS 180-4, FIPS 197, NIST SP 800-38A and
  RFC 2202 vectors.
- **ISO9660 reader, PARAM.SFO reader, ELF reader** and the **PPU classifier**, unchanged from
  0.2.0.

## 5. What is not real

- **No translation.** There is no PPU or SPU lifter. No ARM64 code is produced. The pack has no
  executable payload.
- **No runtime.** No HLE layer, no RSX, no fallback JIT. Nothing executes guest code.
- **No compatibility.** No title can start, so no compatibility claim is made.
- **No NPDRM.** A per-title licence is not processed. `erk`/`riv` alone open a plain (non-NPDRM)
  SELF.

Decrypting a SELF is necessary to run a game, and it is far from sufficient. A playable title
needs, at least: a PPU lifter, an HLE layer for the `cell*` and `sys_*` surface, an RSX command
processor with a Vulkan backend, SPU support for the titles that use SPURS, and a guest memory
and thread model. Those are the M1–M6 milestones in [PLAN.md](PLAN.md); they are not in this
build and cannot be switched on.

## 6. Before calling it 0.4.0

1. Run the app on a physical ARM64 device and confirm decryption against a real `EBOOT.BIN`
   whose keys the tester owns.
2. Add the NPDRM layer so PSN packages can be read too.
3. Start the PPU lifter (plan P1.6) and emit one translation unit per function.
4. Ship a "Hello PPU" pack that executes a hand-written lifted loop on the device (plan P0.7).
5. Keep this document in step with what the app actually does.
