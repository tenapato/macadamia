# Macadamia

A tough nut to crack: PS4 games, recompiled to run natively on Android handhelds.

> **Status: early development.** The app installs and checks your device: its recompiler, processor and graphics. Shadow of the Colossus starts and reaches gameplay on the AYN Thor, slowly and without most of its sound.

Macadamia aims to be a general, open-source PS4 recompiler. One Android app will take your own game dump, translate its x86-64 code to ARM64 on the device, and run it with Vulkan graphics. Each game gets a profile; the core stays free of game-specific code.

- **First device:** AYN Thor (Snapdragon 8 Gen 2, Adreno 740)
- **First game:** Shadow of the Colossus
- **Plan:** [docs/PLAN.md](docs/PLAN.md)

## Releases

[Releases](https://github.com/tenapato/macadamia/releases) has the app (APK) and, for developers, the recompiler alone (zip). [CHANGELOG.md](CHANGELOG.md) lists what changed.

The source came first: when that page is still empty, the first public app has not been released yet.

The app needs a 64-bit ARM device with Android 12 or later and Vulkan 1.3. The app brings its own graphics driver ([Macadamia Turnip](https://github.com/tenapato/macadamia-turnip), for Adreno 7xx): the Thor's built-in driver cannot build the renderer's shaders.

The app opens on a library of your games. To add one, tap **Add game** and pick the PKG of your own dump: the app unpacks it into its folder, and you can leave the app while it works. Packages straight from the store are encrypted and cannot be opened. You can also copy an unpacked folder with `eboot.bin` to `Android/data/io.github.tenapato.macadamia/files/game/CUSA08809` (or `CUSA08034`). Uninstalling the app deletes the games and the saves in it, but not your PKG. To keep the saves, use **Save a copy** on the game's page first, and **Restore** after installing the app again.

When a game stops, its page offers **Save a report**; when it looks wrong, open the menu in the game (L3 + R3) and choose **Report a problem**. Both make one file with the logs, the versions, the device and, while the game runs, a picture. You see what is in it first, and the app sends nothing by itself.

Work happens on `feat/...` branches. Every merge into `main` that changes the app is published by itself as a pre-release. The version marked **Latest** was also tested on a device. [CONTRIBUTING.md](CONTRIBUTING.md) has the details.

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

## Build the app

After the steps above:

```sh
brew install openjdk@21 glslang && brew install --cask android-commandlinetools
sdkmanager --sdk_root=$HOME/Library/Android/sdk "platforms;android-36" "build-tools;35.0.0" "ndk;28.2.13676358" "cmake;3.31.5"
android/build.sh --install     # fetches the submodules, builds the APK and installs it
android/check.sh               # runs the app's own checks on the device
```

The first build makes a signing key in `~/.android/macadamia`. Keep a copy: Android only updates an app signed with the same key.

## No game files

This repo never contains games, firmware, keys, recompiled game code, or shader caches made from a game. You need your own dump of a game you own.

## Credits

The recompiler in `compiler/` is a modified version of the [Bloodborne Android Rebuild Tool](https://github.com/ducvd89/Bloodborne-android-rebuild-tool) by ducvd89, with fixes from [ds3-recomp](https://github.com/Lazaer-YZY/ds3-recomp) by Lazaer-YZY. [docs/PROVENANCE.md](docs/PROVENANCE.md) lists sources, commits and changes.

The PS4 runtime, renderer and loader in `android/` are a modified version of [ShadowOfTheColossus-Android](https://github.com/AjncSystem/ShadowOfTheColossus-Android) by AjncSystem, which builds on [ShadowOfTheColossus-PC](https://github.com/AjncSystem/ShadowOfTheColossus-PC) and [shadPS4](https://github.com/shadps4-emu/shadPS4).

Also used: [Mesa](https://mesa3d.org) (the graphics driver), [ps4-pkg-tools](https://github.com/xXJSONDeruloXx/ps4-pkg-tools) (opens packages), [FEX](https://github.com/FEX-Emu/FEX), [LLVM](https://llvm.org), [SDL](https://github.com/libsdl-org/SDL), [libadrenotools](https://github.com/bylaws/libadrenotools) and others. The app shows all their licences in its settings.

## Licence

GPL-3.0-or-later. See [LICENSE](LICENSE).

Macadamia is an unofficial project, not affiliated with or endorsed by Sony Interactive Entertainment, any game publisher, or the projects above.
