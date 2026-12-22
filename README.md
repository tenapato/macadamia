# Macadamia

A tough nut to crack: PS4 games, recompiled to run natively on Android handhelds.

> **Status: planning.** There is nothing to install or run yet.

Macadamia aims to be a general, open-source PS4 recompiler. One Android app will take your own game dump, translate its x86-64 code to ARM64 on the device, and run it with Vulkan graphics. Each game gets a profile; the core stays free of game-specific code.

- **First device:** AYN Thor (Snapdragon 8 Gen 2, Adreno 740)
- **First game:** Shadow of the Colossus
- **Plan:** [docs/PLAN.md](docs/PLAN.md)

## No game files

This repo never contains games, firmware, keys, recompiled game code, or shader caches made from a game. You need your own dump of a game you own.

## Credits

The plan is to build on these projects. None of their code is in this repo yet; each import will be recorded with its source, commit and licence.

- [Bloodborne Android Rebuild Tool](https://github.com/ducvd89/Bloodborne-android-rebuild-tool) by ducvd89
- [ShadowOfTheColossus-Android](https://github.com/AjncSystem/ShadowOfTheColossus-Android) by AjncSystem
- [shadPS4](https://github.com/shadps4-emu/shadPS4), [FEX](https://github.com/FEX-Emu/FEX), [LLVM](https://llvm.org) and [Mesa Turnip](https://gitlab.freedesktop.org/mesa/mesa)

## Licence

GPL-3.0-or-later. See [LICENSE](LICENSE).

Macadamia is an unofficial project, not affiliated with or endorsed by Sony Interactive Entertainment, any game publisher, or the projects above.
