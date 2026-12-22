# Macadamia

A tough nut to crack: PS4 games, recompiled to run natively on Android handhelds.

> **Status: early development.** The recompiler translates small test programs. No game runs yet, and there is no app to install.

Macadamia aims to be a general, open-source PS4 recompiler. One Android app will take your own game dump, translate its x86-64 code to ARM64 on the device, and run it with Vulkan graphics. Each game gets a profile; the core stays free of game-specific code.

- **First device:** AYN Thor (Snapdragon 8 Gen 2, Adreno 740)
- **First game:** Shadow of the Colossus
- **Plan:** [docs/PLAN.md](docs/PLAN.md)

## Releases

[Releases](https://github.com/tenapato/macadamia/releases) has the recompiler for Android, for developers. [CHANGELOG.md](CHANGELOG.md) lists what changed. There is no app yet.

`scripts/release.sh` builds, packs and tests a release; `scripts/release.sh --publish` also puts it on GitHub.

## Build and test the recompiler

On an Apple Silicon Mac with the Xcode command line tools and Homebrew:

```sh
brew install cmake ninja llvm lld
cmake -S compiler -B build/compiler -G Ninja \
  -DBB_RECOMP_CC=$(brew --prefix llvm)/bin/clang -DBB_RECOMP_CXX=$(brew --prefix llvm)/bin/clang++ \
  -DBB_RECOMP_LLVM_DIR=$(brew --prefix llvm)/lib/cmake/llvm
cmake --build build/compiler
tests/recomp/run.py
```

The tests build small PS4-style programs, recompile them, and compare the ARM64 result with the original x86-64 code running under Rosetta. Without Rosetta, `--no-reference` only compares the recompiled builds with each other.

### On a phone

```sh
compiler/arm64/build-android.sh          # downloads the NDK and LLVM's source (about 1.2 GB), then builds the recompiler for Android
brew install --cask android-platform-tools
tests/recomp/run.py --device --bench     # with the phone connected and USB debugging on
```

The phone recompiles the test programs itself, runs them, and the results are checked. Only `/data/local/tmp/macadamia` on the phone is written.

## No game files

This repo never contains games, firmware, keys, recompiled game code, or shader caches made from a game. You need your own dump of a game you own.

## Credits

The recompiler in `compiler/` is a modified version of the [Bloodborne Android Rebuild Tool](https://github.com/ducvd89/Bloodborne-android-rebuild-tool) by ducvd89, with fixes from [ds3-recomp](https://github.com/Lazaer-YZY/ds3-recomp) by Lazaer-YZY. [docs/PROVENANCE.md](docs/PROVENANCE.md) lists sources, commits and changes.

The plan is to also build on:

- [ShadowOfTheColossus-Android](https://github.com/AjncSystem/ShadowOfTheColossus-Android) by AjncSystem
- [shadPS4](https://github.com/shadps4-emu/shadPS4), [FEX](https://github.com/FEX-Emu/FEX), [LLVM](https://llvm.org) and [Mesa Turnip](https://gitlab.freedesktop.org/mesa/mesa)

## Licence

GPL-3.0-or-later. See [LICENSE](LICENSE).

Macadamia is an unofficial project, not affiliated with or endorsed by Sony Interactive Entertainment, any game publisher, or the projects above.
