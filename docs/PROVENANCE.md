# Where the code comes from

| Path | Source | Commit | Licence |
|---|---|---|---|
| `compiler/` | [Bloodborne Android Rebuild Tool](https://github.com/ducvd89/Bloodborne-android-rebuild-tool) by ducvd89 and contributors, imported with its history | `6ebb33b` | GPL-3.0-or-later with section 7 terms ([ADDITIONAL_TERMS.md](../compiler/ADDITIONAL_TERMS.md)); third-party parts in [NOTICES](../compiler/NOTICES) |
| `compiler/src` (five fixes) | [ds3-recomp](https://github.com/Lazaer-YZY/ds3-recomp) by Lazaer-YZY, `patches/rebuild-tool/0001`–`0005` | `0b962d1` | GPL-3.0-or-later |
| `android/` | [ShadowOfTheColossus-Android](https://github.com/AjncSystem/ShadowOfTheColossus-Android) by AjncSystem and contributors, with code of shadPS4 and SotC-PC (`gpu/VENDOR.txt`, `runtime/VENDOR.txt`) | `682117c` | GPL-2.0-or-later |
| `android/app/src/main/cpp/gpu/third_party/` | Libraries copied by the project above: AMD's register headers (`gcn`), AMD FSR headers (`amd-fsr-sdk`), DejaVu Sans (`fonts`), half, Dear ImGui, magic_enum, miniz, the RenderDoc API header, sirit with SPIRV-Headers, stb | as in the project above | each its own, in its folder or file header |
| `android/externals/` | Submodules at the commits the project above uses | see `git submodule status` | each its own, collected by `scripts/licenses.sh` |
| `android/turnip/` (downloaded by `android/fetch-turnip.sh`) | [Macadamia Turnip](https://github.com/tenapato/macadamia-turnip): Mesa `fdae82f` with two patches by AjncSystem | `v1.0.0` | MIT |
| `android/pkg-tool/` (downloaded by `android/build-pkg-tool.sh`) | [ps4-pkg-tools](https://github.com/xXJSONDeruloXx/ps4-pkg-tools), shadPS4's package code, with `android/patches/pkg-tool` (`0000`–`0001` by ducvd89, `0002` ours) | `45baeda` | GPL-2.0-or-later |
| `android/gradle/wrapper/`, `android/gradlew` | The Gradle wrapper, only used to build (the jar is the official one of Gradle 4.1, it starts Gradle 8.13); `gradlew` comes from the project above | – | Apache-2.0 (wrapper), GPL-3.0-or-later (`gradlew`) |
| `tests/recomp/`, `tools/`, `scripts/`, the app's icons | Written for Macadamia. `GuestState` in `host/host.cpp` follows the layout in `compiler/docs/RECOMP_ABI.md` | – | GPL-3.0-or-later |

FEX is not in this repository: `compiler/fetch-fex.sh` downloads FEX 2609.1 (MIT) when the compiler is built. FEX does not accept
AI-written contributions, so do not send changes made here to FEX.

## What Macadamia changed in `compiler/`

This is a modified version of the Rebuild Tool, not an official release of it. `macadamia-recomp --version` says so and names the original.

- Removed: PKG import, Bloodborne's game checks, the window, patch catalogs, Windows and Linux packaging.
- Module names come from `link.json`. They are never guessed. An image may have no modules.
- The lift base is chosen so that no constant in the program looks like an address of the image.
- x86 memory ordering is on by default (`--tso=full`). It was off.
- `--llvm-bin` links without an Android NDK, for tests only. `--runtime-soname` names the runtime library.

- Three wrong translations fixed, each found by comparing with the original x86-64 code (`tests/recomp`):
  - A return is matched by its address and its stack. Two fibers waiting at the same call no longer get each other's saved registers.
  - Floating-point operations no longer move across a change of the rounding mode.
  - `crc32` with a 64-bit operand passes a 32-bit accumulator on ARM64.
- Long runs of scalar float loads use one barrier for the run (`--tso=full`; `--no-float-runs` turns it off).
- Barriers keep vector accesses in order with integer ones inside a function (`--vector-order`). The original leaves them unordered.
- `arm64/build-android.sh` builds the compiler for the phone on a Mac. It replaces the Linux scripts `arm64/build.sh` and `package-android.sh`.

Not adapted yet: the documents in `compiler/docs/` and `compiler/README.md`, which still
describe the original tool.

## What Macadamia changed in `android/`

Left out of the import (`scripts/vendor-sotc-android.sh`), so not in this repository or its history:

- **`runtime_ngs2.c`**, the software mixer from HayatoG/tlg_pc: it is marked "GPL-2.0" without "or later", which cannot be combined with
  GPL-3.0. `android_stubs.c` makes the silent stand-ins of `runtime_sotc.c` answer instead: games will have no sound through that library
  until we have our own mixer, or permission for this one. Do not copy from that file.
- Artwork of the game (icons, launcher pictures, screenshots), and the updater, which would replace this app with the upstream's.

Changed: name, package, icon and manifest; a library with a page per game, `Checks` and an importer for packages replace the launcher; the
driver in the app (Macadamia Turnip) is the default; reading back results of the graphics chip waits for less. `build.sh` builds on a Mac or
Linux and puts the recompiler into the APK. The full list is the git history since the import (`5ebc1ca`).

## Licences in the app

`scripts/licenses.sh` copies the licence of every part into the APK (Settings, Licences) and into the recompiler's zip. A new dependency needs a
line there and one in the table above. `scripts/check-paths.py` keeps folder names of the building computer out of both files.

## Taking fixes from upstream

For `android/`: `scripts/vendor-sotc-android.sh <commit>`, then `git subtree merge --prefix=android vendor/sotc-android`. For `compiler/`:

`git fetch upstream-recompiler && git subtree merge --prefix=compiler upstream-recompiler/main`, where `upstream-recompiler` is a remote for the
Rebuild Tool. Then run `tests/recomp/run.py` and update the commit above.
