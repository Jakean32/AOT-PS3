**Pre-release.** This build does not play a game yet. It is the phone-side front
end: the app opens a disc, reads firmware containers and analyses a game's code
on the phone.

### Install

1. Download `aotps3-prerelease-0.2.0.apk`.
2. Allow install from this source on the phone.
3. Open **AOT-PS3 pre-release**.

Android 10 or newer, arm64 only. If an earlier build is installed with a
different signing key, uninstall it first.

### What it does now

- Opens a PS3 ISO, reads `PS3_GAME/PARAM.SFO` and pulls out `EBOOT.BIN`.
- Lists the structure of a PS3 firmware update package (`.PUP`) and of a SELF
  file. Structure only. No Sony key is in the app.
- Parses a decrypted `EBOOT.ELF` (ELF64 big-endian PowerPC), walks the `.opd`
  function descriptors and classifies every instruction.
- Writes `<TITLE_ID>.aotpkg` with `analysis/report.json` and
  `analysis/functions.txt` to the app's private files directory.

### What it does not do

- No PPU or SPU to ARM64 translation, so no game runs.
- No SELF or PUP payload decryption. The app ships no keys and no firmware.
- The pack has no executable code and its report says so.

Details: [docs/PRERELEASE.md](docs/PRERELEASE.md).

### Legal

This project ships no Sony code, keys, firmware or game data. Use your own
disc and your own keys. Decryption of your own media is your responsibility.
