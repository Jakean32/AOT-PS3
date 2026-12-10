**Pre-release.** This build decrypts your own SELF files with your own keys and
reads a firmware package. It still does not play a game.

### Install

1. Download `aotps3-prerelease-0.3.0.apk`.
2. Allow install from this source on the phone.
3. Open **AOT-PS3 pre-release**.

Android 10 or newer, arm64 only. If an earlier build is installed with a
different signing key, uninstall it first.

### New in 0.3.0

- **SELF decryption, the way RPCS3 does it.** Load a keys file with `erk` and
  `riv`, then open an `EBOOT.BIN`. The app decrypts the 0x40-byte metadata block
  with AES-256-CBC, the metadata table with AES-128-CTR, and every encrypted
  section with AES-128-CTR under its own key and IV. Compressed sections are
  inflated with the app's own zlib decoder. The result is a plain ELF image.
- **Firmware install.** Open a `PS3UPDAT.PUP`: every segment is written to the
  app's files directory under `firmware/`, and each SELF module among them is
  decrypted to a `.elf` with your keys.
- **The analysis runs on the decrypted code.** Function count, instruction
  classes and the pack are produced from the decrypted image, not from an
  already dumped ELF.
- **New crypto.** AES-256-CBC, AES-128-CTR, AES-CBC encryption for the tests,
  and a zlib/DEFLATE decoder, all checked against the FIPS and NIST vectors.

### What it still does not do

- **No PPU or SPU to ARM64 translation.** No game runs. This is the next large
  piece of work, not a setting.
- **No RSX graphics backend.** There is no Vulkan renderer for the PS3 GPU.
- **No HLE system libraries.** `cellGsmSys`, `cellSpurs`, `cellFs` and the rest
  do not exist yet.
- **No keys are included.** The app decrypts only with a keys file you supply.
  A SELF that needs a per-title licence (NPDRM) needs more than `erk`/`riv`, and
  this build says so instead of guessing.

### Legal

This project ships no Sony code, keys, firmware or game data. Use your own
disc and your own keys. Decryption of your own media is your responsibility.

Details: [docs/PRERELEASE.md](docs/PRERELEASE.md).
