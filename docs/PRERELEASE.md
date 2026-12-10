# AOT-PS3 pre-release 0.2.0

This document describes exactly what the pre-release APK does, and what it does not do. Keep it
accurate: a prerelease that overstates itself is worse than no build at all.

Up: [../README.md](../README.md) · Plan: [PLAN.md](PLAN.md) · Architecture: [ARCHITECTURE.md](ARCHITECTURE.md)

---

## 1. Install

Two ways to get the APK:

- Download `aotps3-prerelease-0.2.0.apk` from the GitHub pre-release. The
  [Android pre-release workflow](../.github/workflows/android-release.yml) builds and publishes
  it on GitHub's machines, with no PC.
- Build it yourself with `android/build_apk.sh`, then install it:

```bash
adb install -r dist/aotps3-prerelease-0.2.0.apk
```

The workflow signs with the repository secrets when they exist: `ANDROID_KEYSTORE_BASE64`,
`ANDROID_KEYSTORE_PASS`, `ANDROID_KEY_ALIAS`, `ANDROID_KEY_PASS`. Without them it makes a
throwaway key, and Android refuses to update an earlier install.

- Package `dev.aotps3`, version code 2, version name `0.2.0-prerelease`.
- Android 10 (API 29) or newer, `arm64-v8a` only, 16 KB-aligned native libraries.
- Signed with the repository debug key. It is not a Play-ready build.
- Debug keystore: `dist/debug.keystore` (password `android`). Treat it as public.

## 2. What the app does

Three buttons, all local, all offline:

| Button | Input | What happens |
|---|---|---|
| Choose a PS3 ISO | A disc image you own | Reads `PS3_GAME/PARAM.SFO`, extracts `EBOOT.BIN`, analyses it, writes a pack |
| Choose a decrypted EBOOT.ELF | An ELF you produced yourself | Analyses the image, writes a pack |
| Open PS3 firmware (.PUP) | A firmware update file | Lists the package and its segments. Nothing is written |

The analysis pack lands in the app's files directory:

```
/data/data/dev.aotps3/files/<TITLE_ID>.aotpkg
```

It is a `game.aotpkg` v1 archive with three stored entries:

- `analysis/report.json` — title, image kind, segment counts, function count, instruction
  counts (decoded and unknown), call and syscall counts, and `"executable_payload": false`.
- `analysis/functions.txt` — up to 4096 `.opd` descriptors, address, TOC and first mnemonic.
- `analysis/README.txt` — the same "analysis only" notice in plain words.

## 3. What is real

- **ISO9660 reader.** Primary volume descriptor, directory walks, file extraction with pread.
- **PARAM.SFO reader.** Both byte orders.
- **PUP reader.** Header, segment table, digest table, published segment names.
- **SELF reader.** Version, header type, control entries, encrypted and compressed flags.
- **Crypto.** SHA-1, SHA-256, HMAC-SHA1, AES-128-CBC decryption, checked against FIPS 180-4,
  FIPS 197, NIST SP 800-38A and RFC 2202 vectors.
- **ELF reader.** ELF64 big-endian PowerPC, `PT_LOAD` segments, `.opd` discovery from `e_entry`,
  bounds checks on every table.
- **PPU classifier.** Primary and common extended opcodes, with an explicit unknown count.

## 4. What is not real

- **No translation.** There is no PPU or SPU lifter. No ARM64 code is produced. The pack has no
  executable payload.
- **No decryption.** SELF and PUP payloads stay encrypted. The project ships no Sony keys, and
  the app will not decrypt with keys it does not have. A decrypted `EBOOT.ELF` is the supported
  input.
- **No runtime.** No HLE layer, no RSX, no fallback JIT. Nothing executes guest code.
- **No compatibility.** No title can start, so no compatibility claim is made.

## 5. Firmware keys

The PUP digest check and the AES code are in the engine so a future build can use them with
keys the user supplies at run time. The repository, the APK and the pack contain no key
material, and a scan of the artifacts is part of the release checklist. See
[LEGAL.md](LEGAL.md).

## 6. Before calling it 0.3.0

1. Run the app on a physical ARM64 device and confirm the three flows and the pack path.
2. Add the PPU lifter (plan P1.6) and emit one translation unit per function.
3. Ship a "Hello PPU" pack that executes a hand-written lifted loop on the device (plan P0.7).
4. Keep this document in step with what the app actually does.
